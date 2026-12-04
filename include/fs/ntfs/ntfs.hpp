#pragma once

#include <fs/block/blockdevice.hpp>
#include <fs/ntfs/ntfs_format.hpp>
#include <fs/vfs/vfs.hpp>
#include <stddef.h>
#include <stdint.h>

// Read-only NTFS (Windows' C: and D:). The driver has no write operation at
// all: every VNode op it offers reads, it is always mounted read-only, and it
// never calls the device's write. Like ext4.cpp it depends only on the heap
// and the string helpers, so tools/ntfs-fixtures compiles it for the host.
//
// What it reads: the boot sector; $MFT through its own (possibly fragmented)
// runlist, records with their update-sequence fixups; resident and
// non-resident attributes, attribute lists (extension records); $FILE_NAME
// (Win32/POSIX names, DOS 8.3 aliases skipped) and $STANDARD_INFORMATION;
// directories as $INDEX_ROOT/$INDEX_ALLOCATION B+trees, listed in index
// order and searched with $UpCase (POSIX-namespace names case-sensitively);
// file data with sparse runs, the initialized size and LZNT1 compression;
// hard links; symlinks and junctions as symlinks (reparseTarget in
// ntfs_format.hpp). Metafiles ($MFT ... $Extend) are hidden, alternate data
// streams ignored. Files it cannot read correctly fail with an error rather
// than give wrong bytes: EFS-encrypted ones, and those kept in a WOF
// (CompactOS, compact.exe) or deduplication store, whose data lives
// elsewhere.

struct NtfsRunList {
    ntfs::Run* runs = nullptr;
    uint32_t count = 0;
    uint32_t capacity = 0;
};

struct NtfsIndex;   // a directory's $INDEX_ROOT copy and $INDEX_ALLOCATION runs

// What a walk through a directory's index does with each named entry.
struct NtfsIndexWalker {
    // False stops the walk.
    virtual bool entry(const ntfs::IndexEntry&, const ntfs::FileName&) { return true; }
};

struct NtfsNode {
    uint64_t record;
    uint16_t sequence;
    uint32_t fileAttrs;     // $STANDARD_INFORMATION's
    uint64_t ctime, mtime, atime;   // Unix seconds
    uint32_t links;         // names that are not DOS aliases
    uint64_t parent;        // the record of the first name's directory
    bool isDir;
    bool isLink;
    uint32_t reparseTag;
    // The unnamed $DATA
    bool hasData;
    bool resident;
    bool compressed;
    bool encrypted;
    uint8_t cuShift;        // log2 of clusters per compression unit
    uint64_t dataSize;
    uint64_t initSize;
    uint8_t* residentData;
    uint32_t residentLength;
    NtfsRunList runs;
    // The last compression unit decompressed (reads come in pieces)
    uint8_t* cuBuffer;
    uint64_t cuIndex;
    bool cuValid;
    uint8_t* reparse;
    uint32_t reparseLength;
    NtfsIndex* index;
    // A WOF-compressed file's real data: the "WofCompressedData" stream
    // (a chunk table, then XPRESS chunks), and its table once read.
    bool hasWof;
    bool wofResident;
    uint64_t wofSize;
    uint8_t* wofData;       // when resident
    NtfsRunList wofRuns;
    uint8_t* wofTable;      // chunk end offsets, as on the disk
    uint32_t wofEntrySize;
};

class NtfsFS : public FileSystem {
public:
    explicit NtfsFS(BlockDevice* device);
    ~NtfsFS() override;

    int mount(const char* path) override;
    int unmount() override { return 0; }
    VNode* getRoot() override { return rootNode; }
    bool isBlockBacked() const override { return true; }
    void releaseNode(VNode* node) override;

    // A valid NTFS boot sector at offset 0 of `device`.
    static bool probe(BlockDevice* device);

    // The volume label ($Volume's $VOLUME_NAME), UTF-8; "" for none.
    void copyLabel(char* out, size_t size) const;
    // $VOLUME_INFORMATION's dirty flag: Windows did not shut down cleanly
    // (or chkdsk is due). The volume is still read, as it is on the disk.
    bool wasDirty() const { return dirty; }
    // hiberfil.sys holds a hibernated system (also Fast Startup): what is on
    // the disk may be older than what Windows will see when it resumes.
    bool hibernated() const { return hiberFile; }
    uint64_t volumeBytes() const { return boot.totalClusters * boot.clusterSize; }
    uint32_t clusterSize() const { return boot.clusterSize; }
    uint32_t mftRunCount() const { return mftRuns.count; }
    uint32_t namesSkipped() const { return longNamesSkipped; }

    static int nodeOpen(VNode* node, int flags);
    static int nodeClose(VNode* node);
    static int64_t nodeRead(VNode* node, void* buffer, uint64_t size, uint64_t offset);
    static int nodeStat(VNode* node, FileStats* stats);
    static int nodeReaddir(VNode* node, DirEntry* entries, uint64_t count, uint64_t* read);
    static VNode* nodeLookup(VNode* node, const char* name);
    static int64_t nodeReadlink(VNode* node, char* buffer, uint64_t size);
    static int nodeStatfs(VNode* node, FsStats* stats);

    // For the fixtures: a node by MFT record number (released with releaseNode).
    VNode* nodeForRecord(uint64_t record) { return makeVNode(record, 0); }

private:
    struct RecordSlot {
        uint64_t record;
        uint32_t lastUse;
        uint8_t* data;
        bool valid;
    };
    struct IndexSlot {
        uint64_t record;
        uint64_t vcn;
        uint32_t lastUse;
        uint8_t* data;
        bool valid;
    };

    bool readDevice(uint64_t offset, void* buffer, uint64_t size);
    bool readRuns(const NtfsRunList& runs, uint64_t offset, uint8_t* buffer, uint64_t size, bool holesAreZero);
    bool readRecord(uint64_t record, uint8_t* out);
    template <typename Fn> bool forEachAttribute(uint64_t record, const uint8_t* base, Fn fn);
    bool loadNode(uint64_t record, NtfsNode* node);
    void freeNode(NtfsNode* node);
    VNode* makeVNode(uint64_t record, uint16_t sequence);
    bool loadIndex(NtfsNode* dir);
    bool readIndexBlock(NtfsNode* dir, uint64_t vcn, uint8_t* out);
    int64_t readData(NtfsNode* node, uint8_t* buffer, uint64_t size, uint64_t offset);
    int64_t readWof(NtfsNode* node, uint8_t* buffer, uint64_t size, uint64_t offset, uint32_t chunk);
    bool readWofStream(NtfsNode* node, uint64_t offset, uint8_t* buffer, uint64_t size);
    bool readCompressionUnit(NtfsNode* node, uint64_t unit);
    bool walkBlock(NtfsNode* dir, uint64_t vcn, uint32_t depth, NtfsIndexWalker& w, bool* stop);
    bool walkNode(NtfsNode* dir, const uint8_t* node, uint32_t avail, uint32_t depth, NtfsIndexWalker& w,
                  bool* stop);
    bool listDirectory(NtfsNode* dir);
    struct Search;
    bool searchBlock(NtfsNode* dir, uint64_t vcn, uint32_t depth, Search& s);
    bool searchNode(NtfsNode* dir, const uint8_t* node, uint32_t avail, uint32_t depth, Search& s);
    bool searchDirectory(NtfsNode* dir, const uint16_t* name, int length, uint64_t* ref);
    bool loadUpcase();
    int64_t interixTarget(NtfsNode* node, char* out, size_t size);
    bool countFreeClusters();

    BlockDevice* device;
    ntfs::BootInfo boot {};
    NtfsRunList mftRuns;
    uint64_t mftRecords = 0;
    VNode* rootNode = nullptr;
    VNodeOps ops {};
    uint16_t* upcase = nullptr;
    char label[128] = {};
    bool dirty = false;
    bool hiberFile = false;
    uint32_t longNamesSkipped = 0;

    static constexpr uint32_t kRecordSlots = 64;
    RecordSlot recordCache[kRecordSlots] {};
    static constexpr uint32_t kIndexSlots = 256;
    IndexSlot indexCache[kIndexSlots] {};
    uint32_t cacheClock = 0;

    // The last directory listed (the volume never changes while mounted,
    // since nothing here writes it and no other system runs), so mlibc's
    // retries with larger buffers and repeated listings cost no disk reads.
    uint64_t listRecord = ~0ull;
    uint8_t* listData = nullptr;   // per entry: inode u64, type u8, name length u8, name
    uint64_t listBytes = 0;
    uint64_t listCount = 0;

    bool freeKnown = false;
    uint64_t freeClusters = 0;
};
