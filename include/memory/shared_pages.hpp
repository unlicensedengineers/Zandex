#pragma once

#include <memory/mapped_object.hpp>
#include <common/spinlock.hpp>
#include <stdint.h>

class FileDescriptor;
class FileSystem;
class VNode;

// Memory several processes map at once: page frames by index, made and zeroed
// as they are first touched. What is written through any mapping, or through
// write() on a file that holds it, is seen by all. It backs RamFS files (so
// /tmp and /dev/shm, shm_open's), memfds, and MAP_SHARED|MAP_ANONYMOUS. Its
// pages are mapped kSharedFrame, which also makes futexes in them work between
// processes. Under the big kernel lock, except for its frame table, which
// has a lock of its own so page faults can make pages without the big lock.
//
// Two kinds of references keep it alive: files (retainFile) and mappings
// (MappedObject's). While something maps it no frame is given back, so a
// mapping never loses a page: truncating zeroes instead, and a page past the
// end reads as zeros (Linux raises SIGBUS there).
class SharedPages final : public MappedObject {
public:
    static constexpr uint64_t kMaxSize = 64ULL << 30;

    static constexpr uint32_t kMaxDepth = 32;   // children of children

    // With one file reference; nullptr if memory is short.
    static SharedPages* create(uint64_t size = 0);
    // A copy-on-write child (a VMO's snapshot child, plans/objects.md step 2):
    // `size` bytes that read as `parent`'s from `offset` (page-aligned) until
    // the child's own page is made, by a write or by a mapping touching it,
    // which copies the parent's page as it is then. What the parent writes
    // later may or may not be seen (Zircon's "snapshot at least on write").
    // With one file reference, holding one on the parent; nullptr if memory
    // is short or the chain is too deep.
    static SharedPages* createChild(SharedPages* parent, uint64_t offset, uint64_t size);
    // A strict snapshot (Zircon's VMO_CHILD_SNAPSHOT, step 4): exactly the
    // parent's contents now, whatever either writes later. The parent's pages
    // move into a hidden object both then descend from; the parent borrows
    // each of them back, and every mapping of it is made read-only
    // (borrowed), so its next write copies. A file's pages are never written
    // in place, so a file's strict child is an ordinary one.
    static SharedPages* createStrictChild(SharedPages* parent, uint64_t offset, uint64_t size);
    // Fork's copy of a private mapping's object: a sibling over the same
    // window when it has no pages of its own (its view is its parent's, which
    // never changes in place), else a strict snapshot. nullptr: too deep or
    // no memory.
    static SharedPages* forkCopy(SharedPages* object);
    // A file's pages (a file's VMO, step 3), `size` bytes: each page is the
    // FileCache's frame of it, taken (with a reference) when first touched and
    // kept, so every mapping and every private mapping of the file share it.
    // Read-only: write, resize and changing ranges are refused. A page taken
    // before the file is written later keeps the old contents. Takes the
    // caller's reference on `file`; with one file reference.
    static SharedPages* createForFile(FileDescriptor* file, uint64_t size);
    // The file's pages, one object per file (step 4 stage 3): found again for
    // every caller while it lives, with a file reference for this one; its
    // size follows the file's. nullptr if memory is short.
    static SharedPages* forFile(FileDescriptor* file);
    // The file's data changed (FileCache::invalidate): its object's pages in
    // the range are dropped and unmapped from every mapping, so they are read
    // again. Snapshots' borrowed copies keep the old contents.
    static void fileChanged(FileSystem* fs, uint64_t inode, uint64_t from, uint64_t length);

    void retainFile() { fileRefs++; }
    void releaseFile();
    void retain() override { mappings++; }
    void release() override;

    // The frame of the page at `offset`, made if there is none; 0 if memory is
    // short or the offset is out of range.
    // 0 also when a file's page is not in memory yet: fill() reads it.
    uint64_t faultPage(uint64_t offset) override;
    int faultMap(uint64_t offset, bool write, PageTable* pml4, uint64_t va, uint64_t flags) override;
    void lockPages() override { tableLock.lock(); }
    void unlockPages() override { tableLock.unlock(); }
    bool fill(uint64_t offset) override;
    bool faultsWithoutBkl() const override { return true; }

    uint64_t size() const { return bytes; }
    bool mapped() const { return mappings != 0; }
    uint64_t frameCount() const { return frames; }

    int64_t read(void* buffer, uint64_t count, uint64_t offset);
    // Grows it; bytes written, or -errno.
    int64_t write(const void* buffer, uint64_t count, uint64_t offset);
    int resize(uint64_t size);   // 0 or -errno

    // Ranges (VMO op_range): make the pages now, give them back (they read as
    // zeros; while something maps them they are zeroed instead), zero them.
    // 0 or -errno (-EOPNOTSUPP: decommitting a child's pages).
    enum class RangeOp { Commit, Decommit, Zero };
    int opRange(RangeOp op, uint64_t offset, uint64_t length);
    bool isChild() const { return snapshotChild; }
    bool isFile() const { return sourceNode != nullptr; }

    // memfd seals (F_SEAL_*).
    uint32_t seals = 0;

private:
    static constexpr uint64_t kPage = 4096;
    static constexpr uint64_t kPerChunk = 512;   // frames in a chunk: 2 MiB

    SharedPages() = default;
    ~SharedPages();
    void destroyIfUnused();
    uint64_t* slot(uint64_t index, bool make);
    // Copies n bytes at `within` of page `index` from the nearest ancestor
    // that has the page into `out`: 1, or 0 if none has it (zeros), or -1 if
    // an ancestor's file page must be read first (fill). Called with this
    // object's table lock held or not; takes the ancestors' in order.
    int readAncestors(uint64_t index, uint64_t within, uint64_t n, uint8_t* out);
    // With the table lock held: a file's page from the FileCache, kept in the
    // table; 0 if it is not in memory.
    uint64_t sourcePageLocked(uint64_t index);
    // With the table lock held: the nearest ancestor's frame of page `index`
    // with a reference for the caller: 1, 0 none, -1 a file page to read.
    int borrowAncestor(uint64_t index, uint64_t* frame);
    // Drops borrowed pages from page `first` on (after a shrink).
    void dropBorrowed(uint64_t first);
    bool fromSource(uint64_t index) const { return sourceNode && index < sourcePages; }
    static SharedPages* findFileLocked(const FileSystem* fs, uint64_t inode);
    static void unregisterFile(SharedPages* object);
    // faultPage, reading a file page first when it must (not under any lock).
    uint64_t faultPageFilled(uint64_t offset);

    uint64_t bytes = 0;
    uint64_t frames = 0;
    uint32_t fileRefs = 1;
    uint32_t mappings = 0;
    uint64_t** chunks = nullptr;   // each kPerChunk frame addresses, or nullptr
    uint64_t chunkCount = 0;
    // A child's parent (a file reference on it), the parent's page of its
    // page 0, and the end of what may come from the parent: a child that
    // shrinks and grows again must read zeros there, not the parent's pages.
    SharedPages* parent = nullptr;
    uint64_t parentPage = 0;
    uint64_t parentLimit = 0;
    uint32_t depth = 0;
    bool snapshotChild = false;   // made as a snapshot (a parent made hidden keeps false)
    bool hidden = false;          // a strict snapshot's hidden parent
    SharedPages* kids[2] = {};    // a hidden object's two children
    // A hidden object down to one child: its pages go into that child, which
    // takes its place in the chain, and it is freed (Zircon's collapse).
    void collapseIntoLastChild();
    void replaceKid(SharedPages* from, SharedPages* to);
    // A file's VMO: the file (a reference), its node and its pages.
    FileDescriptor* sourceFile = nullptr;
    VNode* sourceNode = nullptr;
    uint64_t sourcePages = 0;
    FileSystem* sourceFs = nullptr;
    uint64_t sourceInode = 0;
    SharedPages* registryNext = nullptr;   // forFile's table
    // chunks, chunkCount and frames: faults change them without the big lock.
    Spinlock tableLock{"shared-pages"};
};
