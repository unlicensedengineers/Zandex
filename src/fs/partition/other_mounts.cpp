#include <fs/partition/other_mounts.hpp>

#include <common/string.hpp>
#include <cpu/cereal/cereal.hpp>
#include <fs/ext4/ext4.hpp>
#include <fs/fat32/fat32.hpp>
#include <fs/ntfs/ntfs.hpp>
#include <fs/partition/disk_registry.hpp>
#include <fs/partition/mount_names.hpp>
#include <fs/partition/partition.hpp>
#include <fs/storage/storage_lock.hpp>
#include <fs/vfs/vfs.hpp>

namespace {

// Microsoft reserved: e3c9e316-0b5c-4db8-817d-f92df00215ae.
constexpr uint8_t kMsReservedGuid[16] = {0x16, 0xE3, 0xC9, 0xE3, 0x5C, 0x0B, 0xB8, 0x4D,
                                         0x81, 0x7D, 0xF9, 0x2D, 0xF0, 0x02, 0x15, 0xAE};

void logLine(const char* a, const char* b = "", const char* c = "", const char* d = "", const char* e = "",
             const char* f = "", const char* g = "") {
    char line[400];
    size_t n = 0;
    const char* parts[7] = {a, b, c, d, e, f, g};
    for (const char* part : parts) {
        for (const char* p = part; *p && n + 2 < sizeof(line); ++p) line[n++] = *p;
    }
    line[n++] = '\n';
    line[n] = '\0';
    Cereal::get().write(line);
}

// What a partition we do not read holds, for the log.
const char* recognise(BlockDevice* dev) {
    uint8_t s[512];
    if (dev->read(0, s, sizeof(s))) {
        if (memcmp(s + 3, "-FVE-FS-", 8) == 0) return "bitlocker";
        if (memcmp(s, "LUKS\xBA\xBE", 6) == 0) return "luks";
    }
    if (dev->read(0x10000 + 0x40, s, 8) && memcmp(s, "_BHRfS_M", 8) == 0) return "btrfs";
    if (dev->read(4096 - 10, s, 10) && memcmp(s, "SWAPSPACE2", 10) == 0) return "swap";
    return "unknown filesystem";
}

bool nameTaken(const char* path) { return VFS::get().isMountPoint(path); }

}  // namespace

void OtherMounts::mountDirectory() {
    VFS::get().mount(VFS::mountDirectory(), "/XTDrives", true);
}

void OtherMounts::mountAll() {
    for (size_t i = 0; i < DiskRegistry::count(); ++i) {
        DiskRegistry::Partition* p = DiskRegistry::at(i);
        char dev[24];
        mountnames::partitionName(p->disk, p->index, dev, sizeof(dev));
        if (p->mounted) {
            logLine("[mount] ", dev, ": skipped (the root)");
            continue;
        }
        if (p->instantOS) {
            logLine("[mount] ", dev, ": skipped (an InstantOS partition)");
            continue;
        }
        if (memcmp(p->typeGuid, kMsReservedGuid, 16) == 0) {
            logLine("[mount] ", dev, ": skipped (Microsoft reserved)");
            continue;
        }
        BlockDevice* disk = DiskRegistry::diskDevice(p->disk);
        if (!disk || p->lengthByte == 0) {
            continue;
        }
        BlockDevice* device = new ReadOnlyBlockDevice(new PartitionBlockDevice(disk, p->startByte, p->lengthByte));

        FileSystem* fs = nullptr;
        const char* type = nullptr;
        char label[128] = {};
        const char* note = "";
        {
            // Probing and mounting read the disk: the storage lock's job.
            StorageLock::Section storage;
            if (NtfsFS::probe(device)) {
                NtfsFS* ntfs = new NtfsFS(device);
                if (ntfs->mount(nullptr) == 0) {
                    ntfs->copyLabel(label, sizeof(label));
                    fs = ntfs;
                    type = "ntfs";
                    if (ntfs->hibernated()) note = " (Windows is hibernated or used Fast Startup: files may be older than it sees them)";
                    else if (ntfs->wasDirty()) note = " (not cleanly shut down)";
                } else {
                    delete ntfs;
                    type = "ntfs (damaged)";
                }
            } else if (FAT32FS::probe(device)) {
                FAT32FS* fat = new FAT32FS(device);
                fat->setReadOnly(true);
                if (fat->mount(nullptr) == 0) {
                    fat->copyLabel(label, sizeof(label));
                    fs = fat;
                    type = "fat32";
                } else {
                    delete fat;
                    type = "fat32 (damaged)";
                }
            } else if (Ext4FS::probe(device)) {
                Ext4FS* ext4 = new Ext4FS(device);
                ext4->setReadOnly(true);   // before mount: no journal replay
                if (ext4->mount(nullptr) == 0) {
                    ext4->copyLabel(label, sizeof(label));
                    fs = ext4;
                    type = "ext4";
                    if (ext4->needsRecovery()) note = " (its journal needs recovery, not replayed: files may be older)";
                } else {
                    delete ext4;
                    type = "ext4 (unsupported features or damaged)";
                }
            } else {
                type = recognise(device);
            }
        }
        {
            size_t n = 0;
            for (; type[n] && type[n] != ' ' && n + 1 < sizeof(p->fsType); ++n) p->fsType[n] = type[n];
            p->fsType[n] = 0;
        }
        if (!fs) {
            logLine("[mount] ", dev, ": skipped (", type, ")");
            continue;
        }

        char name[96];
        constexpr char kDir[] = "/XTDrives/";
        constexpr size_t kDirLength = sizeof(kDir) - 1;
        char path[128];
        memcpy(path, kDir, sizeof(kDir));
        if (mountnames::fromLabel(label, name, sizeof(name)) == 0) {
            memcpy(name, dev, strlen(dev) + 1);
        }
        memcpy(path + kDirLength, name, strlen(name) + 1);
        if (nameTaken(path)) {
            memcpy(path + kDirLength, dev, strlen(dev) + 1);   // two volumes with one label
        }
        char source[32] = "/dev/";
        memcpy(source + 5, dev, strlen(dev) + 1);
        if (VFS::get().attach(fs, path, source) != 0) {
            logLine("[mount] ", dev, ": mount failed");
            continue;
        }
        p->readOnlyMount = true;
        {
            size_t n = 0;
            for (; path[n] && n + 1 < sizeof(p->mountPath); ++n) p->mountPath[n] = path[n];
            p->mountPath[n] = 0;
            n = 0;
            for (; label[n] && n + 1 < sizeof(p->label); ++n) p->label[n] = label[n];
            p->label[n] = 0;
        }
        char size[24];
        mountnames::formatSize(p->lengthByte, size, sizeof(size));
        logLine("[mount] ", path, ": ", type, ", read-only, ", size, note);
    }
}
