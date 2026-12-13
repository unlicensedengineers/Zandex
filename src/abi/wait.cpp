// Signals, events and ports (include/abi/wait.hpp, plans/native-abi.md step 2).
//
// Waiting works as poll and epoll do here: the waiter names the wait channels
// of what it waits for (Process::addWaitChannel) before it looks at their
// signals, then blocks until one of them is woken or the deadline passes, so
// a change between the look and the sleep is never missed. Files, pipes,
// sockets and message queues get their signals from poll's own checks
// (pollHandleFor); events and ports are objects of their own here.
//
// A port's waits (object_wait_async) are a list of interests like an
// epoll's: they name the port owner's handles and are checked when someone
// waits on the port, so nothing runs when a watched object changes; a wait
// whose handle was closed goes at the next look. Ports therefore stay in the
// process that made them (Handle Send refuses them).
#include <abi/dir.hpp>
#include <abi/wait_loop.hpp>
#include <cpu/process/handles.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/syscall/epoll.hpp>
#include <cpu/syscall/syscall.hpp>
#include <time/tsc_timer.hpp>

namespace Abi {
namespace {

constexpr int16_t kPollIn = 0x1, kPollOut = 0x4, kPollErr = 0x8, kPollHup = 0x10, kPollNval = 0x20;
constexpr uint32_t kPortCapacity = 256;     // queued packets
constexpr uint32_t kMaxObservers = 4096;    // waits on one port
constexpr uint32_t kMaxWaitMany = 64;
constexpr uint32_t kUserSettable = SignalSignaled | SignalUserAll;

uint64_t gNextId = 1ULL << 40;   // apart from the VMOs' ids

struct Event {
  uint32_t refs = 1;
  uint32_t signals = 0;
  uint64_t id = 0;
};

struct Observer {
  uint64_t handle;
  void* object;          // the handle's object when the wait was made
  uint64_t key;
  uint32_t signals;
  uint32_t options;
  uint64_t seenGeneration;
  bool wasReady;
};

struct Port {
  uint32_t refs = 1;
  uint64_t id = 0;
  Packet* ring = nullptr;
  uint32_t head = 0;
  uint32_t count = 0;
  Observer* observers = nullptr;
  uint32_t observerCount = 0;
  uint32_t observerCapacity = 0;
  uint32_t scanFrom = 0;
};

int gPortDepth = 0;   // a port watching a port

// Objects of the native ABI: their handles need Wait to be waited on.
bool isNative(HandleType type) {
  return type == HandleType::Event || type == HandleType::Port || type == HandleType::Channel ||
         type == HandleType::Process;
}

void retainEvent(void* object) { static_cast<Event*>(object)->refs++; }
void releaseEvent(void* object) {
  auto* event = static_cast<Event*>(object);
  if (--event->refs == 0) delete event;
}
void retainPort(void* object) { static_cast<Port*>(object)->refs++; }
void releasePort(void* object) {
  auto* port = static_cast<Port*>(object);
  if (--port->refs == 0) {
    delete[] port->ring;
    delete[] port->observers;
    delete port;
  }
}

Process* currentProcess() { return Scheduler::get().getCurrentProcess(); }

HandleEntry* entryOf(Process* current, uint64_t handle, HandleType type, uint32_t rights, uint64_t* error) {
  HandleEntry* entry = current ? current->getHandle(handle) : nullptr;
  if (!entry || entry->type != type || !entry->object) {
    *error = syscall_error(entry ? SysErrInvalid : SysErrBadFile);
    return nullptr;
  }
  if ((entry->rights & rights) != rights) {
    *error = syscall_error(SysErrAccess);
    return nullptr;
  }
  return entry;
}

uint32_t scanPort(Process* current, Port* port, Packet* out, bool naming, bool consume);

}  // namespace

bool signalsOf(Process* current, uint64_t handle, uint32_t* signals, const void** channel) {
  HandleEntry* entry = current->getHandle(handle);
  *channel = nullptr;
  if (entry && entry->type == HandleType::Event) {
    *signals = static_cast<Event*>(entry->object)->signals;
    *channel = entry->object;
    return true;
  }
  if (entry && entry->type == HandleType::Channel) {
    channelSignals(entry->object, signals, channel);
    return true;
  }
  if (entry && entry->type == HandleType::Process) {
    return taskSignals(entry->object, signals, channel);
  }
  if (entry && entry->type == HandleType::Port) {
    auto* port = static_cast<Port*>(entry->object);
    bool ready = port->count > 0;
    if (!ready && port->observerCount > 0 && gPortDepth < 4) {
      gPortDepth++;
      ready = scanPort(current, port, nullptr, false, false) > 0;
      gPortDepth--;
    }
    *signals = ready ? SignalReadable : 0;
    *channel = port->observerCount > 0 ? nullptr : port;
    return true;
  }
  const bool pollable = entry ? (entry->type == HandleType::File || entry->type == HandleType::Socket ||
                                 entry->type == HandleType::EventQueue || entry->type == HandleType::Service)
                              : handle <= 2;   // the console's descriptors may have no handle
  if (!pollable) return false;
  const int16_t asked = kPollIn | kPollOut;
  *channel = pollChannelFor(current, static_cast<int64_t>(handle), asked);
  const int16_t now = pollHandleFor(current, static_cast<int64_t>(handle), asked);
  if (now & kPollNval) return false;
  uint32_t s = 0;
  if (now & kPollIn) s |= SignalReadable;
  if (now & kPollOut) s |= SignalWritable;
  if (now & kPollHup) s |= SignalPeerClosed;
  if (now & kPollErr) s |= SignalError;
  *signals = s;
  return true;
}

namespace {

// One look at a port's waits: writes the first one ready to `out` (if any).
// With `naming` the others' channels become the caller's; with `consume` a
// report counts (a once wait goes, a repeat one waits for its next change).
uint32_t scanPort(Process* current, Port* port, Packet* out, bool naming, bool consume) {
  if (port->observerCount == 0) return 0;
  uint32_t i = port->scanFrom % port->observerCount;
  for (uint32_t seen = 0; seen < port->observerCount;) {
    Observer& it = port->observers[i];
    HandleEntry* entry = current->getHandle(it.handle);
    if (!entry || entry->object != it.object) {   // closed: forget it
      port->observers[i] = port->observers[--port->observerCount];
      if (port->observerCount == 0) return 0;
      if (i >= port->observerCount) i = 0;
      continue;
    }
    ++seen;
    uint32_t signals = 0;
    const void* channel = nullptr;
    if (!signalsOf(current, it.handle, &signals, &channel)) {
      i = (i + 1) % port->observerCount;
      continue;
    }
    const uint64_t generation = channel ? Scheduler::channelGeneration(channel) : 0;
    if (naming) current->addWaitChannel(channel);
    const uint32_t hit = signals & it.signals;
    if (!hit) {
      it.wasReady = false;
      i = (i + 1) % port->observerCount;
      continue;
    }
    if (it.options == WaitRepeat && it.wasReady && channel && generation == it.seenGeneration) {
      i = (i + 1) % port->observerCount;
      continue;
    }
    if (out) {
      *out = Packet{};
      out->key = it.key;
      out->type = PacketSignal;
      out->signal.trigger = it.signals;
      out->signal.observed = signals;
      out->signal.count = 1;
    }
    if (consume) {
      if (it.options == WaitOnce) {
        port->observers[i] = port->observers[--port->observerCount];
        port->scanFrom = i;
      } else {
        it.wasReady = true;
        it.seenGeneration = generation;
        port->scanFrom = i + 1;   // the others first next time
      }
    }
    return 1;
  }
  return 0;
}

}  // namespace

uint64_t objectId(const HandleEntry* entry) {
  if (!entry || !entry->object) return 0;
  if (entry->type == HandleType::Event) return static_cast<Event*>(entry->object)->id;
  if (entry->type == HandleType::Port) return static_cast<Port*>(entry->object)->id;
  if (entry->type == HandleType::Channel) return channelObjectId(entry->object);
  if (entry->type == HandleType::Process || entry->type == HandleType::Job) {
    return taskObjectId(entry->type, entry->object);
  }
  if (entry->type == HandleType::Directory) return directoryObjectId(entry->object);
  return 0;
}

uint64_t eventCreate(uint64_t options) {
  if (options != 0) return syscall_error(SysErrInvalid);
  Process* current = currentProcess();
  if (!current) return syscall_error(SysErrInvalid);
  auto* event = new Event{};
  if (!event) return syscall_error(SysErrNoMemory);
  event->id = gNextId++;
  const uint32_t rights = HandleRightSignal | HandleRightWait | HandleRightDuplicate | HandleRightTransfer;
  const uint64_t handle = current->allocateHandle(HandleType::Event, rights, event, retainEvent, releaseEvent);
  if (handle == static_cast<uint64_t>(-1)) {
    delete event;
    return syscall_error(SysErrNoSpace);
  }
  return handle;
}

uint64_t objectSignal(uint64_t handle, uint64_t clearMask, uint64_t setMask) {
  Process* current = currentProcess();
  if ((clearMask | setMask) & ~static_cast<uint64_t>(kUserSettable)) return syscall_error(SysErrInvalid);
  uint64_t error = 0;
  HandleEntry* entry = entryOf(current, handle, HandleType::Event, HandleRightSignal, &error);
  if (!entry) return error;
  auto* event = static_cast<Event*>(entry->object);
  const uint32_t before = event->signals;
  event->signals = (before & ~static_cast<uint32_t>(clearMask)) | static_cast<uint32_t>(setMask);
  if (event->signals != before) Scheduler::get().wakeChannel(event);
  return 0;
}

uint64_t objectWaitOne(uint64_t handle, uint64_t signals, uint64_t deadline, uint64_t observedPtr) {
  Process* current = currentProcess();
  if (!current || signals > 0xFFFFFFFFULL) return syscall_error(SysErrInvalid);
  HandleEntry* entry = current->getHandle(handle);
  if (entry && isNative(entry->type) && !(entry->rights & HandleRightWait)) {
    return syscall_error(SysErrAccess);
  }
  void* object = entry ? entry->object : nullptr;
  Hold hold(entry);
  uint32_t observed = 0;
  bool supported = true;
  const int64_t result = waitUntil(current, deadline, [&](bool naming) -> int64_t {
    HandleEntry* now = current->getHandle(handle);
    if ((now ? now->object : nullptr) != object) return -static_cast<int64_t>(SysErrCanceled);   // closed meanwhile
    const void* channel = nullptr;
    if (!signalsOf(current, handle, &observed, &channel)) {
      supported = false;
      return 1;
    }
    if (naming) current->addWaitChannel(channel);
    return (observed & static_cast<uint32_t>(signals)) ? 1 : 0;
  });
  if (!supported) return syscall_error(entry || handle <= 2 ? SysErrOperationNotSupported : SysErrBadFile);
  if (observedPtr && !Syscall::copyToUser(observedPtr, &observed, sizeof(observed))) return syscall_error(SysErrFault);
  return static_cast<uint64_t>(result);
}

uint64_t objectWaitMany(uint64_t itemsPtr, uint64_t count, uint64_t deadline) {
  Process* current = currentProcess();
  if (!current || count == 0 || count > kMaxWaitMany) return syscall_error(SysErrInvalid);
  WaitItem items[kMaxWaitMany];
  if (!Syscall::copyFromUser(items, itemsPtr, count * sizeof(WaitItem))) return syscall_error(SysErrFault);
  void* objects[kMaxWaitMany];
  for (uint64_t i = 0; i < count; ++i) {
    HandleEntry* entry = current->getHandle(items[i].handle);
    if (entry && isNative(entry->type) && !(entry->rights & HandleRightWait)) {
      return syscall_error(SysErrAccess);
    }
    objects[i] = entry ? entry->object : nullptr;
  }
  // Holds for the events and ports among them (a closed one cancels the wait).
  struct HeldRef {
    void* object;
    HandleReleaseFn release;
  };
  HeldRef held[kMaxWaitMany];
  uint32_t heldCount = 0;
  for (uint64_t i = 0; i < count; ++i) {
    HandleEntry* entry = current->getHandle(items[i].handle);
    if (entry && isNative(entry->type) && entry->retain) {
      entry->retain(entry->object);
      held[heldCount++] = HeldRef{entry->object, entry->release};
    }
  }
  bool supported = true;
  const int64_t result = waitUntil(current, deadline, [&](bool naming) -> int64_t {
    bool any = false;
    for (uint64_t i = 0; i < count; ++i) {
      HandleEntry* now = current->getHandle(items[i].handle);
      if ((now ? now->object : nullptr) != objects[i]) return -static_cast<int64_t>(SysErrCanceled);
      const void* channel = nullptr;
      uint32_t signals = 0;
      if (!signalsOf(current, items[i].handle, &signals, &channel)) {
        supported = false;
        return 1;
      }
      if (naming) current->addWaitChannel(channel);
      items[i].pending = signals;
      if (signals & items[i].waitFor) any = true;
    }
    return any ? 1 : 0;
  });
  for (uint32_t i = 0; i < heldCount; ++i) {
    if (held[i].release) held[i].release(held[i].object);
  }
  if (!supported) return syscall_error(SysErrOperationNotSupported);
  if (!Syscall::copyToUser(itemsPtr, items, count * sizeof(WaitItem))) return syscall_error(SysErrFault);
  return static_cast<uint64_t>(result);
}

uint64_t portCreate(uint64_t options) {
  if (options != 0) return syscall_error(SysErrInvalid);
  Process* current = currentProcess();
  if (!current) return syscall_error(SysErrInvalid);
  auto* port = new Port{};
  Packet* ring = port ? new Packet[kPortCapacity] : nullptr;
  if (!port || !ring) {
    delete port;
    return syscall_error(SysErrNoMemory);
  }
  port->ring = ring;
  port->id = gNextId++;
  const uint32_t rights = HandleRightRead | HandleRightWrite | HandleRightWait | HandleRightDuplicate;
  const uint64_t handle = current->allocateHandle(HandleType::Port, rights, port, retainPort, releasePort);
  if (handle == static_cast<uint64_t>(-1)) {
    releasePort(port);
    return syscall_error(SysErrNoSpace);
  }
  return handle;
}

uint64_t portQueue(uint64_t portHandle, uint64_t packetPtr) {
  Process* current = currentProcess();
  uint64_t error = 0;
  HandleEntry* entry = entryOf(current, portHandle, HandleType::Port, HandleRightWrite, &error);
  if (!entry) return error;
  auto* port = static_cast<Port*>(entry->object);
  Packet packet;
  if (!Syscall::copyFromUser(&packet, packetPtr, sizeof(packet))) return syscall_error(SysErrFault);
  if (port->count == kPortCapacity) return syscall_error(SysErrNoSpace);
  packet.type = PacketUser;
  packet.status = 0;
  port->ring[(port->head + port->count) % kPortCapacity] = packet;
  port->count++;
  Scheduler::get().wakeChannel(port);
  return 0;
}

uint64_t portWait(uint64_t portHandle, uint64_t deadline, uint64_t packetPtr) {
  Process* current = currentProcess();
  uint64_t error = 0;
  HandleEntry* entry = entryOf(current, portHandle, HandleType::Port, HandleRightRead, &error);
  if (!entry) return error;
  auto* port = static_cast<Port*>(entry->object);
  Hold hold(entry);
  Packet packet{};
  const int64_t result = waitUntil(current, deadline, [&](bool naming) -> int64_t {
    HandleEntry* now = current->getHandle(portHandle);
    if (!now || now->object != port) return -static_cast<int64_t>(SysErrCanceled);
    if (naming) current->addWaitChannel(port);
    if (port->count > 0) {
      packet = port->ring[port->head];
      port->head = (port->head + 1) % kPortCapacity;
      port->count--;
      return 1;
    }
    return scanPort(current, port, &packet, naming, true) ? 1 : 0;
  });
  if (result < 0) return static_cast<uint64_t>(result);
  if (!Syscall::copyToUser(packetPtr, &packet, sizeof(packet))) return syscall_error(SysErrFault);
  return 0;
}

uint64_t objectWaitAsync(uint64_t handle, uint64_t portHandle, uint64_t key, uint64_t signals, uint64_t options) {
  Process* current = currentProcess();
  if (signals == 0 || signals > 0xFFFFFFFFULL || options > WaitRepeat) return syscall_error(SysErrInvalid);
  uint64_t error = 0;
  HandleEntry* portEntry = entryOf(current, portHandle, HandleType::Port, HandleRightWrite, &error);
  if (!portEntry) return error;
  if (handle == portHandle) return syscall_error(SysErrInvalid);
  auto* port = static_cast<Port*>(portEntry->object);
  HandleEntry* entry = current->getHandle(handle);
  if (!entry && handle > 2) return syscall_error(SysErrBadFile);
  if (entry && isNative(entry->type) && !(entry->rights & HandleRightWait)) {
    return syscall_error(SysErrAccess);
  }
  uint32_t now = 0;
  const void* channel = nullptr;
  if (!signalsOf(current, handle, &now, &channel)) return syscall_error(SysErrOperationNotSupported);
  if (port->observerCount == port->observerCapacity) {
    const uint32_t capacity = port->observerCapacity ? port->observerCapacity * 2 : 16;
    if (capacity > kMaxObservers) return syscall_error(SysErrNoSpace);
    auto* observers = new Observer[capacity];
    if (!observers) return syscall_error(SysErrNoMemory);
    for (uint32_t i = 0; i < port->observerCount; ++i) observers[i] = port->observers[i];
    delete[] port->observers;
    port->observers = observers;
    port->observerCapacity = capacity;
  }
  port->observers[port->observerCount++] =
      Observer{handle, entry ? entry->object : nullptr, key, static_cast<uint32_t>(signals),
               static_cast<uint32_t>(options), 0, false};
  Scheduler::get().wakeChannel(port);   // a waiter looks at the list again
  return 0;
}

uint64_t portCancel(uint64_t portHandle, uint64_t handle, uint64_t key) {
  Process* current = currentProcess();
  uint64_t error = 0;
  HandleEntry* entry = entryOf(current, portHandle, HandleType::Port, HandleRightWrite, &error);
  if (!entry) return error;
  auto* port = static_cast<Port*>(entry->object);
  uint32_t removed = 0;
  for (uint32_t i = 0; i < port->observerCount;) {
    if (port->observers[i].handle == handle && port->observers[i].key == key) {
      port->observers[i] = port->observers[--port->observerCount];
      removed++;
    } else {
      ++i;
    }
  }
  return removed ? 0 : syscall_error(SysErrNoEntry);
}

}  // namespace Abi
