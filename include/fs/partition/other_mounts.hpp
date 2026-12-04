#pragma once

// The other systems' partitions, mounted read-only for convenience.
//
// After the root is chosen and DiskRegistry::scan has listed every GPT
// partition, each one that holds a file system we read (NTFS, FAT32, ext4)
// is mounted read-only at /XTDrives/<label> (spaces -> '-'), or /XTDrives/diskNpM when
// it has no label or the name is taken. Not mounted: the root, the other
// InstantOS partitions (instant-install's to format), Microsoft reserved,
// and anything else (Btrfs, BitLocker, swap, unknown).
//
// Read-only holds three times over, since these are another system's disks:
// the VFS refuses every write path with EROFS (FileSystem::isReadOnly), the
// drivers that can write check it too (ext4 devWriteBytes, FAT32
// writeSectors; NTFS has no write at all), and the device under them is a
// ReadOnlyBlockDevice whose write() fails. Mounting writes nothing either:
// no ext4 journal replay or RECOVER flag, no FAT dirty bit, no NTFS log.
namespace OtherMounts {

// /XTDrives itself (a read-only directory listing the mounts), always; /mnt
// is its old name (an alias, fs/layout/layout.hpp).
void mountDirectory();

void mountAll();

}  // namespace OtherMounts
