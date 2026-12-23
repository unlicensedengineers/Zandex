#pragma once

// Zandex's own ABI and the posix personality (plans/native-abi.md).
//
// Every process is of one personality, read from its program's ELF note
// (`Zandex` type 1, a u32: 1 native) at spawn and exec; without the note it
// is posix. Native calls are numbered from kNativeBase; the older (posix)
// numbers stay as they are. Step 1 enforces nothing: a native process that
// makes a posix-only call is logged once per call (`[abi] ...`).

#include <stdint.h>

class Process;

namespace Abi {

enum Kind : uint8_t {
  KindPosix = 0,
  KindNative = 1,
  KindLinux = 2,   // an unmodified Linux program (abi/linux.cpp): glibc's loader or a GNU ABI note
};

constexpr uint64_t kNativeBase = 1024;
constexpr uint32_t kNativeVersion = 1;

// The ELF note that marks a native program.
constexpr char kNoteName[] = "Zandex";
constexpr uint32_t kNoteTypeAbi = 1;

enum class NativeCall : uint64_t {
  AbiInfo = kNativeBase,   // (AbiInfo*) the native ABI's version and the caller's personality
  // Signals, events and ports (abi/wait.hpp). Deadlines are uptime ns
  // (ClockMonotonic); ~0 waits for ever, 0 only looks.
  EventCreate = 1025,      // (options 0) -> Event handle: Signal, Wait, Duplicate, Transfer
  ObjectSignal = 1026,     // (handle, clear mask, set mask): an event's Signaled and User0-7 bits
  ObjectWaitOne = 1027,    // (handle, signals, deadline, u32* observed)
  ObjectWaitMany = 1028,   // (WaitItem*, count <= 64, deadline): until any item's signals come up
  PortCreate = 1029,       // (options 0) -> Port handle: Read, Write, Wait, Duplicate
  PortQueue = 1030,        // (port, Packet*): a user packet (key and 48 bytes)
  PortWait = 1031,         // (port, deadline, Packet*): the next packet
  ObjectWaitAsync = 1032,  // (handle, port, key, signals, WaitOnce | WaitRepeat): a packet when they come up
  PortCancel = 1033,       // (port, handle, key): forget those waits
  ClockMonotonic = 1034,   // () -> nanoseconds since boot, the deadlines' clock
  // Channels (abi/channel.hpp).
  ChannelCreate = 1035,    // (options 0, u64 out[2]) -> two endpoints
  ChannelWrite = 1036,     // (channel, bytes, count, handles, count): the handles move
  ChannelRead = 1037,      // (channel, ChannelReadArgs*): -EAGAIN when empty, -EMSGSIZE with the sizes
  ChannelCall = 1038,      // (channel, ChannelCallArgs*, deadline): a request and its reply
  // Processes and jobs (abi/task.hpp).
  ProcessSpawn = 1039,     // (SpawnArgs*) -> Process handle: Read, Wait, Control, Duplicate, Transfer
  StartupTake = 1040,      // (role) -> the handle the spawner gave for it
  TaskKill = 1041,         // (Process or Job handle): Control
  ProcessInfo = 1042,      // (Process handle, ProcessInfo*): Read
  ProcessSelf = 1043,      // () -> a Process handle to the caller's own process
  JobCreate = 1044,        // (parent Job handle or 0) -> Job handle
  TaskExceptionChannel = 1045,   // (Process or Job handle) -> a channel its crashes are reported on
  // Directories and namespaces (abi/dir.hpp).
  DirOpen = 1046,          // (Directory, path, OpenFlag, rights or 0) -> File or Directory handle
  DirRead = 1047,          // (Directory, DirEntryOut*, count, uint64_t* cookie) -> entries read
  DirStat = 1048,          // (Directory, path, NodeStat*)
  DirMake = 1049,          // (Directory, path)
  DirRemove = 1050,        // (Directory, path): a file, link or empty directory
  DirRename = 1051,        // (Directory, path, Directory, path)
  NsBind = 1052,           // (path, Directory)
  NsUnbind = 1053,         // (path)
  NsOpen = 1054,           // (path, OpenFlag, rights or 0) -> File or Directory handle
  DirFromPath = 1055,      // (absolute path, rights or 0): posix programs and root only
  // Step 6: what native programs used kill, dup2 and ioctl for.
  ProcessOpen = 1056,      // (pid) -> Process handle (Control when the caller may end it)
  PtyCreate = 1057,        // (uint64_t[2] out: master, slave)
  PtyControl = 1058,       // (master, op 1 size | 2 foreground | 3 hang up | 4 number, a, b)
  // The native C library (plans/native-toolchain.md step 1): what its fds and
  // terminals need of a file-like handle, by typed operation (HandleCtl), and
  // what a posix-child spawn left the new program (StartupInfoOp).
  HandleControl = 1059,    // (handle, HandleCtl, a, b)
  StartupInfo = 1060,      // (StartupInfoOp, a, b)
  // Linux code ranges (plans/widevine.md): a posix process's syscalls made
  // from [start, start + length) take Linux's numbers and structures
  // (abi/linux.cpp), so a glibc library can run in an mlibc program. At most
  // Process::kMaxLinuxRanges; a Linux or native process may not.
  LinuxRange = 1061,       // (LinuxRangeOp, start, length) -> 0, or the count for LinuxRangeCount
};

enum LinuxRangeOp : uint64_t {
  LinuxRangeAdd = 1,       // EEXIST if it overlaps one, ENOSPC when all are used
  LinuxRangeRemove = 2,    // the one starting at `start`; ENOENT if none
  LinuxRangeClear = 3,
  LinuxRangeCount = 4,
};

enum HandleCtl : uint64_t {
  HandleCtlDuplicate = 1,       // -> a new handle to the same open file
  HandleCtlDuplicateInto = 2,   // (a = the handle to replace, 0-2 for the standard slots) -> it
  HandleCtlGetFlags = 3,        // -> O_* status flags (O_NONBLOCK, O_APPEND, the access mode)
  HandleCtlSetFlags = 4,        // (a = O_NONBLOCK | O_APPEND)
  HandleCtlGetNoInherit = 5,    // -> 1 when a spawn leaves it behind (FD_CLOEXEC)
  HandleCtlSetNoInherit = 6,    // (a = 0 or 1)
  HandleCtlLock = 7,            // (a = F_GETLK/F_SETLK/F_SETLKW/F_OFD_*, b = struct flock*), or a = 0 flock(b)
  HandleCtlTermGet = 8,         // (a = struct termios*)
  HandleCtlTermSet = 9,         // (a = 0 now | 1 drain | 2 flush, b = const struct termios*)
  HandleCtlSizeGet = 10,        // (a = struct winsize*)
  HandleCtlSizeSet = 11,        // (a = const struct winsize*)
  HandleCtlReadable = 12,       // (a = int*): bytes ready to read
  HandleCtlPtyNumber = 13,      // (a = unsigned*): a PTY master's number
  HandleCtlPtyUnlock = 14,      // (a = int*)
  HandleCtlPipeSize = 15,       // -> a pipe's capacity
};

enum StartupInfoOp : uint64_t {
  StartupFdTable = 1,     // (long* table, count) -> entries: fd -> handle, as a posix-child spawn left them
  StartupDirectory = 2,   // (char* buffer, size) -> length: the directory it was started in
};

struct AbiInfo {
  uint32_t version;   // kNativeVersion
  uint32_t kind;      // Kind
};

// Reads the ABI note from a PT_NOTE segment's bytes; KindPosix without one,
// KindLinux for a GNU ABI tag (glibc's static programs) without a Zandex note.
Kind kindFromNotes(const uint8_t* notes, uint64_t size);

// Called for every posix-numbered syscall: a native process may not make the
// posix-only ones (ENOSYS, logged once per process and call); zandex.abi=log
// in the boot options only logs them.
bool posixCallAllowed(Process* process, uint64_t number);

uint64_t handleNative(Process* process, uint64_t number, uint64_t a1, uint64_t a2, uint64_t a3,
                      uint64_t a4, uint64_t a5);

const char* kindName(Kind kind);

// The Linux personality (abi/linux.cpp): unmodified Linux programs, their
// files in the Linux tree at /Linux.
constexpr const char* kLinuxRoot = "/Linux";
// The kernel's path for a Linux program's absolute path: under /Linux, but
// for the system's own trees (/proc, /dev, /sys, /tmp, /Users, /XTDrives,
// /Apps, /Linux). False if it does not fit in `size`.
bool linuxHostPath(const char* path, char* out, uint64_t size);
// Whether absolute paths (symlink targets) resolve in the Linux tree now.
bool linuxPathsActive();
// A Linux syscall of `process` (its registers in its context).
uint64_t linuxSyscall(Process* process);
void linuxRelease(void* state);

} // namespace Abi
