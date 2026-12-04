// AudioTest: plays a caller's PCM on the first audio device (audio plan step
// 2), root only, for /bin/audio-test and the audio suite. The kernel is the
// writer: it keeps the device's ring (written in place, period by period, so
// megabytes of PCM need no kernel buffer) ahead of the position the hardware
// reads, and sleeps between periods on the device's context, which the
// driver's period interrupt wakes (IDRV_IRQ_AUDIO_PERIOD, module_loader.cpp).

#include <cpu/syscall/syscall.hpp>
#include <common/string.hpp>
#include <cpu/cereal/cereal.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <drivers/audio/audio.hpp>
#include <time/tsc_timer.hpp>

namespace {

// The one stream format for now: 48000 Hz, 2 channels, s16le, 10 ms periods,
// 8 of them in the ring (80 ms).
constexpr uint32_t kRate = 48000;
constexpr uint32_t kChannels = 2;
constexpr uint32_t kBits = 16;
constexpr uint32_t kFrameBytes = kChannels * kBits / 8;
constexpr uint32_t kPeriodBytes = 1920;
constexpr uint32_t kPeriods = 8;
constexpr uint32_t kRingBytes = kPeriodBytes * kPeriods;

// Longest sleep between looks at the position: with no interrupt at all the
// writer still keeps up (the ring holds 80 ms, the margin is 10-20 ms).
constexpr uint64_t kWaitMs = 20;
// A stream whose position stands still this long after start is dead.
constexpr uint64_t kStallMs = 500;
// Silence played after the PCM's end before stopping, so the hardware's FIFO
// and the codec have played the tail.
constexpr uint64_t kTailBytes = 4 * kPeriodBytes;
constexpr uint64_t kBytesPerSecond = uint64_t(kRate) * kFrameBytes;

// Appends text or a decimal to a line, which goes to the log in one write so
// other CPUs' lines do not split it.
struct Line {
    char text[160];
    size_t length = 0;

    void add(const char* s) {
        while (*s && length + 1 < sizeof(text)) text[length++] = *s++;
        text[length] = '\0';
    }
    void add(uint64_t value) {
        char digits[21];
        int i = 20;
        digits[i] = '\0';
        do {
            digits[--i] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value);
        add(&digits[i]);
    }
};

void fillInfo(AudioTestResult& result, const Audio::Device& device) {
    memset(&result, 0, sizeof(result));
    result.rate = kRate;
    result.channels = kChannels;
    result.bits = kBits;
    result.periodBytes = kPeriodBytes;
    result.periods = kPeriods;
    result.ringBytes = kRingBytes;
    const char* name = device.ops->name;
    for (size_t i = 0; name && name[i] && i + 1 < sizeof(result.device); ++i) {
        result.device[i] = name[i];
    }
}

// Writes the stream's bytes [at, at + length) into the ring (wrapping at its
// end): the caller's PCM where there is some, zeros past its end.
bool writeRing(uint8_t* ring, uint64_t at, uint64_t length, uint64_t pcm, uint64_t dataEnd) {
    while (length) {
        const uint64_t offset = at % kRingBytes;
        uint64_t chunk = kRingBytes - offset;
        if (chunk > length) chunk = length;
        uint64_t data = 0;
        if (at < dataEnd) {
            data = dataEnd - at < chunk ? dataEnd - at : chunk;
            if (!Syscall::copyFromUser(ring + offset, pcm + at, data)) {
                return false;
            }
        }
        if (data < chunk) {
            memset(ring + offset + data, 0, chunk - data);
        }
        at += chunk;
        length -= chunk;
    }
    return true;
}

// Sleeps until the device's interrupt, kWaitMs or a signal. The caller has
// just checked for a deliverable signal under the big kernel lock: blocking
// with SIGKILL pending would let schedule() end this thread on the spot, with
// the stream still running and the device marked busy.
void waitForPeriod(Process* current, void* channel) {
    current->sleepUntil(time_get_uptime_ms() + kWaitMs, true);
    current->beginWaitChannels();
    current->addWaitChannel(channel);
    current->setState(ProcessState::Blocked);
    Scheduler::get().scheduleFromSyscall();
    current->clearSleep();
    current->endWaitChannels();
}

uint64_t play(Process* current, Audio::Device& device, uint64_t pcm, uint64_t bytes, AudioTestResult& result) {
    const IdrvAudioOps* ops = device.ops;
    void* context = device.context;

    IdrvAudioConfig config = {};
    config.rate = kRate;
    config.channels = kChannels;
    config.format = IDRV_AUDIO_FORMAT_S16LE;
    config.periodBytes = kPeriodBytes;
    config.periods = kPeriods;
    void* ringPointer = nullptr;
    const int opened = ops->open(context, &config, &ringPointer);
    if (opened != IDRV_OK || !ringPointer) {
        // A failed open cleans up after itself; one that "succeeded" without
        // a ring is closed here.
        if (opened == IDRV_OK) {
            ops->close(context);
        }
        Cereal::get().write("[audio] play: the device did not open\n");
        return opened < 0 ? static_cast<uint64_t>(static_cast<int64_t>(opened)) : syscall_error(SysErrIO);
    }
    uint8_t* ring = static_cast<uint8_t*>(ringPointer);

    // W: stream bytes written to the ring; R: stream bytes the hardware has
    // read. Both count from the start, unwrapped.
    const uint64_t dataEnd = bytes;
    uint64_t written = kRingBytes;
    uint64_t read = 0;
    uint32_t lastPosition = 0;
    uint64_t status = 0;
    uint64_t startNs = 0;
    bool started = false;
    // PCM bytes replaced by stale ring data after an underrun (never played).
    uint64_t skipped = 0;
    const uint64_t wakesBefore = device.wakes;

    if (!writeRing(ring, 0, kRingBytes, pcm, dataEnd)) {
        status = syscall_error(SysErrFault);
    } else {
        startNs = time_get_uptime_ns();
        const int startResult = ops->start(context);
        if (startResult != IDRV_OK) {
            status = startResult < 0 ? static_cast<uint64_t>(static_cast<int64_t>(startResult))
                                     : syscall_error(SysErrIO);
        } else {
            started = true;
        }
    }

    uint64_t lastMoveMs = time_get_uptime_ms();
    uint64_t lastLookNs = startNs;
    uint64_t lastPeriods = 0;
    while (started) {
        if (current->hasDeliverableSignal()) {
            status = syscall_error(SysErrInterrupted);
            break;
        }
        waitForPeriod(current, context);

        const uint32_t position = ops->position(context) % kRingBytes;
        uint64_t advanced = (position + kRingBytes - lastPosition) % kRingBytes;
        lastPosition = position;
        // The position only tells where in the ring the hardware is, so a
        // writer kept away longer than the ring (80 ms: a long BKL hold, a
        // busy CPU) would lose whole laps and miss the underrun. The time
        // since the last look says how many: add the laps that bring the
        // count closest to it. Only while the stream moves (the position or
        // its interrupts), so a dead DMA still ends in ETIMEDOUT.
        const uint64_t nowNs = time_get_uptime_ns();
        const uint64_t periods = ops->periodsDone(context);
        if (advanced || periods != lastPeriods) {
            const uint64_t expected = (nowNs - lastLookNs) * kBytesPerSecond / 1000000000ull;
            if (expected > advanced + kRingBytes / 2) {
                advanced += (expected - advanced + kRingBytes / 2) / kRingBytes * kRingBytes;
            }
        }
        lastLookNs = nowNs;
        lastPeriods = periods;
        read += advanced;
        const uint64_t nowMs = time_get_uptime_ms();
        if (advanced) {
            lastMoveMs = nowMs;
        } else if (nowMs - lastMoveMs >= kStallMs) {
            Cereal::get().write("[audio] play: the DMA does not move\n");
            status = syscall_error(SysErrTimedOut);
            break;
        }
        if (read > written) {
            // The hardware went past what was written and replayed old data.
            ++result.underruns;
            const uint64_t from = written < dataEnd ? written : dataEnd;
            const uint64_t to = read < dataEnd ? read : dataEnd;
            skipped += to - from;
            written = read;
        }
        if (read >= dataEnd + kTailBytes) {
            break;   // the PCM and the silence after it have been read
        }
        // Stay a period short of a full ring: the hardware prefetches the
        // period it is about to play.
        bool copied = true;
        while (written + kPeriodBytes <= read + kRingBytes - kPeriodBytes) {
            if (!writeRing(ring, written, kPeriodBytes, pcm, dataEnd)) {
                copied = false;
                break;
            }
            written += kPeriodBytes;
        }
        if (!copied) {
            status = syscall_error(SysErrFault);
            break;
        }
    }

    // Every path ends here: the device is stopped and closed before anyone
    // else may take it, and nothing reads its position or ring afterwards.
    ops->stop(context);
    const uint64_t stopNs = time_get_uptime_ns();
    result.interrupts = ops->periodsDone(context);
    ops->close(context);

    result.framesPlayed = ((read < dataEnd ? read : dataEnd) - skipped) / kFrameBytes;
    result.wakes = device.wakes - wakesBefore;
    result.elapsedUs = started ? (stopNs - startNs) / 1000 : 0;

    Line line;
    line.add("[audio] play: ");
    line.add(result.framesPlayed);
    line.add(" frames in ");
    line.add(result.elapsedUs / 1000);
    line.add(" ms, ");
    line.add(result.interrupts);
    line.add(" interrupts, ");
    line.add(result.wakes);
    line.add(" wakes, ");
    line.add(result.underruns);
    line.add(" underruns\n");
    Cereal::get().write(line.text);
    return status;
}

} // namespace

uint64_t Syscall::sys_audio_test(uint64_t command, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    (void)d;
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current || !current->isPrivileged()) {
        return syscall_error(SysErrPermission);
    }
    const AudioTestCommand which = static_cast<AudioTestCommand>(command);
    if (which != AudioTestCommand::Info && which != AudioTestCommand::Play) {
        return syscall_error(SysErrInvalid);
    }
    Audio::Device* device = Audio::first();
    if (!device) {
        return syscall_error(SysErrNoDevice);
    }

    AudioTestResult result;
    fillInfo(result, *device);

    if (which == AudioTestCommand::Info) {
        return copyToUser(a, &result, sizeof(result)) ? 0 : syscall_error(SysErrFault);
    }

    const uint64_t pcm = a;
    const uint64_t bytes = b;
    const uint64_t resultPtr = c;
    if (bytes == 0 || bytes % kFrameBytes != 0) {
        return syscall_error(SysErrInvalid);
    }
    // Checked up front so a bad buffer fails before the device is touched;
    // each copy checks again, since the caller's other threads may unmap
    // while this one sleeps.
    if (!isValidUserPointer(pcm, bytes) || !isValidUserPointer(resultPtr, sizeof(result))) {
        return syscall_error(SysErrFault);
    }
    if (device->busy) {
        return syscall_error(SysErrBusy);
    }

    device->busy = true;
    uint64_t status = play(current, *device, pcm, bytes, result);
    device->busy = false;

    if (!copyToUser(resultPtr, &result, sizeof(result)) && status == 0) {
        status = syscall_error(SysErrFault);
    }
    return status;
}
