// Advisory file locks (see file_locks.hpp). One list under its own lock, since
// descriptors are also closed by code that runs without the big kernel lock.
#include <common/spinlock.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <fs/file_locks.hpp>
#include <fs/vfs/vfs.hpp>

namespace {
using FileLocks::Kind;

struct Lock {
    const void* fs;
    uint64_t inode;
    const void* owner;
    Kind kind;
    uint64_t start, end;
    int type;
    int32_t pid;
    Lock* next;
};

IrqSpinlock gLock("file-locks");
Lock* gLocks = nullptr;

// What identifies the file: copies of an ext4 node share its inode number.
void fileKey(FileDescriptor* fd, const void** fs, uint64_t* inode) {
    VNode* node = fd->getNode();
    *fs = node->getFS() ? static_cast<const void*>(node->getFS()) : static_cast<const void*>(node);
    *inode = node->getInode();
}

bool sameFile(const Lock* l, const void* fs, uint64_t inode) {
    return l->fs == fs && l->inode == inode;
}

// flock's locks and the others do not see each other (as on Linux).
bool sameSpace(Kind a, Kind b) {
    return (a == Kind::Flock) == (b == Kind::Flock);
}

Lock* conflicting(const void* fs, uint64_t inode, Kind kind, const void* owner, const FileLocks::Range& r) {
    for (Lock* l = gLocks; l; l = l->next) {
        if (!sameFile(l, fs, inode) || !sameSpace(l->kind, kind) || l->owner == owner) continue;
        if (l->end < r.start || l->start > r.end) continue;
        if (l->type == FileLocks::kWrite || r.type == FileLocks::kWrite) return l;
    }
    return nullptr;
}

void freeList(Lock* dead) {
    while (dead) {
        Lock* next = dead->next;
        delete dead;
        dead = next;
    }
}

// Takes the locks `match` picks off the list and frees them.
template <typename Match>
void removeMatching(Match match) {
    if (__atomic_load_n(&gLocks, __ATOMIC_ACQUIRE) == nullptr) return;
    Lock* dead = nullptr;
    {
        IrqSpinlockGuard guard(gLock);
        for (Lock** link = &gLocks; *link;) {
            Lock* l = *link;
            if (match(l)) {
                *link = l->next;
                l->next = dead;
                dead = l;
            } else {
                link = &l->next;
            }
        }
    }
    freeList(dead);
}
}

int FileLocks::set(FileDescriptor* fd, Kind kind, const void* owner, const Range& r) {
    const void* fs;
    uint64_t inode;
    fileKey(fd, &fs, &inode);
    // The lock itself, and the second half of one it splits.
    Lock* fresh = r.type == kUnlock ? nullptr : new Lock;
    Lock* half = new Lock;
    if (!half || (r.type != kUnlock && !fresh)) {
        delete fresh;
        delete half;
        return -12;   // ENOMEM
    }
    Lock* dead = nullptr;
    int result = 0;
    {
        IrqSpinlockGuard guard(gLock);
        if (r.type != kUnlock && conflicting(fs, inode, kind, owner, r)) {
            result = -11;   // EAGAIN
        } else {
            uint64_t start = r.start, end = r.end;
            for (Lock** link = &gLocks; *link;) {
                Lock* l = *link;
                if (!sameFile(l, fs, inode) || l->kind != kind || l->owner != owner) {
                    link = &l->next;
                    continue;
                }
                // A neighbour of the same type grows into the new lock.
                const bool touches = l->type == r.type && (l->end == ~0ULL || l->end + 1 >= start) &&
                                     (end == ~0ULL || l->start <= end + 1);
                if (touches) {
                    if (l->start < start) start = l->start;
                    if (l->end > end) end = l->end;
                } else if (l->end < start || l->start > end) {
                    link = &l->next;
                    continue;
                } else if (l->start < start && l->end > end) {
                    *half = *l;
                    half->start = end + 1;
                    l->end = start - 1;
                    l->next = half;   // half->next is l's old one
                    half = nullptr;
                    break;   // own locks do not overlap: nothing else is in the range
                } else if (l->start < start) {
                    l->end = start - 1;
                    link = &l->next;
                    continue;
                } else if (l->end > end) {
                    l->start = end + 1;
                    link = &l->next;
                    continue;
                }
                *link = l->next;
                l->next = dead;
                dead = l;
            }
            if (fresh) {
                Process* current = Scheduler::get().getCurrentProcess();
                *fresh = Lock{fs, inode, owner, kind, start, end, r.type,
                              kind == Kind::Posix && current ? static_cast<int32_t>(current->getGroupPID()) : -1, gLocks};
                gLocks = fresh;
                fresh = nullptr;
            }
        }
    }
    delete fresh;
    delete half;
    freeList(dead);
    return result;
}

void FileLocks::test(FileDescriptor* fd, Kind kind, const void* owner, Range* r) {
    const void* fs;
    uint64_t inode;
    fileKey(fd, &fs, &inode);
    IrqSpinlockGuard guard(gLock);
    if (const Lock* l = conflicting(fs, inode, kind, owner, *r)) {
        *r = Range{l->start, l->end, l->type, l->pid};
    } else {
        r->type = kUnlock;
    }
}

void FileLocks::handleClosed(const void* owner, FileDescriptor* fd) {
    if (!fd || __atomic_load_n(&gLocks, __ATOMIC_ACQUIRE) == nullptr || !fd->getNode()) return;
    const void* fs;
    uint64_t inode;
    fileKey(fd, &fs, &inode);
    removeMatching([&](Lock* l) { return l->kind == Kind::Posix && l->owner == owner && sameFile(l, fs, inode); });
}

void FileLocks::descriptorFreed(FileDescriptor* fd) {
    removeMatching([&](Lock* l) { return l->owner == fd; });
}
