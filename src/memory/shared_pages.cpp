#include <memory/shared_pages.hpp>
#include <common/string.hpp>
#include <memory/heap.hpp>
#include <memory/pmm.hpp>
#include <memory/vmm.hpp>
#include <memory/file_cache.hpp>
#include <fs/vfs/vfs.hpp>
#include <cpu/tlb.hpp>

namespace {
constexpr int kENOMEM = 12, kEFBIG = 27, kENOSPC = 28;

uint8_t* frameBytes(uint64_t frame) {
    return reinterpret_cast<uint8_t*>(VMM::PhysToVirt(frame));
}
}

SharedPages* SharedPages::create(uint64_t size) {
    if (size > kMaxSize) {
        return nullptr;
    }
    auto* object = new SharedPages();
    if (object) {
        object->bytes = size;
    }
    return object;
}

SharedPages* SharedPages::createChild(SharedPages* parent, uint64_t offset, uint64_t size) {
    if (!parent || (offset % kPage) != 0 || offset > kMaxSize || size > kMaxSize - offset ||
        parent->depth + 1 >= kMaxDepth) {
        return nullptr;
    }
    auto* child = new SharedPages();
    if (!child) {
        return nullptr;
    }
    child->bytes = size;
    child->parent = parent;
    child->parentPage = offset / kPage;
    child->parentLimit = (size + kPage - 1) & ~(kPage - 1);
    child->depth = parent->depth + 1;
    child->snapshotChild = true;
    parent->retainFile();
    return child;
}

SharedPages* SharedPages::forkCopy(SharedPages* object) {
    if (!object) return nullptr;
    object->tableLock.lock();
    SharedPages* up = object->parent;
    const bool plain = object->frames == 0 && up && !up->hidden && object->snapshotChild;
    const uint64_t at = object->parentPage * kPage, size = object->bytes, limit = object->parentLimit;
    object->tableLock.unlock();
    if (plain) {
        SharedPages* sibling = createChild(up, at, size);
        if (sibling) sibling->parentLimit = limit;
        return sibling;
    }
    return createStrictChild(object, 0, size);
}

void SharedPages::replaceKid(SharedPages* from, SharedPages* to) {
    for (SharedPages*& kid : kids) {
        if (kid == from) {
            kid = to;
            return;
        }
    }
}

void SharedPages::collapseIntoLastChild() {
    SharedPages* k = kids[0] ? kids[0] : kids[1];
    if (!k) {
        destroyIfUnused();
        return;
    }
    // Child, then parent: the order every walk takes them in.
    k->tableLock.lock();
    tableLock.lock();
    const uint64_t first = k->parentPage;
    const uint64_t window = k->parentLimit / kPage;
    for (uint64_t c = 0; c < chunkCount; c++) {
        if (!chunks[c]) continue;
        for (uint64_t i = 0; i < kPerChunk; i++) {
            const uint64_t entry = chunks[c][i];
            if (!entry) continue;
            chunks[c][i] = 0;
            const uint64_t frame = entry & ~1ULL;
            const uint64_t index = c * kPerChunk + i;
            uint64_t* s = (index >= first && index - first < window) ? k->slot(index - first, true) : nullptr;
            if (s && !*s) {
                *s = entry;   // the child takes it (still borrowed if this object borrowed it)
                if (!(entry & 1)) k->frames++;
            } else if (s && (*s & 1) && (*s & ~1ULL) == frame) {
                *s = entry;   // it borrowed this very page: now it holds this object's reference
                if (!(entry & 1)) k->frames++;
                PMM::FreeFrame(frame);   // the borrow's own
            } else {
                PMM::FreeFrame(frame);   // the child has its own, or is past it
            }
        }
    }
    // The child takes this object's place.
    const uint64_t limitHere = parentLimit > first * kPage ? parentLimit - first * kPage : 0;
    k->parent = parent;
    k->parentPage = parentPage + first;
    if (k->parentLimit > limitHere) k->parentLimit = limitHere;
    k->depth = depth;
    if (parent && parent->hidden) parent->replaceKid(this, k);
    parent = nullptr;   // the child holds the reference now
    tableLock.unlock();
    k->tableLock.unlock();
    delete this;
}

SharedPages* SharedPages::createStrictChild(SharedPages* p, uint64_t offset, uint64_t size) {
    if (!p || p->sourceNode) {
        return createChild(p, offset, size);
    }
    if ((offset % kPage) != 0 || offset > kMaxSize || size > kMaxSize - offset || p->depth + 2 >= kMaxDepth) {
        return nullptr;
    }
    auto* hidden = new SharedPages();
    auto* child = new SharedPages();
    if (!hidden || !child) {
        delete hidden;
        delete child;
        return nullptr;
    }
    struct Range {
        PageTable* pml4;
        uint64_t va;
        uint64_t pages;
    };
    struct Pass {
        SharedPages* pages;
        Range ranges[16];
        uint32_t count;
        uint32_t seen;
        uint32_t skip;
        uint32_t resume;
        bool more;
    } pass{};
    pass.pages = p;

    p->tableLock.lock();
    // The hidden object takes the parent's table, place and references.
    hidden->chunks = p->chunks;
    hidden->chunkCount = p->chunkCount;
    hidden->frames = p->frames;
    hidden->bytes = p->bytes;
    hidden->parent = p->parent;
    hidden->parentPage = p->parentPage;
    hidden->parentLimit = p->parentLimit;
    hidden->depth = p->depth;
    hidden->hidden = true;
    hidden->fileRefs = 2;   // the parent's and the child's
    if (hidden->parent && hidden->parent->hidden) hidden->parent->replaceKid(p, hidden);
    hidden->kids[0] = p;
    hidden->kids[1] = child;
    p->chunks = nullptr;
    p->chunkCount = 0;
    p->frames = 0;
    p->parent = hidden;
    p->parentPage = 0;
    p->parentLimit = (p->bytes + kPage - 1) & ~(kPage - 1);
    p->depth = hidden->depth + 1;
    // The parent borrows back every page it had (a write then copies it and
    // takes it from every mapping).
    for (uint64_t c = 0; c < hidden->chunkCount; c++) {
        if (!hidden->chunks[c]) continue;
        for (uint64_t i = 0; i < kPerChunk; i++) {
            const uint64_t frame = hidden->chunks[c][i] & ~1ULL;
            if (!frame) continue;
            if (uint64_t* s = p->slot(c * kPerChunk + i, true)) {
                *s = frame | 1;
                PMM::IncRef(frame);
            }
        }
    }
    p->tableLock.unlock();

    // Every mapping of the parent's pages goes read-only, in passes of 16
    // mappings, shot down between passes (no spinlock held then). The table
    // lock is taken in each pass so no fault maps a page writable meanwhile:
    // a write fault on a borrowed page copies it.
    for (;;) {
        pass.count = 0;
        pass.seen = 0;
        pass.more = false;
        p->tableLock.lock();
        p->forEachMapping(
            [](void* context, PageTable* pml4, uint64_t start, uint64_t end, uint64_t offsetAt) {
                auto* pass = static_cast<Pass*>(context);
                const uint32_t index = pass->seen++;
                if (index < pass->skip) return;
                if (pass->count == 16) {
                    if (!pass->more) pass->resume = index;
                    pass->more = true;
                    return;
                }
                bool any = false;
                for (uint64_t va = start; va < end; va += kPage) {
                    const uint64_t* s = pass->pages->slot((offsetAt + (va - start)) / kPage, false);
                    if (s && (*s & 1) && VMM::BorrowLeafIfMaps(pml4, va, *s & ~1ULL)) any = true;
                }
                if (any) pass->ranges[pass->count++] = {pml4, start, (end - start) / kPage};
            },
            &pass);
        p->tableLock.unlock();
        for (uint32_t i = 0; i < pass.count; i++) {
            TLB::shootdown(pass.ranges[i].pml4, pass.ranges[i].va, pass.ranges[i].pages);
        }
        if (!pass.more) break;
        pass.skip = pass.resume;
    }

    child->bytes = size;
    child->parent = hidden;
    child->parentPage = offset / kPage;
    child->parentLimit = (size + kPage - 1) & ~(kPage - 1);
    child->depth = hidden->depth + 1;
    child->snapshotChild = true;
    return child;
}

namespace {
// forFile's table: every file's object while it lives, by (file system, inode).
// It holds no reference; an object leaves it in its destructor, which waits
// for this lock, so whoever holds the lock may use what it finds.
constexpr uint32_t kRegistryBuckets = 256;
Spinlock gRegistryLock;
SharedPages* gRegistry[kRegistryBuckets];

uint32_t registryBucket(const FileSystem* fs, uint64_t inode) {
    const uint64_t h = (reinterpret_cast<uint64_t>(fs) >> 4) * 0x9E3779B97F4A7C15ULL ^ inode * 0xC2B2AE3D27D4EB4FULL;
    return static_cast<uint32_t>(h >> 56) % kRegistryBuckets;
}
}

SharedPages* SharedPages::findFileLocked(const FileSystem* fs, uint64_t inode) {
    for (SharedPages* o = gRegistry[registryBucket(fs, inode)]; o; o = o->registryNext) {
        if (o->sourceFs == fs && o->sourceInode == inode) return o;
    }
    return nullptr;
}

void SharedPages::unregisterFile(SharedPages* object) {
    SpinlockGuard guard(gRegistryLock);
    SharedPages** link = &gRegistry[registryBucket(object->sourceFs, object->sourceInode)];
    while (*link && *link != object) link = &(*link)->registryNext;
    if (*link) *link = object->registryNext;
}

SharedPages* SharedPages::forFile(FileDescriptor* file) {
    VNode* node = file ? file->getNode() : nullptr;
    if (!node || !node->getFS() || !node->ops || !node->ops->stat) {
        return nullptr;
    }
    FileStats st{};
    if (node->ops->stat(node, &st) != 0 || st.size > kMaxSize) {
        return nullptr;
    }
    FileSystem* fs = node->getFS();
    const uint64_t inode = node->getInode();
    auto adopt = [&](SharedPages* o) {
        o->retainFile();
        SpinlockGuard pagesGuard(o->tableLock);
        o->bytes = st.size;   // the file's size now (it may have grown or shrunk)
        o->sourcePages = (st.size + kPage - 1) / kPage;
        return o;
    };
    {
        SpinlockGuard guard(gRegistryLock);
        if (SharedPages* o = findFileLocked(fs, inode)) return adopt(o);
    }
    VFS::get().retain(file);
    SharedPages* made = createForFile(file, st.size);
    if (!made) {
        VFS::get().close(file);
        return nullptr;
    }
    made->sourceFs = fs;
    made->sourceInode = inode;
    SharedPages* found = nullptr;
    {
        SpinlockGuard guard(gRegistryLock);
        found = findFileLocked(fs, inode);
        if (found) {
            adopt(found);
        } else {
            const uint32_t b = registryBucket(fs, inode);
            made->registryNext = gRegistry[b];
            gRegistry[b] = made;
        }
    }
    if (found) {
        made->sourceFs = nullptr;   // never registered
        made->releaseFile();
        return found;
    }
    return made;
}

void SharedPages::fileChanged(FileSystem* fs, uint64_t inode, uint64_t from, uint64_t length) {
    const uint64_t first = from / kPage;
    const uint64_t last = (length == ~0ULL || from + length < from) ? ~0ULL : (from + length - 1) / kPage;
    PageTable* pml4s[32];
    uint64_t vas[32];
    for (uint64_t index = first; index <= last; index++) {
        uint64_t frame = 0;
        bool more = true;
        while (more) {
            uint32_t count = 0;
            more = false;
            gRegistryLock.lock();
            SharedPages* o = findFileLocked(fs, inode);
            if (!o) {
                gRegistryLock.unlock();
                if (frame) PMM::FreeFrame(frame);
                return;
            }
            if (!frame) {
                o->tableLock.lock();
                if (index >= o->chunkCount * kPerChunk) {
                    o->tableLock.unlock();
                    gRegistryLock.unlock();
                    return;
                }
                if (uint64_t* s = o->slot(index, false); s && *s) {
                    frame = *s & ~1ULL;
                    *s = 0;
                    o->frames--;
                }
                o->tableLock.unlock();
            }
            if (frame) {
                more = o->clearMappingsOf(index * kPage, frame, kSharedFrame, pml4s, vas, 32, &count);
            }
            gRegistryLock.unlock();
            for (uint32_t i = 0; i < count; i++) {
                TLB::shootdown(pml4s[i], vas[i], 1);
            }
        }
        if (frame) PMM::FreeFrame(frame);
    }
}

SharedPages* SharedPages::createForFile(FileDescriptor* file, uint64_t size) {
    if (!file || size > kMaxSize) {
        return nullptr;
    }
    auto* object = new SharedPages();
    if (!object) {
        return nullptr;
    }
    object->bytes = size;
    object->sourceFile = file;
    object->sourceNode = file->getNode();
    object->sourcePages = (size + kPage - 1) / kPage;
    return object;
}

uint64_t SharedPages::sourcePageLocked(uint64_t index) {
    const uint64_t frame = FileCache::get(sourceNode, index);   // with a reference: the table's
    if (!frame) {
        return 0;
    }
    uint64_t* entry = slot(index, true);
    if (!entry) {
        PMM::FreeFrame(frame);
        return 0;
    }
    *entry = frame;
    frames++;
    return frame;
}

int SharedPages::readAncestors(uint64_t index, uint64_t within, uint64_t n, uint8_t* out) {
    if (!parent || index * kPage >= parentLimit) {
        return 0;
    }
    const uint64_t at = parentPage + index;
    int found = 0;
    parent->tableLock.lock();
    if (const uint64_t* frame = parent->slot(at, false); frame && *frame) {
        memcpy(out, frameBytes(*frame & ~1ULL) + within, n);
        found = 1;
    } else if (parent->fromSource(at)) {
        if (const uint64_t frame = parent->sourcePageLocked(at)) {
            memcpy(out, frameBytes(frame) + within, n);
            found = 1;
        } else {
            found = -1;
        }
    } else {
        found = parent->readAncestors(at, within, n, out);
    }
    parent->tableLock.unlock();
    return found;
}

int SharedPages::borrowAncestor(uint64_t index, uint64_t* out) {
    if (!parent || index * kPage >= parentLimit) {
        return 0;
    }
    const uint64_t at = parentPage + index;
    int found = 0;
    parent->tableLock.lock();
    if (const uint64_t* frame = parent->slot(at, false); frame && *frame) {
        *out = *frame & ~1ULL;
        PMM::IncRef(*out);
        found = 1;
    } else if (parent->fromSource(at)) {
        if (const uint64_t frame = parent->sourcePageLocked(at)) {
            *out = frame;
            PMM::IncRef(frame);
            found = 1;
        } else {
            found = -1;
        }
    } else {
        found = parent->borrowAncestor(at, out);
    }
    parent->tableLock.unlock();
    return found;
}

int SharedPages::faultMap(uint64_t offset, bool write, PageTable* pml4, uint64_t va, uint64_t flags) {
    if (offset >= kMaxSize) {
        return 0;
    }
    const uint64_t index = offset / kPage;
    const bool aroundOnly = (flags & kFaultAroundOnly) != 0;
    flags &= ~kFaultAroundOnly;
    if (aroundOnly && (write || offset >= bytes)) return 0;
    if (!write && (parent || sourceNode)) {
        // A read: the page it has, a file's page, or the nearest ancestor's
        // borrowed, mapped while the table lock is held (so a write breaking
        // the borrow, or the file changing, finds this PTE when it clears them).
        SpinlockGuard guard(tableLock);
        uint64_t* entry = slot(index, false);
        uint64_t frame = 0;
        bool borrowed = false;
        if (entry && *entry) {
            frame = *entry & ~1ULL;
            borrowed = (*entry & 1) != 0;
        } else if (fromSource(index)) {
            frame = sourcePageLocked(index);
            if (!frame) return 0;   // fill() reads it
        } else if (parent) {
            const int got = borrowAncestor(index, &frame);
            if (got < 0) return 0;   // an ancestor's file page: fill() first
            if (got > 0) {
                entry = slot(index, true);
                if (!entry) {
                    PMM::FreeFrame(frame);
                    return 0;
                }
                *entry = frame | 1;
                borrowed = true;
            }
        }
        if (frame) {
            VMM::MapPageInto(pml4, va, frame,
                             borrowed ? ((flags & ~static_cast<uint64_t>(ReadWrite)) | kSharedFrame | kBorrowedFrame)
                                      : (flags | kSharedFrame));
            return 1;
        }
    }
    if (aroundOnly) return 0;   // nothing there to take without making a page
    const uint64_t frame = faultPage(offset);
    if (!frame) {
        return 0;
    }
    VMM::MapPageInto(pml4, va, frame, flags | kSharedFrame);
    return 1;
}

void SharedPages::dropBorrowed(uint64_t first) {
    for (uint64_t c = first / kPerChunk; c < chunkCount; c++) {
        for (uint64_t i = 0; i < kPerChunk; i++) {
            const uint64_t index = c * kPerChunk + i;
            if (index < first) continue;
            tableLock.lock();
            uint64_t old = (chunks && chunks[c]) ? chunks[c][i] : 0;
            if (old & 1) chunks[c][i] = 0;
            tableLock.unlock();
            if (old & 1) unmapPageEverywhere(index * kPage, old & ~1ULL);
        }
    }
}

uint64_t SharedPages::faultPageFilled(uint64_t offset) {
    for (int tries = 0; tries < 4; tries++) {
        if (const uint64_t frame = faultPage(offset)) return frame;
        if (!fill(offset)) return 0;
    }
    return 0;
}

bool SharedPages::fill(uint64_t offset) {
    // The object whose file page this page comes from, if any: its own, or
    // an ancestor's where it has no page of its own.
    // Hand over hand: an ancestor is only looked at with its lock held, and
    // taken before the child's is let go (a hidden one may be merged away).
    SharedPages* object = this;
    uint64_t index = offset / kPage;
    object->tableLock.lock();
    for (;;) {
        const uint64_t* frame = object->slot(index, false);
        if (frame && *frame) {
            object->tableLock.unlock();
            return true;
        }
        if (object->fromSource(index)) {
            // A file's object lives while any descendant does (this one).
            VNode* node = object->sourceNode;
            const uint64_t pages = object->sourcePages;
            object->tableLock.unlock();
            return FileCache::fill(node, index, pages);
        }
        SharedPages* up = object->parent;
        if (!up || index * kPage >= object->parentLimit) {
            object->tableLock.unlock();
            return true;
        }
        index += object->parentPage;
        up->tableLock.lock();
        object->tableLock.unlock();
        object = up;
    }
}

SharedPages::~SharedPages() {
    for (uint64_t c = 0; c < chunkCount; c++) {
        if (!chunks[c]) continue;
        for (uint64_t i = 0; i < kPerChunk; i++) {
            if (chunks[c][i]) PMM::FreeFrame(chunks[c][i] & ~1ULL);
        }
        kfree(chunks[c]);
    }
    if (chunks) kfree(chunks);
    if (parent) {
        if (parent->hidden) parent->replaceKid(this, nullptr);
        parent->releaseFile();
    }
    if (sourceFile) {
        unregisterFile(this);
        VFS::get().close(sourceFile);
    }
}

void SharedPages::destroyIfUnused() {
    if (fileRefs == 0 && mappings == 0) {
        delete this;
    }
}

void SharedPages::releaseFile() {
    fileRefs--;
    if (hidden && fileRefs == 1 && mappings == 0) {
        collapseIntoLastChild();
        return;
    }
    destroyIfUnused();
}

void SharedPages::release() {
    mappings--;
    destroyIfUnused();
}

uint64_t* SharedPages::slot(uint64_t index, bool make) {
    const uint64_t c = index / kPerChunk;
    if (c >= chunkCount) {
        if (!make) return nullptr;
        uint64_t count = chunkCount ? chunkCount * 2 : 4;
        if (count <= c) count = c + 1;
        auto** grown = reinterpret_cast<uint64_t**>(kmalloc(count * sizeof(uint64_t*)));
        if (!grown) return nullptr;
        for (uint64_t i = 0; i < count; i++) {
            grown[i] = i < chunkCount ? chunks[i] : nullptr;
        }
        if (chunks) kfree(chunks);
        chunks = grown;
        chunkCount = count;
    }
    if (!chunks[c]) {
        if (!make) return nullptr;
        auto* chunk = reinterpret_cast<uint64_t*>(kmalloc(kPerChunk * sizeof(uint64_t)));
        if (!chunk) return nullptr;
        memset(chunk, 0, kPerChunk * sizeof(uint64_t));
        chunks[c] = chunk;
    }
    return &chunks[c][index % kPerChunk];
}

uint64_t SharedPages::faultPage(uint64_t offset) {
    if (offset >= kMaxSize) {
        return 0;
    }
    const uint64_t index = offset / kPage;
    tableLock.lock();
    if (uint64_t* frame = slot(index, false); frame && *frame) {
        if (!(*frame & 1)) {
            const uint64_t found = *frame;
            tableLock.unlock();
            return found;
        }
        // Borrowed from an ancestor: this wants a page of its own (a write).
        const uint64_t old = *frame & ~1ULL;
        const uint64_t fresh = PMM::AllocFrame();
        if (!fresh) {
            tableLock.unlock();
            return 0;
        }
        memcpy(frameBytes(fresh), frameBytes(old), kPage);
        *frame = fresh;
        frames++;
        tableLock.unlock();
        unmapPageEverywhere(index * kPage, old);
        return fresh;
    }
    if (fromSource(index)) {
        const uint64_t found = sourcePageLocked(index);   // 0: fill() reads it
        tableLock.unlock();
        return found;
    }
    tableLock.unlock();
    // Made and filled outside the lock; another fault may get there first. A
    // child's page starts as its parent's.
    const uint64_t fresh = PMM::AllocFrame();
    if (!fresh) {
        return 0;
    }
    tableLock.lock();   // ancestors are walked from under this object's lock
    const int inherited = readAncestors(index, 0, kPage, frameBytes(fresh));
    tableLock.unlock();
    if (inherited < 0) {
        PMM::FreeFrame(fresh);   // an ancestor's file page first: fill()
        return 0;
    }
    if (inherited == 0) {
        memset(frameBytes(fresh), 0, kPage);
    }
    tableLock.lock();
    uint64_t* frame = slot(index, true);
    uint64_t result = 0;
    if (frame && !*frame) {
        *frame = fresh;
        frames++;
        result = fresh;
    } else if (frame && !(*frame & 1)) {
        result = *frame;
    }
    tableLock.unlock();
    if (result != fresh) {
        PMM::FreeFrame(fresh);
    }
    return result;
}

int64_t SharedPages::read(void* buffer, uint64_t count, uint64_t offset) {
    if (offset >= bytes) {
        return 0;
    }
    if (count > bytes - offset) {
        count = bytes - offset;
    }
    auto* out = static_cast<uint8_t*>(buffer);
    // A kernel buffer (read() bounces through one): nothing here faults. A
    // file's page not in memory is read outside the lock, then tried again.
    uint32_t fills = 0;
    for (uint64_t done = 0; done < count;) {
        const uint64_t within = (offset + done) % kPage;
        const uint64_t index = (offset + done) / kPage;
        uint64_t n = kPage - within;
        if (n > count - done) n = count - done;
        tableLock.lock();
        int got = 1;
        const uint64_t* frame = slot(index, false);
        if (frame && *frame) {
            memcpy(out + done, frameBytes(*frame & ~1ULL) + within, n);
        } else if (fromSource(index)) {
            if (const uint64_t page = sourcePageLocked(index)) {
                memcpy(out + done, frameBytes(page) + within, n);
            } else {
                got = -1;
            }
        } else {
            got = readAncestors(index, within, n, out + done);
            if (got == 0) memset(out + done, 0, n);
        }
        tableLock.unlock();
        if (got < 0) {
            if (fills++ >= 3 || !fill(offset + done)) {
                return done ? static_cast<int64_t>(done) : -5;   // EIO
            }
            continue;
        }
        done += n;
    }
    return static_cast<int64_t>(count);
}

int64_t SharedPages::write(const void* buffer, uint64_t count, uint64_t offset) {
    if (sourceNode) {
        return -13;   // EACCES: a file's pages are the FileCache's
    }
    if (offset >= kMaxSize || count > kMaxSize - offset) {
        return -kEFBIG;
    }
    const auto* in = static_cast<const uint8_t*>(buffer);
    uint64_t done = 0;
    while (done < count) {
        const uint64_t within = (offset + done) % kPage;
        uint64_t n = kPage - within;
        if (n > count - done) n = count - done;
        const uint64_t frame = faultPageFilled(offset + done);
        if (!frame) break;
        memcpy(frameBytes(frame) + within, in + done, n);
        done += n;
    }
    if (done == 0 && count != 0) {
        return -kENOSPC;
    }
    if (offset + done > bytes) {
        bytes = offset + done;
    }
    return static_cast<int64_t>(done);
}

int SharedPages::resize(uint64_t size) {
    if (sourceNode) {
        return -13;
    }
    if (size > kMaxSize) {
        return -kEFBIG;
    }
    // A child's page cut in two becomes its own first, so its tail can be zeroed.
    if (parent && size < bytes && (size % kPage) != 0 && !faultPageFilled(size)) {
        return -kENOMEM;
    }
    SpinlockGuard guard(tableLock);
    if (parent && size < bytes) {
        const uint64_t limit = (size + kPage - 1) & ~(kPage - 1);
        if (limit < parentLimit) parentLimit = limit;
    }
    if (size < bytes) {
        // Growing again must find zeros.
        if (const uint64_t within = size % kPage) {
            const uint64_t* frame = slot(size / kPage, false);
            if (frame && *frame) {
                memset(frameBytes(*frame) + within, 0, kPage - within);
            }
        }
        const uint64_t first = (size + kPage - 1) / kPage;
        for (uint64_t c = first / kPerChunk; c < chunkCount; c++) {
            if (!chunks[c]) continue;
            for (uint64_t i = 0; i < kPerChunk; i++) {
                if (!chunks[c][i] || c * kPerChunk + i < first) continue;
                if (chunks[c][i] & 1) continue;   // borrowed: dropBorrowed, after
                if (mappings != 0) {
                    memset(frameBytes(chunks[c][i]), 0, kPage);
                } else {
                    PMM::FreeFrame(chunks[c][i]);
                    chunks[c][i] = 0;
                    frames--;
                }
            }
        }
    }
    const bool drop = parent && size < bytes;
    const uint64_t firstCut = (size + kPage - 1) / kPage;
    bytes = size;
    if (drop) {
        tableLock.unlock();   // the guard's; taken again for it to release
        dropBorrowed(firstCut);
        tableLock.lock();
    }
    return 0;
}

int SharedPages::opRange(RangeOp op, uint64_t offset, uint64_t length) {
    if (offset > kMaxSize || length > kMaxSize - offset) {
        return -kEFBIG;
    }
    const uint64_t first = offset / kPage;
    const uint64_t end = (offset + length + kPage - 1) / kPage;
    if (op == RangeOp::Decommit && parent) {
        return -95;   // EOPNOTSUPP: the parent's pages would show through
    }
    if (sourceNode && op != RangeOp::Commit) {
        return -13;
    }
    for (uint64_t index = first; index < end; index++) {
        const uint64_t pageStart = index * kPage;
        const uint64_t from = pageStart > offset ? pageStart : offset;
        const uint64_t to = pageStart + kPage < offset + length ? pageStart + kPage : offset + length;
        const bool whole = from == pageStart && to == pageStart + kPage;
        switch (op) {
        case RangeOp::Commit:
            if (!faultPageFilled(pageStart)) return -kENOMEM;
            break;
        case RangeOp::Decommit:
        case RangeOp::Zero: {
            tableLock.lock();
            uint64_t* frame = slot(index, false);
            if (frame && (*frame & 1)) {
                tableLock.unlock();
                const uint64_t own = faultPage(pageStart);   // a copy of its own first
                if (!own) return -kENOMEM;
                memset(frameBytes(own) + (from - pageStart), 0, to - from);
                break;
            }
            if (frame && *frame) {
                if (op == RangeOp::Decommit && whole && mappings == 0) {
                    PMM::FreeFrame(*frame);
                    *frame = 0;
                    frames--;
                } else {
                    memset(frameBytes(*frame) + (from - pageStart), 0, to - from);
                }
                tableLock.unlock();
                break;
            }
            tableLock.unlock();
            // No page of its own: zeros already, unless a child's parent has one.
            if (parent && pageStart < parentLimit) {
                const uint64_t made = faultPageFilled(pageStart);
                if (!made) return -kENOMEM;
                memset(frameBytes(made) + (from - pageStart), 0, to - from);
            }
            break;
        }
        }
    }
    return 0;
}
