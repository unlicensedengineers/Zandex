// epoll and eventfd, as Linux has them (include/cpu/syscall/epoll.hpp).
//
// An epoll object is a list of interests: a handle of the calling process, the
// events asked for and the caller's 64 bits. Waiting scans the list with the
// same readiness checks poll uses and sleeps on the objects' wait channels, so
// it costs what a poll over the same descriptors costs, without the copying.
// An interest goes when its handle is closed (found at the next scan: the
// handle is gone or names another object).
//
// Edge-triggered interests (EPOLLET) are reported when they are ready and
// their object has had an event since the last report
// (Scheduler::channelGeneration): never an edge missed, sometimes one too many,
// which a reader that reads until EAGAIN does not notice. An object poll
// cannot name is level-triggered.
#include <common/spinlock.hpp>
#include <common/string.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/syscall/epoll.hpp>
#include <cpu/syscall/syscall.hpp>
#include <fs/inotify.hpp>
#include <fs/vfs/vfs.hpp>
#include <time/tsc_timer.hpp>

namespace evt {
namespace {

constexpr uint32_t kIn = 0x1, kPri = 0x2, kOut = 0x4, kErr = 0x8, kHup = 0x10;
constexpr uint32_t kRdHup = 0x2000, kOneShot = 1u << 30, kEdge = 1u << 31;
constexpr uint64_t kCloseOnExec = 02000000, kNonBlock = 04000, kSemaphore = 1;
constexpr int64_t kErrAgain = -static_cast<int64_t>(SysErrAgain);
constexpr int64_t kErrIntr = -static_cast<int64_t>(SysErrInterrupted);
constexpr uint32_t kMaxInterests = 65536;
constexpr uint32_t kMaxReturned = 128;

struct [[gnu::packed]] UserEvent {   // Linux's struct epoll_event on x86-64
    uint32_t events;
    uint64_t data;
};

struct Interest {
    uint64_t handle;
    void* object;      // the handle's object when it was added
    uint32_t events;
    uint64_t data;
    uint64_t seenGeneration;
    bool disabled;     // EPOLLONESHOT, reported: until EPOLL_CTL_MOD
    bool wasReady;
};

struct Epoll {
    Interest* items;
    uint32_t count;
    uint32_t capacity;
    uint32_t users;    // threads inside a wait
    bool closed;
};

struct Counter {       // an eventfd: read and written without the big kernel lock
    uint64_t value;
    bool semaphore;
    bool nonBlock;
    uint32_t users;
    bool closed;
    Spinlock lock{"eventfd"};
};

int gPollDepth = 0;    // an epoll watching an epoll

// Sleeps until something happens to `channel`; false when a signal is to be acted on.
bool blockOn(const void* channel) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return false;
    if (Scheduler::get().blockForChannels(current)) {
        Scheduler::get().scheduleFromSyscall();
    }
    current->endWaitChannels();
    (void)channel;
    return !current->hasDeliverableSignal() && !current->killPending();
}

// ---- eventfd -------------------------------------------------------------

int counterClose(VNode* node) {
    auto* counter = reinterpret_cast<Counter*>(node->getData());
    node->setData(nullptr);
    if (!counter) return 0;
    counter->lock.lock();
    counter->closed = true;
    const bool unused = counter->users == 0;
    counter->lock.unlock();
    Scheduler::get().wakeChannel(counter);
    if (unused) delete counter;
    return 0;
}

// Under the counter's lock, which it lets go.
void counterLeave(Counter* counter) {
    const bool gone = --counter->users == 0 && counter->closed;
    counter->lock.unlock();
    if (gone) delete counter;
}

// Waits for the counter to change; its lock is held on entry and on return.
// false: a signal (kErrIntr) or the counter closed (-1), in *error.
bool counterWait(Counter* counter, int64_t* error) {
    Process* current = Scheduler::get().getCurrentProcess();
    counter->lock.unlock();
    const bool go = current && blockOn(counter);
    counter->lock.lock();
    if (counter->closed) {
        *error = -1;
        return false;
    }
    if (!go) {
        *error = kErrIntr;
        return false;
    }
    return true;
}

// Named before the counter is looked at (see Process::addWaitChannel).
void counterName(Counter* counter) {
    if (Process* current = Scheduler::get().getCurrentProcess()) {
        current->beginWaitChannels();
        current->addWaitChannel(counter);
    }
}

void counterUnname() {
    if (Process* current = Scheduler::get().getCurrentProcess()) {
        current->endWaitChannels();
    }
}

int64_t counterRead(VNode* node, void* buffer, uint64_t size, uint64_t) {
    auto* counter = reinterpret_cast<Counter*>(node->getData());
    if (!counter || !buffer || size < sizeof(uint64_t)) return -1;
    counterName(counter);
    counter->lock.lock();
    counter->users++;
    while (counter->value == 0) {
        int64_t error = 0;
        if (counter->nonBlock) { counterLeave(counter); counterUnname(); return kErrAgain; }
        if (!counterWait(counter, &error)) { counterLeave(counter); counterUnname(); return error; }
        counter->lock.unlock();
        counterName(counter);
        counter->lock.lock();
    }
    const uint64_t out = counter->semaphore ? 1 : counter->value;
    counter->value -= out;
    memcpy(buffer, &out, sizeof(out));
    counterLeave(counter);
    counterUnname();
    Scheduler::get().wakeChannel(counter);
    return sizeof(uint64_t);
}

int64_t counterWrite(VNode* node, const void* buffer, uint64_t size, uint64_t) {
    auto* counter = reinterpret_cast<Counter*>(node->getData());
    if (!counter || !buffer || size < sizeof(uint64_t)) return -1;
    uint64_t add = 0;
    memcpy(&add, buffer, sizeof(add));
    if (add == ~0ull) return -1;
    counterName(counter);
    counter->lock.lock();
    counter->users++;
    while (counter->value + add < counter->value || counter->value + add == ~0ull) {
        int64_t error = 0;
        if (counter->nonBlock) { counterLeave(counter); counterUnname(); return kErrAgain; }
        if (!counterWait(counter, &error)) { counterLeave(counter); counterUnname(); return error; }
        counter->lock.unlock();
        counterName(counter);
        counter->lock.lock();
    }
    counter->value += add;
    counterLeave(counter);
    counterUnname();
    Scheduler::get().wakeChannel(counter);
    return sizeof(uint64_t);
}

VNodeOps gCounterOps {
    nullptr,
    counterClose,
    counterRead,
    counterWrite,
};

// ---- epoll ---------------------------------------------------------------

int epollClose(VNode* node) {
    auto* ep = reinterpret_cast<Epoll*>(node->getData());
    node->setData(nullptr);
    if (!ep) return 0;
    ep->closed = true;
    Scheduler::get().wakeChannel(ep);
    if (ep->users == 0) {
        delete[] ep->items;
        delete ep;
    }
    return 0;
}

VNodeOps gEpollOps {
    nullptr,
    epollClose,
};

VNode* nodeOf(Process* current, uint64_t handle) {
    HandleEntry* entry = current ? current->getHandle(handle) : nullptr;
    if (!entry || entry->type != HandleType::File) return nullptr;
    auto* fd = reinterpret_cast<FileDescriptor*>(entry->object);
    return fd ? fd->getNode() : nullptr;
}

Epoll* epollOf(Process* current, uint64_t handle) {
    VNode* node = nodeOf(current, handle);
    return node && node->ops == &gEpollOps ? reinterpret_cast<Epoll*>(node->getData()) : nullptr;
}

// The console's descriptors may have no handle (poll reads the keyboard then).
bool isBareStdio(Process* current, uint64_t handle) {
    return handle <= 2 && !current->getHandle(handle);
}

// One pass over the interests: writes up to `max` ready ones to `out`. With
// `naming`, what the others wait on becomes the caller's wait channels; with
// `consume`, a report counts (one-shot and edge-triggered state).
uint32_t scan(Process* current, Epoll* ep, UserEvent* out, uint32_t max, bool naming, bool consume) {
    uint32_t found = 0;
    uint32_t i = 0;
    while (i < ep->count) {
        Interest& it = ep->items[i];
        if (it.object) {
            HandleEntry* entry = current->getHandle(it.handle);
            if (!entry || entry->object != it.object) {   // closed: forget it
                ep->items[i] = ep->items[--ep->count];
                continue;
            }
        }
        ++i;
        if (it.disabled) continue;

        const int16_t asked = static_cast<int16_t>(it.events & (kIn | kPri | kOut));
        // Named, and its generation taken, before it is looked at: a change
        // after the look is then never missed (Process::addWaitChannel).
        const void* waitsOn = pollChannelFor(current, static_cast<int64_t>(it.handle), asked);
        const uint64_t generation = waitsOn ? Scheduler::channelGeneration(waitsOn) : 0;
        if (naming) current->addWaitChannel(waitsOn);
        const uint32_t now = static_cast<uint16_t>(pollHandleFor(current, static_cast<int64_t>(it.handle), asked));
        uint32_t ready = now & (asked | kErr | kHup);
        if ((now & kHup) && (it.events & kRdHup)) ready |= kRdHup;
        if (!ready) {
            it.wasReady = false;
            continue;
        }
        if ((it.events & kEdge) && waitsOn && it.wasReady && generation == it.seenGeneration) {
            continue;
        }
        if (found == max) continue;
        if (out) out[found] = UserEvent { ready, it.data };
        found++;
        if (consume) {
            it.wasReady = true;
            it.seenGeneration = generation;
            if (it.events & kOneShot) it.disabled = true;
        }
    }
    return found;
}

uint64_t epollCreate(uint64_t flags) {
    if (flags & ~kCloseOnExec) return syscall_error(SysErrInvalid);
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);
    auto* ep = new Epoll {};
    auto* node = new VNode(nullptr, 0, FileType::CharDevice);
    if (!ep || !node) {
        delete ep;
        delete node;
        return syscall_error(SysErrNoMemory);
    }
    node->refCount = 0;
    node->ops = &gEpollOps;
    node->setData(ep);
    auto* fd = new FileDescriptor(node, 2);
    if (!fd) {
        delete ep;
        delete node;
        return syscall_error(SysErrNoMemory);
    }
    const uint64_t handle = current->allocateFD(fd, HandleRightRead | HandleRightWrite | HandleRightDuplicate,
                                                (flags & kCloseOnExec) != 0);
    if (handle == static_cast<uint64_t>(-1)) {
        VFS::get().close(fd);
        return syscall_error(SysErrNoSpace);
    }
    return handle;
}

uint64_t epollCtl(uint64_t epHandle, uint64_t op, uint64_t handle, uint64_t eventPtr) {
    Process* current = Scheduler::get().getCurrentProcess();
    Epoll* ep = epollOf(current, epHandle);
    if (!ep) return syscall_error(nodeOf(current, epHandle) ? SysErrInvalid : SysErrBadFile);
    if (handle == epHandle) return syscall_error(SysErrInvalid);

    void* object = nullptr;
    if (!isBareStdio(current, handle)) {
        HandleEntry* entry = current->getHandle(handle);
        if (!entry) return syscall_error(SysErrBadFile);
        object = entry->object;
        // Regular files and directories are always ready: Linux refuses them.
        if (entry->type == HandleType::File) {
            VNode* node = nodeOf(current, handle);
            if (node && (node->getType() == FileType::Regular || node->getType() == FileType::Directory)) {
                return syscall_error(SysErrPermission);
            }
        }
    }

    UserEvent event {};
    if (op != 2 && !Syscall::copyFromUser(&event, eventPtr, sizeof(event))) return syscall_error(SysErrInvalid);

    uint32_t at = ep->count;
    for (uint32_t i = 0; i < ep->count; ++i) {
        if (ep->items[i].handle == handle && ep->items[i].object == object) { at = i; break; }
    }
    // A handle closed and given out again leaves the old interest behind.
    for (uint32_t i = 0; i < ep->count && at == ep->count; ++i) {
        if (ep->items[i].handle == handle) {
            ep->items[i] = ep->items[--ep->count];
            break;
        }
    }
    if (at > ep->count) at = ep->count;

    switch (op) {
        case 1: {   // EPOLL_CTL_ADD
            if (at < ep->count) return syscall_error(SysErrExists);
            if (ep->count == ep->capacity) {
                const uint32_t capacity = ep->capacity ? ep->capacity * 2 : 16;
                if (capacity > kMaxInterests) return syscall_error(SysErrNoSpace);
                auto* items = new Interest[capacity];
                if (!items) return syscall_error(SysErrNoMemory);
                for (uint32_t i = 0; i < ep->count; ++i) items[i] = ep->items[i];
                delete[] ep->items;
                ep->items = items;
                ep->capacity = capacity;
            }
            ep->items[ep->count++] = Interest { handle, object, event.events, event.data, 0, false, false };
            break;
        }
        case 2:     // EPOLL_CTL_DEL
            if (at == ep->count) return syscall_error(SysErrNoEntry);
            ep->items[at] = ep->items[--ep->count];
            break;
        case 3:     // EPOLL_CTL_MOD
            if (at == ep->count) return syscall_error(SysErrNoEntry);
            ep->items[at].events = event.events;
            ep->items[at].data = event.data;
            ep->items[at].disabled = false;
            ep->items[at].wasReady = false;
            break;
        default:
            return syscall_error(SysErrInvalid);
    }
    Scheduler::get().wakeChannel(ep);   // a waiter looks at the list again
    return 0;
}

uint64_t epollWait(uint64_t epHandle, uint64_t eventsPtr, uint64_t max, uint64_t timeoutMs) {
    Process* current = Scheduler::get().getCurrentProcess();
    Epoll* ep = epollOf(current, epHandle);
    if (!ep) return syscall_error(nodeOf(current, epHandle) ? SysErrInvalid : SysErrBadFile);
    if (max == 0 || static_cast<int64_t>(max) < 0) return syscall_error(SysErrInvalid);
    if (max > kMaxReturned) max = kMaxReturned;

    constexpr uint64_t kForever = static_cast<uint64_t>(-1);
    const uint64_t deadline = timeoutMs == kForever ? 0 : time_deadline_after_ms(timeoutMs);
    UserEvent ready[kMaxReturned];
    uint64_t result = 0;
    ep->users++;
    for (;;) {
        const bool naming = timeoutMs != 0;
        if (naming) {
            current->beginWaitChannels();
            current->addWaitChannel(ep);
        }
        const uint32_t found = scan(current, ep, ready, static_cast<uint32_t>(max), naming, true);
        if (found > 0 || timeoutMs == 0) {
            current->endWaitChannels();
            result = found;
            break;
        }
        if (timeoutMs != kForever) {
            if (time_get_uptime_ms() >= deadline) {
                current->endWaitChannels();
                break;
            }
            current->sleepUntil(deadline, true);
        }
        if (Scheduler::get().blockForChannels(current)) {
            Scheduler::get().scheduleFromSyscall();
        }
        current->clearSleep();
        current->endWaitChannels();
        if (ep->closed) {
            result = syscall_error(SysErrBadFile);
            break;
        }
        if (current->hasDeliverableSignal()) {
            result = syscall_error(SysErrInterrupted);
            break;
        }
    }
    if (--ep->users == 0 && ep->closed) {
        delete[] ep->items;
        delete ep;
    }
    if (static_cast<int64_t>(result) > 0 && !Syscall::copyToUser(eventsPtr, ready, result * sizeof(UserEvent))) {
        return syscall_error(SysErrInvalid);
    }
    return result;
}

}  // namespace

uint64_t sysEpoll(uint64_t op, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    switch (op) {
        case EpollCreate: return epollCreate(a);
        case EpollCtl: return epollCtl(a, b, c, d);
        case EpollWait: return epollWait(a, b, c, d);
        default: return syscall_error(SysErrInvalid);
    }
}

uint64_t sysEventFd(uint64_t initial, uint64_t flags) {
    if (flags & ~(kSemaphore | kNonBlock | kCloseOnExec)) return syscall_error(SysErrInvalid);
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);
    auto* counter = new Counter { initial, (flags & kSemaphore) != 0, (flags & kNonBlock) != 0, 0, false };
    auto* node = new VNode(nullptr, 0, FileType::CharDevice);
    if (!counter || !node) {
        delete counter;
        delete node;
        return syscall_error(SysErrNoMemory);
    }
    node->refCount = 0;
    node->ops = &gCounterOps;
    node->setData(counter);
    auto* fd = new FileDescriptor(node, 2);
    if (!fd) {
        delete counter;
        delete node;
        return syscall_error(SysErrNoMemory);
    }
    const uint64_t handle = current->allocateFD(fd, HandleRightRead | HandleRightWrite | HandleRightDuplicate,
                                                (flags & kCloseOnExec) != 0);
    if (handle == static_cast<uint64_t>(-1)) {
        VFS::get().close(fd);
        return syscall_error(SysErrNoSpace);
    }
    return handle;
}

bool isEventNode(VNode* node) {
    return node && (node->ops == &gEpollOps || node->ops == &gCounterOps || Inotify::isNode(node));
}

bool isCounterNode(VNode* node) {
    return node && node->ops == &gCounterOps;
}

bool* nonBlockFlag(VNode* node) {
    if (Inotify::isNode(node)) return Inotify::nonBlockFlag(node);
    auto* counter = isCounterNode(node) ? reinterpret_cast<Counter*>(node->getData()) : nullptr;
    return counter ? &counter->nonBlock : nullptr;
}

int16_t poll(Process* current, VNode* node, int16_t events) {
    int16_t revents = 0;
    if (Inotify::isNode(node)) return Inotify::readableBytes(node) ? events & kIn : 0;
    if (node->ops == &gCounterOps) {
        auto* counter = reinterpret_cast<Counter*>(node->getData());
        if (!counter) return 0;
        if ((events & kIn) && counter->value > 0) revents |= kIn;
        if ((events & kOut) && counter->value < ~0ull - 1) revents |= kOut;
        return revents;
    }
    // An epoll is readable while one of its interests is ready.
    auto* ep = reinterpret_cast<Epoll*>(node->getData());
    if (!ep || !current || gPollDepth >= 4) return 0;
    gPollDepth++;
    if ((events & kIn) && scan(current, ep, nullptr, 1, false, false) > 0) revents |= kIn;
    gPollDepth--;
    return revents;
}

const void* channel(VNode* node) {
    // An epoll's readiness is its interests': any event may change it.
    return node->ops == &gCounterOps || Inotify::isNode(node) ? node->getData() : nullptr;
}

}  // namespace evt
