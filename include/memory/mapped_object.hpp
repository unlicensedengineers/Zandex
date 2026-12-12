#pragma once

#include <stdint.h>
#include <common/spinlock.hpp>

struct VmaRegion;
struct ProcessSharedState;
struct PageTable;

// Something a process maps whose pages it does not own: the mapping holds a
// reference for as long as it exists (split, forked or exec'd away included),
// so the pages cannot be freed under it. The pages are mapped with
// kSharedFrame, so address-space teardown and munmap leave them alone; the
// object frees them when its last reference goes. A GPU buffer object
// (intel_gen9_drm.cpp) is one.
struct MappedObject {
    virtual void retain() = 0;
    virtual void release() = 0;
    // The frame to map at `offset` into it when a page that is not there is
    // touched, or 0: then it is a real fault (a GPU buffer object is mapped
    // whole from the start; SharedPages makes its pages this way).
    virtual uint64_t faultPage(uint64_t offset) {
        (void)offset;
        return 0;
    }
    // faultPage gave 0 because the page must be read first (a file's VMO):
    // reads it, perhaps giving up the big kernel lock meanwhile; called with no
    // address-space lock held. True if the fault should be tried again.
    virtual bool fill(uint64_t offset) {
        (void)offset;
        return false;
    }
    // Whether faultPage may be called without the big kernel lock (from the
    // page-fault handler's fast path, under the address space's MmLock): the
    // object locks what it changes itself.
    virtual bool faultsWithoutBkl() const { return false; }
    // Maps the page at `offset` at `va` of `pml4` for a fault (`flags`: the
    // region's page flags). 1 mapped; 0 not now (fill() may help, or a real
    // fault). Default: faultPage, mapped kSharedFrame. A VMO snapshot maps a
    // page borrowed from an ancestor read-only (kBorrowedFrame) on a read.
    virtual int faultMap(uint64_t offset, bool write, PageTable* pml4, uint64_t va, uint64_t flags);
    // In faultMap's flags: map the page only if it is there to take without
    // making one or reading the disk (fault-around); never in a PTE.
    static constexpr uint64_t kFaultAroundOnly = 1ULL << 62;
    // The lock that serializes this object's page decisions with the PTEs
    // faultMap writes (SharedPages' table lock); none by default.
    virtual void lockPages() {}
    virtual void unlockPages() {}
    // Clears every PTE of every mapping of this object that still maps
    // `frame` borrowed at `offset`, shoots them down, then drops the frame's
    // reference (process.cpp). Called with no spinlock held.
    void unmapPageEverywhere(uint64_t offset, uint64_t frame, uint64_t mustHave = 1ULL << 52);
    // Under mappingLock (taken here): clears up to `cap` PTEs that map
    // `frame` (with `mustHave`) at `offset`, recording them; true if more are
    // left for another pass. No flush: the caller shoots them down.
    bool clearMappingsOf(uint64_t offset, uint64_t frame, uint64_t mustHave, PageTable** pml4s, uint64_t* vas,
                         uint32_t cap, uint32_t* count);

    // Every region that maps it (plans/objects.md step 4, stage 1): linked by
    // Process when a region gets the object (map, split, fork) and unlinked
    // before the region goes, both under the region's address-space MmLock;
    // the list itself is under mappingLock. Order: MmLock, then mappingLock.
    // linkMapping/unlinkMapping/forEachMapping are in process.cpp, which knows
    // VmaRegion.
    void linkMapping(VmaRegion* region);
    void unlinkMapping(VmaRegion* region);
    // Calls fn(context, space, start, end, offset) for each mapping, under
    // mappingLock (fn must not sleep or take an MmLock).
    void forEachMapping(void (*fn)(void* context, PageTable* pml4, uint64_t start, uint64_t end, uint64_t offset),
                        void* context);
    uint32_t mappingCount() const { return __atomic_load_n(&mappings_, __ATOMIC_RELAXED); }

protected:
    ~MappedObject() = default;

private:
    Spinlock mappingLock;
    VmaRegion* mappingHead = nullptr;
    uint32_t mappings_ = 0;
};
