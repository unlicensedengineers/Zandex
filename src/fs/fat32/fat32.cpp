#include <fs/fat32/fat32.hpp>
#include <fs/ahci/ahci.hpp>
#include <graphics/console.hpp>
#include <memory/heap.hpp>
#include <common/string.hpp>
#include <time/time.hpp>

FAT32FS::FAT32FS(BlockDevice* device) : FileSystem("fat32"), device(device), rootNode(nullptr), fatStart(0), dataStart(0), clusterSize(0), rootDirCluster(0) {
    ops.open = nodeOpen;
    ops.close = nodeClose;
    ops.read = nodeRead;
    ops.write = nodeWrite;
    ops.stat = nodeStat;
    ops.readdir = nodeReaddir;
    ops.lookup = nodeLookup;
    ops.create = nodeCreate;
    ops.mkdir = nodeMkdir;
    ops.unlink = nodeUnlink;
    ops.rmdir = nodeRmdir;
    ops.truncate = nodeTruncate;
    ops.rename = nodeRename;
    ops.chmod = nodeChmod;
    ops.utime = nodeUtime;
    ops.statfs = nodeStatfs;
    ops.chown = nodeChown;
    ops.link = nullptr;
}

FAT32FS::~FAT32FS() {
    for (FatCacheSlot& slot : fatCache) {
        if (slot.data) kfree(slot.data);
    }
    if (rootNode) {
        FAT32Node* node = (FAT32Node*)rootNode->getData();
        if (node) kfree(node);
        delete rootNode;
    }
}

int FAT32FS::mount(const char* path) {
    if (!device) {
        Console::get().drawText("[FAT32] No block device\n");
        return -1;
    }
    
    uint8_t buffer[512];
    if (!device->read(0, buffer, 512)) {
        Console::get().drawText("[FAT32] Failed to read boot sector\n");
        return -1;
    }
    
    for (size_t i = 0; i < sizeof(FAT32BPB) && i < 512; i++) {
        ((uint8_t*)&bpb)[i] = buffer[i];
    }
    
    if (bpb.bytesPerSector == 0 || bpb.sectorsPerCluster == 0) {
        Console::get().drawText("[FAT32] Invalid BPB geometry\n");
        return -1;
    }
    if (bpb.fatSize32 == 0) {
        Console::get().drawText("[FAT32] Not a FAT32 volume\n");
        return -1;
    }
    
    fatStart = bpb.reservedSectors;
    dataStart = bpb.reservedSectors + (bpb.numFATs * bpb.fatSize32);
    clusterSize = bpb.bytesPerSector * bpb.sectorsPerCluster;
    rootDirCluster = bpb.rootCluster;

    Console::get().drawText("[FAT32] bytes/sector: ");
    Console::get().drawNumber(bpb.bytesPerSector);
    Console::get().drawText(", sectors/cluster: ");
    Console::get().drawNumber(bpb.sectorsPerCluster);
    Console::get().drawText(", root cluster: ");
    Console::get().drawNumber(rootDirCluster);
    Console::get().drawText("\n");
    
    FAT32Node* rootData = (FAT32Node*)kmalloc(sizeof(FAT32Node));
    if (!rootData) {
        Console::get().drawText("[FAT32] Failed to allocate root node data\n");
        return -1;
    }
    
    rootData->name[0] = '/';
    rootData->name[1] = '\0';
    rootData->cluster = rootDirCluster;
    rootData->size = 0;
    rootData->attr = FAT32_ATTR_DIRECTORY;
    rootData->isDirectory = true;
    rootData->parentCluster = 0;
    rootData->mtime = 0;
    
    rootNode = new VNode(this, rootDirCluster, FileType::Directory);
    if (!rootNode) {
        Console::get().drawText("[FAT32] Failed to allocate root vnode\n");
        kfree(rootData);
        return -1;
    }
    rootNode->setData(rootData);
    rootNode->ops = &ops;
    
    return 0;
}

int FAT32FS::unmount() {
    return 0;
}

bool FAT32FS::probe(BlockDevice* device) {
    uint8_t s[512];
    if (!device || !device->read(0, s, 512) || s[510] != 0x55 || s[511] != 0xAA) {
        return false;
    }
    if (s[0] != 0xEB && s[0] != 0xE9) {
        return false;
    }
    const uint16_t bytesPerSector = static_cast<uint16_t>(s[11] | (s[12] << 8));
    const uint8_t spc = s[13];
    const uint16_t reserved = static_cast<uint16_t>(s[14] | (s[15] << 8));
    const uint8_t fats = s[16];
    const uint16_t rootEntries = static_cast<uint16_t>(s[17] | (s[18] << 8));
    const uint16_t fat16Size = static_cast<uint16_t>(s[22] | (s[23] << 8));
    const uint32_t fat32Size = static_cast<uint32_t>(s[36] | (s[37] << 8) | (s[38] << 16) | (s[39] << 24));
    const uint32_t total = static_cast<uint32_t>(s[32] | (s[33] << 8) | (s[34] << 16) | (s[35] << 24));
    const bool sectorOk = bytesPerSector == 512 || bytesPerSector == 1024 || bytesPerSector == 2048 ||
                          bytesPerSector == 4096;
    const bool spcOk = spc != 0 && (spc & (spc - 1)) == 0;
    return sectorOk && spcOk && reserved != 0 && (fats == 1 || fats == 2) && rootEntries == 0 &&
           fat16Size == 0 && fat32Size != 0 && total > reserved + fats * fat32Size &&
           static_cast<uint64_t>(bytesPerSector) * spc <= 65536;
}

void FAT32FS::copyLabel(char* out, size_t size) {
    if (!size) return;
    out[0] = '\0';
    char label[12];
    bool found = false;
    void* buffer = clusterSize ? kmalloc(clusterSize) : nullptr;
    if (buffer && readCluster(rootDirCluster, buffer)) {
        const FAT32DirEntry* e = static_cast<const FAT32DirEntry*>(buffer);
        for (uint32_t i = 0; i < clusterSize / sizeof(FAT32DirEntry); ++i) {
            const uint8_t first = static_cast<uint8_t>(e[i].name[0]);
            if (first == 0) break;
            if (first == 0xE5 || e[i].attr == FAT32_ATTR_LONG_NAME) continue;
            if ((e[i].attr & (FAT32_ATTR_VOLUME_ID | FAT32_ATTR_DIRECTORY)) == FAT32_ATTR_VOLUME_ID) {
                memcpy(label, e[i].name, 11);
                found = true;
                break;
            }
        }
    }
    if (buffer) kfree(buffer);
    if (!found) {
        memcpy(label, bpb.volumeLabel, 11);
        if (memcmp(label, "NO NAME    ", 11) == 0) return;
    }
    label[11] = '\0';
    int n = 11;
    while (n > 0 && (label[n - 1] == ' ' || label[n - 1] == '\0')) n--;
    size_t k = 0;
    for (int i = 0; i < n && k + 1 < size; ++i) {
        const uint8_t c = static_cast<uint8_t>(label[i]);
        if (c >= 0x20 && c < 0x7F) out[k++] = static_cast<char>(c);   // an OEM code page beyond ASCII: dropped
    }
    out[k] = '\0';
}

VNode* FAT32FS::getRoot() {
    return rootNode;
}

// Each lookup or create makes a VNode and a FAT32Node (createNodeFromEntry)
// that only it uses: free both once the VFS lets go of it, as ext4 does.
void FAT32FS::releaseNode(VNode* node) {
    if (!node || node == rootNode) {
        return;
    }
    if (node->getData()) {
        kfree(node->getData());
    }
    delete node;
}

uint64_t FAT32FS::clusterToSector(uint32_t cluster) {
    return dataStart + (cluster - 2) * bpb.sectorsPerCluster;
}

bool FAT32FS::readSector(uint64_t sector, void* buffer) {
    return readSectors(sector, 1, buffer);
}

bool FAT32FS::writeSector(uint64_t sector, const void* buffer) {
    return writeSectors(sector, 1, buffer);
}

// One device call, so one disk command per 64 KiB (the AHCI bounce buffer)
// instead of one per sector.
bool FAT32FS::readSectors(uint64_t sector, uint32_t count, void* buffer) {
    return device->read(sector * bpb.bytesPerSector, buffer, (uint64_t)count * bpb.bytesPerSector);
}

bool FAT32FS::writeSectors(uint64_t sector, uint32_t count, const void* buffer) {
    // Every write of the driver ends here: a read-only mount never writes.
    if (readOnly) return false;
    return device->write(sector * bpb.bytesPerSector, buffer, (uint64_t)count * bpb.bytesPerSector);
}

// Data clusters on the volume; valid cluster numbers are 2 .. count + 1.
uint32_t FAT32FS::clusterCount() const {
    return (bpb.totalSectors32 - dataStart) / bpb.sectorsPerCluster;
}

bool FAT32FS::readCluster(uint32_t cluster, void* buffer) {
    if (cluster < 2 || cluster >= FAT32_EOC) return false;
    return readSectors(clusterToSector(cluster), bpb.sectorsPerCluster, buffer);
}

bool FAT32FS::writeCluster(uint32_t cluster, const void* buffer) {
    if (cluster < 2 || cluster >= FAT32_EOC) return false;
    return writeSectors(clusterToSector(cluster), bpb.sectorsPerCluster, buffer);
}

// The cached copy of one sector of the first FAT, read on a miss into the
// least recently used slot. Writes go through it to every FAT copy at once
// (writeFATEntry), so it never differs from the disk. Only this driver
// writes the FAT while the volume is mounted (format refuses then), and all
// of it runs under the storage lock.
uint8_t* FAT32FS::fatSectorFor(uint32_t sector) {
    FatCacheSlot* victim = &fatCache[0];
    for (FatCacheSlot& slot : fatCache) {
        if (slot.valid && slot.sector == sector) {
            slot.lastUse = ++fatCacheClock;
            return slot.data;
        }
        if (!slot.valid) {
            if (victim->valid) victim = &slot;
        } else if (victim->valid && slot.lastUse < victim->lastUse) {
            victim = &slot;
        }
    }
    if (!victim->data) {
        victim->data = (uint8_t*)kmalloc(bpb.bytesPerSector);
        if (!victim->data) return nullptr;
    }
    victim->valid = false;
    if (!readSector(sector, victim->data)) return nullptr;
    victim->sector = sector;
    victim->valid = true;
    victim->lastUse = ++fatCacheClock;
    return victim->data;
}

bool FAT32FS::readFATEntry(uint32_t cluster, uint32_t* value) {
    if (!value) return false;

    uint32_t fatOffset = cluster * 4;
    uint32_t fatSector = fatStart + (fatOffset / bpb.bytesPerSector);
    uint32_t entryOffset = fatOffset % bpb.bytesPerSector;

    const uint8_t* data = fatSectorFor(fatSector);
    if (!data) return false;
    *value = *(const uint32_t*)(data + entryOffset) & 0x0FFFFFFF;
    return true;
}

// Sets the entry in the cached sector and writes that sector to each FAT
// copy (they mirror each other), two commands for two FATs where reading and
// rewriting each copy took four.
// The FSInfo sector's free-cluster count goes stale with the first change of
// the FAT: it is set to "unknown" (0xFFFFFFFF) once, which the FAT spec allows
// and Windows and fsck.fat recount, rather than kept up to date.
void FAT32FS::forgetFreeCount() {
    if (freeCountForgotten || bpb.fsInfo == 0 || bpb.fsInfo == 0xFFFF) return;
    freeCountForgotten = true;
    uint8_t* sector = (uint8_t*)kmalloc(bpb.bytesPerSector);
    if (!sector) return;
    auto rd32 = [](const uint8_t* q) { return (uint32_t)q[0] | ((uint32_t)q[1] << 8) | ((uint32_t)q[2] << 16) | ((uint32_t)q[3] << 24); };
    if (readSector(bpb.fsInfo, sector) && rd32(sector) == 0x41615252u && rd32(sector + 484) == 0x61417272u &&
        rd32(sector + 488) != 0xFFFFFFFFu) {
        sector[488] = sector[489] = sector[490] = sector[491] = 0xFF;
        writeSector(bpb.fsInfo, sector);
    }
    kfree(sector);
}

bool FAT32FS::writeFATEntry(uint32_t cluster, uint32_t value) {
    forgetFreeCount();
    uint32_t fatOffset = cluster * 4;
    uint32_t fatSector = fatStart + (fatOffset / bpb.bytesPerSector);
    uint32_t entryOffset = fatOffset % bpb.bytesPerSector;

    uint8_t* data = fatSectorFor(fatSector);
    if (!data) return false;
    uint32_t* entry = (uint32_t*)(data + entryOffset);
    *entry = (*entry & 0xF0000000) | (value & 0x0FFFFFFF);

    bool result = true;
    for (uint32_t copy = 0; copy < bpb.numFATs; ++copy) {
        if (!writeSector(fatSector + (uint64_t)copy * bpb.fatSize32, data)) {
            result = copy != 0;   // the first FAT is the one read back
            if (copy == 0) {
                // The disk may not hold what the cache now says: drop it.
                for (FatCacheSlot& slot : fatCache) {
                    if (slot.valid && slot.sector == fatSector) slot.valid = false;
                }
            }
            break;
        }
    }
    return result;
}

uint32_t FAT32FS::getNextCluster(uint32_t cluster) {
    uint32_t value;
    if (!readFATEntry(cluster, &value)) {
        return FAT32_EOC;
    }
    return value;
}

bool FAT32FS::setNextCluster(uint32_t cluster, uint32_t value) {
    return writeFATEntry(cluster, value);
}

// The next free cluster from where the last search ended, wrapping around
// once (the FSInfo sector's "next free" hint, kept in memory). Scanning from
// cluster 2 every time read past every used cluster on each allocation.
uint32_t FAT32FS::allocateCluster() {
    const uint32_t total = clusterCount();
    if (total == 0) return 0;
    uint32_t start = nextFreeHint;
    if (start < 2 || start >= total + 2) start = 2;

    for (uint32_t n = 0; n < total; n++) {
        const uint32_t i = 2 + (start - 2 + n) % total;
        uint32_t value;
        if (readFATEntry(i, &value) && value == FAT32_FREE) {
            if (writeFATEntry(i, FAT32_EOC)) {
                nextFreeHint = i + 1;
                return i;
            }
        }
    }

    return 0;
}

bool FAT32FS::freeClusterChain(uint32_t startCluster) {
    uint32_t cluster = startCluster;
    
    while (cluster >= 2 && cluster < FAT32_EOC) {
        uint32_t next = getNextCluster(cluster);
        if (!writeFATEntry(cluster, FAT32_FREE)) {
            return false;
        }
        cluster = next;
    }
    
    return true;
}

// Update a file's directory entry on disk: its size and first-cluster fields.
// Used after writes/truncates so the on-disk metadata stays consistent.
static void fatNow(uint16_t* date, uint16_t* time);

// Seconds since 1970 of a FAT date and time (0 for none).
static uint64_t fatToUnix(uint16_t date, uint16_t time) {
    if (date == 0) return 0;
    int64_t y = 1980 + (date >> 9);
    const uint32_t m = (date >> 5) & 15, d = date & 31;
    if (m < 1 || m > 12 || d < 1) return 0;
    // Days from civil (Howard Hinnant's algorithm).
    y -= m <= 2;
    const int64_t era = y / 400;
    const uint32_t yoe = static_cast<uint32_t>(y - era * 400);
    const uint32_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const int64_t days = era * 146097 + static_cast<int64_t>(doe) - 719468;
    const uint64_t secs = static_cast<uint64_t>((time >> 11) * 3600 + ((time >> 5) & 63) * 60 + (time & 31) * 2);
    return static_cast<uint64_t>(days) * 86400 + secs;
}

bool FAT32FS::updateDirEntry(uint32_t parentCluster, const char* name, uint32_t newSize, uint32_t firstCluster) {
    FAT32DirEntry entry;
    uint32_t entryCluster = 0;
    uint32_t entryOffset = 0;
    if (!findEntry(parentCluster, name, &entry, &entryCluster, &entryOffset)) {
        return false;
    }
    const uint32_t oldCluster = ((uint32_t)entry.fstClusHI << 16) | entry.fstClusLO;
    uint16_t date = 0, time = 0;
    fatNow(&date, &time);
    if (entry.fileSize == newSize && oldCluster == firstCluster && entry.wrtDate == date && entry.wrtTime == time) {
        return true;   // nothing new to record (FAT keeps the time in 2 s steps)
    }

    // Only the sector that holds the entry is rewritten, not its cluster.
    uint8_t* buffer = (uint8_t*)kmalloc(bpb.bytesPerSector);
    if (!buffer) return false;
    const uint64_t sector = clusterToSector(entryCluster) + entryOffset / bpb.bytesPerSector;
    if (!readSector(sector, buffer)) {
        kfree(buffer);
        return false;
    }

    FAT32DirEntry* e = (FAT32DirEntry*)(buffer + entryOffset % bpb.bytesPerSector);
    e->fileSize = newSize;
    e->wrtDate = date;
    e->wrtTime = time;
    e->lstAccDate = date;
    e->fstClusHI = (firstCluster >> 16) & 0xFFFF;
    e->fstClusLO = firstCluster & 0xFFFF;

    bool result = writeSector(sector, buffer);
    kfree(buffer);
    return result;
}

void FAT32FS::shortNameFromLong(const char* longName, char* shortName) {
    for (int i = 0; i < 11; i++) {
        shortName[i] = ' ';
    }
    
    int nameLen = 0;
    while (longName[nameLen] && longName[nameLen] != '.') nameLen++;
    
    int extLen = 0;
    if (longName[nameLen] == '.') {
        int extStart = nameLen + 1;
        while (longName[extStart + extLen]) extLen++;
    }
    
    for (int i = 0; i < 8 && i < nameLen; i++) {
        char c = longName[i];
        if (c >= 'a' && c <= 'z') c -= 32;
        shortName[i] = c;
    }
    
    if (extLen > 0) {
        for (int i = 0; i < 3 && i < extLen; i++) {
            char c = longName[nameLen + 1 + i];
            if (c >= 'a' && c <= 'z') c -= 32;
            shortName[8 + i] = c;
        }
    }
}

uint8_t FAT32FS::lfnChecksum(const char* shortName) {
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++) {
        sum = ((sum & 1) << 7) + (sum >> 1) + shortName[i];
    }
    return sum;
}

FAT32Node* FAT32FS::createNodeFromEntry(FAT32DirEntry* entry, const char* longName) {
    FAT32Node* node = (FAT32Node*)kmalloc(sizeof(FAT32Node));
    if (!node) return nullptr;
    
    if (longName && longName[0]) {
        int i = 0;
        while (longName[i] && i < 255) {
            node->name[i] = longName[i];
            i++;
        }
        node->name[i] = '\0';
    } else {
        int nameLen = 0;
        for (int i = 0; i < 8 && entry->name[i] != ' '; i++) {
            char c = entry->name[i];
            if (c >= 'A' && c <= 'Z') c += 32;
            node->name[nameLen++] = c;
        }
        
        if (entry->name[8] != ' ') {
            node->name[nameLen++] = '.';
            for (int i = 8; i < 11 && entry->name[i] != ' '; i++) {
                char c = entry->name[i];
                if (c >= 'A' && c <= 'Z') c += 32;
                node->name[nameLen++] = c;
            }
        }
        node->name[nameLen] = '\0';
    }
    
    node->cluster = ((uint32_t)entry->fstClusHI << 16) | entry->fstClusLO;
    node->size = entry->fileSize;
    node->attr = entry->attr;
    node->isDirectory = (entry->attr & FAT32_ATTR_DIRECTORY) != 0;
    node->parentCluster = 0;
    node->mtime = fatToUnix(entry->wrtDate, entry->wrtTime);
    
    return node;
}

// A long name from its LFN entries. They come last part first (the one with
// bit 0x40 holds the end) and each carries 13 UTF-16 units at its order's
// slot; the short entry after them ends the name, which counts only when its
// checksum matches (else the entries belonged to a name since replaced).
// The units become UTF-8 (surrogate pairs too): Windows writes any Unicode.
struct LfnName {
    static constexpr int kMaxParts = 20;   // 260 units, more than 255
    uint16_t units[kMaxParts * 13];
    int length = -1;                       // -1: no name being collected
    int expect = 0;                        // the order of the next entry
    uint8_t checksum = 0;

    void reset() { length = -1; expect = 0; }

    void add(const uint8_t* raw) {
        const int order = raw[0] & 0x1F;
        if (order < 1 || order > kMaxParts) { reset(); return; }
        if (raw[0] & 0x40) {
            length = order * 13;
            checksum = raw[13];
        } else if (length < 0 || order != expect || raw[13] != checksum) {
            reset();
            return;
        }
        expect = order - 1;
        static const uint8_t kOffsets[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
        for (int k = 0; k < 13; ++k) {
            const uint16_t u = static_cast<uint16_t>(raw[kOffsets[k]] | (raw[kOffsets[k] + 1] << 8));
            const int at = (order - 1) * 13 + k;
            units[at] = u;
            if (u == 0 && (raw[0] & 0x40) && at < length) {
                length = at;
            }
        }
    }

    // The name for the short entry `raw`, or "" when there is none.
    void finish(const uint8_t* raw, char* out, size_t size) {
        out[0] = '\0';
        if (length <= 0 || expect != 0) { reset(); return; }
        uint8_t sum = 0;
        for (int i = 0; i < 11; ++i) sum = static_cast<uint8_t>(((sum & 1) << 7) + (sum >> 1) + raw[i]);
        if (sum != checksum) { reset(); return; }
        size_t n = 0;
        for (int i = 0; i < length; ++i) {
            uint32_t cp = units[i];
            if (cp == 0 || cp == 0xFFFF) break;
            if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < length && units[i + 1] >= 0xDC00 && units[i + 1] < 0xE000) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (units[i + 1] - 0xDC00);
                ++i;
            } else if (cp >= 0xD800 && cp < 0xE000) {
                cp = 0xFFFD;   // a lone surrogate
            }
            uint8_t b[4];
            size_t k = 0;
            if (cp < 0x80) { b[k++] = static_cast<uint8_t>(cp); }
            else if (cp < 0x800) { b[k++] = static_cast<uint8_t>(0xC0 | (cp >> 6)); b[k++] = static_cast<uint8_t>(0x80 | (cp & 0x3F)); }
            else if (cp < 0x10000) { b[k++] = static_cast<uint8_t>(0xE0 | (cp >> 12)); b[k++] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F)); b[k++] = static_cast<uint8_t>(0x80 | (cp & 0x3F)); }
            else { b[k++] = static_cast<uint8_t>(0xF0 | (cp >> 18)); b[k++] = static_cast<uint8_t>(0x80 | ((cp >> 12) & 0x3F)); b[k++] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F)); b[k++] = static_cast<uint8_t>(0x80 | (cp & 0x3F)); }
            if (n + k + 1 > size) break;
            for (size_t j = 0; j < k; ++j) out[n++] = static_cast<char>(b[j]);
        }
        out[n] = '\0';
        reset();
    }
};

// FAT names are case-insensitive (ASCII): "/GLA.TXT" and "/gla.txt" are one file.
static bool fatNameEquals(const char* a, const char* b) {
    for (;; ++a, ++b) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return false;
        if (x == 0) return true;
    }
}

bool FAT32FS::findEntry(uint32_t dirCluster, const char* name, FAT32DirEntry* entry, uint32_t* entryCluster, uint32_t* entryOffset) {
    uint32_t cluster = dirCluster;
    char longName[256] = {0};
    LfnName lfn;
    uint32_t clustersLeft = clusterCount() + 1;   // a looping chain ends too
    
    while (cluster >= 2 && cluster < FAT32_EOC && clustersLeft-- > 0) {
        void* buffer = kmalloc(clusterSize);
        if (!buffer) return false;
        
        if (!readCluster(cluster, buffer)) {
            kfree(buffer);
            return false;
        }
        
        FAT32DirEntry* entries = (FAT32DirEntry*)buffer;
        uint32_t entriesPerCluster = clusterSize / sizeof(FAT32DirEntry);
        
        bool clusterEnded = false;
        for (uint32_t i = 0; i < entriesPerCluster; i++) {
            if (entries[i].name[0] == 0x00) {
                // The end of this cluster's entries; a later cluster of the
                // directory may still hold some (written before createEntry
                // marked the slots it skipped).
                clusterEnded = true;
                break;
            }
            
            if (static_cast<uint8_t>(entries[i].name[0]) == 0xE5) {
                lfn.reset();
                continue;
            }

            if (entries[i].attr == FAT32_ATTR_LONG_NAME) {
                lfn.add(reinterpret_cast<const uint8_t*>(&entries[i]));
                continue;
            }

            if (entries[i].attr & FAT32_ATTR_VOLUME_ID) {
                lfn.reset();
                continue;
            }
            lfn.finish(reinterpret_cast<const uint8_t*>(&entries[i]), longName, sizeof(longName));

            bool match = false;
            if (longName[0]) {
                match = fatNameEquals(name, longName);
            } else {
                char shortName[256];
                int nameLen = 0;
                for (int j = 0; j < 8 && entries[i].name[j] != ' '; j++) {
                    char c = entries[i].name[j];
                    if (c >= 'A' && c <= 'Z') c += 32;
                    shortName[nameLen++] = c;
                }
                if (entries[i].name[8] != ' ') {
                    shortName[nameLen++] = '.';
                    for (int j = 8; j < 11 && entries[i].name[j] != ' '; j++) {
                        char c = entries[i].name[j];
                        if (c >= 'A' && c <= 'Z') c += 32;
                        shortName[nameLen++] = c;
                    }
                }
                shortName[nameLen] = '\0';
                
                match = fatNameEquals(name, shortName);
            }
            
            if (match) {
                for (int j = 0; j < 32; j++) {
                    ((uint8_t*)entry)[j] = ((uint8_t*)&entries[i])[j];
                }
                if (entryCluster) *entryCluster = cluster;
                if (entryOffset) *entryOffset = i * sizeof(FAT32DirEntry);
                kfree(buffer);
                return true;
            }
            
            longName[0] = '\0';
        }
        (void)clusterEnded;
        lfn.reset();
        kfree(buffer);
        cluster = getNextCluster(cluster);
    }
    
    return false;
}

// Punctuation short names allow.
static bool isShortSymbol(char c) {
    const char* allowed = "!#$%&'()-@^_`{}~";
    for (const char* p = allowed; *p; ++p) {
        if (*p == c) return true;
    }
    return false;
}

// The 8.3 form of `name` when it is one already: a base of 1-8 and an
// extension of 0-3 of the characters short names allow, one dot at most,
// each part in one case. Lower case is kept as Windows keeps it, in ntRes
// (0x08 the base, 0x10 the extension), so "kernel.efi" needs no long name.
static bool exactShortName(const char* name, char shortName[11], uint8_t* ntRes) {
    for (int i = 0; i < 11; ++i) shortName[i] = ' ';
    *ntRes = 0;
    if (!name[0] || name[0] == '.') return false;
    const char* dot = nullptr;
    size_t length = 0;
    for (const char* p = name; *p; ++p, ++length) {
        if (*p == '.') {
            if (dot) return false;
            dot = p;
        }
    }
    const size_t baseLength = dot ? static_cast<size_t>(dot - name) : length;
    const size_t extLength = dot ? length - baseLength - 1 : 0;
    if (baseLength < 1 || baseLength > 8 || extLength > 3 || (dot && extLength == 0)) return false;
    auto part = [&](const char* s, size_t n, int at, uint8_t lowerBit) -> bool {
        bool lower = false, upper = false;
        for (size_t i = 0; i < n; ++i) {
            char c = s[i];
            if (c >= 'a' && c <= 'z') {
                lower = true;
                c = static_cast<char>(c - 32);
            } else if (c >= 'A' && c <= 'Z') {
                upper = true;
            } else if (!((c >= '0' && c <= '9') || isShortSymbol(c))) {
                return false;
            }
            shortName[at + i] = c;
        }
        if (lower && upper) return false;
        if (lower) *ntRes |= lowerBit;
        return true;
    };
    return part(name, baseLength, 0, 0x08) && (!dot || part(dot + 1, extLength, 8, 0x10));
}

// A short name's character from a long name's: upper case, or '_' for what
// short names cannot hold.
static char shortChar(unsigned char c) {
    if (c >= 'a' && c <= 'z') return static_cast<char>(c - 32);
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c < 0x80 && c && isShortSymbol(c))) {
        return static_cast<char>(c);
    }
    return '_';
}

// A long name as UTF-16 units (UTF-8 in; four-byte sequences become pairs).
// Returns the count, or -1 when it is longer than 255 units.
static int utf16Units(const char* name, uint16_t* out, int capacity) {
    int n = 0;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(name);
    while (*p) {
        uint32_t cp = *p++;
        int more = 0;
        if (cp >= 0xF0) { cp &= 0x07; more = 3; }
        else if (cp >= 0xE0) { cp &= 0x0F; more = 2; }
        else if (cp >= 0xC0) { cp &= 0x1F; more = 1; }
        else if (cp >= 0x80) { cp = 0xFFFD; }
        for (; more > 0 && (*p & 0xC0) == 0x80; --more) cp = (cp << 6) | (*p++ & 0x3F);
        if (more > 0) cp = 0xFFFD;
        if (cp >= 0x10000) {
            if (n + 2 > capacity) return -1;
            cp -= 0x10000;
            out[n++] = static_cast<uint16_t>(0xD800 + (cp >> 10));
            out[n++] = static_cast<uint16_t>(0xDC00 + (cp & 0x3FF));
        } else {
            if (n + 1 > capacity) return -1;
            out[n++] = static_cast<uint16_t>(cp);
        }
    }
    return n;
}

// The FAT date and time of now (local time is UTC here).
static void fatNow(uint16_t* date, uint16_t* time) {
    uint64_t seconds = time_get_unix_ns() / 1000000000ULL;
    if (seconds < 315532800ULL) seconds = 315532800ULL;   // FAT starts in 1980
    uint64_t days = seconds / 86400;
    const uint32_t rest = static_cast<uint32_t>(seconds % 86400);
    // Civil from days (Howard Hinnant's algorithm).
    days += 719468;
    const uint64_t era = days / 146097;
    const uint32_t doe = static_cast<uint32_t>(days - era * 146097);
    const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const uint32_t mp = (5 * doy + 2) / 153;
    const uint32_t day = doy - (153 * mp + 2) / 5 + 1;
    const uint32_t month = mp < 10 ? mp + 3 : mp - 9;
    const uint32_t year = static_cast<uint32_t>(yoe + era * 400) + (month <= 2 ? 1 : 0);
    *date = static_cast<uint16_t>(((year - 1980) << 9) | (month << 5) | day);
    *time = static_cast<uint16_t>(((rest / 3600) << 11) | (((rest / 60) % 60) << 5) | ((rest % 60) / 2));
}

bool FAT32FS::shortNameTaken(uint32_t dirCluster, const char* shortName) {
    uint32_t cluster = dirCluster;
    uint32_t clustersLeft = clusterCount() + 1;
    uint8_t* buffer = static_cast<uint8_t*>(kmalloc(clusterSize));
    if (!buffer) return true;
    bool taken = false;
    bool done = false;
    while (!done && cluster >= 2 && cluster < FAT32_EOC && clustersLeft-- > 0) {
        if (!readCluster(cluster, buffer)) {
            taken = true;
            break;
        }
        FAT32DirEntry* entries = reinterpret_cast<FAT32DirEntry*>(buffer);
        const uint32_t count = clusterSize / sizeof(FAT32DirEntry);
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t first = static_cast<uint8_t>(entries[i].name[0]);
            if (first == 0x00) {
                break;   // this cluster's end; later clusters are looked at too
            }
            if (first == 0xE5 || entries[i].attr == FAT32_ATTR_LONG_NAME) continue;
            if (memcmp(entries[i].name, shortName, 11) == 0) {
                taken = true;
                done = true;
                break;
            }
        }
        cluster = getNextCluster(cluster);
    }
    kfree(buffer);
    return taken;
}

// A new directory entry for `name`: the short entry alone when the name is
// 8.3, else long-name entries before it (13 UTF-16 units each, the last part
// first, flagged 0x40) and a unique short alias (BASIS~N.EXT), as Windows
// writes them. The entries are consecutive within one cluster of the
// directory; a new cluster is added when none has room.
bool FAT32FS::createEntry(uint32_t dirCluster, const char* name, uint8_t attr, uint32_t cluster, FAT32DirEntry* entry) {
    char shortName[11];
    uint8_t ntRes = 0;
    uint16_t units[260];
    int unitCount = 0;
    int lfnCount = 0;
    if (!exactShortName(name, shortName, &ntRes)) {
        unitCount = utf16Units(name, units, 255);
        if (unitCount <= 0) return false;
        lfnCount = (unitCount + 12) / 13;
        // The basis: the name's characters before its last dot (spaces and
        // dots dropped) and up to three after it.
        const char* lastDot = nullptr;
        for (const char* p = name + 1; *p; ++p) {
            if (*p == '.') lastDot = p;
        }
        char base[8];
        int baseLength = 0;
        for (const char* p = name; *p && p != lastDot && baseLength < 8; ++p) {
            if (*p == ' ' || *p == '.') continue;
            if ((*p & 0xC0) == 0x80) continue;   // UTF-8 continuation: one '_' per character
            base[baseLength++] = shortChar(static_cast<unsigned char>(*p));
        }
        if (baseLength == 0) base[baseLength++] = '_';
        for (int i = 0; i < 11; ++i) shortName[i] = ' ';
        int extLength = 0;
        for (const char* p = lastDot ? lastDot + 1 : ""; *p && extLength < 3; ++p) {
            if (*p == ' ' || (*p & 0xC0) == 0x80) continue;
            shortName[8 + extLength++] = shortChar(static_cast<unsigned char>(*p));
        }
        bool found = false;
        for (uint32_t n = 1; n < 1000000 && !found; ++n) {
            char tail[8];
            int tailLength = 0;
            char digits[7];
            int d = 0;
            for (uint32_t v = n; v; v /= 10) digits[d++] = static_cast<char>('0' + v % 10);
            tail[tailLength++] = '~';
            while (d > 0) tail[tailLength++] = digits[--d];
            const int keep = baseLength < 8 - tailLength ? baseLength : 8 - tailLength;
            for (int i = 0; i < 8; ++i) shortName[i] = ' ';
            for (int i = 0; i < keep; ++i) shortName[i] = base[i];
            for (int i = 0; i < tailLength; ++i) shortName[keep + i] = tail[i];
            found = !shortNameTaken(dirCluster, shortName);
        }
        if (!found) return false;
    }
    if (static_cast<uint8_t>(shortName[0]) == 0xE5) shortName[0] = 0x05;

    FAT32DirEntry shortEntry = {};
    memcpy(shortEntry.name, shortName, 11);
    shortEntry.attr = attr;
    shortEntry.ntRes = ntRes;
    uint16_t date = 0, time = 0;
    fatNow(&date, &time);
    shortEntry.crtDate = date;
    shortEntry.crtTime = time;
    shortEntry.lstAccDate = date;
    shortEntry.wrtDate = date;
    shortEntry.wrtTime = time;
    shortEntry.fstClusHI = (cluster >> 16) & 0xFFFF;
    shortEntry.fstClusLO = cluster & 0xFFFF;
    shortEntry.fileSize = 0;
    const uint8_t checksum = lfnChecksum(shortName);
    const uint32_t total = static_cast<uint32_t>(lfnCount) + 1;
    const uint32_t entriesPerCluster = clusterSize / sizeof(FAT32DirEntry);
    if (total > entriesPerCluster) return false;

    auto fill = [&](FAT32DirEntry* slots) {
        for (int k = 0; k < lfnCount; ++k) {
            // Slot k holds part (lfnCount - k): the last part comes first.
            const int order = lfnCount - k;
            uint8_t* raw = reinterpret_cast<uint8_t*>(&slots[k]);
            memset(raw, 0, 32);
            raw[0] = static_cast<uint8_t>(order | (order == lfnCount ? 0x40 : 0));
            raw[11] = FAT32_ATTR_LONG_NAME;
            raw[13] = checksum;
            static const uint8_t kOffsets[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
            for (int u = 0; u < 13; ++u) {
                const int at = (order - 1) * 13 + u;
                const uint16_t value = at < unitCount ? units[at] : (at == unitCount ? 0x0000 : 0xFFFF);
                raw[kOffsets[u]] = static_cast<uint8_t>(value);
                raw[kOffsets[u] + 1] = static_cast<uint8_t>(value >> 8);
            }
        }
        slots[lfnCount] = shortEntry;
        if (entry) *entry = shortEntry;
    };

    uint8_t* buffer = static_cast<uint8_t*>(kmalloc(clusterSize));
    if (!buffer) return false;
    uint32_t currentCluster = dirCluster;
    uint32_t lastCluster = dirCluster;
    uint32_t clustersLeft = clusterCount() + 1;
    while (currentCluster >= 2 && currentCluster < FAT32_EOC && clustersLeft-- > 0) {
        if (!readCluster(currentCluster, buffer)) {
            kfree(buffer);
            return false;
        }
        FAT32DirEntry* entries = reinterpret_cast<FAT32DirEntry*>(buffer);
        uint32_t run = 0;
        for (uint32_t i = 0; i < entriesPerCluster; ++i) {
            const uint8_t first = static_cast<uint8_t>(entries[i].name[0]);
            run = (first == 0x00 || first == 0xE5) ? run + 1 : 0;
            if (run == total) {
                fill(&entries[i + 1 - total]);
                const bool result = writeCluster(currentCluster, buffer);
                kfree(buffer);
                return result;
            }
        }
        // The entry goes into a later cluster: this one's free slots must
        // not end the directory (0x00) before it, or listings stop here and
        // never see it. They become deleted slots (0xE5) instead.
        {
            bool marked = false;
            for (uint32_t i = 0; i < entriesPerCluster; ++i) {
                if (entries[i].name[0] == 0x00) {
                    entries[i].name[0] = static_cast<char>(0xE5);
                    marked = true;
                }
            }
            if (marked && !writeCluster(currentCluster, buffer)) {
                kfree(buffer);
                return false;
            }
        }
        lastCluster = currentCluster;
        currentCluster = getNextCluster(currentCluster);
    }

    const uint32_t newCluster = allocateCluster();
    if (newCluster == 0) {
        kfree(buffer);
        return false;
    }
    memset(buffer, 0, clusterSize);
    fill(reinterpret_cast<FAT32DirEntry*>(buffer));
    // The cluster's entries first, then the chain that makes it part of the
    // directory: a reader never sees a cluster of old bytes as entries.
    bool result = writeCluster(newCluster, buffer) && setNextCluster(lastCluster, newCluster);
    kfree(buffer);
    return result;
}

// Removes `name`'s entry and the long-name entries before it (also when they
// started in the directory's previous cluster).
bool FAT32FS::deleteEntry(uint32_t dirCluster, const char* name) {
    uint32_t cluster = dirCluster;
    uint32_t previousCluster = 0;
    uint32_t clustersLeft = clusterCount() + 1;
    LfnName lfn;
    char longName[256];
    // Where the long-name entries being collected began.
    uint32_t runCluster = 0;
    uint32_t runIndex = 0;
    uint8_t* buffer = static_cast<uint8_t*>(kmalloc(clusterSize));
    if (!buffer) return false;
    const uint32_t entriesPerCluster = clusterSize / sizeof(FAT32DirEntry);
    while (cluster >= 2 && cluster < FAT32_EOC && clustersLeft-- > 0) {
        if (!readCluster(cluster, buffer)) break;
        FAT32DirEntry* entries = reinterpret_cast<FAT32DirEntry*>(buffer);
        for (uint32_t i = 0; i < entriesPerCluster; ++i) {
            const uint8_t first = static_cast<uint8_t>(entries[i].name[0]);
            if (first == 0x00) {
                break;   // this cluster's end (see findEntry)
            }
            if (first == 0xE5) {
                lfn.reset();
                continue;
            }
            if (entries[i].attr == FAT32_ATTR_LONG_NAME) {
                if (first & 0x40) {
                    runCluster = cluster;
                    runIndex = i;
                }
                lfn.add(reinterpret_cast<const uint8_t*>(&entries[i]));
                continue;
            }
            if (entries[i].attr & FAT32_ATTR_VOLUME_ID) {
                lfn.reset();
                continue;
            }
            const bool hadLong = lfn.length > 0 && lfn.expect == 0;
            lfn.finish(reinterpret_cast<const uint8_t*>(&entries[i]), longName, sizeof(longName));
            bool match = longName[0] && fatNameEquals(name, longName);
            if (!match) {
                char shortName[13];
                int n = 0;
                for (int j = 0; j < 8 && entries[i].name[j] != ' '; j++) shortName[n++] = entries[i].name[j];
                if (entries[i].name[8] != ' ') {
                    shortName[n++] = '.';
                    for (int j = 8; j < 11 && entries[i].name[j] != ' '; j++) shortName[n++] = entries[i].name[j];
                }
                shortName[n] = '\0';
                match = fatNameEquals(name, shortName);
            }
            if (!match) continue;
            const bool withLong = hadLong && longName[0];
            entries[i].name[0] = static_cast<char>(0xE5);
            if (withLong) {
                const uint32_t from = runCluster == cluster ? runIndex : 0;
                for (uint32_t k = from; k < i; ++k) entries[k].name[0] = static_cast<char>(0xE5);
            }
            bool result = writeCluster(cluster, buffer);
            if (result && withLong && runCluster != cluster && runCluster == previousCluster) {
                result = readCluster(runCluster, buffer);
                for (uint32_t k = runIndex; result && k < entriesPerCluster; ++k) {
                    entries[k].name[0] = static_cast<char>(0xE5);
                }
                result = result && writeCluster(runCluster, buffer);
            }
            kfree(buffer);
            return result;
        }
        previousCluster = cluster;
        cluster = getNextCluster(cluster);
    }
    kfree(buffer);
    return false;
}

int FAT32FS::nodeOpen(VNode* node, int flags) {
    return 0;
}

int FAT32FS::nodeClose(VNode* node) {
    return 0;
}

int64_t FAT32FS::nodeRead(VNode* node, void* buffer, uint64_t size, uint64_t offset) {
    if (!node || !buffer) return -1;

    FAT32Node* fatNode = (FAT32Node*)node->getData();
    if (!fatNode || fatNode->isDirectory) return -1;

    if (offset >= fatNode->size) return 0;

    if (offset + size > fatNode->size) {
        size = fatNode->size - offset;
    }

    FAT32FS* fs = (FAT32FS*)node->getFS();
    uint64_t bytesRead = 0;
    uint8_t* dest = (uint8_t*)buffer;

    uint32_t cluster = fatNode->cluster;
    uint64_t clusterOffset = offset / fs->clusterSize;

    for (uint64_t i = 0; i < clusterOffset && cluster >= 2 && cluster < FAT32_EOC; i++) {
        cluster = fs->getNextCluster(cluster);
    }

    uint64_t offsetInCluster = offset % fs->clusterSize;
    uint8_t* clusterBuffer = nullptr;

    while (bytesRead < size && cluster >= 2 && cluster < FAT32_EOC) {
        if (offsetInCluster == 0 && size - bytesRead >= fs->clusterSize) {
            // Whole clusters that follow each other on the disk (the usual
            // layout of a file) are read in one go, straight into the
            // caller's buffer.
            uint32_t run = 1;
            uint32_t next = fs->getNextCluster(cluster);
            while (next == cluster + run && (uint64_t)(run + 1) * fs->clusterSize <= size - bytesRead) {
                ++run;
                next = fs->getNextCluster(next);
            }
            if (!fs->readSectors(fs->clusterToSector(cluster), run * fs->bpb.sectorsPerCluster, dest + bytesRead)) {
                break;
            }
            bytesRead += (uint64_t)run * fs->clusterSize;
            cluster = next;
            continue;
        }

        if (!clusterBuffer) {
            clusterBuffer = (uint8_t*)kmalloc(fs->clusterSize);
            if (!clusterBuffer) break;
        }
        if (!fs->readCluster(cluster, clusterBuffer)) {
            break;
        }

        uint64_t toRead = fs->clusterSize - offsetInCluster;
        if (toRead > size - bytesRead) {
            toRead = size - bytesRead;
        }
        memcpy(dest + bytesRead, clusterBuffer + offsetInCluster, toRead);
        bytesRead += toRead;
        offsetInCluster = 0;
        cluster = fs->getNextCluster(cluster);
    }

    if (clusterBuffer) kfree(clusterBuffer);
    return bytesRead;
}

int64_t FAT32FS::nodeWrite(VNode* node, const void* buffer, uint64_t size, uint64_t offset) {
    if (!node || !buffer) return -1;

    FAT32Node* fatNode = (FAT32Node*)node->getData();
    if (!fatNode || fatNode->isDirectory) return -1;

    FAT32FS* fs = (FAT32FS*)node->getFS();
    uint64_t bytesWritten = 0;
    const uint8_t* src = (const uint8_t*)buffer;
    const uint32_t bps = fs->bpb.bytesPerSector;

    uint32_t cluster = fatNode->cluster;

    if (cluster == 0) {
        cluster = fs->allocateCluster();
        if (cluster == 0) return -1;
        fatNode->cluster = cluster;
    }

    uint64_t clusterOffset = offset / fs->clusterSize;

    for (uint64_t i = 0; i < clusterOffset; i++) {
        uint32_t next = fs->getNextCluster(cluster);
        if (next >= FAT32_EOC) {
            next = fs->allocateCluster();
            if (next == 0) return bytesWritten;
            fs->setNextCluster(cluster, next);
        }
        cluster = next;
    }

    uint64_t offsetInCluster = offset % fs->clusterSize;
    uint8_t* clusterBuffer = (uint8_t*)kmalloc(fs->clusterSize);
    if (!clusterBuffer) return -1;

    while (bytesWritten < size) {
        uint64_t toWrite = fs->clusterSize - offsetInCluster;
        if (toWrite > size - bytesWritten) {
            toWrite = size - bytesWritten;
        }

        // Only the sectors the bytes land in are written; those at either end
        // that keep other bytes are read first. Appending a log line is then
        // one sector read and one sector write, not a cluster of each.
        const uint64_t end = offsetInCluster + toWrite;
        const uint32_t firstSector = (uint32_t)(offsetInCluster / bps);
        const uint32_t sectors = (uint32_t)((end + bps - 1) / bps) - firstSector;
        uint8_t* span = clusterBuffer + (uint64_t)firstSector * bps;
        const uint64_t spanSector = fs->clusterToSector(cluster) + firstSector;
        if (offsetInCluster % bps != 0 || end % bps != 0) {
            if (!fs->readSectors(spanSector, sectors, span)) {
                memset(span, 0, (uint64_t)sectors * bps);
            }
        }
        memcpy(clusterBuffer + offsetInCluster, src + bytesWritten, toWrite);

        if (!fs->writeSectors(spanSector, sectors, span)) {
            break;
        }

        bytesWritten += toWrite;
        offsetInCluster = 0;

        if (bytesWritten < size) {
            uint32_t next = fs->getNextCluster(cluster);
            if (next >= FAT32_EOC) {
                next = fs->allocateCluster();
                if (next == 0) break;
                fs->setNextCluster(cluster, next);
            }
            cluster = next;
        }
    }
    kfree(clusterBuffer);

    if (offset + bytesWritten > fatNode->size) {
        fatNode->size = offset + bytesWritten;
    }
    fatNode->mtime = time_get_unix_ns() / 1000000000ULL;

    // Persist the updated size and first cluster to the directory entry so the
    // file metadata survives and reads see the correct length.
    fs->updateDirEntry(fatNode->parentCluster, fatNode->name, fatNode->size, fatNode->cluster);

    return bytesWritten;
}

int FAT32FS::nodeTruncate(VNode* node, uint64_t size) {
    if (!node) return -1;

    FAT32Node* fatNode = (FAT32Node*)node->getData();
    if (!fatNode || fatNode->isDirectory) return -1;

    FAT32FS* fs = (FAT32FS*)node->getFS();

    // Only truncation to zero is supported for now (the common O_TRUNC case).
    // Free any existing cluster chain past the first cluster and reset size.
    if (size == 0) {
        if (fatNode->cluster >= 2 && fatNode->cluster < FAT32_EOC) {
            uint32_t next = fs->getNextCluster(fatNode->cluster);
            if (next >= 2 && next < FAT32_EOC) {
                fs->freeClusterChain(next);
            }
            // Keep the first cluster but mark it end-of-chain.
            fs->setNextCluster(fatNode->cluster, FAT32_EOC);
        }
        fatNode->size = 0;
        fatNode->mtime = time_get_unix_ns() / 1000000000ULL;
        fs->updateDirEntry(fatNode->parentCluster, fatNode->name, 0, fatNode->cluster);
        return 0;
    }

    // Growing/partial truncation not yet implemented; treat as success if the
    // requested size matches the current size, otherwise reject.
    if (size == fatNode->size) {
        return 0;
    }
    return -1;
}

int FAT32FS::nodeStat(VNode* node, FileStats* stats) {
    if (!node || !stats) return -1;
    
    FAT32Node* fatNode = (FAT32Node*)node->getData();
    if (!fatNode) return -1;
    
    stats->size = fatNode->size;
    stats->inode = fatNode->cluster;
    stats->mode = 0644;
    stats->links = 1;
    stats->atime = fatNode->mtime;
    stats->mtime = fatNode->mtime;
    stats->ctime = fatNode->mtime;
    stats->uid = 0;
    stats->gid = 0;
    stats->rdev = 0;
    stats->dev = reinterpret_cast<uint64_t>(node->getFS());
    
    if (fatNode->isDirectory) {
        stats->type = FileType::Directory;
        stats->mode = 0755;
    } else {
        stats->type = FileType::Regular;
    }
    
    return 0;
}

int FAT32FS::nodeReaddir(VNode* node, DirEntry* entries, uint64_t count, uint64_t* read) {
    if (!node || !entries || !read) return -1;
    
    FAT32Node* fatNode = (FAT32Node*)node->getData();
    if (!fatNode || !fatNode->isDirectory) return -1;
    
    FAT32FS* fs = (FAT32FS*)node->getFS();
    uint32_t cluster = fatNode->cluster;
    uint64_t entryCount = 0;
    char longName[256] = {0};
    LfnName lfn;
    uint32_t clustersLeft = fs->clusterCount() + 1;   // a looping chain ends too

    while (cluster >= 2 && cluster < FAT32_EOC && entryCount < count && clustersLeft-- > 0) {
        void* buffer = kmalloc(fs->clusterSize);
        if (!buffer) break;
        
        if (!fs->readCluster(cluster, buffer)) {
            kfree(buffer);
            break;
        }
        
        FAT32DirEntry* dirEntries = (FAT32DirEntry*)buffer;
        uint32_t entriesPerCluster = fs->clusterSize / sizeof(FAT32DirEntry);
        
        for (uint32_t i = 0; i < entriesPerCluster && entryCount < count; i++) {
            if (dirEntries[i].name[0] == 0x00) {
                break;   // this cluster's end; a later one may hold more (see findEntry)
            }
            
            if (static_cast<uint8_t>(dirEntries[i].name[0]) == 0xE5) {
                lfn.reset();
                continue;
            }

            if (dirEntries[i].attr == FAT32_ATTR_LONG_NAME) {
                lfn.add(reinterpret_cast<const uint8_t*>(&dirEntries[i]));
                continue;
            }

            if (dirEntries[i].attr & FAT32_ATTR_VOLUME_ID) {
                lfn.reset();
                continue;
            }
            lfn.finish(reinterpret_cast<const uint8_t*>(&dirEntries[i]), longName, sizeof(longName));
            
            if (longName[0]) {
                int j = 0;
                while (longName[j] && j < 255) {
                    entries[entryCount].name[j] = longName[j];
                    j++;
                }
                entries[entryCount].name[j] = '\0';
            } else {
                int nameLen = 0;
                for (int j = 0; j < 8 && dirEntries[i].name[j] != ' '; j++) {
                    char c = dirEntries[i].name[j];
                    if (c >= 'A' && c <= 'Z') c += 32;
                    entries[entryCount].name[nameLen++] = c;
                }
                if (dirEntries[i].name[8] != ' ') {
                    entries[entryCount].name[nameLen++] = '.';
                    for (int j = 8; j < 11 && dirEntries[i].name[j] != ' '; j++) {
                        char c = dirEntries[i].name[j];
                        if (c >= 'A' && c <= 'Z') c += 32;
                        entries[entryCount].name[nameLen++] = c;
                    }
                }
                entries[entryCount].name[nameLen] = '\0';
            }
            
            entries[entryCount].inode = ((uint32_t)dirEntries[i].fstClusHI << 16) | dirEntries[i].fstClusLO;
            entries[entryCount].type = (dirEntries[i].attr & FAT32_ATTR_DIRECTORY) ? FileType::Directory : FileType::Regular;
            
            entryCount++;
            longName[0] = '\0';
        }
        lfn.reset();
        kfree(buffer);
        cluster = fs->getNextCluster(cluster);
    }
    
    *read = entryCount;
    return 0;
}

VNode* FAT32FS::nodeLookup(VNode* node, const char* name) {
    if (!node || !name) return nullptr;
    
    FAT32Node* fatNode = (FAT32Node*)node->getData();
    if (!fatNode || !fatNode->isDirectory) return nullptr;
    
    FAT32FS* fs = (FAT32FS*)node->getFS();
    FAT32DirEntry entry;
    
    if (!fs->findEntry(fatNode->cluster, name, &entry, nullptr, nullptr)) {
        return nullptr;
    }
    
    FAT32Node* childNode = fs->createNodeFromEntry(&entry, name);
    if (!childNode) return nullptr;
    
    childNode->parentCluster = fatNode->cluster;
    
    VNode* vnode = new VNode(fs, childNode->cluster, childNode->isDirectory ? FileType::Directory : FileType::Regular);
    vnode->setData(childNode);
    vnode->ops = &fs->ops;
    
    return vnode;
}

int FAT32FS::nodeCreate(VNode* parent, const char* name, uint32_t mode, VNode** result) {
    if (!parent || !name || !result) return -1;
    
    FAT32Node* parentNode = (FAT32Node*)parent->getData();
    if (!parentNode || !parentNode->isDirectory) return -1;
    
    FAT32FS* fs = (FAT32FS*)parent->getFS();

    // A name that is there already (another mkdir of /config each boot made
    // a new directory of the same name every time).
    {
        FAT32DirEntry existing;
        if (fs->findEntry(parentNode->cluster, name, &existing, nullptr, nullptr)) return -1;
    }
    
    uint32_t newCluster = fs->allocateCluster();
    if (newCluster == 0) return -1;
    
    FAT32DirEntry entry;
    if (!fs->createEntry(parentNode->cluster, name, FAT32_ATTR_ARCHIVE, newCluster, &entry)) {
        fs->freeClusterChain(newCluster);
        return -1;
    }
    
    FAT32Node* newNode = fs->createNodeFromEntry(&entry, name);
    if (!newNode) {
        fs->freeClusterChain(newCluster);
        return -1;
    }
    
    newNode->parentCluster = parentNode->cluster;
    
    VNode* vnode = new VNode(fs, newCluster, FileType::Regular);
    vnode->setData(newNode);
    vnode->ops = &fs->ops;
    
    *result = vnode;
    return 0;
}

int FAT32FS::nodeMkdir(VNode* parent, const char* name, uint32_t mode, VNode** result) {
    if (!parent || !name || !result) return -1;
    
    FAT32Node* parentNode = (FAT32Node*)parent->getData();
    if (!parentNode || !parentNode->isDirectory) return -1;
    
    FAT32FS* fs = (FAT32FS*)parent->getFS();

    // A name that is there already (another mkdir of /config each boot made
    // a new directory of the same name every time).
    {
        FAT32DirEntry existing;
        if (fs->findEntry(parentNode->cluster, name, &existing, nullptr, nullptr)) return -1;
    }
    
    uint32_t newCluster = fs->allocateCluster();
    if (newCluster == 0) return -1;
    
    void* buffer = kmalloc(fs->clusterSize);
    if (!buffer) {
        fs->freeClusterChain(newCluster);
        return -1;
    }
    
    for (uint32_t i = 0; i < fs->clusterSize; i++) {
        ((uint8_t*)buffer)[i] = 0;
    }
    
    FAT32DirEntry* entries = (FAT32DirEntry*)buffer;
    
    for (int i = 0; i < 11; i++) {
        entries[0].name[i] = (i == 0) ? '.' : ' ';
    }
    entries[0].attr = FAT32_ATTR_DIRECTORY;
    entries[0].fstClusHI = (newCluster >> 16) & 0xFFFF;
    entries[0].fstClusLO = newCluster & 0xFFFF;
    
    for (int i = 0; i < 11; i++) {
        entries[1].name[i] = (i < 2) ? '.' : ' ';
    }
    entries[1].attr = FAT32_ATTR_DIRECTORY;
    entries[1].fstClusHI = (parentNode->cluster >> 16) & 0xFFFF;
    entries[1].fstClusLO = parentNode->cluster & 0xFFFF;
    
    if (!fs->writeCluster(newCluster, buffer)) {
        kfree(buffer);
        fs->freeClusterChain(newCluster);
        return -1;
    }
    
    kfree(buffer);
    
    FAT32DirEntry entry;
    if (!fs->createEntry(parentNode->cluster, name, FAT32_ATTR_DIRECTORY, newCluster, &entry)) {
        fs->freeClusterChain(newCluster);
        return -1;
    }
    
    FAT32Node* newNode = fs->createNodeFromEntry(&entry, name);
    if (!newNode) {
        fs->freeClusterChain(newCluster);
        return -1;
    }
    
    newNode->parentCluster = parentNode->cluster;
    
    VNode* vnode = new VNode(fs, newCluster, FileType::Directory);
    vnode->setData(newNode);
    vnode->ops = &fs->ops;
    
    *result = vnode;
    return 0;
}

int FAT32FS::nodeUnlink(VNode* parent, const char* name) {
    if (!parent || !name) return -1;
    
    FAT32Node* parentNode = (FAT32Node*)parent->getData();
    if (!parentNode || !parentNode->isDirectory) return -1;
    
    FAT32FS* fs = (FAT32FS*)parent->getFS();
    
    FAT32DirEntry entry;
    if (!fs->findEntry(parentNode->cluster, name, &entry, nullptr, nullptr)) {
        return -1;
    }
    
    if (entry.attr & FAT32_ATTR_DIRECTORY) {
        return -1;
    }
    
    uint32_t cluster = ((uint32_t)entry.fstClusHI << 16) | entry.fstClusLO;
    
    if (!fs->deleteEntry(parentNode->cluster, name)) {
        return -1;
    }
    
    if (cluster >= 2) {
        fs->freeClusterChain(cluster);
    }
    
    return 0;
}

// Rename/move a file or directory within this FAT32 volume. Implemented as
// "create new directory entry referencing the same cluster chain, then remove
// the old entry" so file data is never copied. The cluster chain (and thus the
// file contents) is preserved; only directory entries change.
int FAT32FS::nodeRename(VNode* oldParent, const char* oldName, VNode* newParent, const char* newName) {
    if (!oldParent || !oldName || !newParent || !newName) return -1;

    FAT32Node* oldParentNode = (FAT32Node*)oldParent->getData();
    FAT32Node* newParentNode = (FAT32Node*)newParent->getData();
    if (!oldParentNode || !oldParentNode->isDirectory) return -1;
    if (!newParentNode || !newParentNode->isDirectory) return -1;

    FAT32FS* fs = (FAT32FS*)oldParent->getFS();
    if (fs != (FAT32FS*)newParent->getFS()) return -1;  // same volume only

    // Locate the source entry.
    FAT32DirEntry srcEntry;
    if (!fs->findEntry(oldParentNode->cluster, oldName, &srcEntry, nullptr, nullptr)) {
        return -1;  // source does not exist
    }

    const uint8_t srcAttr = srcEntry.attr;
    const bool srcIsDir = (srcAttr & FAT32_ATTR_DIRECTORY) != 0;
    const uint32_t srcCluster = ((uint32_t)srcEntry.fstClusHI << 16) | srcEntry.fstClusLO;
    const uint32_t srcSize = srcEntry.fileSize;

    // Same path (same parent, identical name): nothing to do.
    // (The whole names: "iboot.efi.new" and "iboot.efi" squeeze to one 8.3 form.)
    if (oldParentNode->cluster == newParentNode->cluster && fatNameEquals(oldName, newName)) {
        return 0;
    }

    // Handle an existing destination (POSIX rename replaces it).
    FAT32DirEntry dstEntry;
    if (fs->findEntry(newParentNode->cluster, newName, &dstEntry, nullptr, nullptr)) {
        const bool dstIsDir = (dstEntry.attr & FAT32_ATTR_DIRECTORY) != 0;
        // Source and destination must be of compatible types.
        if (srcIsDir != dstIsDir) {
            return -1;  // EISDIR / ENOTDIR territory
        }
        if (dstIsDir) {
            // Destination directory must be empty.
            uint32_t dstCluster = ((uint32_t)dstEntry.fstClusHI << 16) | dstEntry.fstClusLO;
            void* dbuf = kmalloc(fs->clusterSize);
            if (!dbuf) return -1;
            if (!fs->readCluster(dstCluster, dbuf)) { kfree(dbuf); return -1; }
            FAT32DirEntry* de = (FAT32DirEntry*)dbuf;
            uint32_t per = fs->clusterSize / sizeof(FAT32DirEntry);
            bool empty = true;
            for (uint32_t i = 2; i < per; i++) {
                if (de[i].name[0] == 0x00) break;
                if ((unsigned char)de[i].name[0] != 0xE5 && de[i].attr != FAT32_ATTR_LONG_NAME) {
                    empty = false; break;
                }
            }
            kfree(dbuf);
            if (!empty) return -1;
            if (!fs->deleteEntry(newParentNode->cluster, newName)) return -1;
            if (dstCluster >= 2) fs->freeClusterChain(dstCluster);
        } else {
            // Replace destination file: remove its entry and reclaim its data.
            uint32_t dstCluster = ((uint32_t)dstEntry.fstClusHI << 16) | dstEntry.fstClusLO;
            if (!fs->deleteEntry(newParentNode->cluster, newName)) return -1;
            if (dstCluster >= 2) fs->freeClusterChain(dstCluster);
        }
    }

    // Create the destination entry pointing at the same cluster chain.
    FAT32DirEntry created;
    if (!fs->createEntry(newParentNode->cluster, newName, srcAttr, srcCluster, &created)) {
        return -1;
    }
    // createEntry() zeroes fileSize; restore the original size (and re-affirm
    // the first cluster) for files. Directories keep size 0.
    if (!srcIsDir) {
        fs->updateDirEntry(newParentNode->cluster, newName, srcSize, srcCluster);
    }

    // If a directory moved to a different parent, fix its ".." entry so it
    // points at the new parent cluster.
    if (srcIsDir && oldParentNode->cluster != newParentNode->cluster && srcCluster >= 2) {
        void* buf = kmalloc(fs->clusterSize);
        if (buf) {
            if (fs->readCluster(srcCluster, buf)) {
                FAT32DirEntry* e = (FAT32DirEntry*)buf;
                // entry[1] is ".."
                uint32_t np = newParentNode->cluster;
                e[1].fstClusHI = (np >> 16) & 0xFFFF;
                e[1].fstClusLO = np & 0xFFFF;
                fs->writeCluster(srcCluster, buf);
            }
            kfree(buf);
        }
    }

    // Remove the source directory entry (does NOT free the cluster chain).
    if (!fs->deleteEntry(oldParentNode->cluster, oldName)) {
        // Best-effort rollback: drop the just-created destination entry.
        fs->deleteEntry(newParentNode->cluster, newName);
        return -1;
    }

    return 0;
}

int FAT32FS::nodeChmod(VNode* node, uint32_t mode) {
    // FAT has no Unix permission bits. Accept and ignore (mirrors Linux's vfat
    // driver), so chmod / install / cp -p do not spuriously fail.
    (void)node;
    (void)mode;
    return 0;
}

int FAT32FS::nodeUtime(VNode* node, uint64_t atime, uint64_t mtime) {
    // FAT stores only coarse timestamps; accept as a no-op so touch / cp -p
    // succeed. (A future improvement could persist mtime into the dir entry.)
    (void)node;
    (void)atime;
    (void)mtime;
    return 0;
}

int FAT32FS::nodeStatfs(VNode* node, FsStats* stats) {
    if (!node || !stats) return -1;
    FAT32FS* fs = (FAT32FS*)node->getFS();
    if (!fs) return -1;

    const uint32_t totalClusters = fs->clusterCount();

    // Count free clusters, reading the FAT 64 KiB at a time: an entry at a
    // time it was a disk command per cluster (half a million on 2 GB).
    uint64_t freeClusters = 0;
    constexpr uint32_t kChunkBytes = 64 * 1024;
    uint8_t* chunk = (uint8_t*)kmalloc(kChunkBytes);
    if (!chunk) return -1;
    const uint32_t entriesPerSector = fs->bpb.bytesPerSector / 4;
    const uint32_t sectorsPerChunk = kChunkBytes / fs->bpb.bytesPerSector;
    const uint64_t lastEntry = (uint64_t)totalClusters + 2;   // exclusive
    for (uint64_t first = 0; first < lastEntry; first += (uint64_t)sectorsPerChunk * entriesPerSector) {
        const uint64_t sector = first / entriesPerSector;
        uint64_t sectors = (lastEntry - first + entriesPerSector - 1) / entriesPerSector;
        if (sectors > sectorsPerChunk) sectors = sectorsPerChunk;
        if (!fs->readSectors(fs->fatStart + sector, (uint32_t)sectors, chunk)) {
            kfree(chunk);
            return -1;
        }
        const uint32_t* entries = (const uint32_t*)chunk;
        for (uint64_t k = 0; k < sectors * entriesPerSector; ++k) {
            const uint64_t cluster = first + k;
            if (cluster >= 2 && cluster < lastEntry && (entries[k] & 0x0FFFFFFF) == FAT32_FREE) {
                freeClusters++;
            }
        }
    }
    kfree(chunk);

    stats->blockSize = fs->clusterSize;
    stats->totalBlocks = totalClusters;
    stats->freeBlocks = freeClusters;
    stats->totalInodes = 0;   // FAT has no fixed inode table
    stats->freeInodes = 0;
    stats->nameMax = 255;
    stats->fsType = 0x4d44;   // "MD" - MSDOS_SUPER_MAGIC
    return 0;
}

int FAT32FS::nodeChown(VNode* node, uint32_t uid, uint32_t gid) {
    // FAT has no Unix ownership; accept as a no-op (mirrors Linux's vfat) so
    // chown / chgrp / cp -p do not spuriously fail.
    (void)node;
    (void)uid;
    (void)gid;
    return 0;
}

int FAT32FS::nodeRmdir(VNode* parent, const char* name) {
    if (!parent || !name) return -1;
    
    FAT32Node* parentNode = (FAT32Node*)parent->getData();
    if (!parentNode || !parentNode->isDirectory) return -1;
    
    FAT32FS* fs = (FAT32FS*)parent->getFS();
    
    FAT32DirEntry entry;
    if (!fs->findEntry(parentNode->cluster, name, &entry, nullptr, nullptr)) {
        return -1;
    }
    
    if (!(entry.attr & FAT32_ATTR_DIRECTORY)) {
        return -1;
    }
    
    uint32_t cluster = ((uint32_t)entry.fstClusHI << 16) | entry.fstClusLO;
    
    void* buffer = kmalloc(fs->clusterSize);
    if (!buffer) return -1;
    
    if (!fs->readCluster(cluster, buffer)) {
        kfree(buffer);
        return -1;
    }
    
    FAT32DirEntry* entries = (FAT32DirEntry*)buffer;
    uint32_t entriesPerCluster = fs->clusterSize / sizeof(FAT32DirEntry);
    
    for (uint32_t i = 2; i < entriesPerCluster; i++) {
        if (entries[i].name[0] == 0x00) break;
        if ((unsigned char)entries[i].name[0] != 0xE5 && entries[i].attr != FAT32_ATTR_LONG_NAME) {
            kfree(buffer);
            return -1;
        }
    }
    
    kfree(buffer);
    
    if (!fs->deleteEntry(parentNode->cluster, name)) {
        return -1;
    }
    
    if (cluster >= 2) {
        fs->freeClusterChain(cluster);
    }
    
    return 0;
}
