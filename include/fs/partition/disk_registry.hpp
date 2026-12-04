#pragma once

#include <stddef.h>
#include <stdint.h>

class AHCIController;
class BlockDevice;

// The GPT partitions of every AHCI disk, scanned once at boot, for the
// installer (instant-install) and the /dev/diskNpM nodes. Partitions that are
// InstantOS's by the rule in partition.hpp (the InstantOS data type, or
// Windows basic data holding FAT32 labelled INSTANTOS or ext4 labelled
// InstantOS) can be written, mounted and re-typed. Any other partition (not
// the EFI system partition, Microsoft reserved or the root) becomes one when
// the installer claims it (setInstantOSType with claim: the user chose to
// erase it); its read-only mount under /XTDrives is detached first. The EFI
// system partition can be mounted read-write for the boot files.
class DiskRegistry {
public:
    struct Partition {
        uint32_t disk;          // AHCI port order among active disks, from 0
        uint32_t index;         // GPT entry number, from 1
        uint64_t startByte;
        uint64_t lengthByte;
        uint8_t typeGuid[16];   // as GPT stores them
        uint8_t uniqueGuid[16];
        char name[40];          // the GPT name, ASCII
        bool instantOS;         // eligible (see above)
        bool esp;               // the EFI system partition
        bool mounted;           // the root, or mounted by PartitionMount
        bool readOnlyMount;     // mounted read-only under /XTDrives (other_mounts)
        BlockDevice* device;    // a PartitionBlockDevice (eligible ones only)
        char fsType[24];        // "ext4", "fat32", "ntfs", "bitlocker", ... ("" not probed yet)
        char label[64];         // the volume's label, when mounted
        char mountPath[96];     // where it is mounted ("" nowhere)
    };

    static constexpr size_t kMaxPartitions = 64;

    // rootPort/rootStart: the partition mounted as / (port -1: none).
    static void scan(AHCIController* controller, int rootPort, uint64_t rootStart);

    static size_t count();
    static Partition* at(size_t i);
    static Partition* find(uint32_t disk, uint32_t index);
    // The whole disk `disk` (a SATABlockDevice), or nullptr.
    static BlockDevice* diskDevice(uint32_t disk);

    // Gives an eligible, unmounted partition the InstantOS data type in both
    // GPT copies (CRCs recomputed). 0 or a negative errno.
    // claim: also another system's partition (erased next by the caller).
    static int setInstantOSType(Partition& p, bool claim = false);
    // Fills fsType by looking at the partition when nothing has yet.
    static void probeType(Partition& p);
};
