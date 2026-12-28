// inotify (include/fs/inotify.hpp).
//
// A watch is an inode of a file system, so a file is found by whatever name it
// is reached, and a rename keeps its watch. Watches sit in a table hashed by
// (file system, inode); each instance (a descriptor) queues its events until
// they are read.
//
// Where this differs from Linux: a file deleted while a program has it open
// reports DeleteSelf at once rather than at the last close, and writes through
// a descriptor opened before a rename still carry the old name.
#include <common/string.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/syscall/syscall.hpp>
#include <fs/inotify.hpp>
#include <fs/vfs/vfs.hpp>
#include <memory/heap.hpp>

namespace Inotify {

uint32_t gWanted = 0;

namespace {

constexpr uint64_t kNonBlock = 04000, kCloseOnExec = 02000000;
constexpr uint32_t kMaxQueued = 16384;    // events, as Linux's max_queued_events
constexpr uint32_t kMaxWatches = 65536;   // an instance's
constexpr uint32_t kBuckets = 1024;
constexpr int kEventBits = 12;

struct UserEvent {   // struct inotify_event, before the name
    int32_t wd;
    uint32_t mask;
    uint32_t cookie;
    uint32_t len;
};

struct Queued {
    Queued* next;
    UserEvent event;   // len: the name's bytes with its padding
    char* name() { return reinterpret_cast<char*>(this + 1); }
};

struct Instance;

struct Watch {
    FileSystem* fs;
    uint64_t inode;
    uint32_t mask;
    int32_t wd;
    Instance* instance;
    Watch* bucketNext;
    Watch* prev;       // the instance's
    Watch* next;
};

struct Instance {
    Watch* watches;
    uint32_t watchCount;
    int32_t lastWd;
    Queued* first;
    Queued* last;
    uint32_t queued;
    uint64_t bytes;
    bool overflowed;   // its last event says so
    bool nonBlock;
};

Watch* gBuckets[kBuckets];
uint32_t gAsked[kEventBits];   // how many watches ask for each event

Watch*& bucketOf(FileSystem* fs, uint64_t inode) {
    const uint64_t h = (reinterpret_cast<uint64_t>(fs) >> 4) * 31 + inode * 0x9E3779B97F4A7C15ull;
    return gBuckets[(h >> 32) % kBuckets];
}

void countMask(uint32_t mask, int by) {
    uint32_t wanted = 0;
    for (int i = 0; i < kEventBits; ++i) {
        if (mask & (1u << i)) gAsked[i] += by;
        if (gAsked[i]) wanted |= 1u << i;
    }
    __atomic_store_n(&gWanted, wanted, __ATOMIC_RELAXED);
}

void wake(Instance* instance) { Scheduler::get().wakeChannel(instance); }

void push(Instance* instance, int32_t wd, uint32_t mask, uint32_t cookie, const char* name) {
    if (instance->overflowed) return;
    uint32_t length = 0;
    while (name && name[length]) length++;
    // The same event again before anyone read the first: one is enough.
    if (Queued* last = instance->last; last && last->event.wd == wd && last->event.mask == mask &&
                                       last->event.cookie == cookie) {
        const char* had = last->event.len ? last->name() : "";
        uint32_t i = 0;
        while (i < length && had[i] == name[i]) i++;
        if (i == length && had[i] == '\0') return;
    }
    if (instance->queued >= kMaxQueued) {
        instance->overflowed = true;
        wd = -1;
        mask = QueueOverflow;
        cookie = length = 0;
    }
    const uint32_t padded = length ? (length + 16) & ~15u : 0;   // at least one NUL
    auto* item = static_cast<Queued*>(kmalloc(sizeof(Queued) + padded));
    if (!item) return;
    item->next = nullptr;
    item->event = UserEvent { wd, mask, cookie, padded };
    if (padded) {
        memset(item->name(), 0, padded);
        memcpy(item->name(), name, length);
    }
    if (instance->last) instance->last->next = item;
    else instance->first = item;
    instance->last = item;
    instance->queued++;
    instance->bytes += sizeof(UserEvent) + padded;
    wake(instance);
}

void forget(Watch* watch) {
    for (Watch** at = &bucketOf(watch->fs, watch->inode); *at; at = &(*at)->bucketNext) {
        if (*at == watch) {
            *at = watch->bucketNext;
            break;
        }
    }
    if (watch->prev) watch->prev->next = watch->next;
    else watch->instance->watches = watch->next;
    if (watch->next) watch->next->prev = watch->prev;
    watch->instance->watchCount--;
    countMask(watch->mask, -1);
    delete watch;
}

void drop(Watch* watch) {   // and say so
    push(watch->instance, watch->wd, Ignored, 0, nullptr);
    forget(watch);
}

int closeNode(VNode* node) {
    auto* instance = static_cast<Instance*>(node->getData());
    node->setData(nullptr);
    if (!instance) return 0;
    while (instance->watches) forget(instance->watches);
    while (Queued* item = instance->first) {
        instance->first = item->next;
        kfree(item);
    }
    delete instance;
    return 0;
}

// Whole events, as many as fit. The caller's descriptor is pinned, so the
// instance stays while this sleeps.
int64_t readNode(VNode* node, void* buffer, uint64_t size, uint64_t) {
    auto* instance = static_cast<Instance*>(node->getData());
    Process* current = Scheduler::get().getCurrentProcess();
    if (!instance || !current) return -1;
    while (!instance->first) {
        if (instance->nonBlock) return -static_cast<int64_t>(SysErrAgain);
        current->beginWaitChannels();
        current->addWaitChannel(instance);
        if (!instance->first && Scheduler::get().blockForChannels(current)) {
            Scheduler::get().scheduleFromSyscall();
        }
        current->endWaitChannels();
        if (!instance->first && (current->hasDeliverableSignal() || current->killPending())) {
            return -static_cast<int64_t>(SysErrInterrupted);
        }
    }
    auto* out = static_cast<uint8_t*>(buffer);
    uint64_t used = 0;
    while (Queued* item = instance->first) {
        const uint64_t bytes = sizeof(UserEvent) + item->event.len;
        if (used + bytes > size) break;
        memcpy(out + used, &item->event, bytes);   // the name follows it
        used += bytes;
        instance->first = item->next;
        if (!instance->first) instance->last = nullptr;
        instance->queued--;
        instance->bytes -= bytes;
        if (item->event.mask == QueueOverflow) instance->overflowed = false;
        kfree(item);
    }
    return used ? static_cast<int64_t>(used) : -static_cast<int64_t>(SysErrInvalid);
}

int statNode(VNode*, FileStats* stats) {
    *stats = FileStats {};
    stats->type = FileType::CharDevice;
    stats->mode = 0600;
    stats->links = 1;
    return 0;
}

VNodeOps gOps {
    nullptr,
    closeNode,
    readNode,
    nullptr,
    statNode,
};

Instance* instanceOf(uint64_t handle, uint64_t* error) {
    Process* current = Scheduler::get().getCurrentProcess();
    FileDescriptor* fd = current ? current->getFD(handle) : nullptr;
    if (!fd) {
        *error = syscall_error(SysErrBadFile);
        return nullptr;
    }
    if (!isNode(fd->getNode())) {
        *error = syscall_error(SysErrInvalid);
        return nullptr;
    }
    return static_cast<Instance*>(fd->getNode()->getData());
}

}  // namespace

void post(FileSystem* fs, uint64_t inode, uint32_t events, const char* name, uint32_t cookie) {
    if (!fs || !wants(events)) return;
    for (Watch* watch = bucketOf(fs, inode); watch;) {
        Watch* next = watch->bucketNext;
        if (watch->fs == fs && watch->inode == inode && (watch->mask & events & AllEvents)) {
            push(watch->instance, watch->wd, events, cookie, name);
            if (watch->mask & OneShot) drop(watch);
        }
        watch = next;
    }
}

uint32_t nextCookie() {
    static uint32_t cookie = 0;
    if (++cookie == 0) ++cookie;
    return cookie;
}

void gone(FileSystem* fs, uint64_t inode) {
    for (Watch* watch = bucketOf(fs, inode); watch;) {
        Watch* next = watch->bucketNext;
        if (watch->fs == fs && watch->inode == inode) {
            if (watch->mask & DeleteSelf) push(watch->instance, watch->wd, DeleteSelf, 0, nullptr);
            drop(watch);
        }
        watch = next;
    }
}

void unmounted(FileSystem* fs) {
    for (Watch*& bucket : gBuckets) {
        for (Watch* watch = bucket; watch;) {
            Watch* next = watch->bucketNext;
            if (watch->fs == fs) {
                push(watch->instance, watch->wd, Unmount, 0, nullptr);
                drop(watch);
            }
            watch = next;
        }
    }
}

uint64_t create(uint64_t flags) {
    if (flags & ~(kNonBlock | kCloseOnExec)) return syscall_error(SysErrInvalid);
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);
    auto* instance = new Instance {};
    auto* node = new VNode(nullptr, 0, FileType::CharDevice);
    auto* fd = instance && node ? new FileDescriptor(node, 0) : nullptr;
    if (!fd) {
        delete instance;
        delete node;
        return syscall_error(SysErrNoMemory);
    }
    node->refCount = 1;   // the descriptor's: its destructor frees the node
    node->ops = &gOps;
    node->setData(instance);
    instance->nonBlock = (flags & kNonBlock) != 0;
    const uint64_t handle = current->allocateFD(fd, HandleRightRead | HandleRightDuplicate, (flags & kCloseOnExec) != 0);
    if (handle == static_cast<uint64_t>(-1)) {
        VFS::get().close(fd);
        return syscall_error(SysErrTooManyFiles);
    }
    return handle;
}

uint64_t check(uint64_t handle) {
    uint64_t error = 0;
    instanceOf(handle, &error);
    return error;
}

uint64_t add(uint64_t handle, VNode* node, uint32_t mask) {
    uint64_t error = 0;
    Instance* instance = instanceOf(handle, &error);
    if (!instance) return error;
    if (!(mask & AllEvents) || (mask & (MaskAdd | MaskCreate)) == (MaskAdd | MaskCreate)) {
        return syscall_error(SysErrInvalid);
    }
    if ((mask & OnlyDir) && node->getType() != FileType::Directory) return syscall_error(SysErrNotDirectory);
    const uint32_t kept = mask & (AllEvents | OneShot);
    FileSystem* fs = node->getFS();
    const uint64_t inode = node->getInode();
    Watch*& bucket = bucketOf(fs, inode);
    for (Watch* watch = bucket; watch; watch = watch->bucketNext) {
        if (watch->instance != instance || watch->fs != fs || watch->inode != inode) continue;
        if (mask & MaskCreate) return syscall_error(SysErrExists);
        const uint32_t now = (mask & MaskAdd) ? watch->mask | kept : kept;
        countMask(now, 1);
        countMask(watch->mask, -1);
        watch->mask = now;
        return static_cast<uint64_t>(watch->wd);
    }
    if (instance->watchCount >= kMaxWatches || instance->lastWd == 0x7FFFFFFF) return syscall_error(SysErrNoSpace);
    auto* watch = new Watch { fs, inode, kept, instance->lastWd + 1, instance, bucket, nullptr, instance->watches };
    if (!watch) return syscall_error(SysErrNoMemory);
    instance->lastWd++;
    instance->watchCount++;
    bucket = watch;
    if (instance->watches) instance->watches->prev = watch;
    instance->watches = watch;
    countMask(kept, 1);
    return static_cast<uint64_t>(watch->wd);
}

uint64_t remove(uint64_t handle, int32_t wd) {
    uint64_t error = 0;
    Instance* instance = instanceOf(handle, &error);
    if (!instance) return error;
    for (Watch* watch = instance->watches; watch; watch = watch->next) {
        if (watch->wd == wd) {
            drop(watch);
            return 0;
        }
    }
    return syscall_error(SysErrInvalid);
}

bool isNode(VNode* node) { return node && node->ops == &gOps; }

uint64_t readableBytes(VNode* node) {
    auto* instance = static_cast<Instance*>(node->getData());
    return instance ? instance->bytes : 0;
}

bool* nonBlockFlag(VNode* node) {
    auto* instance = static_cast<Instance*>(node->getData());
    return instance ? &instance->nonBlock : nullptr;
}

}  // namespace Inotify
