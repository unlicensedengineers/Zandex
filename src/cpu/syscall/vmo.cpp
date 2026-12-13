// The Vmo (193) and Handle (194) syscalls: virtual memory objects and the
// handles that hold them (plans/objects.md, step 1; <instantos/vmo.h>).

#include <abi/wait.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/syscall/shm.hpp>
#include <cpu/syscall/syscall.hpp>
#include <cpu/syscall/user_mapping.hpp>
#include <fs/vfs/vfs.hpp>
#include <memory/file_cache.hpp>
#include <memory/heap.hpp>
#include <memory/shared_pages.hpp>
#include <memory/vmo.hpp>

namespace {

constexpr uint32_t kVmoAllRights = HandleRightRead | HandleRightWrite | HandleRightMap | HandleRightDuplicate |
                                   HandleRightTransfer | HandleRightExecute | HandleRightResize;
constexpr uint64_t kPage = 4096;
constexpr uint64_t kChunk = 64 * 1024;   // read/write bounce buffer
// memfd seals (shm.cpp's kSeal*).
constexpr uint32_t kSealShrink = 2, kSealGrow = 4, kSealWrite = 8, kSealFutureWrite = 16;

uint64_t errorOf(int64_t negativeErrno) {
    return static_cast<uint64_t>(negativeErrno);
}

void retainVmoHandle(void* object) {
    static_cast<Vmo*>(object)->retain();
}

void releaseVmoHandle(void* object) {
    static_cast<Vmo*>(object)->release();
}

// The VMO behind `handle` and its entry, if the handle is one; EBADF if not,
// EACCES if it lacks `rights`.
Vmo* vmoOf(Process* process, uint64_t handle, uint32_t rights, uint64_t* error, HandleEntry** entryOut = nullptr) {
    HandleEntry* entry = process->getHandle(handle);
    if (!entry || entry->type != HandleType::Vmo || !entry->object) {
        *error = syscall_error(SysErrBadFile);
        return nullptr;
    }
    if ((entry->rights & rights) != rights) {
        *error = syscall_error(SysErrAccess);
        return nullptr;
    }
    if (entryOut) *entryOut = entry;
    return static_cast<Vmo*>(entry->object);
}

// Takes the caller's reference to `vmo` (on failure too).
uint64_t installVmo(Process* process, Vmo* vmo, uint32_t rights) {
    const uint64_t handle = process->allocateHandle(HandleType::Vmo, rights, vmo, retainVmoHandle, releaseVmoHandle);
    if (handle == static_cast<uint64_t>(-1)) {
        vmo->release();
        return syscall_error(SysErrNoMemory);
    }
    return handle;
}

uint64_t vmoReadWrite(Process* current, uint64_t handle, uint64_t buffer, uint64_t count, uint64_t offset,
                      bool write) {
    uint64_t error = 0;
    Vmo* vmo = vmoOf(current, handle, write ? HandleRightWrite : HandleRightRead, &error);
    if (!vmo) return error;
    SharedPages* pages = vmo->pages();
    if (write && (pages->seals & (kSealWrite | kSealFutureWrite))) return syscall_error(SysErrPermission);
    if (offset > SharedPages::kMaxSize || count > SharedPages::kMaxSize - offset) {
        return syscall_error(write ? SysErrNoMemory : SysErrInvalid);
    }
    // A slice is a window: reads stop at its end, writes may not pass it.
    if (vmo->isSlice()) {
        const uint64_t size = vmo->size();
        if (offset >= size) return write && count ? syscall_error(SysErrNoSpace) : 0;
        if (count > size - offset) count = size - offset;
        offset += vmo->base();
    }
    if (write && (pages->seals & kSealGrow) && offset + count > pages->size()) {
        return syscall_error(SysErrPermission);
    }
    if (count == 0) return 0;
    auto* bounce = static_cast<uint8_t*>(kmalloc_raw(count < kChunk ? count : kChunk));
    if (!bounce) return syscall_error(SysErrNoMemory);
    uint64_t done = 0;
    uint64_t result = 0;
    while (done < count) {
        const uint64_t n = count - done < kChunk ? count - done : kChunk;
        int64_t moved;
        if (write) {
            if (!Syscall::copyFromUser(bounce, buffer + done, n)) {
                result = syscall_error(SysErrFault);
                break;
            }
            moved = pages->write(bounce, n, offset + done);
        } else {
            moved = pages->read(bounce, n, offset + done);
            if (moved > 0 && !Syscall::copyToUser(buffer + done, bounce, static_cast<uint64_t>(moved))) {
                result = syscall_error(SysErrFault);
                break;
            }
        }
        if (moved < 0) {
            result = static_cast<uint64_t>(moved);
            break;
        }
        done += static_cast<uint64_t>(moved);
        if (static_cast<uint64_t>(moved) < n) break;   // the end, when reading
    }
    kfree(bounce);
    // Bytes moved before a fault still count, as read()/write() report them.
    return done ? done : result;
}

}  // namespace

uint64_t Syscall::sys_vmo(uint64_t op, uint64_t a, uint64_t b, uint64_t c, uint64_t d) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);
    uint64_t error = 0;

    switch (static_cast<VmoOp>(op)) {
    case VmoOp::Create: {
        if (b != 0) return syscall_error(SysErrInvalid);
        if (a > SharedPages::kMaxSize) return syscall_error(SysErrNoMemory);
        Vmo* vmo = Vmo::create((a + kPage - 1) & ~(kPage - 1));
        if (!vmo) return syscall_error(SysErrNoMemory);
        return installVmo(current, vmo, kVmoAllRights);
    }
    case VmoOp::Read:
        return vmoReadWrite(current, a, b, c, d, false);
    case VmoOp::Write:
        return vmoReadWrite(current, a, b, c, d, true);
    case VmoOp::GetSize: {
        Vmo* vmo = vmoOf(current, a, HandleRightNone, &error);
        return vmo ? vmo->size() : error;
    }
    case VmoOp::SetSize: {
        Vmo* vmo = vmoOf(current, a, HandleRightWrite | HandleRightResize, &error);
        if (!vmo) return error;
        if (vmo->isSlice()) return syscall_error(SysErrOperationNotSupported);
        SharedPages* pages = vmo->pages();
        if (b > SharedPages::kMaxSize) return syscall_error(SysErrNoMemory);
        if ((b < pages->size() && (pages->seals & kSealShrink)) || (b > pages->size() && (pages->seals & kSealGrow))) {
            return syscall_error(SysErrPermission);
        }
        const int r = pages->resize(b);
        return r < 0 ? errorOf(r) : 0;
    }
    case VmoOp::Map: {
        VmoMapArgs args{};
        if (!copyFromUser(&args, b, sizeof(args))) return syscall_error(SysErrFault);
        HandleEntry* entry = nullptr;
        Vmo* vmo = vmoOf(current, a, HandleRightMap, &error, &entry);
        if (!vmo) return error;
        constexpr uint64_t kAccess = MemoryProtRead | MemoryProtWrite | MemoryProtExecute;
        const uint64_t access = args.prot & kAccess;
        if ((args.prot & ~(kAccess | MemoryProtNone)) || (access == 0) == ((args.prot & MemoryProtNone) == 0) ||
            (args.flags & ~kVmoMapFixed) || (args.offset & (kPage - 1)) || args.length == 0) {
            return syscall_error(SysErrInvalid);
        }
        if (args.offset > SharedPages::kMaxSize || args.length > SharedPages::kMaxSize - args.offset) {
            return syscall_error(SysErrInvalid);
        }
        // A slice's mapping stays inside it.
        if (vmo->isSlice() && args.offset + args.length > ((vmo->size() + kPage - 1) & ~(kPage - 1))) {
            return syscall_error(SysErrInvalid);
        }
        // What the handle does not allow, the mapping never gets (mprotect too).
        uint64_t deny = 0;
        if (!(entry->rights & HandleRightRead)) deny |= MemoryProtRead;
        if (!(entry->rights & HandleRightWrite)) deny |= MemoryProtWrite;
        if (!(entry->rights & HandleRightExecute)) deny |= MemoryProtExecute;
        if (vmo->pages()->seals & (kSealWrite | kSealFutureWrite)) deny |= MemoryProtWrite;
        if (access & deny) return syscall_error(SysErrAccess);
        const int64_t address = mapObjectIntoCurrent(vmo->pages(), args.addr, args.length, vmo->base() + args.offset, args.prot,
                                                     deny, (args.flags & kVmoMapFixed) != 0);
        return address < 0 ? errorOf(address) : static_cast<uint64_t>(address);
    }
    case VmoOp::FromFd: {
        FileDescriptor* fd = current->getFD(a);
        if (!fd) return syscall_error(SysErrBadFile);
        VNode* node = fd->getNode();
        SharedPages* pages = sharedPagesOf(node);
        if (!pages) {
            // A regular file on ext4 or the initrd: its pages, read-only, as
            // the FileCache keeps them (step 3).
            if (!node || !FileCache::caches(node)) return syscall_error(SysErrInvalid);
            if (!current->getFD(a, HandleRightRead)) return syscall_error(SysErrAccess);
            SharedPages* filePages = SharedPages::forFile(fd);   // the file's one object
            if (!filePages) return syscall_error(SysErrNoMemory);
            Vmo* vmo = Vmo::wrap(filePages);
            filePages->releaseFile();   // the VMO's reference is the one left
            if (!vmo) return syscall_error(SysErrNoMemory);
            return installVmo(current, vmo, HandleRightRead | HandleRightMap | HandleRightExecute |
                                                HandleRightDuplicate | HandleRightTransfer);
        }
        Vmo* vmo = Vmo::wrap(pages);
        if (!vmo) return syscall_error(SysErrNoMemory);
        uint32_t rights = HandleRightRead | HandleRightMap | HandleRightDuplicate | HandleRightTransfer |
                          HandleRightExecute;
        if (current->getFD(a, HandleRightWrite) && sharedPagesMayWrite(node)) {
            rights |= HandleRightWrite;
            if (!(pages->seals & (kSealShrink | kSealGrow))) rights |= HandleRightResize;
        }
        return installVmo(current, vmo, rights);
    }
    case VmoOp::Info: {
        HandleEntry* entry = nullptr;
        Vmo* vmo = vmoOf(current, a, HandleRightNone, &error, &entry);
        if (!vmo) return error;
        VmoInfo info{};
        info.id = vmo->id();
        info.size = vmo->size();
        info.flags = vmo->isSlice() ? kVmoChildSlice : vmo->isSnapshot() ? kVmoChildSnapshot : 0;
        if (vmo->pages()->isFile()) info.flags |= kVmoInfoFile;
        info.committed = vmo->pages()->frameCount() * kPage;
        info.mappings = vmo->pages()->mappingCount();
        info.rights = entry->rights;
        for (uint64_t i = 0; i < sizeof(info.name) && vmo->name()[i]; i++) info.name[i] = vmo->name()[i];
        return copyToUser(b, &info, sizeof(info)) ? 0 : syscall_error(SysErrFault);
    }
    case VmoOp::SetName: {
        Vmo* vmo = vmoOf(current, a, HandleRightWrite, &error);
        if (!vmo) return error;
        char text[Vmo::kNameMax] = {};
        const uint64_t length = c < Vmo::kNameMax - 1 ? c : Vmo::kNameMax - 1;
        if (length && !copyFromUser(text, b, length)) return syscall_error(SysErrFault);
        vmo->setName(text, length);
        return 0;
    }
    case VmoOp::CreateChild: {
        VmoChildArgs args{};
        if (!copyFromUser(&args, b, sizeof(args))) return syscall_error(SysErrFault);
        HandleEntry* entry = nullptr;
        Vmo* parent = vmoOf(current, a, HandleRightRead | HandleRightDuplicate, &error, &entry);
        if (!parent) return error;
        if ((args.flags != kVmoChildSnapshot && args.flags != kVmoChildSlice && args.flags != kVmoChildSnapshotStrict) ||
            (args.offset & (kPage - 1)) ||
            args.offset > SharedPages::kMaxSize || args.size > SharedPages::kMaxSize - args.offset) {
            return syscall_error(SysErrInvalid);
        }
        const uint64_t size = (args.size + kPage - 1) & ~(kPage - 1);
        uint32_t rights = entry->rights;
        Vmo* child;
        if (args.flags == kVmoChildSlice) {
            if (args.offset > parent->size() || size > parent->size() - args.offset) return syscall_error(SysErrInvalid);
            child = Vmo::slice(parent, args.offset, size);
            rights &= ~HandleRightResize;
        } else {
            // A slice's child stays inside the slice's window.
            if (parent->isSlice() && (args.offset > parent->size() || size > parent->size() - args.offset)) {
                return syscall_error(SysErrInvalid);
            }
            // Its own copy: writable and resizable whatever the parent's handle allowed.
            child = Vmo::snapshot(parent, args.offset, size, args.flags == kVmoChildSnapshotStrict);
            rights |= HandleRightWrite | HandleRightResize;
        }
        if (!child) return syscall_error(SysErrNoMemory);
        return installVmo(current, child, rights);
    }
    case VmoOp::OpRange: {
        Vmo* vmo = vmoOf(current, a, HandleRightWrite, &error);
        if (!vmo) return error;
        SharedPages* pages = vmo->pages();
        uint64_t offset = c, length = d;
        if (offset > SharedPages::kMaxSize || length > SharedPages::kMaxSize - offset) return syscall_error(SysErrInvalid);
        if (vmo->isSlice()) {
            if (offset >= vmo->size()) return 0;
            if (length > vmo->size() - offset) length = vmo->size() - offset;
            offset += vmo->base();
        }
        SharedPages::RangeOp rangeOp;
        switch (static_cast<VmoRangeOp>(b)) {
        case VmoRangeOp::Commit: rangeOp = SharedPages::RangeOp::Commit; break;
        case VmoRangeOp::Decommit: rangeOp = SharedPages::RangeOp::Decommit; break;
        case VmoRangeOp::Zero: rangeOp = SharedPages::RangeOp::Zero; break;
        default: return syscall_error(SysErrInvalid);
        }
        if (rangeOp != SharedPages::RangeOp::Commit && (pages->seals & (kSealWrite | kSealFutureWrite))) {
            return syscall_error(SysErrPermission);
        }
        const int r = pages->opRange(rangeOp, offset, length);
        return r < 0 ? errorOf(r) : 0;
    }
    }
    return syscall_error(SysErrInvalid);
}

uint64_t Syscall::sys_handle(uint64_t op, uint64_t a, uint64_t b, uint64_t c) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);
    HandleEntry* entry = current->getHandle(a);
    if (!entry || entry->type == HandleType::None) return syscall_error(SysErrBadFile);

    if (static_cast<HandleOp>(op) == HandleOp::Info) {
        HandleInfo info{};
        info.type = static_cast<uint32_t>(entry->type);
        info.rights = entry->rights;
        info.id = entry->type == HandleType::Vmo ? static_cast<Vmo*>(entry->object)->id() : Abi::objectId(entry);
        return copyToUser(b, &info, sizeof(info)) ? 0 : syscall_error(SysErrFault);
    }
    // VMOs, events and ports move between handles this way; VMOs and events
    // also between processes (a port's waits name its owner's handles).
    const HandleType type = entry->type;
    if (type != HandleType::Vmo && type != HandleType::Event && type != HandleType::Port &&
        type != HandleType::Channel && type != HandleType::Process && type != HandleType::Job &&
        type != HandleType::Directory) {
        return syscall_error(SysErrOperationNotSupported);
    }
    if (static_cast<HandleOp>(op) == HandleOp::Send && type == HandleType::Port) {
        return syscall_error(SysErrOperationNotSupported);
    }
    void* object = entry->object;
    const HandleRetainFn retainFn = entry->retain;
    const HandleReleaseFn releaseFn = entry->release;
    const uint32_t rights = entry->rights;
    // Takes the reference `retainFn` just added (released on failure).
    auto install = [&](Process* into, uint32_t withRights) -> uint64_t {
        const uint64_t handle = into->allocateHandle(type, withRights, object, retainFn, releaseFn);
        if (handle == static_cast<uint64_t>(-1)) {
            if (releaseFn) releaseFn(object);
            return syscall_error(SysErrNoMemory);
        }
        return handle;
    };

    switch (static_cast<HandleOp>(op)) {
    case HandleOp::Duplicate:
    case HandleOp::Replace: {
        const bool replace = static_cast<HandleOp>(op) == HandleOp::Replace;
        if (!replace && !(rights & HandleRightDuplicate)) return syscall_error(SysErrAccess);
        const uint32_t wanted = b == kHandleSameRights ? rights : static_cast<uint32_t>(b);
        if (b != kHandleSameRights && (b > 0xFFFFFFFFULL || (wanted & ~rights))) return syscall_error(SysErrInvalid);
        if (retainFn) retainFn(object);
        const uint64_t handle = install(current, wanted);
        if (static_cast<int64_t>(handle) < 0) return handle;
        if (replace) current->closeHandle(a, type);
        return handle;
    }
    case HandleOp::Send: {
        if (!(rights & HandleRightTransfer)) return syscall_error(SysErrAccess);
        if (c & ~kHandleSendMove) return syscall_error(SysErrInvalid);
        Process* target = b <= UINT32_MAX ? Scheduler::get().getProcessByPID(static_cast<uint32_t>(b)) : nullptr;
        if (!target || target->getState() == ProcessState::Terminated) return syscall_error(SysErrNoProcess);
        if (retainFn) retainFn(object);
        const uint64_t handle = install(target, rights);
        if (static_cast<int64_t>(handle) < 0) return handle;
        if (c & kHandleSendMove) current->closeHandle(a, type);
        return handle;
    }
    case HandleOp::Info:
        break;
    }
    return syscall_error(SysErrInvalid);
}
