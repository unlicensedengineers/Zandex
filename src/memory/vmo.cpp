#include <memory/vmo.hpp>
#include <memory/shared_pages.hpp>
#include <memory/heap.hpp>

namespace {
// Object ids (koids) are never reused; 0 means "no object".
uint64_t nextObjectId = 1;
}

Vmo* Vmo::create(uint64_t size) {
    SharedPages* pages = SharedPages::create(size);
    if (!pages) {
        return nullptr;
    }
    Vmo* vmo = new Vmo();
    if (!vmo) {
        pages->releaseFile();
        return nullptr;
    }
    vmo->pageSet = pages;   // the file reference create() gave
    vmo->objectId = __atomic_fetch_add(&nextObjectId, 1, __ATOMIC_RELAXED);
    return vmo;
}

Vmo* Vmo::wrap(SharedPages* pages) {
    if (!pages) {
        return nullptr;
    }
    Vmo* vmo = new Vmo();
    if (!vmo) {
        return nullptr;
    }
    pages->retainFile();
    vmo->pageSet = pages;
    vmo->objectId = __atomic_fetch_add(&nextObjectId, 1, __ATOMIC_RELAXED);
    return vmo;
}

Vmo* Vmo::snapshot(Vmo* parent, uint64_t offset, uint64_t size, bool strict) {
    if (!parent || (offset % 4096) != 0 || offset > SharedPages::kMaxSize ||
        size > SharedPages::kMaxSize - offset) {
        return nullptr;
    }
    SharedPages* pages = strict ? SharedPages::createStrictChild(parent->pageSet, parent->pageBase + offset, size)
                                : SharedPages::createChild(parent->pageSet, parent->pageBase + offset, size);
    if (!pages) {
        return nullptr;
    }
    Vmo* vmo = new Vmo();
    if (!vmo) {
        pages->releaseFile();
        return nullptr;
    }
    vmo->pageSet = pages;
    vmo->objectId = __atomic_fetch_add(&nextObjectId, 1, __ATOMIC_RELAXED);
    return vmo;
}

Vmo* Vmo::slice(Vmo* parent, uint64_t offset, uint64_t size) {
    if (!parent || (offset % 4096) != 0 || offset > parent->size() || size > parent->size() - offset) {
        return nullptr;
    }
    Vmo* vmo = wrap(parent->pageSet);
    if (!vmo) {
        return nullptr;
    }
    vmo->pageBase = parent->pageBase + offset;
    vmo->sliceSize = size;
    vmo->sliced = true;
    return vmo;
}

uint64_t Vmo::size() const {
    return sliced ? sliceSize : pageSet->size();
}

bool Vmo::isSnapshot() const {
    return !sliced && pageSet->isChild();
}

void Vmo::retain() {
    __atomic_fetch_add(&refs, 1, __ATOMIC_RELAXED);
}

void Vmo::release() {
    if (__atomic_sub_fetch(&refs, 1, __ATOMIC_ACQ_REL) != 0) {
        return;
    }
    // The pages go once nothing maps them either (SharedPages::releaseFile).
    pageSet->releaseFile();
    delete this;
}

void Vmo::setName(const char* text, uint64_t length) {
    if (length >= kNameMax) {
        length = kNameMax - 1;
    }
    for (uint64_t i = 0; i < length; i++) {
        label[i] = text[i];
    }
    label[length] = '\0';
}
