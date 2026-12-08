#include <memory/mm_lock.hpp>
#include <graphics/intel_gen9_drm.hpp>
#include <cpu/syscall/syscall.hpp>
#include <cpu/process/scheduler.hpp>
#include <memory/pmm.hpp>
#include <memory/vmm.hpp>
#include <common/string.hpp>
#include <fs/vfs/vfs.hpp>
#include <cpu/syscall/shm.hpp>
#include <cpu/syscall/user_mapping.hpp>
#include <memory/file_cache.hpp>
#include <memory/shared_pages.hpp>

namespace {
uint64_t pageFlagsForProtection(uint64_t prot, bool defaultReadWrite) {
    if (prot == 0 && defaultReadWrite) {
        prot = MemoryProtRead | MemoryProtWrite;
    }
    if (prot & MemoryProtNone) {
        // A page that is there keeps its frame, read-only (the kernel takes a
        // leaf without UserSuper for its own).
        return Present | UserSuper | NoExecute;
    }

    uint64_t flags = Present;
    if (prot != 0) {
        flags |= UserSuper;
    }
    if (prot & MemoryProtWrite) {
        flags |= ReadWrite;
    }
    if ((prot & MemoryProtExecute) == 0) {
        flags |= NoExecute;
    }
    return flags;
}

// Run page-table mutations with the KERNEL address space active so the VMM's
// raw physical (low-identity-map) page-table walks are never shadowed by a low
// non-PIE (ET_EXEC) user image in the current CR3. Under memory pressure
// AllocTable() falls back below KERNEL_HIGH_ALLOC_MIN, placing a page-table
// frame inside the image window; a walk/store through its identity VA in the
// process's own address space then scribbles into the process's .data/.got
// (observed: collect2's GOT PTE corrupted, only under the in-OS binutils build).
// The VMM ops here take an explicit pageTable and reach frame contents only via
// PhysToVirt, so none of them need the user CR3. Mirrors sys_fork/sys_exec.
struct KernelAsScope {
    uint64_t saved;
    KernelAsScope() {
        asm volatile("mov %%cr3, %0" : "=r"(saved));
        PageTable* k = VMM::GetKernelAddressSpace();
        if (k) VMM::SetAddressSpace(k);
    }
    ~KernelAsScope() { asm volatile("mov %0, %%cr3" :: "r"(saved) : "memory"); }
};

// Only what is mapped costs anything, and a run of pages costs one TLB
// shootdown (a browser's garbage collector unmaps 4 MiB blocks and reserves
// gigabytes; page by page that held the CPU for over a second).
void unmapUserPages(PageTable* pageTable, uint64_t addr, size_t pages) {
    PageTable* kernelPt = VMM::GetKernelAddressSpace();
    const uint64_t end = addr + pages * PAGE_SIZE;
    constexpr size_t kRun = 128;
    uint64_t frames[kRun];
    uint64_t va = VMM::NextMappedIn(pageTable, addr, end);
    while (va < end) {
        const uint64_t start = va;
        size_t run = 0, owned = 0;
        for (; va < end && run < kRun; va += PAGE_SIZE, run++) {
            const uint64_t pa = VMM::VirtualToPhysicalIn(pageTable, va);
            if (!pa) break;
            const uint64_t frame = pa & ~0xFFFULL;
            // Is this the inherited kernel/firmware identity map (VA==kernel's PA
            // for this VA)? Those frames are shared kernel memory present in every
            // process's low half: never free them (double-free / frame-reuse
            // corruption -- root cause of the P7.1 crashes). The mapping goes all
            // the same: UnmapRangeFrom COW-clones the shallow-shared low-half
            // tables before clearing, so the kernel's own identity map is never
            // disturbed, and removing the alias is required so a subsequent
            // (fixed-address) mmap can be re-backed by a fresh private frame via
            // the demand-fault path (observed: ld.so loading a small dependency at
            // a low fixed base over the identity window).
            const bool sharedIdentity = kernelPt &&
                (VMM::VirtualToPhysicalIn(kernelPt, va) & ~0xFFFULL) == frame;
            // A kSharedFrame page (IPC shared memory, a device frame buffer, a
            // GPU buffer object) belongs to its manager, which frees it.
            if (!sharedIdentity && !(VMM::LeafEntryIn(pageTable, va) & kSharedFrame)) {
                frames[owned++] = frame;
            }
        }
        if (run == 0) {
            va += PAGE_SIZE;   // frame 0: nothing of ours
        } else {
            VMM::UnmapRangeFrom(pageTable, start, run);
            for (size_t i = 0; i < owned; i++) {
                PMM::FreeFrame(frames[i]);
            }
        }
        va = VMM::NextMappedIn(pageTable, va, end);
    }
}
}

uint64_t Syscall::sys_mmap(uint64_t addr, uint64_t length, uint64_t prot) {
    if (length == 0) return syscall_error(SysErrInvalid);
    if (addr != 0 && (addr & (PAGE_SIZE - 1)) != 0) return syscall_error(SysErrInvalid);

    // Overflow guard on the requested length.
    if (length > 0x0000800000000000ULL) return syscall_error(SysErrInvalid);
    size_t pages = (length + PAGE_SIZE - 1) / PAGE_SIZE;
    if (pages == 0) return syscall_error(SysErrInvalid);
    size_t aligned_length = pages * PAGE_SIZE;

    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);

    PageTable* pageTable = current->getPageTable();
    uint64_t virt = (addr != 0) ? addr : current->reserveMmapRegion(aligned_length);
    if (virt == 0) return syscall_error(SysErrNoMemory);

    // The whole range must stay in the user (lower) half and not wrap.
    if (virt >= 0x0000800000000000ULL ||
        virt + aligned_length < virt ||
        virt + aligned_length > 0x0000800000000000ULL) {
        return syscall_error(SysErrNoMemory);
    }

    // Demand-paged: record the region and return. Physical frames are allocated
    // lazily (and zero-filled) by Process::handleDemandFault() on first access,
    // so a large mmap never needs a contiguous physical block up front.
    // For an explicit fixed address, drop any prior mapping/reservation there.
    KernelAsScope kas;  // page-table ops below run unshadowed on the kernel AS
    if (addr != 0) {
        // The region first: a thread faulting without the big kernel lock
        // (Process::tryFaultWithoutBkl) maps pages only where a region is.
        current->mmapRemoveRange(virt, aligned_length);
        MmLockGuard mm(current->mmLock());
        unmapUserPages(pageTable, virt, pages);
    }

    if (!current->mmapAddRegion(virt, aligned_length, prot)) {
        return syscall_error(SysErrNoMemory);
    }

    return virt;
}

uint64_t Syscall::sys_mmap_file(uint64_t argsPtr) {
    MmapFileArgs args{};
    if (!copyFromUser(&args, argsPtr, sizeof(args))) {
        return syscall_error(SysErrInvalid);
    }

    // MAP_* bit values (Linux ABI, matching mlibc abis/linux/vm-flags.h).
    constexpr uint64_t kMapShared = 0x01;
    constexpr uint64_t kMapAnonymous = 0x20;

    const uint64_t addr = args.addr;
    const uint64_t length = args.length;
    const uint64_t prot = args.prot;
    const uint64_t flags = args.flags;
    const uint64_t offset = args.offset;

    // An anonymous request carries no backing file: fall back to the plain
    // demand-paged path (keeps a single code path for AnonAllocate/MAP_ANON),
    // unless it is shared: then fork's children get the same memory.
    if ((flags & kMapAnonymous) && !(flags & kMapShared)) {
        return sys_mmap(addr, length, prot);
    }

    if (length == 0) return syscall_error(SysErrInvalid);
    if (addr != 0 && (addr & (PAGE_SIZE - 1)) != 0) return syscall_error(SysErrInvalid);
    if (offset & (PAGE_SIZE - 1)) return syscall_error(SysErrInvalid);
    if (length > 0x0000800000000000ULL) return syscall_error(SysErrInvalid);

    size_t pages = (length + PAGE_SIZE - 1) / PAGE_SIZE;
    if (pages == 0) return syscall_error(SysErrInvalid);
    size_t aligned_length = pages * PAGE_SIZE;

    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);

    // Resolve the backing file handle (must be an open file in this process).
    const bool anonymous = (flags & kMapAnonymous) != 0;
    FileDescriptor* file = anonymous ? nullptr : current->getFD(args.fd);
    if (!file && !anonymous) return syscall_error(SysErrBadFile);
    // A shared writable mapping writes the file back: it needs a handle open
    // for writing (EACCES, as POSIX says), which a read-only mount never
    // hands out (EROFS when asked for one).
    if (file && (flags & kMapShared) && (prot & MemoryProtWrite) && !current->getFD(args.fd, HandleRightWrite)) {
        return syscall_error(VFS::isReadOnly(file) ? SysErrReadOnly : SysErrAccess);
    }

    // Compute how many bytes are available from `offset`; pages beyond this are
    // zero-filled on fault and are never written back (EOF semantics).
    uint64_t fileLength = 0;
    VNode* node = file ? file->getNode() : nullptr;

    // Memory that is the same in every process that maps it: a memfd or RamFS
    // file mapped MAP_SHARED, or anonymous shared memory (a new object).
    SharedPages* pagesObject = nullptr;
    bool fileVmo = false;
    if (flags & kMapShared) {
        if (anonymous) {
            if (length > SharedPages::kMaxSize) return syscall_error(SysErrNoMemory);
            pagesObject = SharedPages::create(aligned_length);
            if (!pagesObject) return syscall_error(SysErrNoMemory);
        } else if ((pagesObject = sharedPagesOf(node)) != nullptr) {
            if (offset >= SharedPages::kMaxSize || aligned_length > SharedPages::kMaxSize - offset) {
                return syscall_error(SysErrInvalid);
            }
            if (prot & MemoryProtWrite) {
                if (!current->getFD(args.fd, HandleRightWrite)) return syscall_error(SysErrAccess);
                if (!sharedPagesMayWrite(node)) return syscall_error(SysErrPermission);
            }
            pagesObject->retainFile();   // until the region holds it
        } else if (!(prot & MemoryProtWrite) && FileCache::caches(node) &&
                   !current->getFD(args.fd, HandleRightWrite)) {
            // A file on a disk or the initrd mapped shared and read-only
            // through a handle that cannot write: the file's VMO, so every
            // such mapping is the same pages and sees the file's later writes
            // (plans/objects.md, step 4 stage 3).
            if (offset >= SharedPages::kMaxSize || aligned_length > SharedPages::kMaxSize - offset) {
                return syscall_error(SysErrInvalid);
            }
            pagesObject = SharedPages::forFile(file);   // with a file reference: until the region holds it
            fileVmo = pagesObject != nullptr;
        }
    }
    struct DropPages {
        SharedPages* pages;
        ~DropPages() {
            if (pages) pages->releaseFile();
        }
    } dropPages{pagesObject};

    if (node && node->ops && node->ops->stat) {
        FileStats st{};
        if (node->ops->stat(node, &st) == 0 && st.size > offset) {
            fileLength = st.size - offset;
        }
    }

    const bool shared = (flags & kMapShared) != 0;

    PageTable* pageTable = current->getPageTable();
    uint64_t virt = (addr != 0) ? addr : current->reserveMmapRegion(aligned_length);
    if (virt == 0) return syscall_error(SysErrNoMemory);

    if (virt >= 0x0000800000000000ULL ||
        virt + aligned_length < virt ||
        virt + aligned_length > 0x0000800000000000ULL) {
        return syscall_error(SysErrNoMemory);
    }

    // Fixed address: flush any prior MAP_SHARED contents, then drop the old
    // mapping/reservation before installing the new one.
    if (addr != 0) {
        current->mmapSyncRange(virt, aligned_length);
        current->mmapRemoveRange(virt, aligned_length);   // first: see sys_mmap
        MmLockGuard mm(current->mmLock());
        unmapUserPages(pageTable, virt, pages);
    }

    if (pagesObject) {
        // Its pages are mapped as they are touched (Process::handleDemandFault).
        if (!current->mmapAddObjectRegion(virt, aligned_length, prot, pagesObject, anonymous ? 0 : offset,
                                          fileVmo ? MemoryProtWrite : 0)) {
            return syscall_error(SysErrNoMemory);
        }
        return virt;
    }

    // A GPU buffer object (mmap on /dev/dri/renderD128 at a GEM_MMAP_OFFSET
    // offset): its pages are mapped now, shared, and the region keeps the
    // object alive.
    if (drm::isDrmNode(node)) {
        drm::MmapTarget target{};
        const uint64_t resolved = drm::resolveMmap(node, offset, aligned_length, &target);
        if (resolved != 0) {
            return resolved;
        }
        uint64_t pageFlags = Present | UserSuper | kSharedFrame | target.cacheFlags;
        if (prot & MemoryProtWrite) pageFlags |= ReadWrite;
        if (!(prot & MemoryProtExecute)) pageFlags |= NoExecute;
        {
            KernelAsScope kas;
            MmLockGuard mm(current->mmLock());
            for (size_t i = 0; i < pages; i++) {
                VMM::MapPageInto(pageTable, virt + i * PAGE_SIZE, target.pages[i], pageFlags);
            }
        }
        if (!current->mmapAddObjectRegion(virt, aligned_length, prot, target.object)) {
            KernelAsScope kas;
            MmLockGuard mm(current->mmLock());
            unmapUserPages(pageTable, virt, pages);
            return syscall_error(SysErrNoMemory);
        }
        return virt;
    }

    if (!current->mmapAddFileRegion(virt, aligned_length, prot, file, offset, fileLength, shared)) {
        return syscall_error(SysErrNoMemory);
    }

    return virt;
}

uint64_t Syscall::sys_msync(uint64_t addr, uint64_t length, uint64_t /*flags*/) {
    if (!addr || length == 0 || (addr & (PAGE_SIZE - 1)) != 0) {
        return syscall_error(SysErrInvalid);
    }
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);
    const uint64_t pages = (length + PAGE_SIZE - 1) / PAGE_SIZE;
    current->mmapSyncRange(addr, pages * PAGE_SIZE);
    return 0;
}

uint64_t Syscall::sys_mprotect(uint64_t addr, uint64_t length, uint64_t prot) {
    if (!addr || length == 0 || (addr & (PAGE_SIZE - 1)) != 0) {
        return syscall_error(SysErrInvalid);
    }

    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) {
        return syscall_error(SysErrInvalid);
    }

    PageTable* pageTable = current->getPageTable();
    const uint64_t pages = (length + PAGE_SIZE - 1) / PAGE_SIZE;
    // PROT_NONE is treated as read/write (legacy reserve-and-write semantics
    // relied on by userspace); explicit PROT_READ/PROT_EXEC are honored.
    const uint64_t leafFlags = pageFlagsForProtection(prot, true);

    // Re-protect only pages that are currently present; not-yet-faulted lazy
    // pages will materialize with the new protection from the updated region
    // record below. This keeps mprotect working on demand-paged mappings.
    KernelAsScope kas;  // page-table walks below run unshadowed on the kernel AS
    // The region first: a page a thread faults in without the big kernel lock
    // meanwhile then gets the new protection, or is there to be changed below
    // (the other way round, a guard page made PROT_NONE could come back
    // writable).
    if (const int denied = current->mmapProtectRange(addr, pages * PAGE_SIZE, prot)) {
        return static_cast<uint64_t>(static_cast<int64_t>(denied));
    }
    MmLockGuard mm(current->mmLock());
    const uint64_t end = addr + pages * PAGE_SIZE;
    uint64_t va = VMM::NextMappedIn(pageTable, addr, end);
    while (va < end) {
        // Neighbours that get the same flags are one change and one shootdown.
        const uint64_t start = va;
        uint64_t runFlags = 0, run = 0;
        for (; va < end && VMM::VirtualToPhysicalIn(pageTable, va) != 0; va += PAGE_SIZE, run++) {
            // A shared page stays one (munmap must not free its frame), and keeps
            // its caching. A frame others have too (copy-on-write after a fork, a
            // file's page) never becomes writable in place: the first write copies it.
            uint64_t flags = leafFlags;
            const uint64_t entry = VMM::LeafEntryIn(pageTable, va);
            if (entry & kSharedFrame) {
                flags |= kSharedFrame | (entry & (WriteCombine | CacheDisab));
            } else if ((flags & ReadWrite) &&
                       PMM::RefCount(VMM::VirtualToPhysicalIn(pageTable, va) & ~0xFFFULL) > 1) {
                flags = (flags & ~static_cast<uint64_t>(ReadWrite)) | kCowPage;
            }
            if (run == 0) {
                runFlags = flags;
            } else if (flags != runFlags) {
                break;
            }
        }
        if (run == 0) {
            va += PAGE_SIZE;
        } else {
            VMM::ProtectRangeIn(pageTable, start, run, runFlags);
        }
        va = VMM::NextMappedIn(pageTable, va, end);
    }

    return 0;
}

uint64_t Syscall::sys_munmap(uint64_t addr, uint64_t length) {
    if (!addr || length == 0 || (addr & (PAGE_SIZE - 1)) != 0) return syscall_error(SysErrInvalid);

    size_t pages = (length + PAGE_SIZE - 1) / PAGE_SIZE;
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);

    // Flush dirty MAP_SHARED file pages before the frames disappear, then free
    // any present frames and drop the region reservation.
    {
        KernelAsScope kas;  // page-table ops below run unshadowed on the kernel AS
        current->mmapSyncRange(addr, pages * PAGE_SIZE);
        current->mmapRemoveRange(addr, pages * PAGE_SIZE);   // first: see sys_mmap
        MmLockGuard mm(current->mmLock());
        unmapUserPages(current->getPageTable(), addr, pages);
    }

    return 0;
}

// madvise: MADV_DONTNEED and MADV_FREE take the pages of private mappings away
// (they read as zeros, or from their file, when touched again); the rest are
// hints that change nothing here.
uint64_t Syscall::sys_madvise(uint64_t addr, uint64_t length, uint64_t advice) {
    constexpr uint64_t kDontNeed = 4, kFree = 8, kCollapse = 25;
    if ((addr & (PAGE_SIZE - 1)) != 0) return syscall_error(SysErrInvalid);
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);
    if (advice > kCollapse) return syscall_error(SysErrInvalid);
    const uint64_t bytes = (length + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (bytes < length || addr + bytes < addr) return syscall_error(SysErrInvalid);
    if (bytes == 0 || (advice != kDontNeed && advice != kFree)) return 0;
    KernelAsScope kas;
    current->mmapDiscardRange(addr, bytes, unmapUserPages);
    return 0;
}

uint64_t mapDmaBufIntoCurrent(VNode* dmaBuf, uint64_t length) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current || !dmaBuf || length == 0) {
        return 0;
    }
    const size_t pages = (length + PAGE_SIZE - 1) / PAGE_SIZE;
    const uint64_t alignedLength = pages * PAGE_SIZE;
    drm::MmapTarget target {};
    if (drm::resolveMmap(dmaBuf, 0, alignedLength, &target) != 0) {
        return 0;
    }
    const uint64_t virt = current->reserveMmapRegion(alignedLength);
    if (virt == 0) {
        return 0;
    }
    const uint64_t pageFlags = Present | UserSuper | ReadWrite | NoExecute | kSharedFrame | target.cacheFlags;
    PageTable* pageTable = current->getPageTable();
    {
        KernelAsScope kas;
        MmLockGuard mm(current->mmLock());
        for (size_t i = 0; i < pages; i++) {
            VMM::MapPageInto(pageTable, virt + i * PAGE_SIZE, target.pages[i], pageFlags);
        }
    }
    if (!current->mmapAddObjectRegion(virt, alignedLength, MemoryProtRead | MemoryProtWrite, target.object)) {
        KernelAsScope kas;
        MmLockGuard mm(current->mmLock());
        unmapUserPages(pageTable, virt, pages);
        return 0;
    }
    return virt;
}

uint64_t mapFramesIntoCurrent(MappedObject* object, uint64_t firstPhys, uint64_t pages) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current || !object || pages == 0) {
        return 0;
    }
    const uint64_t length = pages * PAGE_SIZE;
    const uint64_t virt = current->reserveMmapRegion(length);
    if (virt == 0) {
        return 0;
    }
    const uint64_t pageFlags = Present | UserSuper | ReadWrite | NoExecute | kSharedFrame;
    PageTable* pageTable = current->getPageTable();
    {
        KernelAsScope kas;
        MmLockGuard mm(current->mmLock());
        for (uint64_t i = 0; i < pages; i++) {
            VMM::MapPageInto(pageTable, virt + i * PAGE_SIZE, firstPhys + i * PAGE_SIZE, pageFlags);
        }
    }
    if (!current->mmapAddObjectRegion(virt, length, MemoryProtRead | MemoryProtWrite, object)) {
        KernelAsScope kas;
        MmLockGuard mm(current->mmLock());
        unmapUserPages(pageTable, virt, pages);
        return 0;
    }
    return virt;
}

int64_t mapObjectIntoCurrent(MappedObject* object, uint64_t addr, uint64_t length, uint64_t offset,
                             uint64_t prot, uint64_t denyProt, bool fixed) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current || !object || length == 0) {
        return -SysErrInvalid;
    }
    const uint64_t aligned = (length + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (aligned < length) {
        return -SysErrInvalid;
    }
    uint64_t virt = addr;
    if (fixed) {
        if ((addr & (PAGE_SIZE - 1)) != 0 || addr == 0) {
            return -SysErrInvalid;
        }
    } else {
        virt = current->reserveMmapRegion(aligned);
        if (virt == 0) {
            return -SysErrNoMemory;
        }
    }
    if (virt >= 0x0000800000000000ULL || virt + aligned < virt || virt + aligned > 0x0000800000000000ULL) {
        return -SysErrNoMemory;
    }
    if (fixed) {
        // What was there goes, as with a fixed mmap: the region first.
        current->mmapSyncRange(virt, aligned);
        current->mmapRemoveRange(virt, aligned);
        KernelAsScope kas;
        MmLockGuard mm(current->mmLock());
        unmapUserPages(current->getPageTable(), virt, aligned / PAGE_SIZE);
    }
    // The pages are mapped as they are touched (Process::handleDemandFault).
    if (!current->mmapAddObjectRegion(virt, aligned, prot, object, offset, denyProt)) {
        return -SysErrNoMemory;
    }
    return static_cast<int64_t>(virt);
}

void unmapRangeOfCurrent(uint64_t address, uint64_t length) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current || address == 0 || length == 0) {
        return;
    }
    const size_t pages = (length + PAGE_SIZE - 1) / PAGE_SIZE;
    {
        KernelAsScope kas;
        unmapUserPages(current->getPageTable(), address, pages);
    }
    current->mmapRemoveRange(address, pages * PAGE_SIZE);
}
