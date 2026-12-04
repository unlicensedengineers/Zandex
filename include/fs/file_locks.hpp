#pragma once

#include <stdint.h>

class FileDescriptor;

// Advisory file locks: POSIX record locks (fcntl F_SETLK: owned by the process,
// its handle table), open-file-description locks (F_OFD_SETLK) and flock (both
// owned by the descriptor, which dup and fork share). A lock is on a file (its
// file system and inode), whichever descriptors it was opened with.
namespace FileLocks {
enum class Kind { Posix, Descriptor, Flock };

constexpr int kRead = 0, kWrite = 1, kUnlock = 2;   // F_RDLCK, F_WRLCK, F_UNLCK

struct Range {
    uint64_t start;
    uint64_t end;      // inclusive
    int type;
    int32_t pid;       // filled by test(): the holder, -1 for a descriptor's
};

// Sets (or with kUnlock clears) `owner`'s lock on the range of fd's file.
// 0, -EAGAIN when another owner's lock is in the way, -ENOMEM.
int set(FileDescriptor* fd, Kind kind, const void* owner, const Range& range);
// The first lock in the way of `range`, which becomes it; type kUnlock if none.
void test(FileDescriptor* fd, Kind kind, const void* owner, Range* range);

// A handle of the process with table `owner` on fd's file was closed: POSIX
// gives up every record lock the process has on that file.
void handleClosed(const void* owner, FileDescriptor* fd);
// The last reference to fd went away.
void descriptorFreed(FileDescriptor* fd);
}
