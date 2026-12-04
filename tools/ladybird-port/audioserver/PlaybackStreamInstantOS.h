/*
 * InstantOS's audio backend for the AudioServer (tools/ladybird-port/audioserver,
 * copied into Services/AudioServer by build-ladybird.sh).
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/NonnullRefPtr.h>
#include <LibAudio/PlaybackStream.h>

namespace Audio {

// A device stream played by audio-manager, InstantOS's sound service, which mixes every program's streams into the
// audio device (<instantos/audio.h>). One thread per stream does all the talking to it.
class PlaybackStreamInstantOS final : public PlaybackStream {
public:
    static NonnullRefPtr<CreatePromise> create(OutputState initial_output_state, u32 target_latency_ms, AudioDataRequestCallback&&);

    virtual ~PlaybackStreamInstantOS() override;

    virtual SampleSpecification sample_specification() const override;

    virtual NonnullRefPtr<Core::ThreadedPromise<void>> resume() override;
    virtual NonnullRefPtr<Core::ThreadedPromise<void>> drain_buffer_and_suspend() override;
    virtual NonnullRefPtr<Core::ThreadedPromise<void>> discard_buffer_and_suspend() override;

    virtual void notify_data_available() override;

    virtual NonnullRefPtr<Core::ThreadedPromise<void>> set_volume(double) override;

private:
    class State;

    explicit PlaybackStreamInstantOS(NonnullRefPtr<State>);

    NonnullRefPtr<State> m_state;
};

}
