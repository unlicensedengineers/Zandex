// See audio_manager_instantos.h.

#include "media/audio/instantos/audio_manager_instantos.h"

#include <instantos/audio.h>

#include <stdlib.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

#include "base/logging.h"
#include "base/memory/raw_ptr.h"
#include "base/threading/platform_thread.h"
#include "base/time/time.h"
#include "media/audio/fake_audio_input_stream.h"
#include "media/base/audio_bus.h"
#include "media/base/audio_glitch_info.h"
#include "media/base/audio_parameters.h"
#include "media/base/audio_sample_types.h"
#include "media/base/channel_layout.h"

namespace media {

namespace {

// audio-manager mixes at the device's rate, 48 kHz: streams at that rate
// skip its resampler, and Chromium resamples better anyway.
constexpr int kRate = IA_DEVICE_RATE;
// Chromium's buffers: 10 ms.
constexpr int kFramesPerBuffer = kRate / 100;
// What audio-manager and the device hold after a frame leaves the ring
// (its default latency, 30 ms ahead of the device, plus a period).
constexpr base::TimeDelta kDeviceDelay = base::Milliseconds(40);

// One stream: a thread asks Chromium for a buffer whenever the ring has room
// for one and writes it there, interleaved float. The ring is kept short
// (about 60 ms) so the delay Chromium is told stays small and true.
class InstantOSOutputStream : public AudioOutputStream,
                              public base::PlatformThread::Delegate {
 public:
  InstantOSOutputStream(AudioManagerInstantOS* manager, const AudioParameters& params)
      : manager_(manager),
        params_(params),
        bus_(AudioBus::Create(params)),
        interleaved_(static_cast<size_t>(params.frames_per_buffer()) * params.channels()) {}
  InstantOSOutputStream(const InstantOSOutputStream&) = delete;
  InstantOSOutputStream& operator=(const InstantOSOutputStream&) = delete;
  ~InstantOSOutputStream() override { DCHECK(!opened_); }

  // AudioOutputStream:
  bool Open() override {
    if (params_.channels() < 1 || params_.channels() > 2) {
      LOG(ERROR) << "instantos audio: " << params_.channels() << " channels";
      return false;
    }
    const int ring = std::max(3 * params_.frames_per_buffer(), params_.sample_rate() * 60 / 1000);
    const int status = ia_open(&stream_, params_.sample_rate(), params_.channels(),
                               IA_FORMAT_F32, static_cast<uint32_t>(ring));
    if (status != IA_OK) {
      LOG(ERROR) << "instantos audio: ia_open failed (" << status << ")";
      return false;
    }
    opened_ = true;
    return true;
  }

  void Start(AudioSourceCallback* callback) override {
    if (!opened_ || running_) return;
    callback_ = callback;
    stop_.store(false);
    ia_pause(&stream_, 0);
    if (!base::PlatformThread::CreateWithType(0, this, &thread_,
                                              base::ThreadType::kRealtimeAudio)) {
      LOG(ERROR) << "instantos audio: no thread";
      callback->OnError(AudioSourceCallback::ErrorType::kUnknown);
      return;
    }
    running_ = true;
  }

  void Stop() override {
    if (!running_) return;
    stop_.store(true);
    base::PlatformThread::Join(thread_);
    running_ = false;
    callback_ = nullptr;
    // What is queued plays out; nothing more comes until Start.
    stream_.ring->draining = 1;
  }

  void SetVolume(double volume) override { volume_.store(volume); }
  void GetVolume(double* volume) override { *volume = volume_.load(); }

  void Close() override {
    Stop();
    if (opened_) {
      ia_close(&stream_);
      opened_ = false;
    }
    manager_->ReleaseOutputStream(this);   // deletes this
  }

  void Flush() override {}

  // base::PlatformThread::Delegate:
  void ThreadMain() override {
    base::PlatformThread::SetName("InstantOSAudio");
    const int frames = params_.frames_per_buffer();
    const int rate = params_.sample_rate();
    while (!stop_.load()) {
      if (stream_.ring->closed) {
        callback_->OnError(AudioSourceCallback::ErrorType::kUnknown);
        return;
      }
      const int32_t seen = stream_.ring->read_seq;
      if (ia_writable(&stream_) < static_cast<uint32_t>(frames)) {
        ia__wait(&stream_, seen, 20);
        continue;
      }
      const uint64_t queued = stream_.ring->write_pos - stream_.ring->read_pos;
      const base::TimeDelta delay =
          base::Microseconds(static_cast<int64_t>(queued) * 1000000 / rate) + kDeviceDelay;
      AudioGlitchInfo glitches;
      const uint64_t underruns = stream_.ring->underruns;
      if (underruns != underruns_) {
        glitches.duration = base::Milliseconds(10) * static_cast<int64_t>(underruns - underruns_);
        glitches.count = static_cast<unsigned>(underruns - underruns_);
        underruns_ = underruns;
      }
      const int got = callback_->OnMoreData(delay, base::TimeTicks::Now(), glitches, bus_.get());
      // Chromium leaves the rest of the bus as it was: a short buffer is
      // padded with silence, so the stream keeps its pace.
      if (got < frames) bus_->ZeroFramesPartial(got, frames - got);
      const double volume = volume_.load();
      if (volume != 1.0) bus_->Scale(static_cast<float>(volume));
      bus_->ToInterleaved<Float32SampleTypeTraits>(base::span(interleaved_));
      // Once a second with INSTANTOS_AUDIO_LOG set: what Chromium gave.
      if (log_) {
        float peak = 0;
        for (float v : interleaved_) peak = std::max(peak, std::abs(v));
        peak_ = std::max(peak_, peak);
        given_ += got;
        if (++buffers_ % 100 == 0) {
          LOG(ERROR) << "instantos audio: " << buffers_ << " buffers, " << given_
                     << " frames given, peak " << peak_ << ", volume " << volume
                     << ", ring " << queued << " queued";
          peak_ = 0;
          given_ = 0;
        }
      }
      if (ia_write(&stream_, interleaved_.data(), static_cast<uint32_t>(frames), 1) < 0) {
        callback_->OnError(AudioSourceCallback::ErrorType::kUnknown);
        return;
      }
    }
  }

 private:
  const raw_ptr<AudioManagerInstantOS> manager_;
  const AudioParameters params_;
  std::unique_ptr<AudioBus> bus_;
  std::vector<float> interleaved_;
  ia_stream stream_{};
  bool opened_ = false;
  bool running_ = false;
  raw_ptr<AudioSourceCallback> callback_ = nullptr;
  base::PlatformThreadHandle thread_;
  std::atomic<bool> stop_{false};
  std::atomic<double> volume_{1.0};
  uint64_t underruns_ = 0;
  const bool log_ = getenv("INSTANTOS_AUDIO_LOG") != nullptr;
  uint64_t buffers_ = 0;
  int64_t given_ = 0;
  float peak_ = 0;
};

}  // namespace

AudioManagerInstantOS::AudioManagerInstantOS(std::unique_ptr<AudioThread> audio_thread,
                                             AudioLogFactory* audio_log_factory)
    : AudioManagerBase(std::move(audio_thread), audio_log_factory) {
  SetMaxOutputStreamsAllowed(32);
}

AudioManagerInstantOS::~AudioManagerInstantOS() = default;

bool AudioManagerInstantOS::HasAudioOutputDevices() {
  return true;
}

bool AudioManagerInstantOS::HasAudioInputDevices() {
  return false;
}

const std::string_view AudioManagerInstantOS::GetName() {
  return "InstantOS";
}

AudioOutputStream* AudioManagerInstantOS::MakeStream(const AudioParameters& params) {
  return new InstantOSOutputStream(this, params);
}

AudioOutputStream* AudioManagerInstantOS::MakeLinearOutputStream(
    const AudioParameters& params,
    const LogCallback& log_callback) {
  return MakeStream(params);
}

AudioOutputStream* AudioManagerInstantOS::MakeLowLatencyOutputStream(
    const AudioParameters& params,
    const std::string& device_id,
    const LogCallback& log_callback) {
  return MakeStream(params);
}

AudioInputStream* AudioManagerInstantOS::MakeLinearInputStream(
    const AudioParameters& params,
    const std::string& device_id,
    const LogCallback& log_callback) {
  return FakeAudioInputStream::MakeFakeStream(this, params);
}

AudioInputStream* AudioManagerInstantOS::MakeLowLatencyInputStream(
    const AudioParameters& params,
    const std::string& device_id,
    const LogCallback& log_callback) {
  return FakeAudioInputStream::MakeFakeStream(this, params);
}

AudioParameters AudioManagerInstantOS::GetPreferredOutputStreamParameters(
    const std::string& output_device_id,
    const AudioParameters& input_params) {
  // Stereo at the device's rate; Chromium mixes and resamples to it.
  return AudioParameters(AudioParameters::AUDIO_PCM_LOW_LATENCY,
                         ChannelLayoutConfig::Stereo(), kRate, kFramesPerBuffer);
}

AudioParameters AudioManagerInstantOS::GetInputStreamParameters(const std::string& device_id) {
  return AudioParameters(AudioParameters::AUDIO_PCM_LOW_LATENCY,
                         ChannelLayoutConfig::Stereo(), kRate, kFramesPerBuffer);
}

}  // namespace media
