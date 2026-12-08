#pragma once

#include <stdint.h>

class SharedPages;

// A virtual memory object (plans/objects.md, step 1): memory as a kernel
// object a process holds by handle (HandleType::Vmo), reads and writes, maps
// and passes on with fewer rights. Its pages are a SharedPages: made zeroed
// when first touched, the same memory in every mapping, so a memfd and a VMO
// can be the same pages (vmo_from_fd). Its handles hold references; a mapping
// holds the pages itself (MappedObject), so closing every handle leaves the
// mappings working. Under the big kernel lock; the reference count is atomic.
class Vmo {
public:
    static constexpr uint64_t kNameMax = 32;

    // A VMO of `size` bytes (rounded up to pages), with one reference;
    // nullptr if memory is short.
    static Vmo* create(uint64_t size);
    // A VMO over existing pages (a memfd's), with one reference; it takes a
    // file reference on them.
    static Vmo* wrap(SharedPages* pages);
    // Children (step 2), with one reference. A snapshot is a copy-on-write
    // child (SharedPages::createChild) of `size` bytes from `offset`; a slice
    // is a window onto the same pages, `size` bytes from `offset`, that
    // cannot change size. `offset` page-aligned. nullptr if memory is short,
    // the chain too deep, or a slice reaches past this VMO's end.
    static Vmo* snapshot(Vmo* parent, uint64_t offset, uint64_t size, bool strict = false);
    static Vmo* slice(Vmo* parent, uint64_t offset, uint64_t size);

    void retain();
    void release();

    SharedPages* pages() const { return pageSet; }
    // Where this VMO starts in its pages (a slice's offset), and its size.
    uint64_t base() const { return pageBase; }
    uint64_t size() const;
    bool isSlice() const { return sliced; }
    bool isSnapshot() const;
    uint64_t id() const { return objectId; }
    const char* name() const { return label; }
    void setName(const char* text, uint64_t length);

private:
    Vmo() = default;
    ~Vmo() = default;

    SharedPages* pageSet = nullptr;
    uint64_t pageBase = 0;
    uint64_t sliceSize = 0;
    bool sliced = false;
    uint64_t objectId = 0;
    uint32_t refs = 1;
    char label[kNameMax] = {};
};
