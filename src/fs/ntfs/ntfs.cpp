#include <fs/ntfs/ntfs.hpp>
#include <common/string.hpp>
#include <memory/heap.hpp>

// Read-only NTFS; see include/fs/ntfs/ntfs.hpp. Runs under the storage lock
// (its ops are wrapped by the VFS), so the caches below need no lock of their
// own. releaseNode runs without it and therefore touches only the node.

using namespace ntfs;

namespace {

constexpr uint32_t kMaxDepth = 32;              // index B+tree levels followed
constexpr uint64_t kMaxAttrList = 1u << 20;     // $ATTRIBUTE_LIST bytes read
constexpr uint32_t kMaxRuns = 1u << 20;         // runs of one attribute
constexpr uint64_t kMaxListBytes = 8u << 20;    // the directory listing cache
constexpr uint64_t kReadChunk = 1u << 20;       // one device read at most
constexpr uint64_t kMaxBulkIndex = 16u << 20;   // an index allocation read whole for a listing

bool pushRun(NtfsRunList& list, const Run& run) {
    if (list.count == list.capacity) {
        if (list.capacity >= kMaxRuns) return false;
        const uint32_t cap = list.capacity ? list.capacity * 2 : 8;
        Run* grown = static_cast<Run*>(kmalloc(sizeof(Run) * cap));
        if (!grown) return false;
        if (list.runs) {
            memcpy(grown, list.runs, sizeof(Run) * list.count);
            kfree(list.runs);
        }
        list.runs = grown;
        list.capacity = cap;
    }
    list.runs[list.count++] = run;
    return true;
}

void clearRuns(NtfsRunList& list) {
    if (list.runs) kfree(list.runs);
    list = {};
}

// Extents of one attribute arrive in VCN order from an attribute list, but a
// damaged list may not keep it: insertion sort (almost always no moves).
void sortRuns(NtfsRunList& list) {
    for (uint32_t i = 1; i < list.count; ++i) {
        const Run r = list.runs[i];
        uint32_t j = i;
        while (j > 0 && list.runs[j - 1].vcn > r.vcn) {
            list.runs[j] = list.runs[j - 1];
            --j;
        }
        list.runs[j] = r;
    }
}

// The run holding `vcn`, or -1.
int64_t findRun(const NtfsRunList& list, uint64_t vcn) {
    uint32_t lo = 0, hi = list.count;
    while (lo < hi) {
        const uint32_t mid = (lo + hi) / 2;
        const Run& r = list.runs[mid];
        if (vcn < r.vcn) hi = mid;
        else if (vcn >= r.vcn + r.length) lo = mid + 1;
        else return mid;
    }
    return -1;
}

// Appends the runs of a non-resident attribute extent.
bool appendRuns(NtfsRunList& list, const Attr& a, uint64_t totalClusters) {
    bool ok = false;
    bool room = true;
    decodeRuns(a.runs, a.runsLength, a.lowestVcn, totalClusters, &ok, [&](const Run& r) {
        room = pushRun(list, r);
        return room;
    });
    return ok && room;
}

}  // namespace

// ---------------------------------------------------------------------------
// Directory index of a node
// ---------------------------------------------------------------------------

struct NtfsIndex {
    uint8_t* root;            // $INDEX_ROOT's value
    uint32_t rootLength;
    uint32_t blockSize;       // INDX record bytes
    uint32_t vcnSize;         // bytes per index VCN
    uint64_t allocatedSize;   // $INDEX_ALLOCATION's
    NtfsRunList runs;
    uint8_t* levels[kMaxDepth + 1];   // one block buffer per level of a walk
    uint32_t visited;         // blocks read in the current walk
    uint8_t* bulk;            // during a listing: the whole allocation, read at once
};

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

NtfsFS::NtfsFS(BlockDevice* dev) : FileSystem("ntfs"), device(dev) {
    readOnly = true;   // always: the driver cannot write
    ops.open = nodeOpen;
    ops.close = nodeClose;
    ops.read = nodeRead;
    ops.stat = nodeStat;
    ops.readdir = nodeReaddir;
    ops.lookup = nodeLookup;
    ops.readlink = nodeReadlink;
    ops.statfs = nodeStatfs;
}

NtfsFS::~NtfsFS() {
    if (rootNode) {
        NtfsNode* n = static_cast<NtfsNode*>(rootNode->getData());
        if (n) {
            freeNode(n);
            kfree(n);
        }
        delete rootNode;
    }
    for (RecordSlot& s : recordCache) {
        if (s.data) kfree(s.data);
    }
    for (IndexSlot& s : indexCache) {
        if (s.data) kfree(s.data);
    }
    clearRuns(mftRuns);
    if (upcase) kfree(upcase);
    if (listData) kfree(listData);
}

bool NtfsFS::probe(BlockDevice* dev) {
    uint8_t sector[512];
    BootInfo b;
    return dev && dev->read(0, sector, sizeof(sector)) && parseBootSector(sector, dev->getSize(), &b);
}

void NtfsFS::copyLabel(char* out, size_t size) const {
    if (!size) return;
    size_t i = 0;
    while (label[i] && i + 1 < size) {
        out[i] = label[i];
        ++i;
    }
    out[i] = '\0';
}

void NtfsFS::releaseNode(VNode* node) {
    if (!node || node == rootNode) return;
    NtfsNode* n = static_cast<NtfsNode*>(node->getData());
    if (n) {
        freeNode(n);
        kfree(n);
    }
    delete node;
}

void NtfsFS::freeNode(NtfsNode* n) {
    if (n->residentData) kfree(n->residentData);
    if (n->cuBuffer) kfree(n->cuBuffer);
    if (n->reparse) kfree(n->reparse);
    clearRuns(n->runs);
    clearRuns(n->wofRuns);
    if (n->wofData) kfree(n->wofData);
    if (n->wofTable) kfree(n->wofTable);
    if (n->index) {
        if (n->index->root) kfree(n->index->root);
        clearRuns(n->index->runs);
        for (uint8_t* level : n->index->levels) {
            if (level) kfree(level);
        }
        kfree(n->index);
    }
    memset(n, 0, sizeof(*n));
}

// ---------------------------------------------------------------------------
// Low-level reads
// ---------------------------------------------------------------------------

bool NtfsFS::readDevice(uint64_t offset, void* buffer, uint64_t size) {
    uint8_t* out = static_cast<uint8_t*>(buffer);
    while (size) {
        const uint64_t n = size < kReadChunk ? size : kReadChunk;
        if (!device->read(offset, out, n)) return false;
        offset += n;
        out += n;
        size -= n;
    }
    return true;
}

// `size` bytes at byte `offset` of a non-resident attribute, as runs of
// adjacent clusters in one device read each. A hole (a sparse run, or no run
// at all when holesAreZero) reads as zeros.
bool NtfsFS::readRuns(const NtfsRunList& runs, uint64_t offset, uint8_t* buffer, uint64_t size, bool holesAreZero) {
    const uint64_t cs = boot.clusterSize;
    while (size) {
        const uint64_t vcn = offset / cs;
        const uint64_t inCluster = offset % cs;
        const int64_t i = findRun(runs, vcn);
        uint64_t avail;
        if (i < 0) {
            if (!holesAreZero) return false;
            // Up to the next run (or the end of the request).
            avail = size;
            for (uint32_t k = 0; k < runs.count; ++k) {
                if (runs.runs[k].vcn > vcn) {
                    const uint64_t gap = (runs.runs[k].vcn - vcn) * cs - inCluster;
                    if (gap < avail) avail = gap;
                    break;
                }
            }
            memset(buffer, 0, avail);
        } else {
            const Run& r = runs.runs[i];
            avail = (r.vcn + r.length - vcn) * cs - inCluster;
            if (avail > size) avail = size;
            if (r.lcn == kSparseLcn) {
                memset(buffer, 0, avail);
            } else {
                const uint64_t at = (static_cast<uint64_t>(r.lcn) + (vcn - r.vcn)) * cs + inCluster;
                if (!readDevice(at, buffer, avail)) return false;
            }
        }
        buffer += avail;
        offset += avail;
        size -= avail;
    }
    return true;
}

// MFT record `record`, fixed up, through a small LRU cache.
bool NtfsFS::readRecord(uint64_t record, uint8_t* out) {
    const uint32_t rs = boot.mftRecordSize;
    if (record >= mftRecords) return false;
    RecordSlot* victim = &recordCache[0];
    for (RecordSlot& s : recordCache) {
        if (s.valid && s.record == record) {
            s.lastUse = ++cacheClock;
            memcpy(out, s.data, rs);
            return true;
        }
        if (!s.valid || s.lastUse < victim->lastUse) victim = &s;
    }
    if (!readRuns(mftRuns, record * rs, out, rs, false) || !applyFixups(out, rs, "FILE")) {
        return false;
    }
    RecordHeader h;
    if (!parseRecordHeader(out, rs, &h)) return false;
    if (!victim->data) victim->data = static_cast<uint8_t*>(kmalloc(rs));
    if (victim->data) {
        memcpy(victim->data, out, rs);
        victim->record = record;
        victim->valid = true;
        victim->lastUse = ++cacheClock;
    }
    return true;
}

// Calls fn(const Attr&) for every attribute of the file whose base record is
// `base` (already read), in its extension records too when it has an
// $ATTRIBUTE_LIST. fn returns false to stop.
template <typename Fn>
bool NtfsFS::forEachAttribute(uint64_t record, const uint8_t* base, Fn fn) {
    const uint32_t rs = boot.mftRecordSize;
    // The list, if any.
    Attr listAttr {};
    bool hasList = false;
    if (!forEachAttr(base, rs, [&](const Attr& a) {
            if (a.type == kAttrAttributeList) {
                listAttr = a;
                hasList = true;
                return false;
            }
            return true;
        })) {
        return false;
    }
    if (!hasList) {
        bool go = true;
        return forEachAttr(base, rs, [&](const Attr& a) { return go = fn(a); });
    }

    uint8_t* list = nullptr;
    uint64_t listLength = 0;
    if (!listAttr.nonResident) {
        listLength = listAttr.valueLength;
        list = static_cast<uint8_t*>(kmalloc(listLength ? listLength : 1));
        if (!list) return false;
        memcpy(list, listAttr.value, listLength);
    } else {
        listLength = listAttr.dataSize;
        if (listLength > kMaxAttrList) return false;
        NtfsRunList runs;
        list = static_cast<uint8_t*>(kmalloc(listLength ? listLength : 1));
        const bool ok = list && appendRuns(runs, listAttr, boot.totalClusters) &&
                        readRuns(runs, 0, list, listLength, true);
        clearRuns(runs);
        if (!ok) {
            if (list) kfree(list);
            return false;
        }
    }

    uint8_t* ext = static_cast<uint8_t*>(kmalloc(rs));
    if (!ext) {
        kfree(list);
        return false;
    }
    uint64_t extRecord = ~0ull;
    bool ok = true;
    bool go = true;
    for (uint64_t off = 0; go && off + 26 <= listLength;) {
        const uint8_t* e = list + off;
        const uint32_t type = rd32(e);
        const uint32_t length = rd16(e + 4);
        if (length < 26 || off + length > listLength) {
            ok = false;
            break;
        }
        const uint64_t where = refRecord(rd64(e + 16));
        const uint16_t id = rd16(e + 24);
        off += length;
        const uint8_t* rec = base;
        if (where != record) {
            if (where != extRecord) {
                RecordHeader h;
                if (!readRecord(where, ext) || !parseRecordHeader(ext, rs, &h) ||
                    refRecord(h.baseRecord) != record || !(h.flags & kRecordInUse)) {
                    extRecord = ~0ull;
                    continue;   // a stale entry: Windows would not find it either
                }
                extRecord = where;
            }
            rec = ext;
        }
        forEachAttr(rec, rs, [&](const Attr& a) {
            if (a.type == type && a.id == id) {
                go = fn(a);
                return false;
            }
            return true;
        });
    }
    kfree(ext);
    kfree(list);
    return ok;
}

// ---------------------------------------------------------------------------
// Nodes
// ---------------------------------------------------------------------------

bool NtfsFS::loadNode(uint64_t record, NtfsNode* n) {
    memset(n, 0, sizeof(*n));
    const uint32_t rs = boot.mftRecordSize;
    uint8_t* base = static_cast<uint8_t*>(kmalloc(rs));
    if (!base) return false;
    RecordHeader h;
    if (!readRecord(record, base) || !parseRecordHeader(base, rs, &h) || !(h.flags & kRecordInUse) ||
        refRecord(h.baseRecord) != 0) {
        kfree(base);
        return false;
    }
    n->record = record;
    n->sequence = h.sequence;
    bool sawData = false;
    bool ok = true;
    const bool walked = forEachAttribute(record, base, [&](const Attr& a) {
        switch (a.type) {
        case kAttrStandardInformation:
            if (!a.nonResident && a.valueLength >= 0x24) {
                n->ctime = ntfsTimeToUnix(rd64(a.value));
                n->mtime = ntfsTimeToUnix(rd64(a.value + 8));
                n->atime = ntfsTimeToUnix(rd64(a.value + 0x18));
                n->fileAttrs = rd32(a.value + 0x20);
            }
            break;
        case kAttrFileName:
            if (!a.nonResident) {
                FileName f;
                if (parseFileName(a.value, a.valueLength, &f) && f.nameSpace != kNameDos) {
                    if (n->links == 0) n->parent = refRecord(f.parent);
                    n->links++;
                }
            }
            break;
        case kAttrData:
            if (attrNameIs(a, "WofCompressedData")) {
                // (Read only when the reparse point says WOF; else an ADS.)
                if (!a.nonResident) {
                    if (n->hasWof) break;
                    n->hasWof = n->wofResident = true;
                    n->wofSize = a.valueLength;
                    n->wofData = static_cast<uint8_t*>(kmalloc(a.valueLength ? a.valueLength : 1));
                    if (!n->wofData) { ok = false; return false; }
                    memcpy(n->wofData, a.value, a.valueLength);
                } else {
                    n->hasWof = true;
                    if (a.lowestVcn == 0) n->wofSize = a.dataSize;
                    if (!appendRuns(n->wofRuns, a, boot.totalClusters)) { ok = false; return false; }
                }
                break;
            }
            if (a.nameLength != 0) break;   // an alternate data stream
            if (!a.nonResident) {
                if (sawData) break;
                sawData = true;
                n->hasData = true;
                n->resident = true;
                n->dataSize = n->initSize = a.valueLength;
                n->residentLength = a.valueLength;
                n->residentData = static_cast<uint8_t*>(kmalloc(a.valueLength ? a.valueLength : 1));
                if (!n->residentData) { ok = false; return false; }
                memcpy(n->residentData, a.value, a.valueLength);
            } else {
                n->hasData = true;
                if (a.lowestVcn == 0) {
                    sawData = true;
                    n->dataSize = a.dataSize;
                    n->initSize = a.initializedSize;
                    n->compressed = (a.flags & kAttrFlagCompressed) && a.compressionUnit;
                    n->encrypted = (a.flags & kAttrFlagEncrypted) != 0;
                    n->cuShift = static_cast<uint8_t>(a.compressionUnit);
                }
                if (!appendRuns(n->runs, a, boot.totalClusters)) { ok = false; return false; }
            }
            break;
        case kAttrIndexRoot:
            if (attrNameIs(a, "$I30")) n->isDir = true;
            break;
        case kAttrReparsePoint:
            if (!n->reparse) {
                if (!a.nonResident && a.valueLength >= 8 && a.valueLength <= 16384) {
                    n->reparse = static_cast<uint8_t*>(kmalloc(a.valueLength));
                    if (n->reparse) {
                        memcpy(n->reparse, a.value, a.valueLength);
                        n->reparseLength = a.valueLength;
                        n->reparseTag = rd32(a.value);
                    }
                } else if (a.nonResident && a.dataSize >= 8 && a.dataSize <= 16384) {
                    NtfsRunList runs;
                    uint8_t* data = static_cast<uint8_t*>(kmalloc(a.dataSize));
                    if (data && appendRuns(runs, a, boot.totalClusters) && readRuns(runs, 0, data, a.dataSize, true)) {
                        n->reparse = data;
                        n->reparseLength = static_cast<uint32_t>(a.dataSize);
                        n->reparseTag = rd32(data);
                    } else if (data) {
                        kfree(data);
                    }
                    clearRuns(runs);
                }
            }
            break;
        default:
            break;
        }
        return true;
    });
    kfree(base);
    if (!walked || !ok || (n->hasData && !n->resident && !sawData)) {
        freeNode(n);
        return false;
    }
    sortRuns(n->runs);
    sortRuns(n->wofRuns);
    if (n->initSize > n->dataSize) n->initSize = n->dataSize;
    if (n->resident) n->compressed = false;
    if ((n->fileAttrs & kFileReparsePoint) && n->reparse &&
        (n->reparseTag == kReparseSymlink || n->reparseTag == kReparseMountPoint)) {
        n->isLink = true;
    }
    if (n->links == 0) n->links = 1;
    // ntfs-3g's own symlinks are Interix files, no reparse points.
    if (!n->isDir && !n->isLink && (n->fileAttrs & kFileSystem) && n->hasData && !n->compressed &&
        n->dataSize > kInterixHeader && n->dataSize <= kInterixMax && !n->encrypted &&
        !(n->fileAttrs & kFileReparsePoint)) {
        uint8_t* data = static_cast<uint8_t*>(kmalloc(n->dataSize));
        if (data && readData(n, data, n->dataSize, 0) == static_cast<int64_t>(n->dataSize) &&
            isInterixSymlink(data, n->dataSize)) {
            if (n->reparse) kfree(n->reparse);
            n->reparse = data;
            n->reparseLength = static_cast<uint32_t>(n->dataSize);
            n->reparseTag = kInterixSymlink;
            n->isLink = true;
            data = nullptr;
        }
        if (data) kfree(data);
    }
    return true;
}

VNode* NtfsFS::makeVNode(uint64_t record, uint16_t sequence) {
    NtfsNode* n = static_cast<NtfsNode*>(kmalloc(sizeof(NtfsNode)));
    if (!n) return nullptr;
    if (!loadNode(record, n) || (sequence != 0 && n->sequence != sequence)) {
        // (A reference with another sequence number names a file since
        // deleted whose record was reused: a stale index entry.)
        freeNode(n);
        kfree(n);
        return nullptr;
    }
    const FileType type = n->isLink ? FileType::Symlink : (n->isDir ? FileType::Directory : FileType::Regular);
    VNode* v = new VNode(this, record, type);
    if (!v) {
        freeNode(n);
        kfree(n);
        return nullptr;
    }
    v->setData(n);
    v->ops = &ops;
    return v;
}

// ---------------------------------------------------------------------------
// Mount
// ---------------------------------------------------------------------------

int NtfsFS::mount(const char*) {
    if (!device) return -1;
    uint8_t sector[512];
    if (!device->read(0, sector, sizeof(sector)) || !parseBootSector(sector, device->getSize(), &boot)) {
        return -1;
    }
    const uint32_t rs = boot.mftRecordSize;
    uint8_t* rec = static_cast<uint8_t*>(kmalloc(rs));
    if (!rec) return -1;

    // $MFT's record 0 sits at the boot sector's LCN; its unnamed $DATA maps
    // the rest of the MFT (often in several fragments, and on a big volume
    // continued in extension records named by its attribute list).
    bool ok = readDevice(boot.mftLcn * boot.clusterSize, rec, rs) && applyFixups(rec, rs, "FILE");
    Attr listAttr {};
    bool hasList = false;
    if (ok) {
        ok = forEachAttr(rec, rs, [&](const Attr& a) {
            if (a.type == kAttrAttributeList) {
                listAttr = a;
                hasList = true;
            }
            if (a.type == kAttrData && a.nameLength == 0 && a.nonResident && a.lowestVcn == 0) {
                mftRecords = a.dataSize / rs;
                if (!appendRuns(mftRuns, a, boot.totalClusters)) return false;
            }
            return true;
        });
    }
    ok = ok && mftRuns.count != 0 && mftRecords > kRecordUpCase;
    if (ok && hasList) {
        // The extension records are reached through the runs known so far
        // (Windows keeps them in the MFT's first fragment). Collect the other
        // $DATA extents, then sort.
        uint8_t* base = static_cast<uint8_t*>(kmalloc(rs));
        if (base) {
            memcpy(base, rec, rs);
            ok = forEachAttribute(0, base, [&](const Attr& a) {
                if (a.type == kAttrData && a.nameLength == 0 && a.nonResident && a.lowestVcn != 0) {
                    return appendRuns(mftRuns, a, boot.totalClusters);
                }
                return true;
            });
            kfree(base);
            sortRuns(mftRuns);
        } else {
            ok = false;
        }
    }
    kfree(rec);
    if (!ok) {
        clearRuns(mftRuns);
        return -1;
    }

    loadUpcase();   // without it, names compare in ASCII only

    // $Volume: the label and the dirty flag.
    {
        uint8_t* vol = static_cast<uint8_t*>(kmalloc(rs));
        if (vol && readRecord(kRecordVolume, vol)) {
            forEachAttribute(kRecordVolume, vol, [&](const Attr& a) {
                if (a.type == kAttrVolumeName && !a.nonResident && a.valueLength >= 2) {
                    if (!utf16ToUtf8(a.value, a.valueLength / 2, label, sizeof(label))) label[0] = '\0';
                } else if (a.type == kAttrVolumeInformation && !a.nonResident && a.valueLength >= 12) {
                    dirty = (rd16(a.value + 10) & 0x0001) != 0;
                }
                return true;
            });
        }
        if (vol) kfree(vol);
    }

    rootNode = makeVNode(kRecordRoot, 0);
    if (!rootNode || rootNode->getType() != FileType::Directory) {
        if (rootNode) {
            releaseNode(rootNode);   // not the root yet: frees it
            rootNode = nullptr;
        }
        return -1;
    }

    // hiberfil.sys starting "hibr"/"HIBR": a hibernated Windows (Fast Startup
    // too), which will not see changes made meanwhile. Logged by the caller.
    if (VNode* hib = nodeLookup(rootNode, "hiberfil.sys")) {
        uint8_t magic[4] = {};
        NtfsNode* hn = static_cast<NtfsNode*>(hib->getData());
        if (readData(hn, magic, 4, 0) == 4) {
            hiberFile = (magic[0] == 'h' || magic[0] == 'H') && (magic[1] == 'i' || magic[1] == 'I') &&
                        (magic[2] == 'b' || magic[2] == 'B') && (magic[3] == 'r' || magic[3] == 'R');
        }
        releaseNode(hib);
    }
    return 0;
}

bool NtfsFS::loadUpcase() {
    VNode* v = makeVNode(kRecordUpCase, 0);
    if (!v) return false;
    NtfsNode* n = static_cast<NtfsNode*>(v->getData());
    bool ok = false;
    if (n->hasData && n->dataSize >= 131072) {
        uint8_t* raw = static_cast<uint8_t*>(kmalloc(131072));
        if (raw && readData(n, raw, 131072, 0) == 131072) {
            upcase = reinterpret_cast<uint16_t*>(raw);
            for (uint32_t i = 0; i < 65536; ++i) upcase[i] = rd16(raw + i * 2);   // in place: i*2 >= i
            ok = true;
        } else if (raw) {
            kfree(raw);
        }
    }
    releaseNode(v);
    return ok;
}

// ---------------------------------------------------------------------------
// File data
// ---------------------------------------------------------------------------

// One compression unit into node->cuBuffer: stored as is when all its
// clusters are allocated, zeros when none is, else LZNT1 in its first ones.
bool NtfsFS::readCompressionUnit(NtfsNode* n, uint64_t unit) {
    const uint64_t cs = boot.clusterSize;
    const uint64_t clusters = 1ull << n->cuShift;
    const uint64_t bytes = clusters * cs;
    if (bytes > (4u << 20)) return false;
    if (n->cuValid && n->cuIndex == unit) return true;
    if (!n->cuBuffer) {
        n->cuBuffer = static_cast<uint8_t*>(kmalloc(bytes));
        if (!n->cuBuffer) return false;
    }
    n->cuValid = false;
    const uint64_t first = unit * clusters;
    uint64_t allocated = 0;
    for (uint64_t v = first; v < first + clusters;) {
        const int64_t i = findRun(n->runs, v);
        if (i < 0) {
            ++v;
            continue;
        }
        const Run& r = n->runs.runs[i];
        uint64_t take = r.vcn + r.length - v;
        if (take > first + clusters - v) take = first + clusters - v;
        if (r.lcn != kSparseLcn) allocated += take;
        v += take;
    }
    if (allocated == clusters) {
        if (!readRuns(n->runs, first * cs, n->cuBuffer, bytes, true)) return false;
    } else if (allocated == 0) {
        memset(n->cuBuffer, 0, bytes);
    } else {
        uint8_t* packed = static_cast<uint8_t*>(kmalloc(allocated * cs));
        if (!packed) return false;
        bool ok = readRuns(n->runs, first * cs, packed, allocated * cs, true);
        if (ok) {
            memset(n->cuBuffer, 0, bytes);
            ok = lznt1Decompress(packed, allocated * cs, n->cuBuffer, bytes) >= 0;
        }
        kfree(packed);
        if (!ok) return false;
    }
    n->cuIndex = unit;
    n->cuValid = true;
    return true;
}

int64_t NtfsFS::readData(NtfsNode* n, uint8_t* buffer, uint64_t size, uint64_t offset) {
    if (!n->hasData) return n->isDir ? -1 : 0;
    if (n->encrypted) return -1;   // EFS: the key is Windows'
    if ((n->fileAttrs & kFileReparsePoint) && n->reparseTag == kReparseDedup) {
        return -1;   // the data is in the deduplication store
    }
    if (offset >= n->dataSize) return 0;
    if (size > n->dataSize - offset) size = n->dataSize - offset;
    if ((n->fileAttrs & kFileReparsePoint) && n->reparseTag == kReparseWof) {
        // CompactOS: the unnamed stream is a sparse placeholder; the data is
        // XPRESS chunks in WofCompressedData. LZX ones are not read (EIO).
        const uint32_t chunk = wofChunkSize(n->reparse, n->reparseLength);
        if (!chunk || !n->hasWof) return -1;
        return readWof(n, buffer, size, offset, chunk);
    }
    if (n->resident) {
        memcpy(buffer, n->residentData + offset, size);
        return static_cast<int64_t>(size);
    }
    // Past the initialized size the file reads as zeros.
    uint64_t real = 0;
    if (offset < n->initSize) {
        real = n->initSize - offset;
        if (real > size) real = size;
    }
    if (real) {
        if (!n->compressed) {
            if (!readRuns(n->runs, offset, buffer, real, true)) return -1;
        } else {
            const uint64_t unitBytes = static_cast<uint64_t>(boot.clusterSize) << n->cuShift;
            uint64_t done = 0;
            while (done < real) {
                const uint64_t pos = offset + done;
                if (!readCompressionUnit(n, pos / unitBytes)) return -1;
                const uint64_t in = pos % unitBytes;
                uint64_t take = unitBytes - in;
                if (take > real - done) take = real - done;
                memcpy(buffer + done, n->cuBuffer + in, take);
                done += take;
            }
        }
    }
    if (size > real) memset(buffer + real, 0, size - real);
    return static_cast<int64_t>(size);
}

bool NtfsFS::readWofStream(NtfsNode* n, uint64_t offset, uint8_t* buffer, uint64_t size) {
    if (offset > n->wofSize || size > n->wofSize - offset) return false;
    if (n->wofResident) {
        memcpy(buffer, n->wofData + offset, size);
        return true;
    }
    return readRuns(n->wofRuns, offset, buffer, size, true);
}

// WofCompressedData: a table with the end of every chunk but the last
// (32-bit offsets, 64-bit for files of 4 GiB and more) counted from the end
// of the table, then the chunks. A chunk as long as its output is stored as
// is. The table is read once per node; the last chunk decoded is kept in
// cuBuffer.
int64_t NtfsFS::readWof(NtfsNode* n, uint8_t* buffer, uint64_t size, uint64_t offset, uint32_t chunk) {
    const uint64_t chunks = (n->dataSize + chunk - 1) / chunk;
    if (!n->wofTable) {
        n->wofEntrySize = n->dataSize >= (1ull << 32) ? 8 : 4;
        const uint64_t bytes = (chunks ? chunks - 1 : 0) * n->wofEntrySize;
        if (bytes > (16u << 20)) return -1;
        n->wofTable = static_cast<uint8_t*>(kmalloc(bytes ? bytes : 1));
        if (!n->wofTable) return -1;
        if (bytes && !readWofStream(n, 0, n->wofTable, bytes)) {
            kfree(n->wofTable);
            n->wofTable = nullptr;
            return -1;
        }
    }
    const uint64_t tableBytes = (chunks ? chunks - 1 : 0) * n->wofEntrySize;
    auto chunkStart = [&](uint64_t i) -> uint64_t {
        if (i == 0) return 0;
        const uint8_t* e = n->wofTable + (i - 1) * n->wofEntrySize;
        return n->wofEntrySize == 8 ? rd64(e) : rd32(e);
    };
    if (!n->cuBuffer) {
        n->cuBuffer = static_cast<uint8_t*>(kmalloc(chunk));
        if (!n->cuBuffer) return -1;
        n->cuValid = false;
    }
    uint64_t done = 0;
    while (done < size) {
        const uint64_t pos = offset + done;
        const uint64_t index = pos / chunk;
        const uint64_t outLength = (index + 1 == chunks) ? n->dataSize - index * chunk : chunk;
        if (!(n->cuValid && n->cuIndex == index)) {
            n->cuValid = false;
            const uint64_t start = chunkStart(index);
            const uint64_t end = index + 1 < chunks ? chunkStart(index + 1) : n->wofSize - tableBytes;
            if (end < start || end - start > chunk || tableBytes + end > n->wofSize) return -1;
            const uint64_t inLength = end - start;
            if (inLength == outLength) {
                if (!readWofStream(n, tableBytes + start, n->cuBuffer, inLength)) return -1;
            } else {
                uint8_t* packed = static_cast<uint8_t*>(kmalloc(inLength ? inLength : 1));
                if (!packed) return -1;
                const bool ok = readWofStream(n, tableBytes + start, packed, inLength) &&
                                xpressHuffmanDecompress(packed, inLength, n->cuBuffer, outLength) ==
                                    static_cast<int64_t>(outLength);
                kfree(packed);
                if (!ok) return -1;
            }
            n->cuIndex = index;
            n->cuValid = true;
        }
        const uint64_t in = pos % chunk;
        uint64_t take = outLength - in;
        if (take > size - done) take = size - done;
        memcpy(buffer + done, n->cuBuffer + in, take);
        done += take;
    }
    return static_cast<int64_t>(size);
}

// ---------------------------------------------------------------------------
// Directories
// ---------------------------------------------------------------------------

bool NtfsFS::loadIndex(NtfsNode* dir) {
    if (dir->index) return true;
    if (!dir->isDir) return false;
    const uint32_t rs = boot.mftRecordSize;
    uint8_t* base = static_cast<uint8_t*>(kmalloc(rs));
    NtfsIndex* ix = static_cast<NtfsIndex*>(kmalloc(sizeof(NtfsIndex)));
    if (!base || !ix) {
        if (base) kfree(base);
        if (ix) kfree(ix);
        return false;
    }
    memset(ix, 0, sizeof(*ix));
    bool ok = readRecord(dir->record, base);
    bool sawAlloc = false;
    ok = ok && forEachAttribute(dir->record, base, [&](const Attr& a) {
        if (!attrNameIs(a, "$I30")) return true;
        if (a.type == kAttrIndexRoot && !a.nonResident && !ix->root && a.valueLength >= 32) {
            ix->root = static_cast<uint8_t*>(kmalloc(a.valueLength));
            if (!ix->root) return ok = false;
            memcpy(ix->root, a.value, a.valueLength);
            ix->rootLength = a.valueLength;
        } else if (a.type == kAttrIndexAllocation && a.nonResident) {
            if (a.lowestVcn == 0) {
                ix->allocatedSize = a.dataSize;
                sawAlloc = true;
            }
            if (!appendRuns(ix->runs, a, boot.totalClusters)) return ok = false;
        }
        return true;
    });
    kfree(base);
    if (ok && ix->root && rd32(ix->root) == kAttrFileName) {
        ix->blockSize = rd32(ix->root + 8);
        if (ix->blockSize < 512 || ix->blockSize > 65536 || !isPowerOfTwo(ix->blockSize)) {
            ix->blockSize = boot.indexRecordSize;
        }
        // Index VCNs count clusters, or 512-byte units when a block is
        // smaller than a cluster.
        ix->vcnSize = ix->blockSize >= boot.clusterSize ? boot.clusterSize : 512;
        if (!sawAlloc) clearRuns(ix->runs);
        sortRuns(ix->runs);
        dir->index = ix;
        return true;
    }
    if (ix->root) kfree(ix->root);
    clearRuns(ix->runs);
    kfree(ix);
    return false;
}

bool NtfsFS::readIndexBlock(NtfsNode* dir, uint64_t vcn, uint8_t* out) {
    NtfsIndex* ix = dir->index;
    const uint32_t bs = ix->blockSize;
    if (vcn > ix->allocatedSize / ix->vcnSize || vcn * ix->vcnSize + bs > ix->allocatedSize) return false;
    if (ix->bulk) {
        memcpy(out, ix->bulk + vcn * ix->vcnSize, bs);
        return applyFixups(out, bs, "INDX") && rd64(out + 0x10) == vcn;
    }
    IndexSlot* victim = &indexCache[0];
    for (IndexSlot& s : indexCache) {
        if (s.valid && s.record == dir->record && s.vcn == vcn) {
            s.lastUse = ++cacheClock;
            memcpy(out, s.data, bs);
            return true;
        }
        if (!s.valid || s.lastUse < victim->lastUse) victim = &s;
    }
    if (!readRuns(ix->runs, vcn * ix->vcnSize, out, bs, false) || !applyFixups(out, bs, "INDX") ||
        rd64(out + 0x10) != vcn) {
        return false;
    }
    if (bs <= 4096) {   // big blocks are rare: not cached
        if (!victim->data) victim->data = static_cast<uint8_t*>(kmalloc(4096));
        if (victim->data) {
            memcpy(victim->data, out, bs);
            victim->record = dir->record;
            victim->vcn = vcn;
            victim->valid = true;
            victim->lastUse = ++cacheClock;
        }
    }
    return true;
}


// Walks a directory's B+tree in index order: each entry's subnode (the
// smaller names) before the entry, the last entry's subnode at the end.
// Bounded in depth and in blocks read, so a damaged tree that loops ends.
bool NtfsFS::walkBlock(NtfsNode* dir, uint64_t vcn, uint32_t depth, NtfsIndexWalker& w, bool* stop) {
    NtfsIndex* ix = dir->index;
    if (depth > kMaxDepth || ix->runs.count == 0) return false;
    const uint64_t maxBlocks = ix->allocatedSize / ix->blockSize + 1;
    if (++ix->visited > maxBlocks * 2 + 8) return false;
    if (!ix->levels[depth]) {
        ix->levels[depth] = static_cast<uint8_t*>(kmalloc(ix->blockSize));
        if (!ix->levels[depth]) return false;
    }
    uint8_t* block = ix->levels[depth];
    if (!readIndexBlock(dir, vcn, block)) return false;
    return walkNode(dir, block + 0x18, ix->blockSize - 0x18, depth, w, stop);
}

bool NtfsFS::walkNode(NtfsNode* dir, const uint8_t* node, uint32_t avail, uint32_t depth, NtfsIndexWalker& w,
                      bool* stop) {
    bool ok = true;
    const bool parsed = forEachIndexEntry(node, avail, [&](const IndexEntry& e) {
        if (e.flags & kEntrySubnode) {
            if (!walkBlock(dir, e.subnodeVcn, depth + 1, w, stop)) {
                ok = false;
                return false;
            }
            if (*stop) return false;
        }
        if (e.flags & kEntryLast) return false;
        FileName f;
        if (!parseFileName(e.key, e.keyLength, &f)) {
            ok = false;
            return false;
        }
        if (!w.entry(e, f)) {
            *stop = true;
            return false;
        }
        return true;
    });
    return ok && parsed;
}

namespace {
class Lister : public NtfsIndexWalker {
public:
    Lister(uint8_t* out, uint64_t cap) : out(out), cap(cap) {}
    bool entry(const IndexEntry& e, const FileName& f) override {
        if (f.nameSpace == kNameDos) return true;                    // the 8.3 alias of a long name
        if (refRecord(e.fileRef) < kFirstUserRecord) return true;    // metafiles, and "." in the root
        char name[256];
        if (!utf16ToUtf8(f.name, f.length, name, sizeof(name))) {
            skipped++;   // longer than 255 bytes in UTF-8: the VFS cannot name it
            return true;
        }
        size_t len = 0;
        while (name[len]) len++;
        if (used + 10 + len > cap) {
            full = true;
            return false;
        }
        uint8_t type = static_cast<uint8_t>(FileType::Regular);
        const bool link = (f.flags & kFileReparsePoint) &&
                          (f.reparseTag == kReparseSymlink || f.reparseTag == kReparseMountPoint);
        if (link) type = static_cast<uint8_t>(FileType::Symlink);
        else if (f.flags & kFileNameIsDirectory) type = static_cast<uint8_t>(FileType::Directory);
        const uint64_t inode = refRecord(e.fileRef);
        memcpy(out + used, &inode, 8);
        out[used + 8] = type;
        out[used + 9] = static_cast<uint8_t>(len);
        memcpy(out + used + 10, name, len);
        used += 10 + len;
        count++;
        return true;
    }
    uint8_t* out;
    uint64_t cap;
    uint64_t used = 0;
    uint64_t count = 0;
    uint32_t skipped = 0;
    bool full = false;
};
}  // namespace

// Lists `dir` into the listing cache (listRecord/listData).
bool NtfsFS::listDirectory(NtfsNode* dir) {
    if (listRecord == dir->record && listData) return true;
    if (!loadIndex(dir)) return false;
    // A first guess from the index's size, grown when it was too small.
    uint64_t cap = dir->index->rootLength + dir->index->allocatedSize + 4096;
    if (cap > kMaxListBytes) cap = kMaxListBytes;
    // A listing reads every block: the whole allocation in runs of adjacent
    // clusters is a few disk commands instead of one seek per 4 KiB block
    // (Windows\WinSxS has ~700 of them, seconds on a hard disk).
    NtfsIndex* ix = dir->index;
    if (ix->allocatedSize && ix->allocatedSize <= kMaxBulkIndex && ix->runs.count) {
        ix->bulk = static_cast<uint8_t*>(kmalloc(ix->allocatedSize));
        if (ix->bulk && !readRuns(ix->runs, 0, ix->bulk, ix->allocatedSize, true)) {
            kfree(ix->bulk);
            ix->bulk = nullptr;
        }
    }
    struct DropBulk {
        NtfsIndex* ix;
        ~DropBulk() {
            if (ix->bulk) kfree(ix->bulk);
            ix->bulk = nullptr;
        }
    } dropBulk{ix};
    for (;;) {
        uint8_t* buffer = static_cast<uint8_t*>(kmalloc(cap));
        if (!buffer) return false;
        Lister lister(buffer, cap);
        dir->index->visited = 0;
        bool stop = false;
        const bool ok = walkNode(dir, dir->index->root + 16, dir->index->rootLength - 16, 0, lister, &stop);
        if (lister.full && cap < kMaxListBytes) {
            kfree(buffer);
            cap = cap * 2 > kMaxListBytes ? kMaxListBytes : cap * 2;
            continue;
        }
        if (!ok && !lister.full) {
            kfree(buffer);
            return false;
        }
        if (listData) kfree(listData);
        listData = buffer;
        listBytes = lister.used;
        listCount = lister.count;
        listRecord = dir->record;
        longNamesSkipped += lister.skipped;
        return true;
    }
}

// A lookup descends only where the name can be. Names equal but for case
// may sit on both sides of a node boundary (POSIX names "Readme" and
// "README"), so an entry that collates equal sends the search into its
// subnode and on to the next entry too.
struct NtfsFS::Search {
    const uint16_t* name;
    int length;
    uint64_t exact = 0;      // a name equal unit for unit
    uint64_t folded = 0;     // a Win32 name equal but for case
    uint32_t blocks = 0;
};

bool NtfsFS::searchBlock(NtfsNode* dir, uint64_t vcn, uint32_t depth, Search& s) {
    NtfsIndex* ix = dir->index;
    if (depth > kMaxDepth || ix->runs.count == 0) return false;
    const uint64_t maxBlocks = ix->allocatedSize / ix->blockSize + 1;
    if (++s.blocks > maxBlocks * 2 + 8) return false;
    if (!ix->levels[depth]) {
        ix->levels[depth] = static_cast<uint8_t*>(kmalloc(ix->blockSize));
        if (!ix->levels[depth]) return false;
    }
    uint8_t* block = ix->levels[depth];
    if (!readIndexBlock(dir, vcn, block)) return false;
    return searchNode(dir, block + 0x18, ix->blockSize - 0x18, depth, s);
}

bool NtfsFS::searchNode(NtfsNode* dir, const uint8_t* node, uint32_t avail, uint32_t depth, Search& s) {
    bool ok = true;
    const bool parsed = forEachIndexEntry(node, avail, [&](const IndexEntry& e) {
        if (e.flags & kEntryLast) {
            if ((e.flags & kEntrySubnode) && !searchBlock(dir, e.subnodeVcn, depth + 1, s)) ok = false;
            return false;
        }
        FileName f;
        if (!parseFileName(e.key, e.keyLength, &f)) {
            ok = false;
            return false;
        }
        const int c = collateNames(upcase, s.name, static_cast<uint32_t>(s.length), f.name, f.length);
        if (c < 0) {
            if ((e.flags & kEntrySubnode) && !searchBlock(dir, e.subnodeVcn, depth + 1, s)) ok = false;
            return false;   // every later entry is greater
        }
        if (c > 0) return true;
        if ((e.flags & kEntrySubnode) && !searchBlock(dir, e.subnodeVcn, depth + 1, s)) {
            ok = false;
            return false;
        }
        if (s.exact) return false;
        if (f.nameSpace != kNameDos && refRecord(e.fileRef) >= kFirstUserRecord) {
            if (namesEqualExact(s.name, static_cast<uint32_t>(s.length), f.name, f.length)) {
                s.exact = e.fileRef;
                return false;
            }
            if (f.nameSpace != kNamePosix && !s.folded) s.folded = e.fileRef;
        }
        return true;
    });
    return ok && parsed;
}

bool NtfsFS::searchDirectory(NtfsNode* dir, const uint16_t* name, int length, uint64_t* ref) {
    if (!loadIndex(dir)) return false;
    Search s;
    s.name = name;
    s.length = length;
    searchNode(dir, dir->index->root + 16, dir->index->rootLength - 16, 0, s);
    // (A damaged block on the way may hide the name: it is not found then.)
    const uint64_t found = s.exact ? s.exact : s.folded;
    if (!found) return false;
    *ref = found;
    return true;
}

// ---------------------------------------------------------------------------
// VNode ops
// ---------------------------------------------------------------------------

namespace {
NtfsNode* nodeOf(VNode* v) { return v ? static_cast<NtfsNode*>(v->getData()) : nullptr; }
NtfsFS* fsOf(VNode* v) { return static_cast<NtfsFS*>(v->getFS()); }
}  // namespace

int NtfsFS::nodeOpen(VNode* node, int flags) {
    (void)node;
    return (flags & 3) != 0 ? -30 : 0;   // EROFS: nothing opens for writing
}

int NtfsFS::nodeClose(VNode*) { return 0; }

int64_t NtfsFS::nodeRead(VNode* node, void* buffer, uint64_t size, uint64_t offset) {
    NtfsNode* n = nodeOf(node);
    if (!n || !buffer || n->isDir || n->isLink) return -1;
    return fsOf(node)->readData(n, static_cast<uint8_t*>(buffer), size, offset);
}

int NtfsFS::nodeStat(VNode* node, FileStats* stats) {
    NtfsNode* n = nodeOf(node);
    if (!n || !stats) return -1;
    *stats = {};
    if (n->isLink) {
        char target[256];
        const int64_t len = nodeReadlink(node, target, sizeof(target));
        stats->type = FileType::Symlink;
        stats->mode = 0777;
        stats->size = len > 0 ? static_cast<uint64_t>(len) : 0;
    } else if (n->isDir) {
        stats->type = FileType::Directory;
        stats->mode = 0755;
        stats->size = 4096;
    } else {
        stats->type = FileType::Regular;
        stats->mode = (n->fileAttrs & kFileReadOnly) ? 0444 : 0644;
        stats->size = n->hasData ? n->dataSize : 0;
    }
    stats->inode = n->record;
    stats->links = n->links;
    stats->atime = n->atime;
    stats->mtime = n->mtime;
    stats->ctime = n->ctime;
    stats->dev = reinterpret_cast<uint64_t>(node->getFS());
    return 0;
}

int NtfsFS::nodeReaddir(VNode* node, DirEntry* entries, uint64_t count, uint64_t* read) {
    NtfsNode* n = nodeOf(node);
    NtfsFS* fs = fsOf(node);
    if (!n || !entries || !read || !n->isDir || n->isLink) return -1;
    *read = 0;
    if (!fs->listDirectory(n)) return -1;
    uint64_t used = 0;
    for (int i = 0; i < 2 && used < count; ++i) {
        DirEntry& d = entries[used++];
        d.name[0] = '.';
        d.name[1] = i ? '.' : '\0';
        d.name[2] = '\0';
        d.inode = i ? n->parent : n->record;
        d.type = FileType::Directory;
    }
    for (uint64_t off = 0; off < fs->listBytes && used < count;) {
        const uint8_t* e = fs->listData + off;
        const uint32_t len = e[9];
        DirEntry& d = entries[used++];
        memcpy(&d.inode, e, 8);
        d.type = static_cast<FileType>(e[8]);
        memcpy(d.name, e + 10, len);
        d.name[len] = '\0';
        off += 10 + len;
    }
    *read = used;
    return 0;
}

VNode* NtfsFS::nodeLookup(VNode* node, const char* name) {
    NtfsNode* n = nodeOf(node);
    NtfsFS* fs = fsOf(node);
    if (!n || !name || !name[0] || !n->isDir || n->isLink) return nullptr;
    // "." and ".." are no index entries. The root's parent is the root, so a
    // relative link climbing above it stays on the volume.
    if (name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'))) {
        uint64_t record = n->record;
        if (name[1] == '.' && n->record != kRecordRoot) record = n->parent;
        if (record != kRecordRoot && record < kFirstUserRecord) return nullptr;
        return fs->makeVNode(record, 0);
    }
    uint16_t units[256];
    const int length = utf8ToUtf16(name, units, 255);
    if (length <= 0) return nullptr;
    uint64_t ref = 0;
    if (!fs->searchDirectory(n, units, length, &ref)) return nullptr;
    return fs->makeVNode(refRecord(ref), refSequence(ref));
}

int64_t NtfsFS::nodeReadlink(VNode* node, char* buffer, uint64_t size) {
    NtfsNode* n = nodeOf(node);
    if (!n || !buffer || !size || !n->isLink || !n->reparse) return -1;
    char target[512];
    int64_t len;
    if (n->reparseTag == kInterixSymlink) {
        len = fsOf(node)->interixTarget(n, target, sizeof(target));
    } else {
        len = reparseTarget(n->reparse, n->reparseLength, target, sizeof(target));
    }
    if (len < 0) return -1;
    const uint64_t copy = static_cast<uint64_t>(len) < size ? static_cast<uint64_t>(len) : size;
    memcpy(buffer, target, copy);
    return static_cast<int64_t>(copy);
}

// An Interix link's target. A relative one is used as it is; an absolute one
// meant the root of the volume where it was made (the Unix tree ntfs-3g or
// Services for Unix had mounted), never ours: it becomes a path climbing to
// the volume's root, so it is followed on the volume and nowhere else.
int64_t NtfsFS::interixTarget(NtfsNode* n, char* out, size_t size) {
    char raw[400];
    if (!utf16ToUtf8(n->reparse + kInterixHeader, (n->reparseLength - kInterixHeader) / 2, raw, sizeof(raw))) {
        return -1;
    }
    size_t o = 0;
    const char* rest = raw;
    if (raw[0] == '/') {
        uint32_t depth = 0;
        uint64_t record = n->parent;
        NtfsNode* walker = static_cast<NtfsNode*>(kmalloc(sizeof(NtfsNode)));
        if (!walker) return -1;
        while (record != kRecordRoot && depth < 64) {
            if (!loadNode(record, walker)) {
                kfree(walker);
                return -1;
            }
            record = walker->parent;
            freeNode(walker);
            depth++;
        }
        kfree(walker);
        if (record != kRecordRoot) return -1;
        for (uint32_t i = 0; i < depth; ++i) {
            if (o + 3 >= size) return -1;
            out[o++] = '.';
            out[o++] = '.';
            out[o++] = '/';
        }
        while (*rest == '/') rest++;
        if (!*rest) {
            if (o == 0) out[o++] = '.';
            else o--;   // "../.." for the root itself
        }
    }
    while (*rest) {
        if (o + 1 >= size) return -1;
        out[o++] = *rest++;
    }
    out[o] = '\0';
    return o ? static_cast<int64_t>(o) : -1;
}

// Free clusters: $Bitmap counted once, on the first statfs (a 464 GB volume
// has 15 MB of it), then kept, since nothing changes the volume meanwhile.
bool NtfsFS::countFreeClusters() {
    if (freeKnown) return true;
    VNode* v = makeVNode(kRecordBitmap, 0);
    if (!v) return false;
    NtfsNode* n = nodeOf(v);
    const uint64_t bytes = (boot.totalClusters + 7) / 8;
    constexpr uint64_t kChunk = 256 * 1024;
    uint8_t* chunk = static_cast<uint8_t*>(kmalloc(kChunk));
    bool ok = chunk && n->hasData && n->dataSize >= bytes;
    uint64_t used = 0;
    for (uint64_t off = 0; ok && off < bytes; off += kChunk) {
        const uint64_t take = bytes - off < kChunk ? bytes - off : kChunk;
        if (readData(n, chunk, take, off) != static_cast<int64_t>(take)) {
            ok = false;
            break;
        }
        for (uint64_t i = 0; i < take; ++i) {
            uint8_t b = chunk[i];
            if (off + i == bytes - 1 && (boot.totalClusters & 7)) {
                b &= static_cast<uint8_t>((1u << (boot.totalClusters & 7)) - 1);   // bits past the end
            }
            used += static_cast<uint64_t>(__builtin_popcount(b));
        }
    }
    if (chunk) kfree(chunk);
    releaseNode(v);
    if (ok) {
        freeClusters = used < boot.totalClusters ? boot.totalClusters - used : 0;
        freeKnown = true;
    }
    return ok;
}

int NtfsFS::nodeStatfs(VNode* node, FsStats* stats) {
    if (!node || !stats) return -1;
    NtfsFS* fs = fsOf(node);
    *stats = {};
    stats->blockSize = fs->boot.clusterSize;
    stats->totalBlocks = fs->boot.totalClusters;
    stats->freeBlocks = fs->countFreeClusters() ? fs->freeClusters : 0;
    stats->totalInodes = fs->mftRecords;
    stats->nameMax = 255;
    stats->fsType = 0x5346544E;   // "NTFS", Linux's NTFS_SB_MAGIC
    return 0;
}
