// Chromium's sound on InstantOS: output streams through audio-manager
// (<instantos/audio.h>), which mixes every program's streams into the audio
// device. Copied to media/audio/instantos by build.sh; audio_manager_linux.cc
// makes it on InstantOS (patch-chromium.py). No input yet (fake streams).

#ifndef MEDIA_AUDIO_INSTANTOS_AUDIO_MANAGER_INSTANTOS_H_
#define MEDIA_AUDIO_INSTANTOS_AUDIO_MANAGER_INSTANTOS_H_

#include <memory>
#include <string>

#include "media/audio/audio_manager_base.h"

namespace media {

class MEDIA_EXPORT AudioManagerInstantOS : public AudioManagerBase {
 public:
  AudioManagerInstantOS(std::unique_ptr<AudioThread> audio_thread,
                        AudioLogFactory* audio_log_factory);
  AudioManagerInstantOS(const AudioManagerInstantOS&) = delete;
  AudioManagerInstantOS& operator=(const AudioManagerInstantOS&) = delete;
  ~AudioManagerInstantOS() override;

  // AudioManager:
  bool HasAudioOutputDevices() override;
  bool HasAudioInputDevices() override;
  const std::string_view GetName() override;

  // AudioManagerBase:
  AudioOutputStream* MakeLinearOutputStream(const AudioParameters& params,
                                            const LogCallback& log_callback) override;
  AudioOutputStream* MakeLowLatencyOutputStream(const AudioParameters& params,
                                                const std::string& device_id,
                                                const LogCallback& log_callback) override;
  AudioInputStream* MakeLinearInputStream(const AudioParameters& params,
                                          const std::string& device_id,
                                          const LogCallback& log_callback) override;
  AudioInputStream* MakeLowLatencyInputStream(const AudioParameters& params,
                                              const std::string& device_id,
                                              const LogCallback& log_callback) override;
  AudioParameters GetInputStreamParameters(const std::string& device_id) override;

 protected:
  AudioParameters GetPreferredOutputStreamParameters(
      const std::string& output_device_id,
      const AudioParameters& input_params) override;

 private:
  AudioOutputStream* MakeStream(const AudioParameters& params);
};

}  // namespace media

#endif  // MEDIA_AUDIO_INSTANTOS_AUDIO_MANAGER_INSTANTOS_H_
