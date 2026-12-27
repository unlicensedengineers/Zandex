#include <cpu/syscall/posix_timer.hpp>
#include <abi/dir.hpp>
#include <abi/abi.hpp>
#include <memory/mapped_object.hpp>
#include <cpu/process/process.hpp>
#include <memory/mm_lock.hpp>
#include <graphics/intel_gen9.hpp>
#include <memory/heap.hpp>
#include <memory/vmm.hpp>
#include <memory/file_cache.hpp>
#include <memory/shared_pages.hpp>
#include <memory/pmm.hpp>
#include <cpu/gdt/gdt.hpp>
#include <cpu/syscall/syscall.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/cpuid.hpp>
#include <fs/vfs/vfs.hpp>
#include <ipc/ipc.hpp>
#include <common/string.hpp>
#include <common/ports.hpp>
#include <cpu/tlb.hpp>
#include <cpu/profiler.hpp>
#include <cpu/cereal/cereal.hpp>
#include <graphics/console.hpp>
#include <debug/diag.hpp>

extern "C" void forkChildTrampoline();

extern "C" void enterUsermode(uint64_t entry, uint64_t stack);

constexpr uint64_t USER_STACK_TOP = 0x00007FFFFFFFE000;
constexpr size_t USER_STACK_PAGES = 32;
constexpr uint64_t kUserStackReserve = Process::kMainStackBytes;   // demand-paged below the 32 pages

namespace {

}

// A demand-paged memory region (VMA). Held in a sorted singly-linked list per
// address space; frames are populated lazily on page fault. When `file` is null
// the region is anonymous (zero-filled). When `file` is set the region is
// demand-paged from that file, and MAP_SHARED regions are written back.
struct VmaRegion {
    uint64_t start;         // inclusive, page-aligned
    uint64_t end;           // exclusive, page-aligned
    uint64_t prot;          // MemoryProt* bits (0 == inaccessible / PROT_NONE)
    FileDescriptor* file;   // nullptr => anonymous; else backing file (retained)
    uint64_t fileOffset;    // file byte offset mapped at `start`
    uint64_t fileLength;    // bytes from fileOffset sourced from the file (EOF clamp)
    bool shared;            // MAP_SHARED (write back) vs MAP_PRIVATE (copy)
    MappedObject* object;   // pages owned by this object (referenced), or nullptr
    uint64_t denyProt;      // MemoryProt bits it may never get (a VMO handle's missing rights)
    VmaRegion* next;
    // With an object: the address space it is in and its links in the
    // object's list of mappings (MappedObject::linkMapping).
    ProcessSharedState* space;
    VmaRegion* objPrev;
    VmaRegion* objNext;
};

void MappedObject::linkMapping(VmaRegion* region) {
    SpinlockGuard guard(mappingLock);
    region->objPrev = nullptr;
    region->objNext = mappingHead;
    if (mappingHead) mappingHead->objPrev = region;
    mappingHead = region;
    __atomic_add_fetch(&mappings_, 1, __ATOMIC_RELAXED);
}

void MappedObject::unlinkMapping(VmaRegion* region) {
    SpinlockGuard guard(mappingLock);
    if (region->objPrev) {
        region->objPrev->objNext = region->objNext;
    } else if (mappingHead == region) {
        mappingHead = region->objNext;
    } else {
        return;   // not on the list
    }
    if (region->objNext) region->objNext->objPrev = region->objPrev;
    region->objPrev = region->objNext = nullptr;
    __atomic_sub_fetch(&mappings_, 1, __ATOMIC_RELAXED);
}


namespace {
// A region gets its object: a reference and a place in its list of mappings.
void attachObject(VmaRegion* region, ProcessSharedState* space) {
    region->space = space;
    region->object->retain();
    region->object->linkMapping(region);
}
}

struct ProcessSharedState {
    MmLock mmLock;   // its regions and page-table entries (see MmLock)
    PageTable* pageTable;
    HandleTable handleTable;
    uint64_t mmapBase;
    uint32_t refCount;
    VmaRegion* vmaList;   // demand-paged mmap regions, sorted by start
    // The region the last lookup found: faults come in runs over one region,
    // and a big program has thousands. Cleared whenever a region is freed.
    VmaRegion* vmaHint;
    uint64_t cpuCycles = 0;   // run by all its threads (cpu/stats.hpp)
    uint8_t abi = 0;          // abi/abi.hpp Kind: posix unless its program says native
    uint64_t posixSeen[4] = {};   // posix calls already logged for a native process
    void* abiTask = nullptr;      // abi/task.cpp's Task, with a reference, while it lives
    void* abiNamespace = nullptr; // abi/dir.cpp's Namespace, owned
    void* linuxState = nullptr;   // abi/linux.cpp's LinuxState, owned
    // Linux code ranges: [start, end) each, end 0 when free. Written under the
    // big kernel lock; syscall entry reads them without it (linuxCallFrom).
    uint64_t linuxRangeStart[Process::kMaxLinuxRanges] = {};
    uint64_t linuxRangeEnd[Process::kMaxLinuxRanges] = {};
    uint32_t linuxRanges = 0;     // how many are in use

    ProcessSharedState()
        : pageTable(nullptr), mmapBase(0x0000600000000000UL), refCount(1), vmaList(nullptr), vmaHint(nullptr) {}
};

int MappedObject::faultMap(uint64_t offset, bool write, PageTable* pml4, uint64_t va, uint64_t flags) {
    (void)write;
    if (flags & kFaultAroundOnly) return 0;
    const uint64_t frame = faultPage(offset);
    if (!frame) {
        return 0;
    }
    VMM::MapPageInto(pml4, va, frame, flags | kSharedFrame);
    return 1;
}

void MappedObject::forEachMapping(void (*fn)(void*, PageTable*, uint64_t, uint64_t, uint64_t), void* context) {
    SpinlockGuard guard(mappingLock);
    for (VmaRegion* r = mappingHead; r; r = r->objNext) {
        if (r->space) fn(context, r->space->pageTable, r->start, r->end, r->fileOffset);
    }
}

bool MappedObject::clearMappingsOf(uint64_t offset, uint64_t frame, uint64_t mustHave, PageTable** pml4s,
                                   uint64_t* vas, uint32_t cap, uint32_t* count) {
    bool more = false;
    *count = 0;
    SpinlockGuard guard(mappingLock);
    for (VmaRegion* r = mappingHead; r; r = r->objNext) {
        const uint64_t length = r->end - r->start;
        if (offset < r->fileOffset || offset - r->fileOffset >= length || !r->space) continue;
        if (*count == cap) {
            more = true;
            break;
        }
        const uint64_t va = r->start + (offset - r->fileOffset);
        PageTable* pml4 = r->space->pageTable;
        if (VMM::ClearLeafIfMaps(pml4, va, frame, mustHave)) {
            pml4s[*count] = pml4;
            vas[*count] = va;
            (*count)++;
        }
    }
    return more;
}

void MappedObject::unmapPageEverywhere(uint64_t offset, uint64_t frame, uint64_t mustHave) {
    // Cleared under the object's page lock (no fault maps the old frame after
    // it) and the list's; shot down after both are let go (a spinlock's
    // waiters do not answer shootdowns). In passes of up to 32.
    PageTable* pml4s[32];
    uint64_t vas[32];
    for (;;) {
        uint32_t count = 0;
        lockPages();
        const bool more = clearMappingsOf(offset, frame, mustHave, pml4s, vas, 32, &count);
        unlockPages();
        for (uint32_t i = 0; i < count; i++) {
            TLB::shootdown(pml4s[i], vas[i], 1);
        }
        if (!more) break;
    }
    PMM::FreeFrame(frame);
}


namespace {
constexpr uint32_t kDefaultFileRights = HandleRightRead | HandleRightWrite | HandleRightDuplicate;
constexpr uint64_t kKernelStackSize = 4 * PAGE_SIZE;

// Kernel stacks are heap blocks used through the higher-half direct map, not
// their low identity address: a non-PIE program (gcc, cc1: 0x400000 up) maps
// its image over the identity addresses of whatever frames lie there, so a
// stack in that range was the program's own memory during its syscalls (cc1's
// pointers got kernel values) and vanished when exec unmapped the old image
// (double fault in gcc's Exec, P7.1).
uint64_t kernelStackTop(void* block) {
    return VMM::PhysToVirt(reinterpret_cast<uint64_t>(block)) + kKernelStackSize;
}

}  // namespace

bool Process::kernelStackHolds(uint64_t sp) const {
    return kernelStack && sp <= kernelStack && sp > kernelStack - kKernelStackSize;
}

namespace {
void* kernelStackBlock(uint64_t top) {
    const uint64_t base = top - kKernelStackSize;
    const uint64_t dm = VMM::DirectMapBase();
    return reinterpret_cast<void*>(dm && base >= dm ? base - dm : base);
}

uint64_t alignUp(uint64_t value, uint64_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

// Write back every present page of a writable MAP_SHARED file region to its
// backing file. Conservative: it flushes all present pages (the PTE dirty bit
// is not surfaced by VirtualToPhysicalIn), which is correct — a clean page just
// rewrites identical bytes. No-op for anonymous, read-only, or private regions.
// The physical frame is reached through the kernel's identity map, as in
// handleDemandFault().
void vmaWritebackRegion(PageTable* pageTable, VmaRegion* r) {
    if (!pageTable || !r || !r->file || !r->shared || !(r->prot & MemoryProtWrite)) {
        return;
    }
    VNode* node = r->file->getNode();
    if (!node || !node->ops || !node->ops->write) {
        return;
    }
    if (node->getFS() && node->getFS()->isReadOnly()) {
        return;   // a read-only mount (sys_mmap_file refuses such a mapping anyway)
    }
    const uint64_t mappedEnd = r->fileOffset + r->fileLength;
    for (uint64_t va = r->start; va < r->end; va += PAGE_SIZE) {
        uint64_t pa = VMM::VirtualToPhysicalIn(pageTable, va);
        if (!pa) {
            continue;   // never faulted in -> nothing dirty here
        }
        pa &= ~0xFFFULL;
        const uint64_t filePos = r->fileOffset + (va - r->start);
        if (filePos >= mappedEnd) {
            continue;   // page lies past the file-backed window
        }
        uint64_t n = mappedEnd - filePos;
        if (n > PAGE_SIZE) {
            n = PAGE_SIZE;
        }
        // Read the frame through the higher-half direct map, not the low
        // identity map (which a non-PIE user image can shadow while active).
        node->ops->write(node, reinterpret_cast<void*>(VMM::PhysToVirt(pa)), n, filePos);
    }
}

void retainSharedState(ProcessSharedState* state) {
    if (state) {
        __sync_add_and_fetch(&state->refCount, 1);
    }
}

void releaseSharedState(ProcessSharedState* state) {
    if (!state) {
        return;
    }

    if (__sync_sub_and_fetch(&state->refCount, 1) != 0) {
        return;
    }

    state->handleTable.closeAll();
    Abi::namespaceRelease(state->abiNamespace);
    state->abiNamespace = nullptr;
    Abi::linuxRelease(state->linuxState);
    state->linuxState = nullptr;
    // Flush dirty MAP_SHARED file mappings while the address space (and its
    // frames) are still live. The region keeps its own reference to the backing
    // file, so it survives handleTable.closeAll() above.
    if (state->pageTable) {
        for (VmaRegion* r = state->vmaList; r; r = r->next) {
            vmaWritebackRegion(state->pageTable, r);
            // Off its object's list before the tables go: unmapPageEverywhere
            // walks the tables of every region on it.
            if (r->object) {
                r->object->unlinkMapping(r);
            }
        }
        VMM::FreeAddressSpace(state->pageTable);
    }
    // Release demand-paged region records (the frames themselves were reclaimed
    // by FreeAddressSpace above) and drop each region's backing-file reference.
    VmaRegion* v = state->vmaList;
    while (v) {
        VmaRegion* next = v->next;
        if (v->file) {
            VFS::get().close(v->file);
        }
        if (v->object) {
            v->object->unlinkMapping(v);
            v->object->release();
        }
        delete v;
        v = next;
    }
    state->vmaList = nullptr;
    delete state;
    __atomic_fetch_sub(&g_liveSharedStates, 1, __ATOMIC_RELAXED);
}

void retainFileHandle(void* object) {
    VFS::get().retain(reinterpret_cast<FileDescriptor*>(object));
}

void releaseFileHandle(void* object) {
    VFS::get().close(reinterpret_cast<FileDescriptor*>(object));
}

bool initializeAddressSpace(ProcessSharedState* state) {
    if (!state) {
        return false;
    }

    state->pageTable = VMM::AllocTable();
    if (!state->pageTable) {
        return false;
    }

    PageTable* kPml4 = VMM::GetKernelAddressSpace();
    if (!kPml4) {
        VMM::FreeAddressSpace(state->pageTable);
        state->pageTable = nullptr;
        return false;
    }

    for (int i = 256; i < 512; i++) {
        state->pageTable->entries[i] = kPml4->entries[i];
    }

    for (int i = 0; i < 256; i++) {
        if (kPml4->entries[i] & Present) {
            auto* srcPdpt = reinterpret_cast<PageTable*>(kPml4->entries[i] & ADDR_MASK);
            PageTable* newPdpt = VMM::AllocTable();
            if (!newPdpt) {
                VMM::FreeAddressSpace(state->pageTable);
                state->pageTable = nullptr;
                return false;
            }

            // Copy the kernel PDPT's entries, but CLEAR the "private table" bit
            // (1<<9): those entries still point at the KERNEL's shared PD/PT
            // structures, not tables private to this address space. If the bit
            // were left set, clone_table_if_needed() would skip copy-on-write and
            // let MapPageInto() mutate the shared kernel identity map (splitting a
            // huge page / adding a leaf), corrupting it for everyone -- observed
            // as garbage in freshly-loaded non-PIE (ET_EXEC) images at low VAs,
            // whose low-VA mappings force exactly such splits.
            constexpr uint64_t kPrivateTable = 1ULL << 9;
            for (int j = 0; j < 512; j++) {
                newPdpt->entries[j] = srcPdpt->entries[j] & ~kPrivateTable;
            }
            // newPdpt itself IS private to this address space; mark it so it is
            // not needlessly re-cloned on first write.
            state->pageTable->entries[i] =
                reinterpret_cast<uint64_t>(newPdpt) | (kPml4->entries[i] & ~ADDR_MASK) | kPrivateTable;
        }
    }

    return true;
}
}

Process::Process(uint32_t pid)
    : sharedState(nullptr), sessionID(0), uid(0), gid(0), pid(pid), groupPID(pid), parentPID(0), exitCode(0),
      state(ProcessState::Ready), priority(ProcessPriority::Normal), kernelStack(0), userStack(0),
      userStackBase(0), userStackSize(0), userStackHeapBacked(false), fpuState(nullptr), userFpuState(nullptr), validUserState(false), savedUserRSP(0),
      userFsBase(0), userGsBase(0), sleepDeadlineMs(0), sleeping(false),
      threadObject(nullptr) {
    next = nullptr;
    allNext = nullptr;
    cwd[0] = '/';
    cwd[1] = '\0';
    name[0] = '\0';
    syscallTrace.active = false;
    syscallTrace.number = 0;
    syscallTrace.arg1 = 0;
    syscallTrace.arg2 = 0;
    syscallTrace.arg3 = 0;
    syscallTrace.arg4 = 0;
    syscallTrace.arg5 = 0;

    for (int i = 0; i < NSIG; i++) {
        signalHandler.handlers[i] = nullptr;
        signalHandler.masks[i] = 0;
        signalHandler.flags[i] = 0;
        signalHandler.restorers[i] = 0;
    }
    signalHandler.pending = 0;
    signalHandler.blocked = 0;
    signalHandler.altStackSp = 0;
    signalHandler.altStackSize = 0;
    signalHandler.altStackFlags = SS_DISABLE;

    sharedState = new ProcessSharedState();
    if (sharedState) __atomic_fetch_add(&g_liveSharedStates, 1, __ATOMIC_RELAXED);
    if (!sharedState || !initializeAddressSpace(sharedState)) {
        return;
    }

    void* kstackPhys = kmalloc_aligned(kKernelStackSize, PAGE_SIZE);
    if (kstackPhys) {
        kernelStack = kernelStackTop(kstackPhys);
    }

    userStackBase = USER_STACK_TOP - (USER_STACK_PAGES * PAGE_SIZE);
    userStackSize = USER_STACK_PAGES * PAGE_SIZE;
    void* ustackPhys = kmalloc_aligned(userStackSize, PAGE_SIZE);
    if (ustackPhys) {
        memset(reinterpret_cast<void*>(VMM::PhysToVirt(reinterpret_cast<uint64_t>(ustackPhys))), 0, userStackSize);
        VMM::MapRangeInto(sharedState->pageTable, userStackBase, reinterpret_cast<uint64_t>(ustackPhys),
                          USER_STACK_PAGES,
                          PageFlags::Present | PageFlags::ReadWrite | PageFlags::UserSuper | PageFlags::NoExecute);
        userStack = USER_STACK_TOP - 8;
        userStackHeapBacked = true;
        // The rest of an 8 MiB stack (Linux's default RLIMIT_STACK) below the
        // mapped part, filled with zero pages on first touch: GNU ld recursed
        // past 128 KiB linking as-new (P7.1).
        mmapAddRegion(USER_STACK_TOP - kUserStackReserve, kUserStackReserve - userStackSize,
                      MemoryProtRead | MemoryProtWrite);
    }

    void* fpuPhys = kmalloc_aligned(sizeof(FPUState), 64);
    if (fpuPhys) {
        fpuState = reinterpret_cast<FPUState*>(fpuPhys);
        CPU::initializeExtendedState(fpuState);
    }

    void* userFpuPhys = kmalloc_aligned(sizeof(FPUState), 64);
    if (userFpuPhys) {
        userFpuState = reinterpret_cast<FPUState*>(userFpuPhys);
        CPU::initializeExtendedState(userFpuState);
    }

    context.rax = 0;
    context.rbx = 0;
    context.rcx = 0;
    context.rdx = 0;
    context.rsi = 0;
    context.rdi = 0;
    context.rbp = 0;
    context.rsp = kernelStack;
    context.r8 = 0;
    context.r9 = 0;
    context.r10 = 0;
    context.r11 = 0;
    context.r12 = 0;
    context.r13 = 0;
    context.r14 = 0;
    context.r15 = 0;
    context.rip = 0;
    context.rflags = 0x202;

    context.cr3 = reinterpret_cast<uint64_t>(sharedState->pageTable) & ADDR_MASK;
    context.xstate = reinterpret_cast<uint64_t>(fpuState);

    if (fpuState) {
        CPU::initializeExtendedState(fpuState);
    }
}

Process::Process(uint32_t pid, Process* sharedFrom, uint64_t stackSize)
    : sharedState(nullptr), sessionID(0), uid(0), gid(0), pid(pid), groupPID(sharedFrom->getGroupPID()), parentPID(0), exitCode(0),
      state(ProcessState::Ready), priority(ProcessPriority::Normal), kernelStack(0), userStack(0),
      userStackBase(0), userStackSize(0), userStackHeapBacked(false), fpuState(nullptr), validUserState(false), savedUserRSP(0),
      userFsBase(0), userGsBase(0), sleepDeadlineMs(0), sleeping(false),
      threadObject(nullptr) {
    next = nullptr;
    allNext = nullptr;
    cwd[0] = '/';
    cwd[1] = '\0';
    name[0] = '\0';
    syscallTrace.active = false;
    syscallTrace.number = 0;
    syscallTrace.arg1 = 0;
    syscallTrace.arg2 = 0;
    syscallTrace.arg3 = 0;
    syscallTrace.arg4 = 0;
    syscallTrace.arg5 = 0;

    for (int i = 0; i < NSIG; i++) {
        signalHandler.handlers[i] = nullptr;
        signalHandler.masks[i] = 0;
        signalHandler.flags[i] = 0;
        signalHandler.restorers[i] = 0;
    }
    signalHandler.pending = 0;
    signalHandler.blocked = 0;
    signalHandler.altStackSp = 0;
    signalHandler.altStackSize = 0;
    signalHandler.altStackFlags = SS_DISABLE;

    if (!sharedFrom || !sharedFrom->sharedState || !sharedFrom->sharedState->pageTable) {
        return;
    }

    const SignalHandler* parentSignals = sharedFrom->getSignalHandler();
    if (parentSignals) {
        for (int i = 0; i < NSIG; i++) {
            signalHandler.handlers[i] = parentSignals->handlers[i];
            signalHandler.masks[i] = parentSignals->masks[i];
            signalHandler.flags[i] = parentSignals->flags[i];
            signalHandler.restorers[i] = parentSignals->restorers[i];
        }
        signalHandler.blocked = parentSignals->blocked;
    }

    sharedState = sharedFrom->sharedState;
    retainSharedState(sharedState);

    void* kstackPhys = kmalloc_aligned(kKernelStackSize, PAGE_SIZE);
    if (kstackPhys) {
        kernelStack = kernelStackTop(kstackPhys);
    }

    void* ustackPhys = nullptr;
    if (stackSize != kNoUserStack) {
        userStackSize = alignUp(stackSize ? stackSize : (16 * PAGE_SIZE), PAGE_SIZE);
        userStackBase = reserveMmapRegion(userStackSize);
        ustackPhys = kmalloc_aligned(userStackSize, PAGE_SIZE);
    }
    if (ustackPhys) {
        memset(reinterpret_cast<void*>(VMM::PhysToVirt(reinterpret_cast<uint64_t>(ustackPhys))), 0, userStackSize);
        MmLockGuard mm(&sharedState->mmLock);
        VMM::MapRangeInto(sharedState->pageTable, userStackBase, reinterpret_cast<uint64_t>(ustackPhys),
                          userStackSize / PAGE_SIZE,
                          PageFlags::Present | PageFlags::ReadWrite | PageFlags::UserSuper | PageFlags::NoExecute);
        userStack = userStackBase + userStackSize - 8;
        userStackHeapBacked = true;
    }

    void* fpuPhys = kmalloc_aligned(sizeof(FPUState), 64);
    if (fpuPhys) {
        fpuState = reinterpret_cast<FPUState*>(fpuPhys);
    }

    // Where kernel entries from user mode save the vector registers: without it
    // an interrupt, page fault or syscall of a thread left it the kernel's.
    void* userFpuPhys = kmalloc_aligned(sizeof(FPUState), 64);
    if (userFpuPhys) {
        userFpuState = reinterpret_cast<FPUState*>(userFpuPhys);
        CPU::initializeExtendedState(userFpuState);
    }

    context.rax = 0;
    context.rbx = 0;
    context.rcx = 0;
    context.rdx = 0;
    context.rsi = 0;
    context.rdi = 0;
    context.rbp = 0;
    context.rsp = kernelStack;
    context.r8 = 0;
    context.r9 = 0;
    context.r10 = 0;
    context.r11 = 0;
    context.r12 = 0;
    context.r13 = 0;
    context.r14 = 0;
    context.r15 = 0;
    context.rip = 0;
    context.rflags = 0x202;
    context.cr3 = sharedFrom->getContext()->cr3;
    context.xstate = reinterpret_cast<uint64_t>(fpuState);

    if (fpuState) {
        CPU::initializeExtendedState(fpuState);
    }
}

uint64_t* Process::makeFdStash(int count) {
    dropFdStash();
    if (count <= 0) {
        return nullptr;
    }
    fdStash = static_cast<uint64_t*>(kmalloc(static_cast<uint64_t>(count) * sizeof(uint64_t)));
    fdStashCapacity = fdStash ? count : 0;
    return fdStash;
}

void Process::dropFdStash() {
    if (fdStash) {
        kfree(fdStash);
    }
    fdStash = nullptr;
    fdStashCapacity = 0;
    fdStashCount = -1;
}

HandleTable* Process::getHandleTable() {
    return sharedState ? &sharedState->handleTable : nullptr;
}

void Process::getNofileLimit(uint64_t* soft, uint64_t* hard) const {
    const bool have = sharedState != nullptr;
    *soft = have ? sharedState->handleTable.nofileSoft : HandleTable::DefaultNofileSoft;
    *hard = have ? sharedState->handleTable.nofileHard : HandleTable::MaxNofile;
}

void Process::setNofileLimit(uint64_t soft, uint64_t hard) {
    if (!sharedState) return;
    sharedState->handleTable.nofileSoft = soft;
    sharedState->handleTable.nofileHard = hard;
}

int Process::openHandleCount() const {
    return sharedState ? sharedState->handleTable.openCount() : 0;
}

Process::~Process() {
    if (state == ProcessState::Blocked) schedBlockedChanged(this, false);
    dropFdStash();
    PosixTimers::release(this);
    if (linuxScratch) {
        kfree(linuxScratch);
        linuxScratch = nullptr;
    }
    futexForget(this);
    IPCManager::get().cleanupProcess(this);
    // The compositor's scanout buffers must not stay on screen without it.
    intel_gen9::IntelGen9Driver::get().displayProcessGone(pid);

    if (threadObject) {
        threadObject->completed = true;
        threadObject->exitCode = exitCode;
        threadObject->process = nullptr;
        threadObject->release();
        threadObject = nullptr;
    }

    if (kernelStack) {
        kfree(kernelStackBlock(kernelStack));
    }

    if (userStackBase && userStackSize && getPageTable()) {
        if (userStackHeapBacked) {
            // Unmap (and shoot down) before freeing: sibling threads may still
            // be running in this address space on other CPUs.
            uint64_t ustackPhys = VMM::VirtualToPhysicalIn(getPageTable(), userStackBase);
            {
                MmLockGuard mm(mmLock());
                VMM::UnmapRangeFrom(getPageTable(), userStackBase, userStackSize / PAGE_SIZE);
            }
            if (ustackPhys) {
                kfree(reinterpret_cast<void*>(ustackPhys));
            }
        }
        // For non-heap-backed (forked) stacks, FreeAddressSpace() reclaims the
        // copied frame; do not kfree() it here.
    }

    if (fpuState) {
        kfree(fpuState);
    }

    if (userFpuState) {
        kfree(userFpuState);
    }

    if (sharedState && sharedState->refCount == 1) {
        profileNoteMaps();
    }
    releaseSharedState(sharedState);
    sharedState = nullptr;
}

bool Process::isLastThread() const {
    return !sharedState || sharedState->refCount <= 1;
}

PageTable* Process::getPageTable() const {
    return sharedState ? sharedState->pageTable : nullptr;
}

bool Process::cloneAddressSpaceFrom(Process* parent) {
    if (!sharedState || !sharedState->pageTable || !parent || !parent->sharedState ||
        !parent->sharedState->pageTable) {
        return false;
    }

    // This Process was built with the spawn constructor, which kmalloc()'d a
    // user stack and mapped it at USER_STACK_TOP. The copy below replaces every
    // user PTE with freshly-allocated PMM frames (including the stack), so the
    // constructor's heap-backed stack must be released now to avoid leaking it
    // and to ensure the destructor frees the copied frame via FreeAddressSpace()
    // (not kfree()).
    if (userStackHeapBacked && userStackBase && userStackSize) {
        uint64_t ustackPhys = VMM::VirtualToPhysicalIn(sharedState->pageTable, userStackBase);
        VMM::UnmapRangeFrom(sharedState->pageTable, userStackBase, userStackSize / PAGE_SIZE);
        if (ustackPhys) {
            kfree(reinterpret_cast<void*>(ustackPhys));
        }
        userStackHeapBacked = false;
    }

    // Stacks the kernel made (the main thread's, and those of ThreadCreate's
    // threads) are kernel heap memory: copied at once, never copy-on-write (see
    // below). Every thread's, whichever of them forks.
    struct StackRange {
        uint64_t start, end;
    };
    uint64_t stackCount = 1;
    for (Process* p = Scheduler::get().getAllProcessesHead(); p; p = p->allNext) {
        if (p->sharesStateWith(parent)) stackCount++;
    }
    auto* stacks = reinterpret_cast<StackRange*>(kmalloc(stackCount * sizeof(StackRange)));
    if (!stacks) return false;
    // The parent's other threads may fault meanwhile: the copy (and the
    // copy-on-write marking of the parent's pages) is one step for them.
    MmLockGuard parentMm(&parent->sharedState->mmLock);
    struct FreeStacks {
        StackRange* p;
        ~FreeStacks() { kfree(p); }
    } freeStacks{stacks};
    uint64_t stackRanges = 0;
    if (parent->userStackSize) {
        stacks[stackRanges++] = {parent->userStackBase, parent->userStackBase + parent->userStackSize};
    }
    for (Process* p = Scheduler::get().getAllProcessesHead(); p && stackRanges < stackCount; p = p->allNext) {
        if (p != parent && p->sharesStateWith(parent) && p->userStackHeapBacked && p->userStackSize) {
            stacks[stackRanges++] = {p->userStackBase, p->userStackBase + p->userStackSize};
        }
    }

    PageTable* parentPml4 = parent->sharedState->pageTable;
    PageTable* childPml4 = sharedState->pageTable;
    PageTable* kernelPml4 = VMM::GetKernelAddressSpace();

    // Parent pages turned read-only below must not stay writable in any CPU's
    // TLB (the parent's other threads), or their writes would leak into the
    // child's copy. One shootdown once the walk is done, on every exit path.
    bool parentDowngraded = false;
    struct ParentFlush {
        PageTable* pml4;
        bool* needed;
        ~ParentFlush() {
            if (*needed) TLB::shootdown(pml4, 0, 0);
        }
    } parentFlush{parentPml4, &parentDowngraded};

    // Walk only the user half (PML4 entries 0..255). The child already has the
    // kernel half copied from its construction.
    for (int i = 0; i < 256; i++) {
        uint64_t pml4e = parentPml4->entries[i];
        if (!(pml4e & Present)) {
            continue;
        }
        // Skip PML4 sub-trees that are shared verbatim with the kernel address
        // space (identity map, kernel code/data mapped into the low half). These
        // must NOT be copied: doing so clobbers the child's kernel mappings with
        // private frames and makes FreeAddressSpace() later free live kernel
        // memory. Only genuine user pages (U/S set at the leaf) are cloned below.
        if (kernelPml4 && pml4e == kernelPml4->entries[i]) {
            continue;
        }
        auto* parentPdpt = reinterpret_cast<PageTable*>(pml4e & ADDR_MASK);
        for (int j = 0; j < 512; j++) {
            uint64_t pdpte = parentPdpt->entries[j];
            if (!(pdpte & Present) || (pdpte & LargePage)) {
                continue;
            }
            auto* parentPd = reinterpret_cast<PageTable*>(pdpte & ADDR_MASK);
            for (int k = 0; k < 512; k++) {
                uint64_t pde = parentPd->entries[k];
                if (!(pde & Present) || (pde & LargePage)) {
                    continue;
                }
                auto* parentPt = reinterpret_cast<PageTable*>(pde & ADDR_MASK);
                for (int l = 0; l < 512; l++) {
                    uint64_t pte = parentPt->entries[l];
                    if (!(pte & Present)) {
                        continue;
                    }
                    // Only copy genuine userspace pages. Kernel pages reachable
                    // through the low half lack the U/S bit and must be left
                    // pointing at the shared kernel frames.
                    if (!(pte & UserSuper)) {
                        continue;
                    }

                    const uint64_t vaddr =
                        (static_cast<uint64_t>(i) << 39) |
                        (static_cast<uint64_t>(j) << 30) |
                        (static_cast<uint64_t>(k) << 21) |
                        (static_cast<uint64_t>(l) << 12);
                    const uint64_t srcPhys = pte & ADDR_MASK;
                    const uint64_t flags = pte & ~ADDR_MASK;

                    // The user stack is eagerly copied: it is small and is
                    // heap-backed (kmalloc) for every exec'd/spawn'd process
                    // (createUserProcessWithArgs kmalloc_aligned()s it), which
                    // must never enter the PMM copy-on-write refcount scheme -- a
                    // COW break or teardown FreeFrame() would hand a live kmalloc
                    // arena frame back to the PMM, which then re-allocates it (e.g.
                    // for tmpfs during an in-OS untar) while the heap still owns
                    // it, double-mapping the frame and corrupting both users
                    // (observed: binutils source text overwriting collect2's
                    // .got/stack -> GOT[environ]=0 NULL-write crash).
                    // NOTE: test against the PARENT's stack region -- `this` is the
                    // freshly bare-constructed fork child whose userStack* are 0,
                    // so using them here disabled the eager copy entirely.
                    bool inStack = false;
                    for (uint64_t s = 0; s < stackRanges && !inStack; s++) {
                        inStack = vaddr >= stacks[s].start && vaddr < stacks[s].end;
                    }

                    // A page participates in COW if it is writable now, or is
                    // already a shared COW page from an earlier fork generation.
                    const bool cowShare = (flags & ReadWrite) || (flags & kCowPage);

                    if ((flags & kSharedFrame) && (flags & (kBorrowedFrame | kPrivateObject))) {
                        // A VMO snapshot's borrowed page: the child faults it
                        // in again (and is then found when the borrow ends).
                    } else if (flags & kSharedFrame) {
                        // IPC shared memory or the framebuffer BAR: shared writable
                        // across fork, owned by its manager (or MMIO). Never COW or
                        // refcount it here -- teardown must not free it either.
                        VMM::MapPageInto(childPml4, vaddr, srcPhys, flags);
                    } else if (inStack) {
                        // Private eager copy (legacy behavior for the stack).
                        uint64_t newPhys = PMM::AllocFrames(1);
                        if (!newPhys) {
                            return false;
                        }
                        // Copy through the higher-half direct map, not the low
                        // identity map: the parent may be a non-PIE (ET_EXEC)
                        // image mapped at a low VA, whose image shadows the
                        // identity VA of these frames in the active address
                        // space, so a raw identity copy would hit the user image
                        // instead of the stack frame (observed: write fault on a
                        // read-only user page during fork).
                        memcpy(reinterpret_cast<void*>(VMM::PhysToVirt(newPhys)),
                               reinterpret_cast<const void*>(VMM::PhysToVirt(srcPhys)), PAGE_SIZE);
                        VMM::MapPageInto(childPml4, vaddr, newPhys, flags);
                    } else if (cowShare) {
                        // Copy-on-write share. Downgrade the parent to read-only
                        // COW only if it is currently writable (an already-COW
                        // parent stays as-is). Map the child with writable upper
                        // tables (so a later COW write is not blocked by a
                        // read-only intermediate entry) but a read-only COW leaf.
                        if (flags & ReadWrite) {
                            parentPt->entries[l] = (pte & ~ReadWrite) | kCowPage;
                            parentDowngraded = true;
                        }
                        VMM::MapPageInto(childPml4, vaddr, srcPhys, flags | ReadWrite);
                        if (!VMM::ProtectPageIn(childPml4, vaddr,
                                                (flags & ~ReadWrite) | kCowPage)) {
                            return false;
                        }
                        PMM::IncRef(srcPhys);
                    } else {
                        // Genuine read-only page (e.g. code/rodata): share the
                        // frame directly. A write faults to SIGSEGV as expected.
                        VMM::MapPageInto(childPml4, vaddr, srcPhys, flags);
                        PMM::IncRef(srcPhys);
                    }
                }
            }
        }
    }

    return true;
}

void Process::setupForkResume(const ProcessContext& userContext, uint64_t fsBase) {
    // Build a frame on the child's kernel stack consumed by forkChildTrampoline.
    uint64_t sp = kernelStack & ~0xFULL;

    // iretq frame (top): SS, RSP, RFLAGS, CS, RIP -- pushed high to low.
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = 0x1B;                  // SS
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.rsp;       // user RSP
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.rflags | 0x200; // RFLAGS (IF)
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = 0x23;                  // CS
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.rip;       // user RIP

    // GP register frame (must match forkChildTrampoline offsets).
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = fsBase;                // [+120]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = 0;                     // [+112] rax = 0
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.rbx;       // [+104]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.rcx;       // [+96]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.rdx;       // [+88]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.rsi;       // [+80]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.rdi;       // [+72]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.rbp;       // [+64]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.r8;        // [+56]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.r9;        // [+48]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.r10;       // [+40]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.r11;       // [+32]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.r12;       // [+24]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.r13;       // [+16]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.r14;       // [+8]
    sp -= 8; *reinterpret_cast<uint64_t*>(sp) = userContext.r15;       // [+0]

    // Context the scheduler restores when switching to the child: it `ret`s
    // into forkChildTrampoline with rsp pointing at the frame above.
    context.rip = reinterpret_cast<uint64_t>(&forkChildTrampoline);
    context.rsp = sp;
    context.rbp = 0;
    context.cr3 = reinterpret_cast<uint64_t>(sharedState->pageTable) & ADDR_MASK;
    context.rflags = 0x202;
    context.xstate = reinterpret_cast<uint64_t>(fpuState);

    // The child has NOT yet returned to user mode: it must first run
    // forkChildTrampoline (at CPL0) which performs the iretq back to user. So it
    // must be treated like a freshly-created process. If we marked the user
    // state valid here, the timer-preemption scheduler path
    // (Scheduler::schedule(InterruptFrame*)) would take its "resume user
    // directly" branch and iretq with context.rip == forkChildTrampoline as if
    // it were a *user* RIP -- faulting on an instruction fetch of supervisor
    // kernel code from CPL3. Leaving this false routes the child through
    // switchContext() -> forkChildTrampoline -> iretq, which is correct.
    setValidUserState(false);
}

uint64_t Process::getMmapBase() const {
    return sharedState ? sharedState->mmapBase : 0;
}

uint64_t Process::reserveMmapRegion(uint64_t size) {
    if (!sharedState) {
        return 0;
    }

    size = alignUp(size, PAGE_SIZE);
    uint64_t base = sharedState->mmapBase;
    sharedState->mmapBase += size;
    return base;
}

// ── Demand-paged mmap region bookkeeping ───────────────────────────────────
namespace {
// Convert MemoryProt* bits to leaf page flags for a demand-filled user page.
// A prot of 0 (PROT_NONE) is treated as read/write: userspace (mlibc's
// allocator) reserves address space with PROT_NONE and writes into it without
// an explicit commit, relying on the historical mmap behavior where reserved
// pages were always accessible. Explicit PROT_READ/PROT_EXEC are honored.
uint64_t vmaPageFlags(uint64_t prot) {
    if (prot == 0) {
        prot = MemoryProtRead | MemoryProtWrite;
    }
    uint64_t flags = Present | UserSuper;
    if (prot & MemoryProtWrite) {
        flags |= ReadWrite;
    }
    if ((prot & MemoryProtExecute) == 0) {
        flags |= NoExecute;
    }
    return flags;
}

// An object region's page flags: a private one's pages are marked so fork
// leaves them to the child's own snapshot.
uint64_t objectPageFlags(const VmaRegion* region) {
    return vmaPageFlags(region->prot) | (region->shared ? 0 : kPrivateObject);
}

// After a read fault on a private object region: up to 15 pages after it
// that the object can give without making or reading one (file pages in
// memory) are mapped too, as the file path does.
void objectFaultAround(VmaRegion* region, PageTable* pml4, uint64_t va) {
    if (region->shared) return;
    for (uint64_t at = va + 0x1000, n = 0; at < region->end && n < 15; at += 0x1000, n++) {
        if (VMM::VirtualToPhysicalIn(pml4, at)) continue;
        if (region->object->faultMap(region->fileOffset + (at - region->start), false, pml4, at,
                                     objectPageFlags(region) | MappedObject::kFaultAroundOnly) <= 0) {
            break;
        }
    }
}

// Ensure no region straddles `addr`: if one does, split it in two at `addr`.
bool vmaSplitAt(VmaRegion*& list, uint64_t addr) {
    for (VmaRegion* r = list; r; r = r->next) {
        if (addr > r->start && addr < r->end) {
            const uint64_t delta = addr - r->start;
            VmaRegion* tail = new VmaRegion{};
            if (!tail) return false;
            tail->start = addr;
            tail->end = r->end;
            tail->prot = r->prot;
            tail->file = r->file;
            tail->shared = r->shared;
            tail->object = r->object;
            tail->denyProt = r->denyProt;
            if (tail->object) {
                attachObject(tail, r->space);
            }
            // The file window splits at `delta`: the tail starts that far in.
            tail->fileOffset = r->fileOffset + delta;
            tail->fileLength = (r->fileLength > delta) ? (r->fileLength - delta) : 0;
            tail->next = r->next;
            // Both halves now reference the same backing file: take a second ref.
            if (r->file) {
                VFS::get().retain(r->file);
                if (r->fileLength > delta) {
                    r->fileLength = delta;
                }
            }
            r->end = addr;
            r->next = tail;
            return true;
        }
    }
    return true;
}
}

bool Process::mmapAddRegion(uint64_t start, uint64_t length, uint64_t prot) {
    if (!sharedState || length == 0) {
        return false;
    }
    MmLockGuard mm(&sharedState->mmLock);

    const uint64_t end = start + length;
    // Drop any existing coverage first (MAP_FIXED / re-reservation semantics).
    mmapRemoveRange(start, length);

    VmaRegion* node = new VmaRegion{};
    if (!node) {
        return false;
    }
    node->start = start;
    node->end = end;
    node->prot = prot;
    node->file = nullptr;
    node->fileOffset = 0;
    node->fileLength = 0;
    node->shared = false;

    // Insert keeping the list sorted by start address.
    VmaRegion** link = &sharedState->vmaList;
    while (*link && (*link)->start < start) {
        link = &(*link)->next;
    }
    node->next = *link;
    *link = node;
    return true;
}

bool Process::mmapAddFileRegion(uint64_t start, uint64_t length, uint64_t prot,
                                FileDescriptor* file, uint64_t fileOffset,
                                uint64_t fileLength, bool shared) {
    if (!sharedState || length == 0) {
        return false;
    }
    MmLockGuard mm(&sharedState->mmLock);

    const uint64_t end = start + length;
    // Drop any existing coverage first (MAP_FIXED / re-reservation semantics).
    // mmapRemoveRange writes back and releases any shared file mapping it evicts.
    mmapRemoveRange(start, length);

    VmaRegion* node = new VmaRegion{};
    if (!node) {
        return false;
    }
    node->start = start;
    node->end = end;
    node->prot = prot;
    node->file = file;
    node->fileOffset = fileOffset;
    node->fileLength = fileLength;
    node->shared = shared;
    if (file) {
        VFS::get().retain(file);   // the region owns a reference until dropped
    }
    // A private mapping of a file the FileCache keeps (shared libraries,
    // programs): a snapshot of the file's object (plans/objects.md step 4b),
    // which borrows the file's pages until written; fork gives the child a
    // strict snapshot of it.
    if (file && !shared && FileCache::caches(file->getNode()) && (fileOffset & 0xFFF) == 0) {
        if (SharedPages* filePages = SharedPages::forFile(file)) {
            // From the file's start, as a region's fileOffset is its offset into
            // the object.
            SharedPages* snapshot = SharedPages::createChild(filePages, 0, fileOffset + length);
            filePages->releaseFile();   // the snapshot holds it now
            if (snapshot) {
                node->object = snapshot;
                attachObject(node, sharedState);
                snapshot->releaseFile();   // the region's mapping keeps it
            }
        }
    }

    // Insert keeping the list sorted by start address.
    VmaRegion** link = &sharedState->vmaList;
    while (*link && (*link)->start < start) {
        link = &(*link)->next;
    }
    node->next = *link;
    *link = node;
    return true;
}

// A region whose pages the caller has mapped already (kSharedFrame) and
// `object` owns; the region keeps a reference to it until it is dropped.
bool Process::mmapAddObjectRegion(uint64_t start, uint64_t length, uint64_t prot, MappedObject* object,
                                  uint64_t offset, uint64_t denyProt) {
    if (!sharedState || length == 0 || !object) {
        return false;
    }
    MmLockGuard mm(&sharedState->mmLock);
    mmapRemoveRange(start, length);
    VmaRegion* node = new VmaRegion{};
    if (!node) {
        return false;
    }
    node->start = start;
    node->end = start + length;
    node->prot = prot;
    node->shared = true;
    node->object = object;
    node->fileOffset = offset;
    node->denyProt = denyProt;
    attachObject(node, sharedState);
    VmaRegion** link = &sharedState->vmaList;
    while (*link && (*link)->start < start) {
        link = &(*link)->next;
    }
    node->next = *link;
    *link = node;
    return true;
}

void Process::mmapRemoveRange(uint64_t start, uint64_t length) {
    if (!sharedState || length == 0) {
        return;
    }

    const uint64_t end = start + length;
    VmaRegion* removed = nullptr;
    {
        MmLockGuard mm(&sharedState->mmLock);
        // Split so no region straddles the range boundaries, then drop whole nodes.
        vmaSplitAt(sharedState->vmaList, start);
        vmaSplitAt(sharedState->vmaList, end);

        VmaRegion** link = &sharedState->vmaList;
        while (*link) {
            VmaRegion* r = *link;
            if (r->start >= start && r->end <= end) {
                *link = r->next;
                r->next = removed;
                removed = r;
                sharedState->vmaHint = nullptr;
                if (r->object) {
                    r->object->unlinkMapping(r);
                }
            } else {
                link = &r->next;
            }
        }
    }
    // Their files and objects are let go of outside the lock (closing a file
    // may wait for the disk). Callers that need the contents flushed (munmap,
    // MAP_FIXED replace) run mmapSyncRange() first.
    while (removed) {
        VmaRegion* r = removed;
        removed = r->next;
        if (r->file) {
            VFS::get().close(r->file);
        }
        if (r->object) {
            r->object->release();
        }
        delete r;
    }
}

void Process::mmapDiscardRange(uint64_t start, uint64_t length, void (*unmap)(PageTable*, uint64_t, size_t)) {
    if (!sharedState || !sharedState->pageTable) {
        return;
    }
    const uint64_t end = start + length;
    MmLockGuard mm(&sharedState->mmLock);
    for (VmaRegion* r = sharedState->vmaList; r && r->start < end; r = r->next) {
        if (r->end <= start || r->shared || r->object) continue;
        const uint64_t from = r->start > start ? r->start : start;
        const uint64_t to = r->end < end ? r->end : end;
        unmap(sharedState->pageTable, from, (to - from) / PAGE_SIZE);
    }
}

int Process::mmapProtectRange(uint64_t start, uint64_t length, uint64_t prot) {
    if (!sharedState || length == 0) {
        return 0;
    }

    const uint64_t end = start + length;
    MmLockGuard mm(&sharedState->mmLock);
    // Protection 0 is read and write (see MemoryProtection).
    const uint64_t wanted = prot == 0 ? (MemoryProtRead | MemoryProtWrite)
                                      : (prot & (MemoryProtRead | MemoryProtWrite | MemoryProtExecute));
    for (VmaRegion* r = sharedState->vmaList; r && r->start < end; r = r->next) {
        if (r->end > start && (wanted & r->denyProt)) {
            return -SysErrAccess;
        }
    }
    if (!vmaSplitAt(sharedState->vmaList, start)) return 0;
    if (!vmaSplitAt(sharedState->vmaList, end)) return 0;

    VmaRegion* before = nullptr;   // the last region that ends at or below the range
    for (VmaRegion* r = sharedState->vmaList; r; r = r->next) {
        if (r->end <= start) before = r;
        if (r->start >= start && r->end <= end) {
            r->prot = prot;
        }
    }
    // Anonymous neighbours that are alike again become one: code that flips the
    // protection of pages back and forth (a JIT) would otherwise leave a region
    // per page, and every fault walks the list.
    for (VmaRegion* r = before ? before : sharedState->vmaList; r && r->start <= end;) {
        VmaRegion* n = r->next;
        if (n && n->start == r->end && n->prot == r->prot && !r->file && !n->file &&
            !r->object && !n->object && r->shared == n->shared && r->denyProt == n->denyProt) {
            r->end = n->end;
            r->next = n->next;
            sharedState->vmaHint = nullptr;
            delete n;
        } else {
            r = n;
        }
    }
    return 0;
}

void Process::mmapSyncRange(uint64_t start, uint64_t length) {
    if (!sharedState || !sharedState->pageTable || length == 0) {
        return;
    }
    const uint64_t end = start + length;
    // Flush every writable MAP_SHARED file region overlapping the range. Whole
    // overlapping regions are written back (a superset of the requested window,
    // which is always correct).
    for (VmaRegion* r = sharedState->vmaList; r; r = r->next) {
        if (r->start < end && r->end > start) {
            vmaWritebackRegion(sharedState->pageTable, r);
        }
    }
}

bool Process::mmapRegionAt(uint64_t addr, uint64_t* prot, uint64_t* end) const {
    if (!sharedState) {
        return false;
    }
    MmLockGuard mm(&sharedState->mmLock);
    // The list is sorted by start; the last one found is tried first.
    VmaRegion* hint = sharedState->vmaHint;
    VmaRegion* found = nullptr;
    if (hint && addr >= hint->start && addr < hint->end) {
        found = hint;
    } else {
        for (VmaRegion* r = sharedState->vmaList; r; r = r->next) {
            if (addr >= r->start && addr < r->end) {
                found = r;
                break;
            }
            if (r->start > addr) {
                break;
            }
        }
    }
    if (!found) {
        return false;
    }
    sharedState->vmaHint = found;
    if (prot) *prot = found->prot;
    if (end) *end = found->end;
    return true;
}

bool Process::mmapRegionCovers(uint64_t addr) const {
    uint64_t prot = 0;
    // covered by a reserved region; will fault in on access
    return mmapRegionAt(addr, &prot, nullptr) && (prot & MemoryProtNone) == 0;
}

bool Process::mmapRegionProt(uint64_t addr, uint64_t* prot) const {
    return mmapRegionAt(addr, prot, nullptr);
}

void Process::profileNoteMaps() const {
    if (!Profiler::active() || !sharedState) {
        return;
    }
    for (VmaRegion* r = sharedState->vmaList; r; r = r->next) {
        if (r->file && r->file->getPath()[0] && (r->prot & MemoryProtExecute)) {
            Profiler::addMap(getGroupPID(), r->start, r->end, r->fileOffset, r->file->getPath());
        }
    }
    Profiler::addMap(getGroupPID(), 0x0000400000000000ULL, 0x0000400100000000ULL, 0, name);
    Profiler::addMap(getGroupPID(), 0x0000500000000000ULL, 0x0000500010000000ULL, 0, "[ld.so]");
}

void Process::describeAddress(uint64_t addr, const char** file, uint64_t* offset) const {
    constexpr uint64_t kExecBase = 0x0000400000000000ULL;     // exec.cpp's USER_ELF_BASE
    constexpr uint64_t kInterpBase = 0x0000500000000000ULL;   // USER_INTERP_BASE
    *file = "[anon]";
    *offset = addr;
    for (VmaRegion* r = sharedState ? sharedState->vmaList : nullptr; r; r = r->next) {
        if (addr >= r->start && addr < r->end) {
            if (r->file && r->file->getPath()[0]) {
                *file = r->file->getPath();
                *offset = r->fileOffset + (addr - r->start);
            }
            return;
        }
    }
    if (addr >= kInterpBase && addr < kInterpBase + 0x10000000ULL) {
        *file = "[ld.so]";
        *offset = addr - kInterpBase;
    } else if (addr >= kExecBase && addr < kExecBase + 0x100000000ULL) {
        *file = name;
        *offset = addr - kExecBase;
    } else if (addr < 0x100000000ULL) {
        *file = name;   // a program that is not position-independent
    }
}

void Process::forEachRegion(void (*emit)(void*, uint64_t, uint64_t, uint64_t, bool, const char*, uint64_t, uint64_t),
                            void* ctx) const {
    if (!sharedState) return;
    MmLockGuard mm(&sharedState->mmLock);
    for (VmaRegion* r = sharedState->vmaList; r; r = r->next) {
        const char* path = r->file && r->file->getPath()[0] ? r->file->getPath() : nullptr;
        const uint64_t inode = path && r->file->getNode() ? r->file->getNode()->getInode() : 0;
        emit(ctx, r->start, r->end, r->prot, r->shared, path, path ? r->fileOffset : 0, inode);
    }
}

int16_t pollReadinessFor(Process* thread, int64_t fd, int16_t events);   // fs.cpp

namespace {
// A log line built in place and written whole, so lines of other CPUs do not
// cut into it.
struct HangLine {
    char buf[480];
    size_t n = 0;
    void put(const char* s) { while (s && *s && n + 2 < sizeof buf) buf[n++] = *s++; }
    void num(uint64_t v) {
        char t[24];
        int k = 0;
        do { t[k++] = static_cast<char>('0' + v % 10); v /= 10; } while (v && k < 24);
        while (k && n + 2 < sizeof buf) buf[n++] = t[--k];
    }
    void hex(uint64_t v) {
        put("0x");
        char t[17];
        int k = 0;
        do { t[k++] = "0123456789abcdef"[v & 0xf]; v >>= 4; } while (v && k < 16);
        while (k && n + 2 < sizeof buf) buf[n++] = t[--k];
    }
    bool full() const { return n + 80 >= sizeof buf; }
    void flush() {
        buf[n++] = '\n';
        buf[n] = 0;
        Cereal::get().write(buf);
        n = 0;
    }
};

const char* baseName(const char* path) {
    const char* base = path;
    for (const char* p = path; p && *p; ++p) {
        if (*p == '/') base = p + 1;
    }
    return base;
}
} // namespace

void Process::logStuckState(uint64_t nowMs, uint64_t userRip, uint64_t userRsp) {
    HangLine line;
    const Debug::SyscallTrace& trace = syscallTrace;
    line.put("[hang]   tid ");
    line.num(pid);
    line.put(state == ProcessState::Blocked ? " blocked" : state == ProcessState::Running ? " running"
             : state == ProcessState::Ready ? " ready" : " ended");
    if (trace.active) {
        line.put(" in ");
        line.put(Debug::syscallName(trace.number));
        line.put(" #");
        line.num(trace.number);
        line.put(" for ");
        line.num(nowMs >= trace.startMs ? nowMs - trace.startMs : 0);
        line.put(" ms (");
        line.hex(trace.arg1);
        line.put(", ");
        line.hex(trace.arg2);
        line.put(", ");
        line.hex(trace.arg3);
        line.put(", ");
        line.hex(trace.arg4);
        line.put(")");
    } else {
        line.put(" in user mode");
    }
    if (state == ProcessState::Blocked && (waitChannelCount != 0 || waitAnyChannel)) {
        if (waitAnyChannel) {
            line.put(", waits for any event");
        } else {
            line.put(", waits on ");
            line.num(waitChannelCount);
            line.put(" channels");
        }
    }
    // In a syscall the program's registers are what syscallEntry pushed at the
    // top of this thread's kernel stack (rax first: rcx, the return rip, is
    // the third word down), and its rsp is the one the switch saved; `context`
    // holds the kernel's own once the thread has been switched out.
    uint64_t rip = 0;
    uint64_t rsp = 0;
    if (trace.active && kernelStack > 0x1000) {
        rip = *reinterpret_cast<const uint64_t*>(kernelStack - 3 * 8);
        rsp = state == ProcessState::Running ? 0 : savedUserRSP;
    }
    // A thread dying of a signal passes the user registers it was stopped at.
    const bool known = trace.active || userRsp != 0;
    if (userRsp != 0) {
        rip = userRip;
        rsp = userRsp;
    }
    if (known) {
        const char* file = nullptr;
        uint64_t offset = 0;
        describeAddress(rip, &file, &offset);
        line.put(" at ");
        line.put(baseName(file));
        line.put("+");
        line.hex(offset);
        line.put(" rsp ");
        line.hex(rsp);
    }
    line.flush();
    if (!known || !sharedState || !sharedState->pageTable || rsp < 0x1000 ||
        rsp >= 0x0000800000000000ULL) {
        return;
    }

    // Return addresses: words on the stack that point into code (the top
    // 16 KiB, as far as it is mapped). Some are stale, but the first ones are
    // the calls the thread is in.
    uint64_t savedCR3;
    asm volatile("mov %%cr3, %0" : "=r"(savedCR3));
    VMM::SetAddressSpace(sharedState->pageTable);

    // In poll: is any of its descriptors ready already? Then its wake-up was
    // lost (it sleeps on while there is something to do).
    if (trace.number == static_cast<uint64_t>(SyscallNumber::Poll) && trace.arg2 != 0 && trace.arg2 <= 1024) {
        uint32_t ready = 0;
        line.put("[hang]     poll of ");
        line.num(trace.arg2);
        line.put(" fds, ready now:");
        for (uint64_t i = 0; i < trace.arg2; ++i) {
            const uint64_t at = trace.arg1 + i * sizeof(PollFD);
            if (!VMM::IsMapped(at & ~0xFFFULL) || !VMM::IsMapped((at + sizeof(PollFD) - 1) & ~0xFFFULL)) break;
            const auto* user = reinterpret_cast<const volatile PollFD*>(at);
            const int64_t pollFd = user->fd;
            const int16_t pollEvents = user->events;
            const int16_t revents = pollReadinessFor(this, pollFd, pollEvents);
            if (revents == 0) continue;
            ready++;
            if (line.full()) continue;
            line.put(" ");
            line.hex(static_cast<uint64_t>(pollFd));
            line.put("=");
            line.hex(static_cast<uint16_t>(revents));
        }
        if (ready == 0) line.put(" none");
        line.flush();
    }

    // In a futex wait: the word now, and whether this thread is still queued.
    // A word that moved while the thread is queued is a lost wake-up.
    if (trace.number == static_cast<uint64_t>(SyscallNumber::FutexWait) && (trace.arg1 & 3) == 0 &&
        trace.arg1 < 0x0000800000000000ULL && VMM::IsMapped(trace.arg1 & ~0xFFFULL)) {
        const uint32_t now = *reinterpret_cast<const volatile uint32_t*>(trace.arg1);
        line.put("[hang]     futex word now ");
        line.hex(now);
        line.put(now == static_cast<uint32_t>(trace.arg2) ? " (unchanged)" : " (CHANGED)");
        line.put(futex.queued ? ", queued" : ", not queued");
        line.flush();
    }

    logUserStack(rsp, "[hang]     stack:");
    asm volatile("mov %0, %%cr3" :: "r"(savedCR3) : "memory");
}

// The return addresses on a user stack: words from rsp up (the top 16 KiB, as
// far as it is mapped) that point into code the program ran, as file+offset.
// Some are stale, but the first ones are the calls the thread is in.
void Process::logUserStack(uint64_t rsp, const char* prefix) {
    if (!sharedState || !sharedState->pageTable || rsp < 0x1000 || rsp >= 0x0000800000000000ULL) return;
    HangLine line;
    uint64_t savedCR3;
    asm volatile("mov %%cr3, %0" : "=r"(savedCR3));
    VMM::SetAddressSpace(sharedState->pageTable);
    line.put(prefix);
    uint32_t found = 0;
    uint64_t lastPrinted = 0;
    uint64_t mappedPage = 0;
    for (uint64_t addr = rsp & ~7ULL; addr < (rsp & ~7ULL) + 16384 && found < 40; addr += 8) {
        const uint64_t page = addr & ~0xFFFULL;
        if (page != mappedPage) {
            if (!VMM::IsMapped(page)) break;
            mappedPage = page;
        }
        const uint64_t word = *reinterpret_cast<const volatile uint64_t*>(addr);
        if (word < 0x1000 || word >= 0x0000800000000000ULL || word == lastPrinted) continue;
        // Code the program ran: a present user page without NX (the program's
        // own image, ld.so and the libraries alike).
        const uint64_t leaf = VMM::LeafEntryIn(sharedState->pageTable, word);
        if (!(leaf & Present) || !(leaf & UserSuper) || (leaf & NoExecute)) continue;
        const char* file = nullptr;
        uint64_t offset = 0;
        describeAddress(word, &file, &offset);
        line.put(" ");
        line.put(baseName(file));
        line.put("+");
        line.hex(offset);
        lastPrinted = word;
        found++;
        if (line.full()) {
            line.flush();
            line.put(prefix);
        }
    }
    asm volatile("mov %0, %%cr3" :: "r"(savedCR3) : "memory");
    if (line.n > __builtin_strlen(prefix)) line.flush();
}

bool Process::pollHasReadyFd(int64_t* fd, int16_t* revents) {
    const Debug::SyscallTrace& trace = syscallTrace;
    if (state != ProcessState::Blocked || !trace.active ||
        trace.number != static_cast<uint64_t>(SyscallNumber::Poll) || trace.arg2 == 0 || trace.arg2 > 1024 ||
        !sharedState || !sharedState->pageTable) {
        return false;
    }
    uint64_t savedCR3;
    asm volatile("mov %%cr3, %0" : "=r"(savedCR3));
    VMM::SetAddressSpace(sharedState->pageTable);
    bool found = false;
    for (uint64_t i = 0; i < trace.arg2 && !found; ++i) {
        const uint64_t at = trace.arg1 + i * sizeof(PollFD);
        if (!VMM::IsMapped(at & ~0xFFFULL) || !VMM::IsMapped((at + sizeof(PollFD) - 1) & ~0xFFFULL)) break;
        const auto* user = reinterpret_cast<const volatile PollFD*>(at);
        const int64_t pollFd = user->fd;
        const int16_t ready = pollReadinessFor(this, pollFd, user->events);
        if (ready != 0) {
            *fd = pollFd;
            *revents = ready;
            found = true;
        }
    }
    asm volatile("mov %0, %%cr3" :: "r"(savedCR3) : "memory");
    return found;
}

bool Process::mmapTouchShared(uint64_t addr) {
    if (!sharedState || !sharedState->pageTable) {
        return false;
    }
    for (VmaRegion* r = sharedState->vmaList; r; r = r->next) {
        if (addr < r->start || addr >= r->end) continue;
        if (!r->object) return false;
        // On the kernel's address space, as for any demand fault (isr.cpp).
        uint64_t savedCR3;
        asm volatile("mov %%cr3, %0" : "=r"(savedCR3));
        if (PageTable* kernel = VMM::GetKernelAddressSpace()) VMM::SetAddressSpace(kernel);
        const bool there = handleDemandFault(addr);
        asm volatile("mov %0, %%cr3" :: "r"(savedCR3) : "memory");
        return there;
    }
    return false;
}

MmLock* Process::mmLock() const {
    return sharedState ? &sharedState->mmLock : nullptr;
}

namespace {
// The region covering va (the address space's lock held).
VmaRegion* findRegion(ProcessSharedState* state, uint64_t va) {
    VmaRegion* region = state->vmaHint;
    if (region && va >= region->start && va < region->end) {
        return region;
    }
    region = nullptr;
    for (VmaRegion* r = state->vmaList; r; r = r->next) {
        if (va >= r->start && va < r->end) {
            region = r;
            break;
        }
        if (r->start > va) {
            break;   // sorted by start
        }
    }
    state->vmaHint = region;
    return region;
}

// A fresh zero page at va in anonymous memory, and fault-around (the lock held).
bool mapAnonymous(ProcessSharedState* state, VmaRegion* region, uint64_t va) {
    uint64_t phys = PMM::AllocFrame();
    if (!phys) {
        return false;   // OOM -> fatal fault
    }
    // Anonymous region: zero the fresh frame before it becomes visible. Reach
    // it through the higher-half direct map, NOT the low identity map: when the
    // faulting process is a non-PIE (ET_EXEC) image mapped at a low VA, that
    // image shadows the identity VA of this frame in the active address space,
    // so an identity zero would clobber the user image (or fault) instead.
    memset(reinterpret_cast<void*>(VMM::PhysToVirt(phys)), 0, PAGE_SIZE);
    VMM::MapPageInto(state->pageTable, va, phys, vmaPageFlags(region->prot));

    // Fault-around: memory a program walks through in order (an allocator
    // handing out a fresh span) gets the next few untouched pages of the region
    // with this one: one fault instead of eight. Only when the page below is
    // there already, as a readahead would judge it: mapping ahead of a first
    // touch cost the browser 60 MiB of pages it never used. Writable private
    // memory, never past the region.
    constexpr uint64_t kAnonFaultAround = 7;
    if (!region->shared && (vmaPageFlags(region->prot) & ReadWrite) && va > region->start &&
        VMM::VirtualToPhysicalIn(state->pageTable, va - PAGE_SIZE)) {
        for (uint64_t i = 1; i <= kAnonFaultAround; ++i) {
            const uint64_t next = va + i * PAGE_SIZE;
            if (next >= region->end || VMM::VirtualToPhysicalIn(state->pageTable, next)) {
                break;
            }
            const uint64_t frame = PMM::AllocFrame();
            if (!frame) {
                break;
            }
            memset(reinterpret_cast<void*>(VMM::PhysToVirt(frame)), 0, PAGE_SIZE);
            VMM::MapPageInto(state->pageTable, next, frame, vmaPageFlags(region->prot));
        }
    }
    return true;
}
}  // namespace

namespace {
// Maps `frame`, a cached page of a file mapped privately by `region` (a
// reference from FileCache::get, which this takes over), at va: read-only and
// shared, copy-on-write where the mapping is writable, or a copy at once for a
// write; a read-only mapping gets the cached neighbours of the page too.
// Under the address space's MmLock.
bool mapCachedFilePage(PageTable* pageTable, VmaRegion* region, uint64_t va, bool write, VNode* node,
                       uint64_t page, uint64_t frame) {
    const uint64_t mappedEnd = region->fileOffset + region->fileLength;
    const uint64_t flags = vmaPageFlags(region->prot);
    const bool writable = (flags & ReadWrite) != 0;
    if (writable && write) {
        const uint64_t own = PMM::AllocFrame();
        if (!own) {
            PMM::FreeFrame(frame);
            return false;
        }
        memcpy(reinterpret_cast<void*>(VMM::PhysToVirt(own)),
               reinterpret_cast<const void*>(VMM::PhysToVirt(frame)), PAGE_SIZE);
        PMM::FreeFrame(frame);
        VMM::MapPageInto(pageTable, va, own, flags);
        return true;
    }
    // (The upper tables stay writable, as fork's: a copy-on-write
    // leaf becomes writable in place.)
    const uint64_t shared = writable ? (flags & ~static_cast<uint64_t>(ReadWrite)) | kCowPage : flags;
    VMM::MapPageInto(pageTable, va, frame, shared);
    if (!writable) {
        const uint64_t first = page - page % FileCache::kClusterPages;
        for (uint64_t p = first; p < first + FileCache::kClusterPages; p++) {
            const uint64_t pos = p * PAGE_SIZE;
            if (p == page || pos < region->fileOffset || pos >= mappedEnd) continue;
            const uint64_t at = region->start + (pos - region->fileOffset);
            if (at >= region->end || VMM::VirtualToPhysicalIn(pageTable, at)) continue;
            if (const uint64_t other = FileCache::get(node, p)) {
                VMM::MapPageInto(pageTable, at, other, shared);
            }
        }
    }
    return true;
}
}  // namespace

bool Process::tryFaultWithoutBkl(uint64_t faultAddr, uint64_t errCode) {
    constexpr uint64_t kErrPresent = 1, kErrWrite = 2, kErrReserved = 8, kErrProtKey = 32;
    if (!sharedState || !sharedState->pageTable || (errCode & (kErrReserved | kErrProtKey))) {
        return false;
    }
    const uint64_t va = faultAddr & ~0xFFFULL;
    if (va < kFastFaultMin || va >= 0x0000800000000000ULL) {
        return false;
    }
    MmLock& lock = sharedState->mmLock;
    if (!lock.tryLock()) {
        return false;
    }
    bool handled = false;
    if (errCode & kErrPresent) {
        // A write to a present page: a copy-on-write break (anything else, as
        // a stale TLB entry, goes the usual way).
        if (errCode & kErrWrite) {
            handled = VMM::HandleCowFault(sharedState->pageTable, faultAddr);
            // A write to a page a VMO snapshot borrowed: its own copy now.
            if (!handled && (VMM::LeafEntryIn(sharedState->pageTable, va) & (kBorrowedFrame | kPrivateObject))) {
                VmaRegion* region = findRegion(sharedState, va);
                if (region && region->object && region->object->faultsWithoutBkl() &&
                    (vmaPageFlags(region->prot) & ReadWrite)) {
                    handled = region->object->faultMap(region->fileOffset + (va - region->start), true,
                                                       sharedState->pageTable, va, objectPageFlags(region)) > 0;
                }
            }
        }
    } else if (VmaRegion* region = findRegion(sharedState, va)) {
        PageTable* pageTable = sharedState->pageTable;
        if (region->prot & MemoryProtNone) {
            // a guard page or a reservation: the usual way
        } else if (VMM::VirtualToPhysicalIn(pageTable, va) &&
                   !((errCode & kErrWrite) && (VMM::LeafEntryIn(pageTable, va) & (kBorrowedFrame | kPrivateObject)))) {
            handled = true;   // another thread's fault mapped it (a write to a borrowed page goes on)
        } else if (region->object && VMM::VirtualToPhysicalIn(pageTable, va)) {
            if (region->object->faultsWithoutBkl() && (vmaPageFlags(region->prot) & ReadWrite)) {
                handled = region->object->faultMap(region->fileOffset + (va - region->start), true, pageTable, va,
                                                   objectPageFlags(region)) > 0;
            }
        } else if (!region->file && !region->object) {
            handled = mapAnonymous(sharedState, region, va);
        } else if (region->object) {
            // Shared memory (memfd, /dev/shm, MAP_SHARED|MAP_ANONYMOUS).
            if (region->object->faultsWithoutBkl()) {
                handled = region->object->faultMap(region->fileOffset + (va - region->start), (errCode & kErrWrite) != 0,
                                                   pageTable, va, objectPageFlags(region)) > 0;
                if (handled && !(errCode & kErrWrite)) objectFaultAround(region, pageTable, va);
            }
        } else if (!region->shared && FileCache::caches(region->file->getNode())) {
            // A page of a file mapped privately that is in memory already
            // (shared libraries, programs); a miss reads the disk, locked.
            VNode* node = region->file->getNode();
            const uint64_t filePos = region->fileOffset + (va - region->start);
            if (filePos < region->fileOffset + region->fileLength) {
                const uint64_t page = filePos / PAGE_SIZE;
                if (const uint64_t frame = FileCache::get(node, page)) {
                    handled = mapCachedFilePage(pageTable, region, va, (errCode & kErrWrite) != 0, node, page, frame);
                }
            }
        }
    }
    lock.unlock();
    return handled;
}

// A fault inside a mapped region that could not be served (or needed more than
// one read): the program is about to get SIGSEGV for a page it may use. The
// first 40 a boot.
void Process::logFailedFault(uint64_t addr, bool write, uint64_t start, uint64_t end, uint64_t prot, const char* why,
                             uint64_t offset, int fills, bool filled) {
    static uint32_t left = 40;
    if (!left) return;
    --left;
    auto& con = Console::get();
    con.drawText("[fault] pid ");
    con.drawNumber(static_cast<int64_t>(getPID()));
    con.drawText(" (");
    con.drawText(getName());
    con.drawText(") ");
    con.drawText(write ? "write " : "read ");
    con.drawHex(addr);
    con.drawText(": ");
    con.drawText(why);
    con.drawText(", region ");
    con.drawHex(start);
    con.drawText("-");
    con.drawHex(end);
    con.drawText(" prot ");
    con.drawHex(prot);
    con.drawText(" offset ");
    con.drawHex(offset);
    con.drawText(" fills ");
    con.drawNumber(fills);
    con.drawText(filled ? " (last filled)" : " (last not filled)");
    con.drawText(" free MiB ");
    con.drawNumber(static_cast<int64_t>(PMM::FreeFrameCount() * PAGE_SIZE >> 20));
    con.drawText("\n");
}

bool Process::handleDemandFault(uint64_t faultAddr, bool write) {
    if (!sharedState || !sharedState->pageTable) {
        return false;
    }

    const uint64_t va = faultAddr & ~0xFFFULL;
    if (va >= 0x0000800000000000ULL) {
        return false;   // not a user address
    }
    // Dropped around what may sleep (reading the disk); the region is looked
    // up again after.
    MmLockGuard mm(&sharedState->mmLock);
    int fills = 0;
again:

    // Find the covering region.
    VmaRegion* region = findRegion(sharedState, va);
    if (!region) {
        return false;   // address is in no mmap region -> genuine fault (SIGSEGV)
    }

    if (region->prot & MemoryProtNone) {
        return false;   // a guard page or a reservation
    }
    // Already backed (e.g. a duplicate fault) -> nothing to do, but for a
    // write to a page a VMO snapshot borrowed (faultMap makes its own copy).
    if (VMM::VirtualToPhysicalIn(sharedState->pageTable, va)) {
        const uint64_t leaf = VMM::LeafEntryIn(sharedState->pageTable, va);
        if (!(write && region->object && (leaf & (kBorrowedFrame | kPrivateObject)) && (vmaPageFlags(region->prot) & ReadWrite))) {
            return true;
        }
    }
    // An object gives its own pages (or none: one mapped whole when it was
    // made), never a place for an anonymous frame.
    if (region->object) {
        const uint64_t at = region->fileOffset + (va - region->start);
        const int shared = region->object->faultMap(at, write, sharedState->pageTable, va, objectPageFlags(region));
        if (!shared) {
            // A file's VMO: the page is read first, without the address
            // space's lock (the big kernel lock may go too), then found again.
            bool filled = false;
            if (fills++ < 3) {
                MappedObject* object = region->object;
                object->retain();
                mm.drop();
                filled = object->fill(at);
                object->release();
                mm.take();
                if (filled) goto again;
            }
            logFailedFault(faultAddr, write, region->start, region->end, region->prot, "object page not mapped",
                           at, fills, filled);
            return false;
        }
        if (fills > 1) {
            logFailedFault(faultAddr, write, region->start, region->end, region->prot, "object page took fills", at,
                           fills, true);
        }
        if (!write) objectFaultAround(region, sharedState->pageTable, va);
        return true;
    }

    // A page of a file mapped privately: the one kept for every process that
    // maps it, read-only (copy-on-write where the mapping is writable), and its
    // neighbours with it; or a copy of its own when it is being written.
    if (region->file && !region->shared && FileCache::caches(region->file->getNode())) {
        FileDescriptor* file = region->file;
        VNode* node = file->getNode();
        const uint64_t filePos = region->fileOffset + (va - region->start);
        const uint64_t mappedEnd = region->fileOffset + region->fileLength;
        if (filePos < mappedEnd) {
            const uint64_t page = filePos / PAGE_SIZE;
            uint64_t frame = FileCache::get(node, page);
            if (!frame && fills++ < 3) {
                // The big kernel lock may be gone for a while: the region too.
                VFS::get().retain(file);
                mm.drop();
                const bool kept = FileCache::fill(node, page, (mappedEnd + PAGE_SIZE - 1) / PAGE_SIZE);
                VFS::get().close(file);
                mm.take();
                if (!kept) fills = 3;
                goto again;
            }
            if (frame) {
                return mapCachedFilePage(sharedState->pageTable, region, va, write, node, page, frame);
            }
        }
    }

    // File-backed region: page in the file contents at the mapped offset and
    // zero-fill any bytes past the file window (EOF tail / short read). The read
    // uses the vnode's positioned read, so the process's fd offset is untouched.
    if (region->file) {
        uint64_t phys = PMM::AllocFrame();
        if (!phys) {
            return false;   // OOM -> fatal fault
        }
        // Reach the fresh frame through the higher-half direct map (see the
        // anonymous-zero path below for why the identity map is unsafe here).
        uint8_t* dst = reinterpret_cast<uint8_t*>(VMM::PhysToVirt(phys));
        const uint64_t filePos = region->fileOffset + (va - region->start);
        const uint64_t mappedEnd = region->fileOffset + region->fileLength;
        uint64_t got = 0;
        if (filePos < mappedEnd) {
            uint64_t want = mappedEnd - filePos;
            if (want > PAGE_SIZE) {
                want = PAGE_SIZE;
            }
            VNode* node = region->file->getNode();
            if (node && node->ops && node->ops->read) {
                const uint64_t flags = vmaPageFlags(region->prot);
                FileDescriptor* file = region->file;
                VFS::get().retain(file);   // the region may go meanwhile
                mm.drop();   // the read may wait for the disk
                int64_t rd = node->ops->read(node, dst, want, filePos);
                VFS::get().close(file);
                mm.take();
                if (rd > 0) {
                    got = static_cast<uint64_t>(rd);
                }
                for (uint64_t i = got; i < PAGE_SIZE; i++) {
                    dst[i] = 0;
                }
                if (VMM::VirtualToPhysicalIn(sharedState->pageTable, va)) {
                    PMM::FreeFrame(phys);   // mapped meanwhile
                    return true;
                }
                VMM::MapPageInto(sharedState->pageTable, va, phys, flags);
                return true;
            }
        }
        for (uint64_t i = got; i < PAGE_SIZE; i++) {
            dst[i] = 0;
        }
        VMM::MapPageInto(sharedState->pageTable, va, phys, vmaPageFlags(region->prot));
        return true;
    }

    // Anonymous region.
    return mapAnonymous(sharedState, region, va);
}

bool Process::mmapCloneRegionsFrom(const Process* parent) {
    if (!sharedState || !parent || !parent->sharedState) {
        return false;
    }

    // Copy the parent's region list verbatim (physical pages are shared
    // copy-on-write by cloneAddressSpaceFrom; not-yet-faulted pages fault in
    // independently on each side). File-backed regions carry their backing file
    // across; the child takes its own reference so both survive independently.
    // The child's own records go first: its constructor already added its
    // stack reserve (the parent's list has one too), and writing the copy over
    // the list head leaked that record on every fork.
    while (VmaRegion* old = sharedState->vmaList) {
        sharedState->vmaList = old->next;
        if (old->file) {
            VFS::get().close(old->file);
        }
        if (old->object) {
            old->object->unlinkMapping(old);
            old->object->release();
        }
        delete old;
    }
    sharedState->vmaHint = nullptr;
    // Private mappings' objects: the child gets a snapshot of each, one per
    // object however many regions (split pieces) share it.
    struct Pair {
        SharedPages* from;
        SharedPages* to;
    };
    Pair* pairs = nullptr;
    uint32_t pairCount = 0, pairRoom = 0;
    struct DropPairs {
        Pair*& pairs;
        uint32_t& count;
        ~DropPairs() {
            for (uint32_t i = 0; i < count; i++) pairs[i].to->releaseFile();   // the regions keep them
            if (pairs) kfree(pairs);
        }
    } dropPairs{pairs, pairCount};
    VmaRegion** link = &sharedState->vmaList;
    for (VmaRegion* r = parent->sharedState->vmaList; r; r = r->next) {
        VmaRegion* copy = new VmaRegion{};
        if (!copy) {
            return false;
        }
        copy->start = r->start;
        copy->end = r->end;
        copy->prot = r->prot;
        copy->file = r->file;
        copy->fileOffset = r->fileOffset;
        copy->fileLength = r->fileLength;
        copy->shared = r->shared;
        copy->object = r->object;
        copy->denyProt = r->denyProt;
        copy->next = nullptr;
        if (copy->file) {
            VFS::get().retain(copy->file);
        }
        if (copy->object && !copy->shared) {
            auto* from = static_cast<SharedPages*>(r->object);
            SharedPages* to = nullptr;
            for (uint32_t i = 0; i < pairCount && !to; i++) {
                if (pairs[i].from == from) to = pairs[i].to;
            }
            if (!to) {
                if (pairCount == pairRoom) {
                    const uint32_t room = pairRoom ? pairRoom * 2 : 16;
                    auto* grown = static_cast<Pair*>(kmalloc(room * sizeof(Pair)));
                    if (!grown) {
                        copy->object = nullptr;
                        if (copy->file) VFS::get().close(copy->file);
                        delete copy;
                        return false;
                    }
                    for (uint32_t i = 0; i < pairCount; i++) grown[i] = pairs[i];
                    if (pairs) kfree(pairs);
                    pairs = grown;
                    pairRoom = room;
                }
                to = SharedPages::forkCopy(from);
                if (!to) {
                    Cereal::get().write("[fork] no snapshot for a private mapping (too deep or no memory)\n");
                    copy->object = nullptr;
                    if (copy->file) VFS::get().close(copy->file);
                    delete copy;
                    return false;
                }
                pairs[pairCount++] = {from, to};
            }
            copy->object = to;
        }
        if (copy->object) {
            attachObject(copy, sharedState);
        }
        *link = copy;
        link = &copy->next;
    }
    // Continue the parent's mmap cursor. A fresh child starts at the bottom of
    // the mmap area, where everything it just inherited lives (ld.so's heap,
    // the libraries, the TLS block and DTV): its first mmap landed on top of
    // them and its munmap took them away (P7.2: bash's command-substitution
    // children freed a 2.25 MiB string and lost the DTV page at
    // 0x60000023f000, then crashed in __tls_get_addr).
    if (parent->sharedState->mmapBase > sharedState->mmapBase) {
        sharedState->mmapBase = parent->sharedState->mmapBase;
    }
    return true;
}

uint8_t Process::abiKind() const {
    return sharedState ? sharedState->abi : 0;
}

void Process::setAbiKind(uint8_t kind) {
    if (sharedState) sharedState->abi = kind;
}

void* Process::abiNamespace() const {
    return sharedState ? sharedState->abiNamespace : nullptr;
}

void Process::setAbiNamespace(void* ns) {
    if (sharedState) sharedState->abiNamespace = ns;
}

void* Process::linuxState() const {
    return sharedState ? sharedState->linuxState : nullptr;
}

void Process::setLinuxState(void* s) {
    if (sharedState) sharedState->linuxState = s;
}

uint64_t Process::addLinuxRange(uint64_t start, uint64_t end) {
    if (!sharedState) return syscall_error(SysErrInvalid);
    ProcessSharedState* st = sharedState;
    for (int i = 0; i < kMaxLinuxRanges; ++i) {
        const uint64_t e = __atomic_load_n(&st->linuxRangeEnd[i], __ATOMIC_ACQUIRE);
        if (e && st->linuxRangeStart[i] < end && start < e) return syscall_error(SysErrExists);
    }
    for (int i = 0; i < kMaxLinuxRanges; ++i) {
        if (__atomic_load_n(&st->linuxRangeEnd[i], __ATOMIC_ACQUIRE)) continue;
        // The start first: a reader that sees the end sees its start.
        __atomic_store_n(&st->linuxRangeStart[i], start, __ATOMIC_RELEASE);
        __atomic_store_n(&st->linuxRangeEnd[i], end, __ATOMIC_RELEASE);
        __atomic_add_fetch(&st->linuxRanges, 1, __ATOMIC_RELEASE);
        return 0;
    }
    return syscall_error(SysErrNoSpace);
}

uint64_t Process::removeLinuxRange(uint64_t start) {
    if (!sharedState) return syscall_error(SysErrInvalid);
    ProcessSharedState* st = sharedState;
    for (int i = 0; i < kMaxLinuxRanges; ++i) {
        if (!__atomic_load_n(&st->linuxRangeEnd[i], __ATOMIC_ACQUIRE) || st->linuxRangeStart[i] != start) continue;
        // The end first, so no reader pairs a new start with this end.
        __atomic_store_n(&st->linuxRangeEnd[i], 0, __ATOMIC_RELEASE);
        __atomic_store_n(&st->linuxRangeStart[i], 0, __ATOMIC_RELEASE);
        __atomic_sub_fetch(&st->linuxRanges, 1, __ATOMIC_RELEASE);
        return 0;
    }
    return syscall_error(SysErrNoEntry);
}

void Process::clearLinuxRanges() {
    if (!sharedState) return;
    ProcessSharedState* st = sharedState;
    for (int i = 0; i < kMaxLinuxRanges; ++i) {
        __atomic_store_n(&st->linuxRangeEnd[i], 0, __ATOMIC_RELEASE);
        __atomic_store_n(&st->linuxRangeStart[i], 0, __ATOMIC_RELEASE);
    }
    __atomic_store_n(&st->linuxRanges, 0, __ATOMIC_RELEASE);
}

int Process::linuxRangeCount() const {
    return sharedState ? static_cast<int>(__atomic_load_n(&sharedState->linuxRanges, __ATOMIC_ACQUIRE)) : 0;
}

bool Process::linuxCallFrom(uint64_t rip) const {
    const ProcessSharedState* st = sharedState;
    if (!st) return false;
    if (st->abi == Abi::KindLinux) return true;
    if (!__atomic_load_n(&st->linuxRanges, __ATOMIC_ACQUIRE)) return false;
    // rip is the instruction after the 2-byte `syscall`: the call itself is
    // at rip - 2.
    const uint64_t at = rip - 2;
    for (int i = 0; i < kMaxLinuxRanges; ++i) {
        const uint64_t s1 = __atomic_load_n(&st->linuxRangeStart[i], __ATOMIC_ACQUIRE);
        const uint64_t e = __atomic_load_n(&st->linuxRangeEnd[i], __ATOMIC_ACQUIRE);
        const uint64_t s2 = __atomic_load_n(&st->linuxRangeStart[i], __ATOMIC_ACQUIRE);
        if (e && s1 == s2 && at >= s1 && at < e) return true;
    }
    return false;
}

void* Process::abiTask() const {
    return sharedState ? sharedState->abiTask : nullptr;
}

void Process::setAbiTask(void* task) {
    if (sharedState) sharedState->abiTask = task;
}

bool Process::markPosixCallSeen(uint32_t number) {
    if (!sharedState || number >= 256) return false;
    const uint64_t bit = 1ULL << (number & 63);
    uint64_t& word = sharedState->posixSeen[number >> 6];
    if (word & bit) return false;
    word |= bit;
    return true;
}

bool Process::replaceImageFrom(Process* image) {
    if (!image || !sharedState || !image->sharedState || !image->sharedState->pageTable) {
        return false;
    }

    profileNoteMaps();
    MmLockGuard mm(&sharedState->mmLock);
    MmLockGuard imageMm(&image->sharedState->mmLock);
    PageTable* oldPageTable = sharedState->pageTable;
    const uint64_t oldMmapBase = sharedState->mmapBase;
    VmaRegion* oldVmaList = sharedState->vmaList;
    const uint64_t oldUserStackBase = userStackBase;
    const uint64_t oldUserStackSize = userStackSize;
    const uint64_t oldUserStack = userStack;
    const bool oldUserStackHeapBacked = userStackHeapBacked;

    sharedState->pageTable = image->sharedState->pageTable;
    sharedState->mmapBase = image->sharedState->mmapBase;
    sharedState->vmaList = image->sharedState->vmaList;
    sharedState->vmaHint = nullptr;
    image->sharedState->vmaHint = nullptr;
    sharedState->abi = image->sharedState->abi;   // the new program's personality
    for (uint64_t& w : sharedState->posixSeen) w = 0;
    userStackBase = image->userStackBase;
    userStackSize = image->userStackSize;
    userStack = image->userStack;
    userStackHeapBacked = image->userStackHeapBacked;

    // The old address space (and its region list) moves to the throwaway image
    // process, which is destroyed right after exec -> releaseSharedState frees it.
    image->sharedState->pageTable = oldPageTable;
    image->sharedState->mmapBase = oldMmapBase;
    image->sharedState->vmaList = oldVmaList;
    image->userStackBase = oldUserStackBase;
    image->userStackSize = oldUserStackSize;
    image->userStack = oldUserStack;
    image->userStackHeapBacked = oldUserStackHeapBacked;
    // Each region names the address space it belongs to (mapping records):
    // the lists changed hands, so do their regions.
    for (VmaRegion* r = sharedState->vmaList; r; r = r->next) r->space = sharedState;
    for (VmaRegion* r = image->sharedState->vmaList; r; r = r->next) r->space = image->sharedState;

    context.cr3 = reinterpret_cast<uint64_t>(sharedState->pageTable) & ADDR_MASK;
    context.xstate = reinterpret_cast<uint64_t>(fpuState);
    validUserState = false;
    savedUserRSP = 0;
    userFsBase = 0;
    userGsBase = 0;
    if (Scheduler::get().getCurrentProcess() == this) {
        wrmsr(0xC0000102, 0); // live user GS base of the current process
    }
    exitCode = 0;
    exitRequested = false;
    termSignal = 0;
    signalHandler.pending = 0;
    signalHandler.blocked = 0;
    for (int i = 0; i < NSIG; ++i) {
        signalHandler.handlers[i] = nullptr;
        signalHandler.masks[i] = 0;
        signalHandler.flags[i] = 0;
        signalHandler.restorers[i] = 0;
    }
    signalHandler.altStackSp = 0;
    signalHandler.altStackSize = 0;
    signalHandler.altStackFlags = SS_DISABLE;
    signalHandler.suspended = false;
    fullUserRestore = false;
    return true;
}

void Process::jumpToUsermode(uint64_t entry, GDT* gdt) {
    VMM::SetAddressSpace(getPageTable());

    if (gdt) {
        gdt->setKernelStack(kernelStack);
    }

    Syscall::get().setKernelStack(kernelStack);

    context.rip = entry;
    context.rsp = userStack;

    enterUsermode(entry, userStack);
}

bool Process::hasDeliverableSignal() const {
    // SIGKILL can never be blocked or ignored and always interrupts a wait.
    if (signalHandler.pending & (1ULL << SIGKILL)) {
        return true;
    }

    // A pending signal only interrupts a blocking syscall (EINTR) if it would
    // actually be acted upon. Signals whose disposition is "ignore" -- either
    // SIG_IGN or SIG_DFL with a default-ignore action such as SIGCHLD -- are
    // discarded by handlePendingSignals() and must NOT wake/EINTR a waiter.
    uint64_t deliverable = signalHandler.pending & ~signalHandler.blocked;
    while (deliverable) {
        const int sig = __builtin_ctzll(deliverable);
        deliverable &= deliverable - 1;

        const sighandler_t handler = signalHandler.handlers[sig];
        if (handler == reinterpret_cast<sighandler_t>(1)) {
            continue; // SIG_IGN: explicitly ignored.
        }
        if (!handler && signalIgnoredByDefault(sig)) {
            continue; // SIG_DFL with a default-ignore disposition (SIGCHLD).
        }
        return true; // Custom handler, or a default action that terminates.
    }
    return false;
}

bool Process::terminateIfKilled() {
    if (state == ProcessState::Terminated || !killPending()) return false;
    signalHandler.pending &= ~(1ULL << SIGKILL);
    closeFilesOnExit();
    setState(ProcessState::Terminated);
    if (!exitRequested) {
        exitCode = 128 + SIGKILL;
        termSignal = SIGKILL;
    }
    return true;
}

void Process::closeFilesOnExit() {
    // The compositor's scanout buffers must not stay on screen once it is
    // gone, reaped or not (also from ~Process).
    intel_gen9::IntelGen9Driver::get().displayProcessGone(pid);
    // POSIX _exit semantics: drop this process's file descriptors at termination
    // so a lingering zombie no longer pins shared file descriptions (e.g. a pipe
    // write end). Without this, a peer blocked reading that pipe never sees EOF
    // until the parent reaps the zombie via wait() -- but the parent may itself
    // be the blocked reader (command substitution `$(cmd)`), which deadlocks.
    //
    // Only act when we exclusively own the descriptor table (refCount == 1).
    // Threads share the table (refCount > 1); closing it would break siblings,
    // so their descriptors are released when the last reference drops in
    // ~Process -> releaseSharedState. closeAllFiles() clears each slot, so the
    // later closeAll() at reap is a harmless no-op over these slots.
    if (!sharedState || sharedState->refCount != 1) {
        return;
    }
    sharedState->handleTable.closeAllFiles();
}

uint64_t Process::allocateFD(FileDescriptor* fd) {
    return allocateHandle(HandleType::File, kDefaultFileRights, fd, retainFileHandle, releaseFileHandle);
}

uint64_t Process::allocateFD(FileDescriptor* fd, uint32_t rights) {
    return allocateHandle(HandleType::File, rights, fd, retainFileHandle, releaseFileHandle);
}

uint64_t Process::allocateFD(FileDescriptor* fd, uint32_t rights, bool closeOnExec) {
    return sharedState
        ? sharedState->handleTable.allocate(HandleType::File, rights, fd, retainFileHandle, releaseFileHandle, closeOnExec)
        : static_cast<uint64_t>(-1);
}

uint64_t Process::allocateFDAt(int slot, FileDescriptor* fd, uint32_t rights, bool closeOnExec) {
    if (!sharedState) {
        return static_cast<uint64_t>(-1);
    }
    uint64_t handle = HandleTable::encodeHandle(HandleType::File, slot);
    if (handle == static_cast<uint64_t>(-1)) {
        return handle;
    }
    return sharedState->handleTable.allocateAt(handle, HandleType::File, rights, fd,
                                               retainFileHandle, releaseFileHandle, closeOnExec);
}

void Process::cloneHandlesFrom(Process* source, bool skipCloseOnExec, bool filesOnly) {
    if (!sharedState || !source || !source->sharedState) {
        return;
    }
    sharedState->handleTable.cloneFrom(source->sharedState->handleTable, skipCloseOnExec, filesOnly);
}

FileDescriptor* Process::getFD(uint64_t fileHandle) {
    return reinterpret_cast<FileDescriptor*>(getHandleObject(fileHandle, HandleType::File));
}

FileDescriptor* Process::getFD(uint64_t fileHandle, uint32_t requiredRights) {
    return reinterpret_cast<FileDescriptor*>(getHandleObject(fileHandle, HandleType::File, requiredRights));
}

void Process::closeFD(uint64_t fileHandle) {
    closeHandle(fileHandle, HandleType::File);
}

uint64_t Process::duplicateFD(uint64_t fileHandle) {
    return sharedState ? sharedState->handleTable.duplicate(fileHandle, HandleType::File) : static_cast<uint64_t>(-1);
}

bool Process::duplicateFDTo(uint64_t oldFileHandle, uint64_t newFileHandle) {
    return sharedState && sharedState->handleTable.duplicateTo(oldFileHandle, newFileHandle, HandleType::File);
}

bool Process::getHandleCloseOnExec(uint64_t handle, bool* enabled) const {
    return sharedState && sharedState->handleTable.getCloseOnExec(handle, enabled);
}

bool Process::setHandleCloseOnExec(uint64_t handle, bool enabled) {
    return sharedState && sharedState->handleTable.setCloseOnExec(handle, enabled);
}

void Process::closeOnExecHandles() {
    if (sharedState) {
        sharedState->handleTable.closeOnExecHandles();
    }
}

uint64_t Process::allocateHandle(HandleType type, uint32_t rights, void* object, HandleRetainFn retain, HandleReleaseFn release) {
    return sharedState ? sharedState->handleTable.allocate(type, rights, object, retain, release) : static_cast<uint64_t>(-1);
}

bool Process::closeHandle(uint64_t handle) {
    return sharedState && sharedState->handleTable.close(handle);
}

bool Process::closeHandle(uint64_t handle, HandleType expectedType) {
    return sharedState && sharedState->handleTable.close(handle, expectedType);
}

uint64_t Process::duplicateHandle(uint64_t handle) {
    return sharedState ? sharedState->handleTable.duplicate(handle) : static_cast<uint64_t>(-1);
}

bool Process::duplicateHandleTo(uint64_t oldHandle, uint64_t newHandle) {
    return sharedState && sharedState->handleTable.duplicateTo(oldHandle, newHandle);
}

HandleEntry* Process::getHandle(uint64_t handle) {
    return sharedState ? sharedState->handleTable.get(handle) : nullptr;
}

void* Process::getHandleObject(uint64_t handle, HandleType expectedType, uint32_t requiredRights) {
    return sharedState ? sharedState->handleTable.getObject(handle, expectedType, requiredRights) : nullptr;
}

uint64_t Process::mmapRegionCount() const {
    uint64_t n = 0;
    for (VmaRegion* r = sharedState ? sharedState->vmaList : nullptr; r; r = r->next) {
        n++;
    }
    return n;
}

// ---- the Task Manager's figures (cpu/stats.hpp) ----------------------------

void Process::chargeCpu(uint64_t cycles) {
    burstCycles += cycles;
    __atomic_add_fetch(&threadCycles, cycles, __ATOMIC_RELAXED);
    if (sharedState) {
        __atomic_add_fetch(&sharedState->cpuCycles, cycles, __ATOMIC_RELAXED);
    }
}

uint64_t Process::cpuCycles() const {
    return sharedState ? __atomic_load_n(&sharedState->cpuCycles, __ATOMIC_RELAXED) : 0;
}

// User pages present in the lower half: only tables this address space owns
// (kPrivateTable, bit 9) are walked, so the kernel's shared identity tables are
// skipped, and only user leaves (U/S set) are counted.
uint64_t Process::residentBytes() const {
    if (!sharedState || !sharedState->pageTable) {
        return 0;
    }
    constexpr uint64_t kPrivateTable = 1ULL << 9;
    auto table = [](uint64_t entry) {
        return reinterpret_cast<const PageTable*>(VMM::PhysToVirt(entry & ADDR_MASK));
    };
    auto owned = [](uint64_t entry) {
        return (entry & Present) && (entry & kPrivateTable);
    };
    uint64_t pages = 0;
    const PageTable* pml4 = table(reinterpret_cast<uint64_t>(sharedState->pageTable));
    for (int i4 = 0; i4 < 256; ++i4) {
        const uint64_t e4 = pml4->entries[i4];
        if (!owned(e4)) {
            continue;
        }
        const PageTable* pdpt = table(e4);
        for (int i3 = 0; i3 < 512; ++i3) {
            const uint64_t e3 = pdpt->entries[i3];
            if (!(e3 & Present) || (e3 & LargePage)) {
                continue;   // 1 GiB pages are the kernel's identity map
            }
            if (!(e3 & kPrivateTable)) {
                continue;
            }
            const PageTable* pd = table(e3);
            for (int i2 = 0; i2 < 512; ++i2) {
                const uint64_t e2 = pd->entries[i2];
                if (!(e2 & Present)) {
                    continue;
                }
                if (e2 & LargePage) {
                    if (e2 & UserSuper) {
                        pages += 512;
                    }
                    continue;
                }
                if (!(e2 & kPrivateTable)) {
                    continue;
                }
                const PageTable* pt = table(e2);
                for (int i1 = 0; i1 < 512; ++i1) {
                    const uint64_t e1 = pt->entries[i1];
                    if ((e1 & Present) && (e1 & UserSuper)) {
                        ++pages;
                    }
                }
            }
        }
    }
    return pages * PAGE_SIZE;
}

// root, or an administrator (cpu/user/user.hpp): the account system lets
// administrators change the system as root can.
bool Process::isPrivileged() const {
    return uid == ROOT_UID || UserManager::get().isAdmin(uid);
}
