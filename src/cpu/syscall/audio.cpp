// The Audio syscall (audio plan step 4): audio devices for userland. A
// device's stream has one owner at a time (audio-manager), which gets the
// device's ring mapped into its address space and an Audio handle. The owner
// writes samples ahead of the hardware and says how far it has written; the
// kernel follows the hardware's read position at every period interrupt
// (Audio::Listener), so an underrun is caught even while the owner is not
// running: it is counted, logged and the ring silenced (the hardware would
// otherwise loop the stale ring). Wait sleeps on the device's context, which
// the driver's period and jack interrupts wake.
//
// The stream lives as long as the handle or the ring's mapping (a
// MappedObject, so fork, split and exec keep it alive like any mapping); when
// both are gone it is stopped and closed and the device is free again.

#include <cpu/syscall/syscall.hpp>
#include <common/string.hpp>
#include <cpu/cereal/cereal.hpp>
#include <cpu/process/handles.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/syscall/user_mapping.hpp>
#include <drivers/audio/audio.hpp>
#include <memory/mapped_object.hpp>
#include <memory/pmm.hpp>
#include <memory/vmm.hpp>
#include <time/tsc_timer.hpp>

namespace {

// A device without preferredFormat plays this (HDA's: 48000 Hz stereo s16).
constexpr uint32_t kRate = 48000;
constexpr uint32_t kChannels = 2;
constexpr uint32_t kBits = 16;
constexpr uint32_t kDefaultPeriods = 8;
// Underruns logged one by one, then every kLogEvery-th (a stuck writer would
// otherwise fill the log at 100 lines a second).
constexpr uint64_t kLogFirst = 8;
constexpr uint64_t kLogEvery = 100;

// Appends text or a decimal to a line that goes to the log in one write.
struct Line {
    char text[192];
    size_t length = 0;

    Line& add(const char* s) {
        while (*s && length + 1 < sizeof(text)) text[length++] = *s++;
        text[length] = '\0';
        return *this;
    }
    Line& add(uint64_t value) {
        char digits[21];
        int i = 20;
        digits[i] = '\0';
        do {
            digits[--i] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value);
        return add(&digits[i]);
    }
    void write() {
        add("\n");
        Cereal::get().write(text);
    }
};

class AudioStream final : public MappedObject, public Audio::Listener {
public:
    Audio::Device* device = nullptr;
    uint8_t* ring = nullptr;
    uint32_t ringBytes = 0;
    uint32_t periodBytes = 0;
    uint64_t bytesPerSecond = 0;   // of the open format

    // The position, unwrapped: bytes the hardware has read since Start, and
    // what the owner says it has written.
    bool running = false;
    uint64_t played = 0;
    uint64_t written = 0;
    uint64_t underruns = 0;
    uint64_t seenWakes = 0;     // the device's wakes at the owner's last Wait

    void retain() override { ++refs; }
    void release() override {
        if (--refs == 0) {
            finish();
        }
    }

    void onPeriod() override {
        if (running) {
            follow();
        }
    }

    void start(uint64_t alreadyWritten) {
        played = 0;
        written = alreadyWritten;
        underruns = 0;
        silenced = false;
        lastPosition = 0;
        lastPeriods = 0;
        startNs = lastLookNs = time_get_uptime_ns();
        running = device->ops->start(device->context) == IDRV_OK;
    }

    void stop() {
        if (running) {
            follow();
            device->ops->stop(device->context);
            running = false;
            // A Wait on this stream in another thread returns now (the owner
            // may be moving to another device).
            Scheduler::get().wakeChannel(device->context);
        }
    }

    // Brings `played` up to the hardware and checks it against `written`.
    void follow() {
        const IdrvAudioOps* ops = device->ops;
        const uint32_t position = ops->position(device->context) % ringBytes;
        uint64_t advanced = (position + ringBytes - lastPosition) % ringBytes;
        lastPosition = position;
        // The position only says where in the ring the hardware is; if no one
        // looked for longer than the ring lasts (interrupts held off), whole
        // laps went by. The time since the last look says how many. Only while
        // the stream moves, so a dead DMA does not look like progress.
        const uint64_t nowNs = time_get_uptime_ns();
        const uint64_t periods = ops->periodsDone(device->context);
        if (advanced || periods != lastPeriods) {
            const uint64_t expected = (nowNs - lastLookNs) * bytesPerSecond / 1000000000ull;
            if (expected > advanced + ringBytes / 2) {
                advanced += (expected - advanced + ringBytes / 2) / ringBytes * ringBytes;
            }
        }
        lastLookNs = nowNs;
        lastPeriods = periods;
        played += advanced;

        if (played > written) {
            // Nothing new was written for what the hardware is about to play:
            // silence the whole ring once, so it plays zeros, not the old ring
            // over and over, until the owner catches up.
            if (!silenced) {
                silenced = true;
                ++underruns;
                memset(ring, 0, ringBytes);
                if (underruns <= kLogFirst || underruns % kLogEvery == 0) {
                    Line().add("[audio] underrun ").add(underruns).add(": played ").add(played)
                        .add(" bytes, written ").add(written).add(" (")
                        .add((nowNs - startNs) / 1000000).add(" ms into the stream)").write();
                }
            }
        } else {
            silenced = false;
        }
    }

    // The last reference: the stream ends and the device is free.
    void finish() {
        stop();
        device->ops->close(device->context);
        device->listener = nullptr;
        device->busy = false;
        Line().add("[audio] stream closed: ").add(underruns).add(" underruns").write();
        delete this;
    }

private:
    uint32_t refs = 1;
    bool silenced = false;
    uint32_t lastPosition = 0;
    uint64_t lastPeriods = 0;
    uint64_t lastLookNs = 0;
    uint64_t startNs = 0;
};

void retainStream(void* object) { static_cast<AudioStream*>(object)->retain(); }
void releaseStream(void* object) { static_cast<AudioStream*>(object)->release(); }

template <size_t N>
void copyName(char (&out)[N], const char* name) {
    size_t i = 0;
    for (; name && name[i] && i + 1 < N; ++i) out[i] = name[i];
    out[i] = '\0';
}

// The format the device plays best (its driver's word, else HDA's).
void preferredFormat(const Audio::Device& device, IdrvAudioConfig& config) {
    config = {};
    config.rate = kRate;
    config.channels = kChannels;
    config.format = IDRV_AUDIO_FORMAT_S16LE;
    if (IDRV_AUDIO_HAS(device.ops, preferredFormat)) {
        IdrvAudioConfig preferred {};
        if (device.ops->preferredFormat(device.context, &preferred) == IDRV_OK && preferred.rate &&
            preferred.channels) {
            config.rate = preferred.rate;
            config.channels = preferred.channels;
        }
    }
}

uint64_t fromDriver(int result) {
    if (result == IDRV_OK) return 0;
    return result < 0 ? static_cast<uint64_t>(static_cast<int64_t>(result)) : syscall_error(SysErrIO);
}

void fillInfo(const Audio::Device& device, size_t index, AudioDeviceInfo& info) {
    memset(&info, 0, sizeof(info));
    copyName(info.name, device.ops->name);
    IdrvAudioConfig format;
    preferredFormat(device, format);
    info.rate = format.rate;
    info.channels = format.channels;
    info.bits = kBits;
    info.busy = device.busy ? 1 : 0;
    info.present = device.present ? 1 : 0;
    info.index = static_cast<uint32_t>(index);
    const IdrvAudioOps* ops = device.ops;
    if (IDRV_AUDIO_HAS(ops, describe)) {
        ops->describe(device.context, info.label, sizeof(info.label));
        info.label[sizeof(info.label) - 1] = '\0';
    }
    if (!info.label[0]) copyName(info.label, ops->name);
    if (!device.present) return;   // what it says about its hardware no longer holds
    if (IDRV_AUDIO_HAS(ops, volumeRange)) {
        IdrvAudioVolumeRange range {};
        uint32_t step = 0;
        uint32_t muted = 0;
        if (ops->volumeRange(device.context, &range, &step, &muted) == IDRV_OK) {
            info.volumeSteps = range.steps;
            info.volumeStepCentiDb = range.stepCentiDb;
            info.volumeZeroDbStep = range.zeroDbStep;
            info.hasMute = range.hasMute;
            info.volumeStep = step;
            info.muted = muted;
        }
    }
    if (IDRV_AUDIO_HAS(ops, jacks)) {
        info.jacks = ops->jacks(device.context);
    }
}

uint32_t jacksOf(const Audio::Device& device) {
    return IDRV_AUDIO_HAS(device.ops, jacks) ? device.ops->jacks(device.context) : 0;
}

} // namespace

uint64_t Syscall::sys_audio(uint64_t command, uint64_t a, uint64_t b, uint64_t c) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) {
        return syscall_error(SysErrInvalid);
    }
    const AudioCommand which = static_cast<AudioCommand>(command);

    if (which == AudioCommand::Info) {
        Audio::Device* device = Audio::at(a);
        if (!device) return syscall_error(SysErrNoDevice);
        AudioDeviceInfo info;
        fillInfo(*device, a, info);
        return copyToUser(b, &info, sizeof(info)) ? 0 : syscall_error(SysErrFault);
    }

    if (which == AudioCommand::Open) {
        if (!current->isPrivileged()) return syscall_error(SysErrPermission);
        Audio::Device* device = Audio::at(a);
        if (!device || !device->present) return syscall_error(SysErrNoDevice);
        AudioOpenArgs args;
        if (!copyFromUser(&args, b, sizeof(args))) return syscall_error(SysErrFault);
        if (device->busy) return syscall_error(SysErrBusy);
        IdrvAudioConfig config;
        preferredFormat(*device, config);
        if (args.rate) config.rate = args.rate;
        if (args.channels) config.channels = args.channels;
        if (config.channels < 1 || config.channels > 8 || config.rate < 8000 || config.rate > 192000) {
            return syscall_error(SysErrInvalid);
        }
        const uint32_t frameBytes = config.channels * kBits / 8;
        // 10 ms by default, in whole frames and a multiple of 128 bytes.
        uint32_t periodBytes = args.periodBytes;
        if (!periodBytes) {
            periodBytes = (config.rate / 100) * frameBytes;
            periodBytes = (periodBytes + 127) / 128 * 128;
            while (periodBytes % frameBytes) periodBytes += 128;
        }
        const uint32_t periods = args.periods ? args.periods : kDefaultPeriods;
        if (periodBytes % 128 != 0 || periodBytes % frameBytes != 0 || periods < 2 || periods > 32) {
            return syscall_error(SysErrInvalid);
        }
        config.periodBytes = periodBytes;
        config.periods = periods;
        void* ringPointer = nullptr;
        const int opened = device->ops->open(device->context, &config, &ringPointer);
        if (opened != IDRV_OK || !ringPointer) {
            if (opened == IDRV_OK) device->ops->close(device->context);
            return opened == IDRV_OK ? syscall_error(SysErrIO) : fromDriver(opened);
        }
        // The driver's ring is contiguous DMA memory reached through the
        // direct map (IdrvKernelApi::dmaAlloc), page aligned.
        const uint64_t ringVirt = reinterpret_cast<uint64_t>(ringPointer);
        const uint64_t base = VMM::DirectMapBase();
        const uint64_t ringPhys = base ? ringVirt - base : ringVirt;
        const uint64_t ringBytes = uint64_t(periodBytes) * periods;
        const uint64_t pages = (ringBytes + PMM::PAGE_SIZE - 1) / PMM::PAGE_SIZE;

        AudioStream* stream = new AudioStream();
        if (!stream) {
            device->ops->close(device->context);
            return syscall_error(SysErrNoMemory);
        }
        stream->device = device;
        stream->ring = static_cast<uint8_t*>(ringPointer);
        stream->ringBytes = static_cast<uint32_t>(ringBytes);
        stream->periodBytes = periodBytes;
        stream->bytesPerSecond = uint64_t(config.rate) * frameBytes;
        stream->seenWakes = device->wakes;
        device->busy = true;
        device->listener = stream;

        // The stream's first reference is the handle's; the mapping takes its
        // own. Any failure below drops what was taken, which closes it again.
        const uint64_t address = mapFramesIntoCurrent(stream, ringPhys, pages);
        if (!address) {
            stream->release();
            return syscall_error(SysErrNoMemory);
        }
        const uint64_t handle = current->getHandleTable()->allocate(
            HandleType::Audio, HandleRightRead | HandleRightWrite | HandleRightMap | HandleRightControl,
            stream, retainStream, releaseStream);
        if (handle == static_cast<uint64_t>(-1) || handle == 0) {   // allocate fails with -1
            unmapRangeOfCurrent(address, pages * PMM::PAGE_SIZE);
            stream->release();
            return syscall_error(SysErrNoMemory);
        }
        args.periodBytes = periodBytes;
        args.periods = periods;
        args.rate = config.rate;
        args.channels = config.channels;
        args.handle = handle;
        args.ring = address;
        args.ringBytes = static_cast<uint32_t>(ringBytes);
        if (!copyToUser(b, &args, sizeof(args))) {
            current->getHandleTable()->close(handle);
            unmapRangeOfCurrent(address, pages * PMM::PAGE_SIZE);
            return syscall_error(SysErrFault);
        }
        Line().add("[audio] stream opened on ").add(device->ops->name).add(": ").add(uint64_t(periods))
            .add(" periods of ").add(uint64_t(periodBytes)).add(" bytes").write();
        return 0;
    }

    AudioStream* stream = static_cast<AudioStream*>(
        current->getHandleTable()->getObject(a, HandleType::Audio));
    if (!stream) {
        return syscall_error(SysErrBadFile);
    }
    Audio::Device* device = stream->device;
    // An unplugged device: the owner learns it from any call but Stop (and
    // closes the handle; the stream then ends).
    if (!device->present && which != AudioCommand::Stop) {
        if (which == AudioCommand::Wait) stream->running = false;
        return syscall_error(SysErrNoDevice);
    }

    switch (which) {
    case AudioCommand::Start:
        if (stream->running) return syscall_error(SysErrBusy);
        stream->start(b);
        return stream->running ? 0 : syscall_error(SysErrIO);

    case AudioCommand::Stop:
        stream->stop();
        return 0;

    case AudioCommand::SetVolume: {
        const IdrvAudioOps* ops = device->ops;
        if (!IDRV_AUDIO_HAS(ops, setVolume)) return syscall_error(SysErrOperationNotSupported);
        return fromDriver(ops->setVolume(device->context, static_cast<uint32_t>(b), c ? 1u : 0u));
    }

    case AudioCommand::Wait: {
        AudioWaitArgs args;
        if (!copyFromUser(&args, b, sizeof(args))) return syscall_error(SysErrFault);
        // The owner's word on what it has written stands until the next one;
        // it never goes backwards.
        if (args.written > stream->written) stream->written = args.written;
        if (stream->running) stream->follow();

        uint64_t status = 0;
        // Held across the sleep: another thread may close the handle and
        // unmap the ring meanwhile.
        stream->retain();
        const uint64_t deadline = args.timeoutMs ? time_get_uptime_ms() + args.timeoutMs : 0;
        // A period since the last Wait, or a jack change the caller has not
        // seen, returns at once; else sleep on the device until one comes.
        // The check and the block are one step under the big kernel lock, so
        // no wake is lost; a signal must be checked before blocking (a pending
        // SIGKILL would end the thread inside schedule()).
        while (device->wakes == stream->seenWakes && device->jackEvents == args.jackEvents && deadline &&
               device->present && stream->running) {
            if (current->hasDeliverableSignal()) {
                status = syscall_error(SysErrInterrupted);
                break;
            }
            if (time_get_uptime_ms() >= deadline) break;
            current->sleepUntil(deadline, true);
            current->beginWaitChannels();
            current->addWaitChannel(device->context);
            current->setState(ProcessState::Blocked);
            Scheduler::get().scheduleFromSyscall();
            current->clearSleep();
            current->endWaitChannels();
        }
        if (stream->running) stream->follow();
        stream->seenWakes = device->wakes;

        args.played = stream->played;
        args.periods = stream->running ? device->ops->periodsDone(device->context) : 0;
        args.underruns = stream->underruns;
        args.jackEventsNow = device->jackEvents;
        args.jacks = jacksOf(*device);
        args.running = stream->running ? 1 : 0;
        if (!device->present && status == 0) {
            stream->running = false;   // unplugged while waiting
            status = syscall_error(SysErrNoDevice);
        }
        stream->release();   // may end the stream if the handle and ring went meanwhile
        if (!copyToUser(b, &args, sizeof(args)) && status == 0) status = syscall_error(SysErrFault);
        return status;
    }

    default:
        return syscall_error(SysErrInvalid);
    }
}
