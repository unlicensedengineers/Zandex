#include <drivers/audio/audio.hpp>
#include <cpu/cereal/cereal.hpp>
#include <cpu/process/scheduler.hpp>

namespace Audio {

namespace {

// Plain storage, no constructors: modules register from the boot scan, long
// after static init, and USB devices whenever they are plugged in.
Device gDevices[kMaxDevices];
size_t gDeviceCount = 0;
uint64_t gChanges = 0;

Device* byContext(void* context) {
    for (size_t i = 0; i < gDeviceCount; ++i) {
        if (gDevices[i].context == context) {
            return &gDevices[i];
        }
    }
    return nullptr;
}

// Anyone waiting on any device (audio-manager waits on the one it plays)
// learns that the set of devices changed.
void wakeAll() {
    for (size_t i = 0; i < gDeviceCount; ++i) {
        Scheduler::get().wakeChannel(gDevices[i].context);
    }
}

void logDevice(const Device& device, size_t index, const char* what) {
    char label[64] = {};
    if (device.ops->size >= offsetof(IdrvAudioOps, describe) + sizeof(device.ops->describe) && device.ops->describe) {
        device.ops->describe(device.context, label, sizeof(label));
    }
    char line[160];
    size_t n = 0;
    auto add = [&](const char* s) {
        while (*s && n + 2 < sizeof(line)) line[n++] = *s++;
    };
    add("[audio] device ");
    char digit[2] = {static_cast<char>('0' + index % 10), 0};
    add(digit);
    add(" (");
    add(device.ops->name);
    add(label[0] ? ": " : "");
    add(label);
    add(") ");
    add(what);
    line[n++] = '\n';
    line[n] = 0;
    Cereal::get().write(line);
}

} // namespace

bool registerDevice(const IdrvAudioOps* ops, void* context) {
    if (!ops) {
        return false;
    }
    if (Device* device = byContext(context)) {
        device->ops = ops;
        device->present = true;
        ++gChanges;
        logDevice(*device, static_cast<size_t>(device - gDevices), "is back");
        wakeAll();
        return true;
    }
    if (gDeviceCount >= kMaxDevices) {
        return false;
    }
    Device& device = gDevices[gDeviceCount];
    device.ops = ops;
    device.context = context;
    device.present = true;
    device.busy = false;
    device.wakes = 0;
    device.jackEvents = 0;
    device.listener = nullptr;
    ++gDeviceCount;
    ++gChanges;
    logDevice(device, gDeviceCount - 1, "registered");
    wakeAll();
    return true;
}

void unregisterDevice(void* context) {
    Device* device = byContext(context);
    if (!device || !device->present) {
        return;
    }
    device->present = false;
    ++gChanges;
    logDevice(*device, static_cast<size_t>(device - gDevices), "is gone");
    wakeAll();
}

Device* first() {
    for (size_t i = 0; i < gDeviceCount; ++i) {
        if (gDevices[i].present) return &gDevices[i];
    }
    return nullptr;
}

size_t count() {
    return gDeviceCount;
}

Device* at(size_t index) {
    return index < gDeviceCount ? &gDevices[index] : nullptr;
}

uint64_t changeCount() {
    return gChanges;
}

void periodInterrupt(void* context) {
    // Counted here, not in the driver, so the suite checks the whole path
    // (the driver's flag, the shared context, the wake), not just the IRQ.
    if (Device* device = byContext(context)) {
        ++device->wakes;
        if (device->listener) {
            device->listener->onPeriod();
        }
    }
    Scheduler::get().wakeChannel(context);
}

void jackInterrupt(void* context) {
    if (Device* device = byContext(context)) {
        ++device->jackEvents;
    }
    Scheduler::get().wakeChannel(context);
}

} // namespace Audio
