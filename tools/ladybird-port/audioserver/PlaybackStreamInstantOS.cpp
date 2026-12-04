/*
 * InstantOS's audio backend for the AudioServer (tools/ladybird-port/audioserver,
 * copied into Services/AudioServer by build-ladybird.sh).
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/AtomicRefCounted.h>
#include <AK/ConditionVariable.h>
#include <AK/Format.h>
#include <AK/Math.h>
#include <AK/Mutex.h>
#include <AK/Time.h>
#include <AK/Vector.h>
#include <AudioServer/PlatformAudio.h>
#include <AudioServer/PlaybackStreamInstantOS.h>
#include <LibThreading/Thread.h>

#include <instantos/audio.h>
#include <unistd.h>

namespace Audio {

// audio-manager mixes at the device's rate in stereo float, so a stream in that format goes into the mix as it is,
// without its resampler.
static constexpr u32 SAMPLE_RATE = IA_DEVICE_RATE;
static constexpr u32 CHANNEL_COUNT = 2;
// audio-manager takes a 10 ms period at a time: asking the mixer for less would only cost calls.
static constexpr u32 PERIOD_FRAMES = SAMPLE_RATE / 100;
// The smallest ring audio-manager makes.
static constexpr u32 MINIMUM_RING_FRAMES = 1024;
// How often a stream that could not be opened is tried again, while the callback runs at the wall clock's pace.
static constexpr i64 REOPEN_INTERVAL_MS = 1000;
// A new stream is filled to two periods first, and the fill then grows by an eighth of what each request gets, to
// the whole ring after about 160 ms. Filling the ring at once took 40 ms from the mixer the moment playback resumed,
// before the media sink's pipeline (which keeps only 60 ms decoded ahead in its client ring) had made more: the first
// sound of a page often had a 10-30 ms gap at 60 ms in (run-sound-suite.sh's WAV, under KVM).
static constexpr u32 START_FILL_FRAMES = 2 * PERIOD_FRAMES;
static constexpr u32 FILL_GROWTH_DIVISOR = 8;

// Every call into audio-manager is made on the stream's own thread, which owns the ia_stream: the control functions
// only queue tasks for it. While playing, the thread keeps the stream's ring as full as the target latency asks,
// sleeping on the ring's futex, which audio-manager bumps whenever it takes a period. While suspended no stream is
// open at all, so audio-manager can give the device back when nothing plays.
class PlaybackStreamInstantOS::State final : public AtomicRefCounted<State> {
public:
    enum class TaskKind : u8 {
        Resume,
        Drain,
        Discard,
        Volume,
        DataAvailable,
    };

    State(OutputState initial_output_state, u32 target_latency_ms, AudioDataRequestCallback data_request_callback)
        : m_data_request_callback(move(data_request_callback))
        , m_ring_frames(max(MINIMUM_RING_FRAMES, SAMPLE_RATE * target_latency_ms / 1000))
        , m_mode(initial_output_state == OutputState::Playing ? Mode::Playing : Mode::Suspended)
    {
    }

    void start()
    {
        auto thread = MUST(Threading::Thread::try_create("Audio Output"sv, [self = NonnullRefPtr(*this)] {
            return self->thread_main();
        }));
        thread->start();
        thread->detach();
    }

    NonnullRefPtr<Core::ThreadedPromise<void>> enqueue(TaskKind kind, double volume = 0)
    {
        auto promise = Core::ThreadedPromise<void>::create();
        MutexLocker locker(m_mutex);
        if (m_stop) {
            promise->reject(Error::from_string_literal("The InstantOS playback stream has stopped"));
            return promise;
        }
        m_tasks.append({ .kind = kind, .promise = promise, .volume = volume });
        m_wake_condition.signal();
        return promise;
    }

    void notify_data_available()
    {
        MutexLocker locker(m_mutex);
        m_tasks.append({ .kind = TaskKind::DataAvailable, .promise = nullptr, .volume = 0 });
        m_wake_condition.signal();
    }

    void stop()
    {
        MutexLocker locker(m_mutex);
        m_stop = true;
        m_wake_condition.signal();
    }

private:
    enum class Mode : u8 {
        Suspended,
        Playing,
        // The callback had less than was asked for: no more requests until notify_data_available().
        Underrun,
    };

    struct Task {
        TaskKind kind;
        RefPtr<Core::ThreadedPromise<void>> promise;
        double volume;
    };

    intptr_t thread_main()
    {
        while (true) {
            Vector<Task> tasks;
            bool stop = false;
            {
                MutexLocker locker(m_mutex);
                while (m_tasks.is_empty() && !m_stop && m_mode != Mode::Playing)
                    m_wake_condition.wait();
                tasks = move(m_tasks);
                stop = m_stop;
            }
            for (auto& task : tasks)
                run(task);
            if (stop) {
                close_stream();
                return 0;
            }
            if (m_mode == Mode::Playing)
                pump();
        }
    }

    void run(Task& task)
    {
        switch (task.kind) {
        case TaskKind::Resume:
            m_mode = Mode::Playing;
            break;
        case TaskKind::DataAvailable:
            if (m_mode == Mode::Underrun)
                m_mode = Mode::Playing;
            break;
        case TaskKind::Drain:
            if (m_open) {
                auto& ring = *m_stream.ring;
                u64 queued_ms = (ring.write_pos - ring.read_pos) * 1000 / SAMPLE_RATE;
                // Until audio-manager has taken all of it; then it is in the device's buffer, which plays out in the
                // latency audio-manager keeps there.
                (void)ia_drain(&m_stream, queued_ms + 500);
                usleep(m_device_latency_frames * 1'000'000ull / SAMPLE_RATE);
                close_stream();
            }
            m_mode = Mode::Suspended;
            break;
        case TaskKind::Discard:
            // Closing the stream drops what it still has queued.
            close_stream();
            m_mode = Mode::Suspended;
            break;
        case TaskKind::Volume:
            m_volume = static_cast<float>(clamp(task.volume, 0.0, 1.0));
            if (m_open && ia_set_volume(&m_stream, m_volume, 0) != IA_OK) {
                task.promise->reject(Error::from_string_literal("audio-manager did not set the stream's volume"));
                return;
            }
            break;
        }
        if (task.promise)
            task.promise->resolve();
    }

    bool open_stream()
    {
        auto now = MonotonicTime::now();
        if (now < m_next_open_attempt)
            return false;
        int status = ia_open(&m_stream, SAMPLE_RATE, CHANNEL_COUNT, IA_FORMAT_F32, m_ring_frames);
        if (status != IA_OK) {
            if (!m_open_failure_reported)
                warnln("PlaybackStreamInstantOS: audio-manager did not open a stream ({}); playing into nothing", status);
            m_open_failure_reported = true;
            m_next_open_attempt = now + AK::Duration::from_milliseconds(REOPEN_INTERVAL_MS);
            return false;
        }
        m_open = true;
        m_open_failure_reported = false;
        m_fill_frames = min(START_FILL_FRAMES, m_stream.capacity);
        // What audio-manager keeps queued on the device once it has mixed a frame: part of every frame's latency.
        ia_reply reply;
        if (ia_master(IA_KEEP, IA_KEEP, &reply) == IA_OK)
            m_device_latency_frames = reply.latency_frames;
        if (m_volume != 1.0f)
            (void)ia_set_volume(&m_stream, m_volume, 0);
        return true;
    }

    void close_stream()
    {
        if (!m_open)
            return;
        ia_close(&m_stream);
        m_open = false;
    }

    // One round of playing: fill the ring up to the fill level, or wait until a period of it is free.
    void pump()
    {
        if (!m_open && !open_stream()) {
            play_into_nothing();
            return;
        }
        auto& ring = *m_stream.ring;
        if (ring.closed) {
            // audio-manager dropped the stream (it went away, or the output did): a new one is opened at once.
            warnln("PlaybackStreamInstantOS: audio-manager closed the stream");
            close_stream();
            return;
        }

        i32 seen = ring.read_seq;
        u32 queued_frames = m_stream.capacity - ia_writable(&m_stream);
        if (queued_frames + PERIOD_FRAMES > m_fill_frames) {
            ia__wait(&m_stream, seen, 20);
            return;
        }

        u32 room = m_fill_frames - queued_frames;
        auto starts_playing_at = MonotonicTime::now() + AK::Duration::from_time_units(queued_frames + m_device_latency_frames, 1, SAMPLE_RATE);
        m_buffer.resize(room * CHANNEL_COUNT);
        auto samples = m_data_request_callback(m_buffer.span(), starts_playing_at);
        u32 frames = min<u32>(room, samples.size() / CHANNEL_COUNT);
        if (frames > 0) {
            (void)ia_write(&m_stream, samples.data(), frames, 0);
            m_fill_frames = min(m_stream.capacity, m_fill_frames + frames / FILL_GROWTH_DIVISOR);
        }
        if (frames < room) {
            // Nothing more for now. Draining tells audio-manager that the end of what was written is no underrun of
            // its own; the next write clears it.
            ring.draining = 1;
            m_mode = Mode::Underrun;
        }
    }

    // Without a stream the callback still runs at the wall clock's pace, so the clients' clocks go on and playback
    // continues silently, as on a null output, until a stream opens again.
    void play_into_nothing()
    {
        m_buffer.resize(PERIOD_FRAMES * CHANNEL_COUNT);
        (void)m_data_request_callback(m_buffer.span(), MonotonicTime::now());
        MutexLocker locker(m_mutex);
        if (m_tasks.is_empty() && !m_stop)
            m_wake_condition.wait_for(AK::Duration::from_milliseconds(PERIOD_FRAMES * 1000 / SAMPLE_RATE));
    }

    AudioDataRequestCallback m_data_request_callback;
    u32 const m_ring_frames;

    Mutex m_mutex;
    ConditionVariable m_wake_condition { m_mutex };
    Vector<Task> m_tasks;
    bool m_stop { false };

    // The stream thread's own.
    Mode m_mode;
    ia_stream m_stream {};
    bool m_open { false };
    bool m_open_failure_reported { false };
    // How much of the ring to keep filled (START_FILL_FRAMES).
    u32 m_fill_frames { 0 };
    MonotonicTime m_next_open_attempt { MonotonicTime::now() };
    u32 m_device_latency_frames { 0 };
    float m_volume { 1.0f };
    Vector<float> m_buffer;
};

NonnullRefPtr<PlaybackStream::CreatePromise> create_platform_playback_stream(OutputState initial_output_state, u32 target_latency_ms, PlaybackStream::AudioDataRequestCallback data_request_callback)
{
    return PlaybackStreamInstantOS::create(initial_output_state, target_latency_ms, move(data_request_callback));
}

NonnullRefPtr<PlaybackStream::CreatePromise> PlaybackStreamInstantOS::create(OutputState initial_output_state, u32 target_latency_ms, AudioDataRequestCallback&& data_request_callback)
{
    auto promise = CreatePromise::construct();
    // Without audio-manager the tab plays into nothing (Tabs.cpp's fallback). Without a device it still gets a stream:
    // audio-manager has one as soon as a device is plugged in.
    ia_reply reply;
    if (ia_master(IA_KEEP, IA_KEEP, &reply) != IA_OK) {
        promise->reject(Error::from_string_literal("audio-manager is not running"));
        return promise;
    }
    auto state = make_ref_counted<State>(initial_output_state, target_latency_ms, move(data_request_callback));
    state->start();
    promise->resolve(adopt_ref(*new PlaybackStreamInstantOS(move(state))));
    return promise;
}

PlaybackStreamInstantOS::PlaybackStreamInstantOS(NonnullRefPtr<State> state)
    : m_state(move(state))
{
}

PlaybackStreamInstantOS::~PlaybackStreamInstantOS()
{
    m_state->stop();
}

SampleSpecification PlaybackStreamInstantOS::sample_specification() const
{
    return { SAMPLE_RATE, ChannelMap::stereo() };
}

NonnullRefPtr<Core::ThreadedPromise<void>> PlaybackStreamInstantOS::resume()
{
    return m_state->enqueue(State::TaskKind::Resume);
}

NonnullRefPtr<Core::ThreadedPromise<void>> PlaybackStreamInstantOS::drain_buffer_and_suspend()
{
    return m_state->enqueue(State::TaskKind::Drain);
}

NonnullRefPtr<Core::ThreadedPromise<void>> PlaybackStreamInstantOS::discard_buffer_and_suspend()
{
    return m_state->enqueue(State::TaskKind::Discard);
}

void PlaybackStreamInstantOS::notify_data_available()
{
    m_state->notify_data_available();
}

NonnullRefPtr<Core::ThreadedPromise<void>> PlaybackStreamInstantOS::set_volume(double volume)
{
    return m_state->enqueue(State::TaskKind::Volume, volume);
}

}
