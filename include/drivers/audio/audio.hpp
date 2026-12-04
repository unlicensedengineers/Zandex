#pragma once

#include <idrv/idrv.h>

// Audio output devices (audio plan steps 2, 4 and 6). Drivers register
// through IdrvKernelApi::audioRegister (.idrv modules: HDA) or call
// registerDevice directly (built in: USB Audio Class on xHCI). A device can go
// away (a USB headset unplugged): unregisterDevice marks it gone, and when the
// same context registers again (plugged back in) the slot comes back, so
// indices stay stable. One writer at a time owns a device's stream: the
// AudioTest syscall (step 2's test path) or an Audio handle (the Audio
// syscall, src/cpu/syscall/audio.cpp: the ring is mapped into the owner,
// normally audio-manager). Writers sleep on the device's context, which the
// driver's interrupt wakes (periodInterrupt, jackInterrupt; for modules
// through IDRV_IRQ_AUDIO_PERIOD and IDRV_IRQ_AUDIO_JACK in ModuleInterrupt::Run).
// Everything here runs under the big kernel lock.
//
// A driver's ops and context stay valid for good (also after it is gone);
// after unregisterDevice its ops must be harmless (start fails, position
// stands still, close frees what open made).
namespace Audio {

// What a writer that owns the stream is told at each period interrupt (an
// Audio handle uses it to keep the hardware's position and catch underruns
// even while its owner is not running).
struct Listener {
    virtual void onPeriod() = 0;

protected:
    ~Listener() = default;
};

struct Device {
    const IdrvAudioOps* ops;
    void* context;
    bool present;         // false once unregistered (unplugged)
    bool busy;            // a writer has the stream open
    uint64_t wakes;       // period interrupts that woke the writer (periodInterrupt)
    uint64_t jackEvents;  // jack changes the driver reported (jackInterrupt)
    Listener* listener;   // the open Audio handle's stream, if any
};

constexpr size_t kMaxDevices = 8;

// Adds a device, or brings back the gone one with this context; false when
// every slot is taken. ops and context stay the driver's for good.
bool registerDevice(const IdrvAudioOps* ops, void* context);
// The device with this context is gone (unplugged): writers waiting on it
// are woken and see it.
void unregisterDevice(void* context);

// The first present device, or nullptr if there is none.
Device* first();
// The number of slots (present or gone), and the one at `index` (nullptr past
// the end).
size_t count();
Device* at(size_t index);
// Bumped whenever a device registers or goes; Wait on any Audio handle
// returns when it changes (audio-manager follows plugs this way).
uint64_t changeCount();

// A driver's interrupt finished a period for `context`: counts it on the
// device registered with that context, tells its listener and wakes its
// writer.
void periodInterrupt(void* context);
// ...or its jacks changed: counts the change and wakes the writer.
void jackInterrupt(void* context);

} // namespace Audio
