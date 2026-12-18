#include <memory/file_cache.hpp>
#include <memory/shared_pages.hpp>

#include <common/spinlock.hpp>
#include <common/string.hpp>
#include <fs/vfs/vfs.hpp>
#include <memory/heap.hpp>
#include <memory/pmm.hpp>
#include <memory/vmm.hpp>
#include <cpu/cereal/cereal.hpp>

namespace {

constexpr uint64_t kPage = PMM::PAGE_SIZE;
constexpr uint64_t kChunkPages = 512;

// 2 MiB of a file.
struct Chunk {
    uint64_t frames[kChunkPages];   // 0: not here
    uint32_t count;
};

struct File {
    FileSystem* fs;
    uint64_t inode;
    Chunk** chunks;
    uint64_t chunkCapacity;
    File* next;
    uint64_t size;   // the file's size when last asked, if sizeKnown
    bool sizeKnown;
};

constexpr uint32_t kBuckets = 256;
File* gBuckets[kBuckets];
// Counts the changes of the files in each bucket, so that a page read while its
// file changed is not kept.
uint32_t gChanges[kBuckets];
uint64_t gPages = 0;
uint32_t gReclaimBucket = 0;
IrqSpinlock gLock("file-cache");

// Where clusters are read before they are spread over single frames. One that
// is taken is not waited for: its holder may need the big kernel lock to go on.
constexpr uint32_t kBuffers = 4;
uint64_t gBuffers[kBuffers];
uint32_t gBufferBusy[kBuffers];

uint32_t bucketOf(const FileSystem* fs, uint64_t inode) {
    const uint64_t h = (reinterpret_cast<uint64_t>(fs) >> 4) * 0x9E3779B97F4A7C15ULL ^ inode * 0xC2B2AE3D27D4EB4FULL;
    return static_cast<uint32_t>(h >> 56) % kBuckets;
}

File* findFile(uint32_t bucket, const FileSystem* fs, uint64_t inode) {
    for (File* f = gBuckets[bucket]; f; f = f->next) {
        if (f->fs == fs && f->inode == inode) return f;
    }
    return nullptr;
}

uint64_t* slot(File* f, uint64_t page) {
    const uint64_t c = page / kChunkPages;
    if (!f || c >= f->chunkCapacity || !f->chunks[c]) return nullptr;
    return &f->chunks[c]->frames[page % kChunkPages];
}

// Takes pages [first, last] of `f` that `may` allows out, up to `limit`; frees
// the records that become empty. Under the lock (frames are only counted down).
template <typename May>
uint64_t dropPages(File* f, uint64_t first, uint64_t last, uint64_t limit, May may) {
    uint64_t dropped = 0;
    for (uint64_t c = first / kChunkPages; c < f->chunkCapacity && c <= last / kChunkPages && dropped < limit; c++) {
        Chunk* chunk = f->chunks[c];
        if (!chunk) continue;
        for (uint64_t i = 0; i < kChunkPages && chunk->count && dropped < limit; i++) {
            const uint64_t page = c * kChunkPages + i;
            const uint64_t frame = chunk->frames[i];
            if (!frame || page < first || page > last || !may(frame)) continue;
            chunk->frames[i] = 0;
            chunk->count--;
            gPages--;
            dropped++;
            PMM::FreeFrame(frame);
        }
    }
    return dropped;
}

int takeBuffer() {
    for (uint32_t i = 0; i < kBuffers; i++) {
        if (__atomic_exchange_n(&gBufferBusy[i], 1, __ATOMIC_ACQUIRE) != 0) continue;
        if (!gBuffers[i]) gBuffers[i] = PMM::AllocFrames(FileCache::kReadPages);
        if (gBuffers[i]) return static_cast<int>(i);
        __atomic_store_n(&gBufferBusy[i], 0, __ATOMIC_RELEASE);
        return -1;
    }
    return -1;
}

void giveBuffer(int i) {
    __atomic_store_n(&gBufferBusy[i], 0, __ATOMIC_RELEASE);
}

// Room for `page` in the file's records. Allocates outside the lock (the heap
// may have to ask reclaim() for memory).
bool makeRoom(FileSystem* fs, uint64_t inode, uint64_t page) {
    const uint32_t bucket = bucketOf(fs, inode);
    const uint64_t c = page / kChunkPages;
    for (int attempt = 0; attempt < 4; attempt++) {
        bool needFile = false, needChunk = false;
        uint64_t needCapacity = 0;
        {
            IrqSpinlockGuard guard(gLock);
            File* f = findFile(bucket, fs, inode);
            needFile = f == nullptr;
            if (f && c >= f->chunkCapacity) needCapacity = c + 1 > f->chunkCapacity * 2 ? c + 1 : f->chunkCapacity * 2;
            if (f && !needCapacity) needChunk = f->chunks[c] == nullptr;
        }
        if (!needFile && !needCapacity && !needChunk) return true;
        File* newFile = needFile ? new File{fs, inode, nullptr, 0, nullptr, 0, false} : nullptr;
        Chunk** newChunks = needCapacity ? new Chunk*[needCapacity] : nullptr;
        Chunk* newChunk = needChunk ? new Chunk : nullptr;
        if ((needFile && !newFile) || (needCapacity && !newChunks) || (needChunk && !newChunk)) {
            delete newFile;
            delete[] newChunks;
            delete newChunk;
            return false;
        }
        if (newChunk) memset(newChunk, 0, sizeof(*newChunk));
        Chunk** oldChunks = nullptr;
        {
            IrqSpinlockGuard guard(gLock);
            File* f = findFile(bucket, fs, inode);
            if (newFile && !f) {
                newFile->next = gBuckets[bucket];
                gBuckets[bucket] = newFile;
                newFile = nullptr;
            }
            if (newChunks && f && needCapacity > f->chunkCapacity) {
                for (uint64_t i = 0; i < needCapacity; i++) newChunks[i] = i < f->chunkCapacity ? f->chunks[i] : nullptr;
                oldChunks = f->chunks;
                f->chunks = newChunks;
                f->chunkCapacity = needCapacity;
                newChunks = nullptr;
            }
            if (newChunk && f && c < f->chunkCapacity && !f->chunks[c]) {
                f->chunks[c] = newChunk;
                newChunk = nullptr;
            }
        }
        delete newFile;
        delete[] newChunks;
        delete[] oldChunks;
        delete newChunk;
    }
    return false;
}

}

bool FileCache::caches(VNode* node) {
    return node && node->getFS() && node->getFS()->cachesPages() && node->getType() == FileType::Regular &&
           node->ops && node->ops->read;
}

uint64_t FileCache::get(VNode* node, uint64_t page) {
    const uint32_t bucket = bucketOf(node->getFS(), node->getInode());
    IrqSpinlockGuard guard(gLock);
    uint64_t* s = slot(findFile(bucket, node->getFS(), node->getInode()), page);
    if (!s || !*s) return 0;
    PMM::IncRef(*s);
    return *s;
}

namespace FileCache {
// One read of the cluster; *raced: a change to the bucket kept pages out.
bool fillOnce(VNode* node, uint64_t page, uint64_t filePages, bool* raced);
}

bool FileCache::fill(VNode* node, uint64_t page, uint64_t filePages) {
    // With little memory left, what nothing maps goes first.
    constexpr uint64_t kLow = 32ULL << 20;
    if (PMM::FreeMemory() < kLow) {
        reclaim(kClusterPages * 8);
        if (PMM::FreeMemory() < kLow / 2) return false;
    }
    // A change to a file of the same bucket while the disk was read makes the
    // pages unsafe to keep (they may be this file's old bytes); that is no
    // failure, the file is read again. Returning false for it made a program's
    // page fault on its own code fail with SIGSEGV while another program wrote
    // a file that shared the bucket (Chromium writing its profile as it
    // started: content_shell died on a text page).
    for (int attempt = 0; attempt < 8; attempt++) {
        bool raced = false;
        if (fillOnce(node, page, filePages, &raced)) {
            if (attempt) {
                static uint32_t left = 20;   // how often it happens, the first few
                if (left && left--) Cereal::get().write("[filecache] a change in the bucket during the read: read again\n");
            }
            return true;
        }
        if (!raced) return false;
    }
    return false;
}

bool FileCache::fillOnce(VNode* node, uint64_t page, uint64_t filePages, bool* raced) {
    FileSystem* fs = node->getFS();
    const uint64_t inode = node->getInode();
    const uint32_t bucket = bucketOf(fs, inode);
    uint64_t first = page - page % kReadPages;
    uint64_t count = filePages - first < kReadPages ? filePages - first : kReadPages;
    const int buffer = takeBuffer();
    uint64_t single = 0;
    uint8_t* to;
    if (buffer >= 0) {
        to = reinterpret_cast<uint8_t*>(VMM::PhysToVirt(gBuffers[buffer]));
    } else {
        first = page;
        count = 1;
        single = PMM::AllocFrame();
        if (!single) return false;
        to = reinterpret_cast<uint8_t*>(VMM::PhysToVirt(single));
    }
    uint32_t changes;
    {
        IrqSpinlockGuard guard(gLock);
        changes = gChanges[bucket];
    }
    const int64_t got = node->ops->read(node, to, count * kPage, first * kPage);
    bool kept = false;
    if (got > 0 && makeRoom(fs, inode, first + count - 1) && makeRoom(fs, inode, first)) {
        memset(to + got, 0, count * kPage - static_cast<uint64_t>(got));
        const uint64_t have = (static_cast<uint64_t>(got) + kPage - 1) / kPage;   // the rest is not the file's
        for (uint64_t i = 0; i < have; i++) {
            {   // Often some of them are here already.
                IrqSpinlockGuard guard(gLock);
                uint64_t* s = slot(findFile(bucket, fs, inode), first + i);
                if (s && *s) {
                    kept = kept || first + i == page;
                    continue;
                }
            }
            uint64_t frame = single;
            if (frame) {
                single = 0;
            } else {
                frame = PMM::AllocFrame();
                if (!frame) break;
                memcpy(reinterpret_cast<void*>(VMM::PhysToVirt(frame)), to + i * kPage, kPage);
            }
            bool in = false;
            {
                IrqSpinlockGuard guard(gLock);
                if (gChanges[bucket] == changes) {
                    File* f = findFile(bucket, fs, inode);
                    uint64_t* s = slot(f, first + i);
                    if (s && !*s) {
                        *s = frame;
                        f->chunks[(first + i) / kChunkPages]->count++;
                        gPages++;
                        in = true;
                    }
                    kept = kept || (first + i == page && s && *s);
                } else {
                    *raced = true;
                }
            }
            if (!in) PMM::FreeFrame(frame);
        }
    }
    if (single) PMM::FreeFrame(single);
    if (buffer >= 0) giveBuffer(buffer);
    if (!kept && !*raced) {
        // Why a page could not be kept: the read's answer and the cluster.
        static uint32_t left = 20;
        if (left && left--) {
            auto hex = [](char* out, uint64_t v) {
                char tmp[17];
                int n = 0;
                do { tmp[n++] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v);
                int i = 0;
                while (n) out[i++] = tmp[--n];
                out[i] = 0;
            };
            char a[20], b[20], c[20], d[20], e[20];
            hex(a, static_cast<uint64_t>(got));
            hex(b, page);
            hex(c, first);
            hex(d, count);
            hex(e, filePages);
            Cereal& log = Cereal::get();
            log.write("[filecache] not kept: read gave 0x");
            log.write(got < 0 ? "-" : "");
            log.write(got < 0 ? "(error)" : a);
            log.write(" page 0x"); log.write(b);
            log.write(" cluster 0x"); log.write(c);
            log.write(" count 0x"); log.write(d);
            log.write(" file pages 0x"); log.write(e);
            log.write(buffer >= 0 ? " buffer\n" : " single\n");
        }
    }
    return kept;
}

void FileCache::invalidate(FileSystem* fs, uint64_t inode, uint64_t from, uint64_t length) {
    if (length == 0) return;
    {
        const uint32_t bucket = bucketOf(fs, inode);
        IrqSpinlockGuard guard(gLock);
        gChanges[bucket]++;
        if (File* f = findFile(bucket, fs, inode)) {
            f->sizeKnown = false;
            const uint64_t last = length == ~0ULL || from + length < from ? ~0ULL : (from + length - 1) / kPage;
            dropPages(f, from / kPage, last, ~0ULL, [](uint64_t) { return true; });
        }
    }
    // The file's VMO (if any) lets go of those pages too, and its mappings.
    SharedPages::fileChanged(fs, inode, from, length);
}

uint64_t FileCache::reclaim(uint64_t pages) {
    if (gLock.heldByThisCpu()) return 0;
    IrqSpinlockGuard guard(gLock);
    uint64_t done = 0;
    for (uint32_t i = 0; i < kBuckets && done < pages; i++) {
        gReclaimBucket = (gReclaimBucket + 1) % kBuckets;
        for (File* f = gBuckets[gReclaimBucket]; f && done < pages; f = f->next) {
            done += dropPages(f, 0, ~0ULL, pages - done, [](uint64_t frame) { return PMM::RefCount(frame) == 1; });
        }
    }
    return done;
}

int64_t FileCache::read(VNode* node, void* buffer, uint64_t size, uint64_t offset, bool* whole) {
    *whole = false;
    FileSystem* fs = node ? node->getFS() : nullptr;
    if (!fs || !fs->isBlockBacked() || !caches(node) || size == 0) return -1;
    const uint64_t inode = node->getInode();
    const uint32_t bucket = bucketOf(fs, inode);
    // The size: remembered since the last change, else asked (which takes the
    // storage lock) and remembered if nothing changed meanwhile.
    uint64_t fileSize = 0;
    bool known = false;
    uint32_t changes;
    {
        IrqSpinlockGuard guard(gLock);
        changes = gChanges[bucket];
        if (File* f = findFile(bucket, fs, inode); f && f->sizeKnown) {
            fileSize = f->size;
            known = true;
        }
    }
    if (!known) {
        FileStats st{};
        if (!node->ops->stat || node->ops->stat(node, &st) != 0) return -1;
        fileSize = st.size;
    }
    if (offset >= fileSize) {
        *whole = true;
        return 0;
    }
    if (size > fileSize - offset) size = fileSize - offset;
    const uint64_t filePages = (fileSize + kPage - 1) / kPage;
    auto* out = static_cast<uint8_t*>(buffer);
    uint64_t done = 0;
    int misses = 0;
    while (done < size) {
        const uint64_t at = offset + done;
        const uint64_t page = at / kPage;
        const uint64_t within = at % kPage;
        uint64_t n = kPage - within;
        if (n > size - done) n = size - done;
        if (const uint64_t frame = get(node, page)) {
            memcpy(out + done, reinterpret_cast<const uint8_t*>(VMM::PhysToVirt(frame)) + within, n);
            PMM::FreeFrame(frame);   // get()'s reference
            done += n;
            misses = 0;
            continue;
        }
        // A miss reads the page's cluster; one reclaimed again at once is
        // tried twice more, then the rest is read directly.
        if (misses++ >= 3 || !fill(node, page, filePages)) break;
    }
    if (!known && done) {
        IrqSpinlockGuard guard(gLock);
        if (gChanges[bucket] == changes) {
            if (File* f = findFile(bucket, fs, inode)) {
                f->size = fileSize;
                f->sizeKnown = true;
            }
        }
    }
    *whole = done == size;
    return done ? static_cast<int64_t>(done) : -1;
}

uint64_t FileCache::pages() {
    return __atomic_load_n(&gPages, __ATOMIC_RELAXED);
}
