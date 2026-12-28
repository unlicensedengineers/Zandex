#include <abi/dir.hpp>
#include <abi/task.hpp>
#include <cpu/klock.hpp>
#include <cpu/syscall/unix_socket.hpp>
#include <graphics/intel_gen9_drm.hpp>
#include <cpu/syscall/shm.hpp>
#include <cpu/syscall/syscall.hpp>
#include <cpu/syscall/epoll.hpp>
#include <cpu/cereal/cereal.hpp>
#include <cpu/process/scheduler.hpp>
#include <time/tsc_timer.hpp>
#include <cpu/tty/pty.hpp>
#include <drivers/usb/ohci.hpp>
#include <fs/vfs/vfs.hpp>
#include <fs/file_locks.hpp>
#include <fs/inotify.hpp>
#include <graphics/console.hpp>
#include <interrupts/keyboard.hpp>
#include <ipc/ipc.hpp>
#include <common/string.hpp>
#include <memory/heap.hpp>
#include <cpu/syscall/netlink.hpp>

extern int16_t pollSocketHandle(void* object, uint32_t rights, int16_t events);
extern const void* socketWaitChannel(void* object, int16_t events);
extern uint64_t socketReadableBytes(void* object);
extern bool socketIsNonBlocking(void* object);
extern void socketSetNonBlocking(void* object, bool nonBlocking);

namespace {
// Holds a reference on an fd for the rest of a syscall. Disk I/O can run
// without the big kernel lock (StorageLock), and a sibling thread could close
// the fd while this one waits for the disk.
class PinnedFd {
public:
    explicit PinnedFd(FileDescriptor* fd) : fd(fd) { VFS::get().retain(fd); }
    ~PinnedFd() { VFS::get().close(fd); }

    PinnedFd(const PinnedFd&) = delete;
    PinnedFd& operator=(const PinnedFd&) = delete;

private:
    FileDescriptor* fd;
};

// The bounce buffer read()/write() move a regular file's bytes through. 512
// bytes a call into the file system made every 4 KiB block eight calls, and on
// a disk eight commands (a partial block goes straight to it); a whole run of
// blocks is one command. Pipes, devices and the rest keep the 512-byte chunks
// on the stack, as their blocking and short counts follow them.
struct FileChunk {
    static constexpr uint64_t kMax = 64 * 1024;
    char* data = nullptr;
    uint64_t size = 0;
    FileChunk(FileDescriptor* fd, uint64_t count) {
        VNode* node = fd ? fd->getNode() : nullptr;
        if (count <= 512 || !node || node->getType() != FileType::Regular) return;
        size = count < kMax ? count : kMax;
        data = static_cast<char*>(kmalloc_raw(size));
        if (!data) size = 0;
    }
    ~FileChunk() { if (data) kfree(data); }
    FileChunk(const FileChunk&) = delete;
    FileChunk& operator=(const FileChunk&) = delete;
};

constexpr uint64_t kOpenAccessModeMask = 0x3;
constexpr uint64_t kOpenWriteOnly = 0x1;
constexpr uint64_t kOpenReadWrite = 0x2;
constexpr uint64_t kOpenCloseOnExec = 02000000;
// Linux's default pipe capacity. bash measures it at build time (PIPESIZE) and
// writes a here-document that fits into a pipe of its own before anything reads
// it, so a smaller pipe deadlocks the shell (binutils' config.status, 9 KiB).
constexpr uint64_t kPipeBufferSize = 65536;
constexpr uint64_t kFcntlGetPipeSize = 1032;   // F_GETPIPE_SZ
constexpr uint64_t kFcntlAddSeals = 1033;
constexpr uint64_t kFcntlGetSeals = 1034;
// Record locks (Linux's x86-64 numbers), the descriptor-owned ones, and flock's
// operation (a number of our own, for mlibc).
constexpr uint64_t kFcntlGetLk = 5, kFcntlSetLk = 6, kFcntlSetLkW = 7;
constexpr uint64_t kFcntlOfdGetLk = 36, kFcntlOfdSetLk = 37, kFcntlOfdSetLkW = 38;
constexpr uint64_t kFcntlFlock = 0x494f4c4b;
constexpr uint64_t kFcntlGetFD = 1;
constexpr uint64_t kFcntlSetFD = 2;
constexpr uint64_t kFdCloseOnExec = 1;
constexpr uint64_t kFcntlDupFD = 0;
constexpr uint64_t kFcntlGetFL = 3;
constexpr uint64_t kFcntlSetFL = 4;
constexpr uint64_t kFcntlDupFDCloExec = 1030;
constexpr uint64_t kOpenCreate = 0100;
constexpr uint64_t kOpenExclusive = 0200;
constexpr uint64_t kOpenTruncate = 01000;
constexpr uint64_t kOpenAppend = 02000;
constexpr uint64_t kOpenNonBlock = 04000;
constexpr uint64_t kOpenDirectory = 0200000;
constexpr uint64_t kOpenNoFollow = 0400000;
constexpr uint64_t kOpenTmpFileBit = 020000000; // __O_TMPFILE (O_TMPFILE is it | O_DIRECTORY)
// Flags the kernel accepts but does not act on: TTY / large-file / durability
// advisory bits that GNU userland (gzip/grep/tar/coreutils, autotools configure)
// routinely ORs into open()/openat(). The open path only inspects the acted-upon
// flags above, so these are naturally ignored; they are listed here purely so the
// unsupported-flag guard does not reject the whole open with EINVAL.
constexpr uint64_t kOpenNoCtty = 0400;        // O_NOCTTY    (no controlling-tty semantics here)
constexpr uint64_t kOpenLargeFile = 0100000;  // O_LARGEFILE (file offsets are always 64-bit)
constexpr uint64_t kOpenDsync = 010000;       // O_DSYNC
constexpr uint64_t kOpenAsync = 020000;       // O_ASYNC
constexpr uint64_t kOpenDirect = 040000;      // O_DIRECT
constexpr uint64_t kOpenNoAtime = 01000000;   // O_NOATIME
constexpr uint64_t kOpenSync = 04010000;      // O_SYNC / O_RSYNC
// O_PATH (also O_SEARCH / O_EXEC in the mlibc ABI): a "reference-only" open.
// gnulib/tar/coreutils open directories with O_SEARCH to obtain a fd used purely
// for fchdir()/openat()/fstat() (never read()/write()). InstantOS has no separate
// path-handle type, so treat it as an ordinary open; the resulting directory fd
// works for exactly those operations (verified: fstat/fd_path/chdir all succeed).
constexpr uint64_t kOpenPath = 010000000;     // O_PATH / O_SEARCH / O_EXEC
constexpr uint64_t kOpenIgnoredFlags = kOpenNoCtty | kOpenLargeFile | kOpenDsync |
    kOpenAsync | kOpenDirect | kOpenNoAtime | kOpenSync | kOpenPath;
constexpr uint64_t kOpenSupportedFlags = kOpenAccessModeMask | kOpenCreate | kOpenExclusive |
    kOpenTruncate | kOpenAppend | kOpenNonBlock | kOpenDirectory | kOpenNoFollow |
    kOpenCloseOnExec | kOpenIgnoredFlags;
constexpr uint32_t kModeReadBits = 0444;
constexpr uint32_t kModeWriteBits = 0222;
constexpr uint32_t kModeExecBits = 0111;
constexpr int16_t kPollIn = 0x0001;
constexpr int16_t kPollOut = 0x0004;
constexpr int16_t kPollErr = 0x0008;
constexpr int16_t kPollHup = 0x0010;
constexpr int16_t kPollNval = 0x0020;

enum class PathCopyStatus {
    Ok,
    Invalid,
    Empty,
    TooLong,
};

// A pipe's state is under its own lock: reads and writes run without the big
// kernel lock (sys_read/sys_write), opens and closes with both. Nothing that
// can fault or sleep happens under it (the bytes go through kernel buffers).
struct PipeObject {
    char buffer[kPipeBufferSize];
    uint64_t head;
    uint64_t tail;
    uint64_t size;
    uint32_t refs;
    uint32_t readOpen;
    uint32_t writeOpen;
    Spinlock lock{"pipe"};
};

struct PipeEndpoint {
    PipeObject* pipe;
    bool writeEnd;
    bool nonBlock;   // O_NONBLOCK: read/write return -EAGAIN instead of blocking
    bool readWrite = false;   // a FIFO opened O_RDWR: both ends in one (writeEnd is false)
};

// Internal sentinels returned by pipeRead/pipeWrite through the int64_t ops ABI.
// They are distinct negative values so sys_read/sys_write can translate them to
// the correct userspace errno (a plain -1 would collapse EAGAIN, EPIPE, and
// EBADF together). They intentionally sit outside the small positive range of a
// real byte count.
constexpr int64_t kPipeErrAgain = -static_cast<int64_t>(SysErrAgain);   // -11 (EAGAIN)
constexpr int64_t kPipeErrIntr = -static_cast<int64_t>(SysErrInterrupted);   // -4: a signal to act on
constexpr int64_t kPipeErrPipe = -static_cast<int64_t>(SysErrBrokenPipe);   // -32 (EPIPE; 29, SysErrPipe, is ESPIPE, which this used to report)

// Named-FIFO registry: all opens of the same on-disk FIFO (identified by its
// filesystem + inode) share one PipeObject ring buffer, so a writer and reader
// that open the same path actually communicate. Anonymous pipes do not use this
// table (they create their own PipeObject directly).
struct FifoEntry {
    FileSystem* fs;
    uint64_t inode;
    PipeObject* pipe;
};
constexpr int kMaxFifos = 32;
FifoEntry gFifos[kMaxFifos] = {};

PipeObject* fifoLookup(FileSystem* fs, uint64_t inode) {
    for (int i = 0; i < kMaxFifos; ++i) {
        if (gFifos[i].pipe && gFifos[i].fs == fs && gFifos[i].inode == inode) {
            return gFifos[i].pipe;
        }
    }
    return nullptr;
}

PipeObject* fifoGetOrCreate(FileSystem* fs, uint64_t inode) {
    PipeObject* existing = fifoLookup(fs, inode);
    if (existing) return existing;
    for (int i = 0; i < kMaxFifos; ++i) {
        if (!gFifos[i].pipe) {
            PipeObject* pipe = new PipeObject();
            if (!pipe) return nullptr;
            pipe->head = pipe->tail = pipe->size = 0;
            pipe->refs = 0;
            pipe->readOpen = 0;
            pipe->writeOpen = 0;
            gFifos[i].fs = fs;
            gFifos[i].inode = inode;
            gFifos[i].pipe = pipe;
            return pipe;
        }
    }
    return nullptr;
}

void fifoForget(PipeObject* pipe) {
    for (int i = 0; i < kMaxFifos; ++i) {
        if (gFifos[i].pipe == pipe) {
            gFifos[i].pipe = nullptr;
            gFifos[i].fs = nullptr;
            gFifos[i].inode = 0;
        }
    }
}

void traceStr(const char* text) {
    Cereal::get().write(text);
}

void traceDec(uint64_t value) {
    char buf[21];
    int pos = 0;
    if (value == 0) {
        Cereal::get().write('0');
        return;
    }

    while (value > 0 && pos < static_cast<int>(sizeof(buf))) {
        buf[pos++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    }

    while (pos > 0) {
        Cereal::get().write(buf[--pos]);
    }
}

void tracePrintableChar(char c) {
    if (c == '\n') {
        Cereal::get().write("\\n");
    } else if (c == '\r') {
        Cereal::get().write("\\r");
    } else if (c == '\b') {
        Cereal::get().write("\\b");
    } else if (c == '\t') {
        Cereal::get().write("\\t");
    } else {
        Cereal::get().write(c);
    }
}

bool appendPathChar(char* out, uint64_t& len, char c) {
    if (len >= 255) {
        return false;
    }
    out[len++] = c;
    out[len] = '\0';
    return true;
}

bool appendPathSegment(char* out, uint64_t& len, const char* segment, uint64_t segmentLen) {
    if (segmentLen == 0 || (segmentLen == 1 && segment[0] == '.')) {
        return true;
    }
    if (segmentLen == 2 && segment[0] == '.' && segment[1] == '.') {
        if (len > 1) {
            if (out[len - 1] == '/') {
                len--;
            }
            while (len > 1 && out[len - 1] != '/') {
                len--;
            }
            if (len > 1 && out[len - 1] == '/') {
                len--;
            }
            out[len] = '\0';
        }
        return true;
    }

    if (len > 1 && !appendPathChar(out, len, '/')) {
        return false;
    }
    for (uint64_t i = 0; i < segmentLen; ++i) {
        if (!appendPathChar(out, len, segment[i])) {
            return false;
        }
    }
    return true;
}

bool normalizeAbsolutePath(const char* input, char* out) {
    if (!input || input[0] != '/') {
        return false;
    }

    uint64_t outLen = 0;
    if (!appendPathChar(out, outLen, '/')) {
        return false;
    }

    uint64_t index = 1;
    while (input[index]) {
        while (input[index] == '/') {
            index++;
        }
        const uint64_t start = index;
        while (input[index] && input[index] != '/') {
            index++;
        }
        if (!appendPathSegment(out, outLen, input + start, index - start)) {
            return false;
        }
    }

    if (outLen == 0) {
        out[0] = '/';
        out[1] = '\0';
    }
    return true;
}

bool rawPathRequiresDirectory(const char* path) {
    if (!path) {
        return false;
    }

    uint64_t len = 0;
    bool sawNonSlash = false;
    while (path[len]) {
        if (path[len] != '/') {
            sawNonSlash = true;
        }
        len++;
    }
    return sawNonSlash && len > 0 && path[len - 1] == '/';
}

bool dirEntryIsDotOrDotDot(const ::DirEntry& entry) {
    return (entry.name[0] == '.' && entry.name[1] == '\0') ||
           (entry.name[0] == '.' && entry.name[1] == '.' && entry.name[2] == '\0');
}

bool parentPathOf(const char* path, char* parent) {
    if (!path || path[0] != '/') {
        return false;
    }

    uint64_t len = 0;
    while (path[len]) {
        len++;
    }
    if (len == 0) {
        return false;
    }

    uint64_t slash = len;
    while (slash > 0 && path[slash - 1] != '/') {
        slash--;
    }
    if (slash == 0) {
        return false;
    }
    if (slash == 1) {
        parent[0] = '/';
        parent[1] = '\0';
        return true;
    }

    for (uint64_t i = 0; i < slash - 1; ++i) {
        parent[i] = path[i];
    }
    parent[slash - 1] = '\0';
    return true;
}

bool pathParentIsNonDirectory(const char* path) {
    char parent[256];
    if (!parentPathOf(path, parent)) {
        return false;
    }

    FileStats parentStats {};
    return VFS::get().stat(parent, &parentStats) == 0 && parentStats.type != FileType::Directory;
}

bool pathParentDeniesSearch(const char* path) {
    char parent[256];
    if (!parentPathOf(path, parent)) {
        return false;
    }

    FileStats parentStats {};
    return VFS::get().stat(parent, &parentStats) == 0 &&
           parentStats.type == FileType::Directory &&
           (parentStats.mode & kModeExecBits) == 0;
}

bool pathParentDeniesWrite(const char* path) {
    char parent[256];
    if (!parentPathOf(path, parent)) {
        return false;
    }

    FileStats parentStats {};
    return VFS::get().stat(parent, &parentStats) == 0 &&
           parentStats.type == FileType::Directory &&
           (parentStats.mode & kModeWriteBits) == 0;
}

// EROFS comes before EACCES and the existence checks, as on Linux, where a
// read-only mount refuses a write before it looks at permissions.
bool readOnlyEntry(const char* path) { return VFS::get().isReadOnly(path, true); }
bool readOnlyNode(const char* path) { return VFS::get().isReadOnly(path, false); }

uint64_t missingPathError(const char* path) {
    if (VFS::get().getLastError() == SysErrLoop) {
        return syscall_error(SysErrLoop);
    }
    return syscall_error(pathParentIsNonDirectory(path) ? SysErrNotDirectory : SysErrNoEntry);
}

bool trailingSlashRejectsNonDirectory(const char* path, bool requiresDirectory) {
    if (!requiresDirectory) {
        return false;
    }

    FileStats stats {};
    return VFS::get().stat(path, &stats) == 0 && stats.type != FileType::Directory;
}

bool makeAbsolutePathImpl(const char* path, char* out) {
    if (!path || path[0] == '\0') {
        return false;
    }

    char combined[512];
    uint64_t len = 0;
    if (path[0] == '/') {
        while (path[len] && len < sizeof(combined) - 1) {
            combined[len] = path[len];
            len++;
        }
        if (path[len]) {
            return false;
        }
        combined[len] = '\0';
        return normalizeAbsolutePath(combined, out);
    }

    Process* current = Scheduler::get().getCurrentProcess();
    const char* cwd = current ? current->getCwd() : "/";
    while (cwd[len] && len < sizeof(combined) - 1) {
        combined[len] = cwd[len];
        len++;
    }
    if (cwd[len]) {
        return false;
    }
    if (len == 0 || combined[len - 1] != '/') {
        if (len >= sizeof(combined) - 1) {
            return false;
        }
        combined[len++] = '/';
    }
    for (uint64_t i = 0; path[i]; ++i) {
        if (len >= sizeof(combined) - 1) {
            return false;
        }
        combined[len++] = path[i];
    }
    combined[len] = '\0';
    return normalizeAbsolutePath(combined, out);
}

PathCopyStatus copyUserPathDetailed(uint64_t path, char* pathname, bool* requiresDirectory = nullptr) {
    if (requiresDirectory) {
        *requiresDirectory = false;
    }
    // A path the native directory calls resolved (abi/dir.cpp, through
    // Syscall::abiFileCall): a kernel buffer, already absolute.
    if (Process* p = Scheduler::get().getCurrentProcess()) {
        for (const char* k : p->abiKernelPaths) {
            if (k && path == reinterpret_cast<uint64_t>(k)) {
                strncpy(pathname, k, 255);
                pathname[255] = '\0';
                if (requiresDirectory) *requiresDirectory = rawPathRequiresDirectory(k);
                return PathCopyStatus::Ok;
            }
        }
    }
    if (!Syscall::isValidUserPointer(path, 1)) {
        return PathCopyStatus::Invalid;
    }

    char raw[256];
    for (uint64_t i = 0; i < sizeof(raw); ++i) {
        char c = '\0';
        if (!Syscall::copyFromUser(&c, path + i, 1)) {
            return PathCopyStatus::Invalid;
        }
        raw[i] = c;
        if (c == '\0') {
            if (i == 0) {
                return PathCopyStatus::Empty;
            }
            if (requiresDirectory) {
                *requiresDirectory = rawPathRequiresDirectory(raw);
            }
            return makeAbsolutePathImpl(raw, pathname) ? PathCopyStatus::Ok : PathCopyStatus::TooLong;
        }
    }
    return PathCopyStatus::TooLong;
}

uint64_t pathCopyError(PathCopyStatus status) {
    return syscall_error(status == PathCopyStatus::TooLong ? SysErrNameTooLong : SysErrInvalid);
}

// There is no /proc, but /proc/self/exe is what programs (Rust's current_exe,
// Ladybird) use to find themselves: it names the program's own file here.
bool isProcSelfExe(const char* pathname) {
    const char* self = "/proc/self/exe";
    size_t i = 0;
    for (; self[i] && pathname[i] == self[i]; i++) {
    }
    return self[i] == 0 && pathname[i] == 0;
}

bool copyUserPathOrError(uint64_t path, char* pathname, uint64_t& error, bool* requiresDirectory = nullptr,
                         bool followSelfExe = true) {
    const PathCopyStatus status = copyUserPathDetailed(path, pathname, requiresDirectory);
    if (status == PathCopyStatus::Ok) {
        if (followSelfExe && isProcSelfExe(pathname)) {
            Process* current = Scheduler::get().getCurrentProcess();
            const char* exe = current ? current->getExePath() : "";
            size_t i = 0;
            for (; exe[i] && i < 255; i++) pathname[i] = exe[i];
            pathname[i] = 0;
        }
        return true;
    }
    error = pathCopyError(status);
    return false;
}

uint32_t fileRightsFromOpenFlags(uint64_t flags) {
    uint32_t rights = HandleRightDuplicate;

    switch (flags & kOpenAccessModeMask) {
        case kOpenWriteOnly:
            rights |= HandleRightWrite;
            break;
        case kOpenReadWrite:
            rights |= HandleRightRead | HandleRightWrite;
            break;
        default:
            rights |= HandleRightRead;
            break;
    }

    return rights;
}

bool openFlagsAllowedByMode(uint64_t flags, uint32_t mode) {
    const bool truncates = (flags & kOpenTruncate) != 0;
    switch (flags & kOpenAccessModeMask) {
        case kOpenWriteOnly:
            return (mode & kModeWriteBits) != 0;
        case kOpenReadWrite:
            return (mode & kModeReadBits) != 0 && (mode & kModeWriteBits) != 0;
        default:
            return (mode & kModeReadBits) != 0 && (!truncates || (mode & kModeWriteBits) != 0);
    }
}

void wakePipeWaiters(const void* pipe = nullptr) {
    if (pipe) {
        Scheduler::get().wakeChannel(pipe);
    } else {
        Scheduler::get().wakeAllBlockedProcesses();
    }
}

bool blockCurrentForPipe(const void* pipe = nullptr) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) {
        return false;
    }

    if (pipe) {
        current->beginWaitChannels();
        current->addWaitChannel(pipe);
    }
    current->setState(ProcessState::Blocked);
    Scheduler::get().scheduleFromSyscall();
    current->endWaitChannels();
    return true;
}

PipeEndpoint* pipeEndpoint(VNode* node) {
    return node ? reinterpret_cast<PipeEndpoint*>(node->getData()) : nullptr;
}

extern VNodeOps pipeOps;

// read()/write() of these run without the big kernel lock once the handle is
// found and pinned: anonymous pipes and FIFOs, and eventfds (their objects
// have locks of their own).
bool runsWithoutBkl(FileDescriptor* fd) {
    VNode* node = fd ? fd->getNode() : nullptr;
    return node && (node->ops == &pipeOps || evt::isCounterNode(node));
}

// Resolve a process handle to its pipe/FIFO endpoint, or nullptr if the handle
// is not a pipe. Used by fcntl(F_GETFL/F_SETFL) to read and toggle O_NONBLOCK.
PipeEndpoint* pipeEndpointFromHandle(Process* current, uint64_t handle) {
    if (!current) {
        return nullptr;
    }
    HandleEntry* entry = current->getHandle(handle);
    if (!entry || entry->type != HandleType::File) {
        return nullptr;
    }
    auto* fileFd = reinterpret_cast<FileDescriptor*>(entry->object);
    VNode* node = fileFd ? fileFd->getNode() : nullptr;
    if (!node || node->getType() != FileType::Pipe) {
        return nullptr;
    }
    return pipeEndpoint(node);
}

// The O_NONBLOCK of an eventfd or inotify descriptor, or nullptr.
bool* eventNonBlockFlag(Process* current, uint64_t handle) {
    HandleEntry* entry = current ? current->getHandle(handle) : nullptr;
    if (!entry || entry->type != HandleType::File) return nullptr;
    auto* fd = reinterpret_cast<FileDescriptor*>(entry->object);
    return fd ? evt::nonBlockFlag(fd->getNode()) : nullptr;
}

int16_t pollPipe(PipeEndpoint* endpoint, int16_t events) {
    if (!endpoint || !endpoint->pipe) {
        return kPollNval;
    }

    PipeObject* pipe = endpoint->pipe;
    int16_t revents = 0;
    if (endpoint->readWrite) {
        // It is its own reader and writer, so neither end is ever closed.
        if ((events & kPollIn) && pipe->size > 0) revents |= kPollIn;
        if ((events & kPollOut) && pipe->size < kPipeBufferSize) revents |= kPollOut;
        return revents;
    }
    if (endpoint->writeEnd) {
        if (pipe->readOpen == 0) {
            revents |= kPollErr;
        } else if ((events & kPollOut) && pipe->size < kPipeBufferSize) {
            revents |= kPollOut;
        }
    } else {
        if ((events & kPollIn) && (pipe->size > 0 || pipe->writeOpen == 0)) {
            revents |= kPollIn;
        }
        if (pipe->writeOpen == 0) {
            revents |= kPollHup;
        }
    }
    return revents;
}

int16_t pollMessageQueue(MessageQueueObject* queue, const HandleEntry& entry, int16_t events) {
    if (!queue) {
        return kPollNval;
    }

    int16_t revents = 0;
    if ((events & kPollIn) && (entry.rights & HandleRightRead) && queue->hasMessages()) {
        revents |= kPollIn;
    }
    if ((events & kPollOut) && (entry.rights & HandleRightWrite) &&
        queue->pendingCount() < MessageQueueObject::MaxMessages) {
        revents |= kPollOut;
    }
    return revents;
}

// The kernel object whose changes can end a poll on `fd` (Process::addWaitChannel),
// or nullptr when it cannot be named: then any event ends the wait.
const void* pollChannel(Process* current, const PollFD& fd);

int16_t pollHandle(Process* current, const PollFD& fd) {
    if (fd.fd < 0) {
        return 0;
    }

    uint64_t resolved = static_cast<uint64_t>(fd.fd);
    bool boundStdio = false;
    if ((fd.fd == 0 || fd.fd == 1 || fd.fd == 2) && current) {
        uint64_t encoded = HandleTable::encodeHandle(HandleType::File, fd.fd);
        if (current->getHandle(encoded) != nullptr) {
            resolved = encoded;
            boundStdio = true;
        }
    }

    if (!boundStdio && fd.fd == 0) {
        USBInput::get().poll();
        Keyboard::get().servicePendingInput();
        return (fd.events & kPollIn) && Keyboard::get().hasKey() ? kPollIn : 0;
    }
    if (!boundStdio && (fd.fd == 1 || fd.fd == 2)) {
        return (fd.events & kPollOut) ? kPollOut : 0;
    }

    if (!current) {
        return kPollNval;
    }

    auto* entry = current->getHandle(resolved);
    if (!entry) {
        return kPollNval;
    }

    if (entry->type == HandleType::EventQueue) {
        return pollMessageQueue(
            reinterpret_cast<MessageQueueObject*>(entry->object),
            *entry,
            fd.events
        );
    }
    if (entry->type == HandleType::Service) {
        auto* service = reinterpret_cast<ServiceObject*>(entry->object);
        return pollMessageQueue(service ? service->getQueue() : nullptr, *entry, fd.events);
    }
    if (unixsock::isUnixEntry(entry)) {
        return unixsock::poll(entry->object, fd.events);
    }
    if (entry->type == HandleType::Socket) {
        return pollSocketHandle(entry->object, entry->rights, fd.events);
    }
    if (entry->type != HandleType::File) {
        return kPollNval;
    }

    auto* fileFd = reinterpret_cast<FileDescriptor*>(entry->object);
    VNode* node = fileFd ? fileFd->getNode() : nullptr;
    if (!node) {
        return kPollNval;
    }

    if (node->getType() == FileType::Pipe) {
        return pollPipe(pipeEndpoint(node), fd.events);
    }
    if (drm::isDrmNode(node)) {
        return drm::poll(node, fd.events);   // sync_files and dma-bufs wait for the GPU
    }
    if (evt::isEventNode(node)) {
        return evt::poll(current, node, fd.events);
    }

    if (node->getType() == FileType::CharDevice) {
        if (PtyDevice* m = ptyDeviceFromMasterNode(node)) {
            return m->pollMaster(fd.events);
        }
        if (PtyDevice* s = ptyDeviceFromSlaveNode(node)) {
            return s->pollSlave(fd.events);
        }
    }

    int16_t revents = 0;
    if ((fd.events & kPollIn) && (entry->rights & HandleRightRead)) {
        revents |= kPollIn;
    }
    if ((fd.events & kPollOut) && (entry->rights & HandleRightWrite)) {
        revents |= kPollOut;
    }
    return revents;
}

int pipeClose(VNode* node) {
    PipeEndpoint* endpoint = pipeEndpoint(node);
    if (!endpoint) {
        return 0;
    }

    PipeObject* pipe = endpoint->pipe;
    if (pipe) {
        pipe->lock.lock();
        if (endpoint->writeEnd || endpoint->readWrite) {
            if (pipe->writeOpen > 0) {
                pipe->writeOpen--;
            }
        }
        if (!endpoint->writeEnd && pipe->readOpen > 0) {
            pipe->readOpen--;
        }

        if (pipe->refs > 0) {
            pipe->refs--;
        }
        const bool last = pipe->refs == 0;
        pipe->lock.unlock();
        // The last endpoint: nobody else can be inside it.
        if (last) {
            fifoForget(pipe);  // no-op for anonymous pipes (not registered)
            delete pipe;
        }
    }

    delete endpoint;
    node->setData(nullptr);
    wakePipeWaiters(pipe);   // only compared, never followed: it may be gone
    return 0;
}

int64_t pipeRead(VNode* node, void* buffer, uint64_t size, uint64_t) {
    PipeEndpoint* endpoint = pipeEndpoint(node);
    if (!endpoint || endpoint->writeEnd || !buffer) {
        return -1;
    }
    if (size == 0) {
        return 0;
    }

    PipeObject* pipe = endpoint->pipe;
    Process* current = Scheduler::get().getCurrentProcess();
    if (!pipe || !current) {
        return -1;
    }

    for (;;) {
        // Named before looking (see Process::addWaitChannel).
        current->beginWaitChannels();
        current->addWaitChannel(pipe);
        pipe->lock.lock();
        if (pipe->size > 0) {
            break;
        }
        const bool eof = pipe->writeOpen == 0;
        pipe->lock.unlock();
        if (eof || endpoint->nonBlock) {
            current->endWaitChannels();
            // EOF: no writers remain and the buffer is drained. O_NONBLOCK: a
            // would-be-blocking read on an empty pipe with live writers
            // returns EAGAIN instead of sleeping.
            return eof ? 0 : kPipeErrAgain;
        }
        if (Scheduler::get().blockForChannels(current)) {
            Scheduler::get().scheduleFromSyscall();
        }
        current->endWaitChannels();
        // A signal to act on: EINTR (or the read starts again, SA_RESTART).
        if (current->hasDeliverableSignal() || current->killPending()) {
            return kPipeErrIntr;
        }
    }

    // The lock is held.
    uint64_t copied = size < pipe->size ? size : pipe->size;
    char* out = reinterpret_cast<char*>(buffer);
    const uint64_t first = copied < kPipeBufferSize - pipe->tail ? copied : kPipeBufferSize - pipe->tail;
    memcpy(out, pipe->buffer + pipe->tail, first);
    memcpy(out + first, pipe->buffer, copied - first);
    pipe->tail = (pipe->tail + copied) % kPipeBufferSize;
    pipe->size -= copied;
    pipe->lock.unlock();
    current->endWaitChannels();

    wakePipeWaiters(pipe);
    return static_cast<int64_t>(copied);
}

int64_t pipeWrite(VNode* node, const void* buffer, uint64_t size, uint64_t) {
    PipeEndpoint* endpoint = pipeEndpoint(node);
    if (!endpoint || !(endpoint->writeEnd || endpoint->readWrite) || !buffer) {
        return -1;
    }
    if (size == 0) {
        return 0;
    }

    PipeObject* pipe = endpoint->pipe;
    Process* current = Scheduler::get().getCurrentProcess();
    if (!pipe || !current) {
        return -1;
    }

    // Writing to a pipe whose read end is fully closed is a broken pipe: POSIX
    // requires SIGPIPE to be raised on the writer and, if the signal is caught
    // or ignored, write() to fail with EPIPE. Raise it once here (on the calling
    // process, with the big kernel lock: this may run without it) and let the
    // caller translate the sentinel into -EPIPE.
    auto brokenPipe = [&](uint64_t alreadyWritten) -> int64_t {
        if (alreadyWritten > 0) {
            return static_cast<int64_t>(alreadyWritten);
        }
        KernelLock::enter(KernelLock::kSiteOther);
        current->sendSignal(SIGPIPE);
        KernelLock::leave();
        return kPipeErrPipe;
    };

    uint64_t written = 0;
    const char* in = reinterpret_cast<const char*>(buffer);
    while (written < size) {
        current->beginWaitChannels();
        current->addWaitChannel(pipe);
        pipe->lock.lock();
        if (pipe->readOpen == 0) {
            pipe->lock.unlock();
            current->endWaitChannels();
            return brokenPipe(written);
        }
        if (pipe->size == kPipeBufferSize) {
            pipe->lock.unlock();
            // O_NONBLOCK: never sleep. If nothing has been written yet the call
            // fails with EAGAIN; otherwise return the partial count so the caller
            // can retry the remainder.
            if (endpoint->nonBlock) {
                current->endWaitChannels();
                return written > 0 ? static_cast<int64_t>(written) : kPipeErrAgain;
            }
            if (Scheduler::get().blockForChannels(current)) {
                Scheduler::get().scheduleFromSyscall();
            }
            current->endWaitChannels();
            if (current->hasDeliverableSignal() || current->killPending()) {
                return written > 0 ? static_cast<int64_t>(written) : kPipeErrIntr;
            }
            continue;
        }

        const uint64_t room = kPipeBufferSize - pipe->size;
        const uint64_t n = size - written < room ? size - written : room;
        const uint64_t first = n < kPipeBufferSize - pipe->head ? n : kPipeBufferSize - pipe->head;
        memcpy(pipe->buffer + pipe->head, in + written, first);
        memcpy(pipe->buffer, in + written + first, n - first);
        pipe->head = (pipe->head + n) % kPipeBufferSize;
        pipe->size += n;
        written += n;
        pipe->lock.unlock();
        current->endWaitChannels();
        wakePipeWaiters(pipe);
    }

    return static_cast<int64_t>(written);
}

int pipeStat(VNode*, FileStats* stats) {
    if (!stats) {
        return -1;
    }
    memset(stats, 0, sizeof(*stats));
    stats->type = FileType::Pipe;
    stats->mode = 0010000 | 0600;
    stats->links = 1;
    return 0;
}

bool copyStatToUser(const FileStats& fileStats, uint64_t statbuf) {
    Stat stat {};
    stat.st_dev = fileStats.dev;
    stat.st_ino = fileStats.inode;
    stat.st_mode = fileStats.mode;
    stat.st_nlink = fileStats.links;
    stat.st_uid = fileStats.uid;
    stat.st_gid = fileStats.gid;
    stat.st_rdev = fileStats.rdev;
    stat.st_size = fileStats.size;
    stat.st_blksize = 4096;
    stat.st_blocks = (fileStats.size + 511) / 512;
    stat.st_atime = fileStats.atime;
    stat.st_mtime = fileStats.mtime;
    stat.st_ctime = fileStats.ctime;

    if (fileStats.type == FileType::Directory) {
        stat.st_mode |= 0040000;
    } else if (fileStats.type == FileType::CharDevice) {
        stat.st_mode |= 0020000;
    } else if (fileStats.type == FileType::BlockDevice) {
        stat.st_mode |= 0060000;
    } else if (fileStats.type == FileType::Pipe) {
        stat.st_mode |= 0010000;
    } else if (fileStats.type == FileType::Symlink) {
        stat.st_mode |= 0120000;
    } else if (fileStats.type == FileType::Socket) {
        stat.st_mode |= 0140000;
    } else {
        stat.st_mode |= 0100000;
    }

    return Syscall::copyToUser(statbuf, &stat, sizeof(Stat));
}

VNodeOps pipeOps {
    nullptr,
    pipeClose,
    pipeRead,
    pipeWrite,
    pipeStat,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr
};

// ---- PTY open helpers -----------------------------------------------------

bool pathEquals(const char* a, const char* b) {
    int i = 0;
    while (a[i] || b[i]) {
        if (a[i] != b[i]) {
            return false;
        }
        i++;
    }
    return true;
}

// Match "/dev/pts/<n>" and return the index, or false.
bool matchPtsPath(const char* path, uint32_t* index) {
    const char* prefix = "/dev/pts/";
    int i = 0;
    while (prefix[i]) {
        if (path[i] != prefix[i]) {
            return false;
        }
        i++;
    }
    if (path[i] == '\0') {
        return false;
    }
    uint32_t value = 0;
    for (; path[i]; i++) {
        if (path[i] < '0' || path[i] > '9') {
            return false;
        }
        value = value * 10 + static_cast<uint32_t>(path[i] - '0');
        if (value >= kMaxPtys) {
            return false;
        }
    }
    *index = value;
    return true;
}

// Allocate a fresh PTY pair, returning the master fd handle in the calling
// process (used for /dev/ptmx).
uint64_t openPtyMaster(Process* current, uint64_t flags) {
    PtyDevice* dev = PtyManager::get().allocate();
    if (!dev) {
        return syscall_error(SysErrNoMemory);
    }
    VNode* node = PtyManager::get().createMasterNode(dev);
    if (!node) {
        PtyManager::get().release(dev);
        return syscall_error(SysErrNoMemory);
    }
    FileDescriptor* fd = new FileDescriptor(node, static_cast<int>(flags));
    if (!fd) {
        gPtyMasterOps.close(node);
        delete node;
        return syscall_error(SysErrNoMemory);
    }
    uint64_t handle = current->allocateFD(fd, HandleRightRead | HandleRightWrite | HandleRightDuplicate,
                                          (flags & kOpenCloseOnExec) != 0);
    if (handle == static_cast<uint64_t>(-1)) {
        VFS::get().close(fd);
        return syscall_error(SysErrNoMemory);
    }
    return handle;
}

// One open of the DRM render node: a DRM file of its own (handles, GPU
// address space), destroyed when the last descriptor of it closes.
uint64_t openRenderNode(Process* current, uint64_t flags) {
    VNode* node = drm::createFileNode();
    if (!node) {
        return syscall_error(drm::available() ? SysErrNoMemory : SysErrNoDevice);
    }
    FileDescriptor* fd = new FileDescriptor(node, static_cast<int>(flags), "/dev/dri/renderD128");
    if (!fd) {
        node->ops->close(node);
        delete node;
        return syscall_error(SysErrNoMemory);
    }
    uint64_t handle = current->allocateFD(fd, HandleRightRead | HandleRightWrite | HandleRightDuplicate,
                                          (flags & kOpenCloseOnExec) != 0);
    if (handle == static_cast<uint64_t>(-1)) {
        VFS::get().close(fd);
        return syscall_error(SysErrNoMemory);
    }
    return handle;
}

// Open the slave end of an existing pty by index (used for /dev/pts/N).
uint64_t openPtySlave(Process* current, uint32_t index, uint64_t flags) {
    PtyDevice* dev = PtyManager::get().deviceForIndex(index);
    if (!dev) {
        return syscall_error(SysErrNoEntry);
    }
    VNode* node = PtyManager::get().createSlaveNode(dev);
    if (!node) {
        return syscall_error(SysErrNoMemory);
    }
    FileDescriptor* fd = new FileDescriptor(node, static_cast<int>(flags));
    if (!fd) {
        gPtySlaveOps.close(node);
        delete node;
        return syscall_error(SysErrNoMemory);
    }
    uint64_t handle = current->allocateFD(fd, HandleRightRead | HandleRightWrite | HandleRightDuplicate,
                                          (flags & kOpenCloseOnExec) != 0);
    if (handle == static_cast<uint64_t>(-1)) {
        VFS::get().close(fd);
        return syscall_error(SysErrNoMemory);
    }
    return handle;
}

// Open a named FIFO. All opens of the same FIFO (keyed by fs+inode) share one
// PipeObject. POSIX blocking semantics: open(O_RDONLY) blocks until a writer is
// present and open(O_WRONLY) blocks until a reader is present (unless
// O_NONBLOCK); O_RDWR never blocks. Returns a handle over a pipe-endpoint VNode
// so the existing pipeRead/pipeWrite/pipeClose/pollPipe machinery applies.
uint64_t openFifo(Process* current, VNode* fifoNode, uint64_t flags) {
    PipeObject* pipe = fifoGetOrCreate(fifoNode->getFS(), fifoNode->getInode());
    if (!pipe) {
        return syscall_error(SysErrNoMemory);
    }

    const uint64_t access = flags & kOpenAccessModeMask;
    const bool wantWrite = (access == kOpenWriteOnly) || (access == kOpenReadWrite);
    const bool wantRead = (access != kOpenWriteOnly);  // RO or RW
    const bool nonBlock = (flags & kOpenNonBlock) != 0;

    // O_RDWR is one endpoint that reads and writes (Linux allows it; make's and
    // Ninja's FIFO jobserver open theirs that way). It counted as a writer but
    // could not write, and its close never gave the writer count back.
    auto* endpoint = new PipeEndpoint { pipe, wantWrite && !wantRead, nonBlock, wantWrite && wantRead };
    VNode* node = new VNode(nullptr, fifoNode->getInode(), FileType::Pipe);
    if (!endpoint || !node) {
        delete endpoint;
        delete node;
        return syscall_error(SysErrNoMemory);
    }
    node->refCount = 0;
    node->ops = &pipeOps;
    node->setData(endpoint);

    // Account this open against the shared pipe.
    pipe->lock.lock();
    pipe->refs++;
    if (wantRead) pipe->readOpen++;
    if (wantWrite) pipe->writeOpen++;
    pipe->lock.unlock();
    wakePipeWaiters();  // a new peer may unblock the other side's open()

    // POSIX rendezvous: a read-only open blocks until a writer exists; a
    // write-only open blocks until a reader exists. O_RDWR (wantRead &&
    // wantWrite) never blocks.
    if (!nonBlock) {
        if (access == 0) {  // O_RDONLY
            while (pipe->writeOpen == 0) {
                if (!blockCurrentForPipe()) break;
            }
        } else if (access == kOpenWriteOnly) {
            while (pipe->readOpen == 0) {
                if (!blockCurrentForPipe()) break;
            }
        }
    }

    FileDescriptor* fd = new FileDescriptor(node, static_cast<int>(flags));
    if (!fd) {
        pipeClose(node);
        delete node;
        return syscall_error(SysErrNoMemory);
    }

    uint32_t rights = HandleRightDuplicate;
    if (wantRead) rights |= HandleRightRead;
    if (wantWrite) rights |= HandleRightWrite;
    uint64_t handle = current->allocateFD(fd, rights, (flags & kOpenCloseOnExec) != 0);
    if (handle == static_cast<uint64_t>(-1)) {
        VFS::get().close(fd);
        return syscall_error(SysErrNoMemory);
    }
    return handle;
}
}

bool Syscall::makeAbsolutePath(const char* path, char* out) {
    return makeAbsolutePathImpl(path, out);
}

// write()'s work on a file handle; at >= 0: at that offset, the handle's own
// offset unchanged (pwrite).
static uint64_t writeToFile(Process* current, uint64_t fileHandle, uint64_t buf, uint64_t count, int64_t at) {
    FileDescriptor* fileFd = current->getFD(fileHandle, HandleRightWrite);
    if (!fileFd) return syscall_error(SysErrBadFile);
    PinnedFd pin(fileFd);
    // Ended before the pin, which needs the lock.
    KernelLock::Released unlocked(runsWithoutBkl(fileFd));

    char stackChunk[512];
    FileChunk big(fileFd, count);
    char* chunk = big.data ? big.data : stackChunk;
    const uint64_t chunkSize = big.data ? big.size : sizeof(stackChunk);
    uint64_t total = 0;
    while (total < count) {
        uint64_t toCopy = count - total;
        if (toCopy > chunkSize) {
            toCopy = chunkSize;
        }
        if (!Syscall::copyFromUser(chunk, buf + total, toCopy)) {
            return syscall_error(SysErrInvalid);
        }

        int64_t written = VFS::get().write(fileFd, chunk, toCopy, at >= 0 ? at + static_cast<int64_t>(total) : -1);
        if (written < 0) {
            VNode* node = fileFd->getNode();
            // A pipe/FIFO reports EAGAIN (nonblocking, would block) or EPIPE
            // (broken pipe) through distinct negative sentinels. Surface the
            // first-chunk error directly; a later chunk failing after progress
            // is reported as a short write below via `total`.
            if (written == kPipeErrAgain) {
                return total > 0 ? total : syscall_error(SysErrAgain);
            }
            if (written == kPipeErrIntr) {
                return total > 0 ? total : syscall_error(SysErrInterrupted);
            }
            if (written == kPipeErrPipe) {
                return total > 0 ? total : syscall_error(SysErrBrokenPipe);
            }
            if (total > 0) {
                return total;
            }
            if (node && node->getType() == FileType::Pipe) {
                return syscall_error(SysErrBrokenPipe);
            }
            if (node && node->getType() == FileType::Directory) {
                return syscall_error(SysErrIsDirectory);
            }
            return syscall_error(SysErrBadFile);
        }
        total += static_cast<uint64_t>(written);
        if (static_cast<uint64_t>(written) != toCopy) {
            break;
        }
    }

    return total;
}

// read()'s work on a file handle; at >= 0: at that offset, the handle's own
// offset unchanged (pread).
static uint64_t readFromFile(Process* current, uint64_t fileHandle, uint64_t buf, uint64_t count, int64_t at) {
    FileDescriptor* fileFd = current->getFD(fileHandle, HandleRightRead);
    if (!fileFd) return syscall_error(SysErrBadFile);
    PinnedFd pin(fileFd);
    KernelLock::Released unlocked(runsWithoutBkl(fileFd));

    char stackChunk[512];
    FileChunk big(fileFd, count);
    char* chunk = big.data ? big.data : stackChunk;
    const uint64_t chunkSize = big.data ? big.size : sizeof(stackChunk);
    uint64_t total = 0;
    while (total < count) {
        uint64_t toRead = count - total;
        if (toRead > chunkSize) {
            toRead = chunkSize;
        }

        int64_t bytesRead = VFS::get().read(fileFd, chunk, toRead, at >= 0 ? at + static_cast<int64_t>(total) : -1);
        if (bytesRead < 0) {
            if (total > 0) {
                return total;
            }
            // A nonblocking pipe/FIFO read with no data available reports EAGAIN.
            if (bytesRead == kPipeErrAgain) {
                return syscall_error(SysErrAgain);
            }
            if (bytesRead == kPipeErrIntr) {
                return syscall_error(SysErrInterrupted);
            }
            VNode* node = fileFd->getNode();
            if (Inotify::isNode(node)) return syscall_error(SysErrInvalid);   // no room for one event
            return syscall_error(node && node->getType() == FileType::Directory ? SysErrIsDirectory : SysErrBadFile);
        }
        if (bytesRead == 0) {
            break;
        }
        if (!Syscall::copyToUser(buf + total, chunk, static_cast<size_t>(bytesRead))) {
            return syscall_error(SysErrInvalid);
        }
        total += static_cast<uint64_t>(bytesRead);
        // (inotify's queue may be empty now: another read would sleep.)
        if (static_cast<uint64_t>(bytesRead) != toRead || Inotify::isNode(fileFd->getNode())) {
            break;
        }
    }

    return total;
}

uint64_t Syscall::sys_write(uint64_t fileHandle, uint64_t buf, uint64_t count) {
    // If the process has a real file handle bound to a stdio slot (e.g. a tty
    // inherited from its parent), route through it instead of the kernel
    // console. Bare integers 0/1/2 map to encoded File handles in those slots.
    Process* stdioProc = Scheduler::get().getCurrentProcess();
    if ((fileHandle == 1 || fileHandle == 2) && stdioProc) {
        uint64_t encoded = HandleTable::encodeHandle(HandleType::File, static_cast<int>(fileHandle));
        if (stdioProc->getHandle(encoded) != nullptr) {
            fileHandle = encoded;
        }
    }

    if (fileHandle == 1 || fileHandle == 2) {
        if (count == 0) return count;
        if (!isValidUserPointer(buf, count)) return syscall_error(SysErrInvalid);

        char chunk[256];
        uint64_t total = 0;
        while (total < count) {
            uint64_t toCopy = count - total;
            if (toCopy > sizeof(chunk)) {
                toCopy = sizeof(chunk);
            }
            if (!copyFromUser(chunk, buf + total, toCopy)) {
                return syscall_error(SysErrInvalid);
            }

            // The console writes every character to the log (serial and the
            // KernelLog ring) itself; a second copy here doubled every line of
            // console-less programs (all of Ladybird's) and overflowed the
            // ring on the PC, losing what it held. Once the compositor owns
            // the screen the console draws nothing, so the chunk goes to the
            // log in one piece without the big kernel lock (as below).
            if (Console::get().framebufferOutputOn()) {
                for (uint64_t i = 0; i < toCopy; i++) {
                    char temp[2] = { chunk[i], '\0' };
                    Console::get().drawText(temp);
                }
            } else {
                const uint32_t bklDepth = KernelLock::suspend();
                Cereal::get().write(chunk, toCopy);
                KernelLock::resume(bklDepth);
            }
            total += toCopy;
        }

        return count;
    }

    if (!isValidUserPointer(buf, count)) {
        return syscall_error(SysErrInvalid);
    }

    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);

    // write() on a socket is send() with no flags, as on Linux.
    if (HandleEntry* entry = current->getHandle(fileHandle); entry && entry->type == HandleType::Socket) {
        return sys_send(fileHandle, buf, count, 0);
    }
    return writeToFile(current, fileHandle, buf, count, -1);
}

uint64_t Syscall::sys_serial_write(uint64_t buf, uint64_t count) {
    if (count == 0) {
        return count;
    }
    if (!isValidUserPointer(buf, count)) {
        return syscall_error(SysErrInvalid);
    }

    char chunk[256];
    uint64_t total = 0;
    while (total < count) {
        uint64_t toCopy = count - total;
        if (toCopy > sizeof(chunk)) {
            toCopy = sizeof(chunk);
        }
        if (!copyFromUser(chunk, buf + total, toCopy)) {
            return syscall_error(SysErrInvalid);
        }

        // The UART drains at its own pace (a 256-byte chunk takes ~6 ms at
        // 38400 baud) and the log has its own lock: the big kernel lock would
        // only stall every other CPU meanwhile (a Ladybird run printing pages
        // held it for 6 ms a call). The copy above stays under it.
        // One piece per chunk: without the big kernel lock, writers on other
        // CPUs would otherwise interleave character by character (a test's
        // marker line came out mixed with another program's and was missed).
        const uint32_t bklDepth = KernelLock::suspend();
        Cereal::get().write(chunk, toCopy);
        KernelLock::resume(bklDepth);
        total += toCopy;
    }

    return count;
}

uint64_t Syscall::sys_read(uint64_t fileHandle, uint64_t buf, uint64_t count) {
    // Route stdin through a bound tty/file handle when one exists.
    Process* stdinProc = Scheduler::get().getCurrentProcess();
    if (fileHandle == 0 && stdinProc) {
        uint64_t encoded = HandleTable::encodeHandle(HandleType::File, 0);
        if (stdinProc->getHandle(encoded) != nullptr) {
            fileHandle = encoded;
        }
    }

    if (fileHandle == 0) {
        if (!isValidUserPointer(buf, count)) {
            traceStr("[stdin] read invalid user buffer count=");
            traceDec(count);
            traceStr("\n");
            return syscall_error(SysErrInvalid);
        }

        Process* current = Scheduler::get().getCurrentProcess();
        traceStr("[stdin] read begin pid=");
        traceDec(current ? current->getPID() : 0);
        traceStr(" name=");
        traceStr(current ? current->getName() : "<none>");
        traceStr(" count=");
        traceDec(count);
        traceStr("\n");

        size_t bytesRead = 0;

        while (bytesRead < count) {
            USBInput::get().poll();
            Keyboard::get().servicePendingInput();

            if (!Keyboard::get().hasKey()) {
                current = Scheduler::get().getCurrentProcess();
                if (!current) {
                    traceStr("[stdin] read no current process while blocking\n");
                    return syscall_error(SysErrInvalid);
                }

                traceStr("[stdin] read blocking pid=");
                traceDec(current->getPID());
                traceStr(" name=");
                traceStr(current->getName());
                traceStr(" bytes=");
                traceDec(bytesRead);
                traceStr("\n");
                current->setState(ProcessState::Blocked);
                Scheduler::get().scheduleFromSyscall();
                if (current->hasDeliverableSignal()) {
                    return bytesRead > 0 ? bytesRead : syscall_error(SysErrInterrupted);
                }
                traceStr("[stdin] read woke pid=");
                traceDec(current->getPID());
                traceStr(" name=");
                traceStr(current->getName());
                traceStr("\n");
                continue;
            }

            char c = Keyboard::get().getKey();

            if (!copyToUser(buf + bytesRead, &c, 1)) {
                traceStr("[stdin] read copy_to_user failed byte=");
                traceDec(bytesRead);
                traceStr("\n");
                return syscall_error(SysErrInvalid);
            }
            bytesRead++;
            traceStr("[stdin] read char=");
            tracePrintableChar(c);
            traceStr(" bytes=");
            traceDec(bytesRead);
            traceStr("\n");

            if (!Keyboard::get().hasKey()) {
                break;
            }
        }

        traceStr("[stdin] read end bytes=");
        traceDec(bytesRead);
        traceStr("\n");
        return bytesRead;
    }

    if (!isValidUserPointer(buf, count)) {
        return syscall_error(SysErrInvalid);
    }

    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);

    // read() on a socket is recv() with no flags.
    if (HandleEntry* entry = current->getHandle(fileHandle); entry && entry->type == HandleType::Socket) {
        return sys_recv(fileHandle, buf, count, 0);
    }
    return readFromFile(current, fileHandle, buf, count, -1);
}

// pread/pwrite: a file at an offset, its handle's own offset left alone, so
// threads sharing a descriptor do not race (mlibc used seek, read, seek back).
// Pipes, sockets, terminals and devices: ESPIPE, as on Linux.
static uint64_t positionedIo(Process* current, uint64_t fileHandle, uint64_t buf, uint64_t count, uint64_t offset, bool write) {
    if (!current) return syscall_error(SysErrInvalid);
    if (static_cast<int64_t>(offset) < 0) return syscall_error(SysErrInvalid);
    if (!Syscall::isValidUserPointer(buf, count)) return syscall_error(SysErrInvalid);
    HandleEntry* entry = current->getHandle(fileHandle);
    if (!entry || entry->type != HandleType::File) {
        return syscall_error(entry && entry->type == HandleType::Socket ? SysErrPipe : SysErrBadFile);
    }
    FileDescriptor* fd = current->getFD(fileHandle);
    if (!fd) return syscall_error(SysErrBadFile);
    VNode* node = fd->getNode();
    if (!node || node->getType() == FileType::Pipe || node->getType() == FileType::CharDevice) {
        return syscall_error(SysErrPipe);
    }
    return write ? writeToFile(current, fileHandle, buf, count, static_cast<int64_t>(offset))
                 : readFromFile(current, fileHandle, buf, count, static_cast<int64_t>(offset));
}

uint64_t Syscall::sys_pread(uint64_t fileHandle, uint64_t buf, uint64_t count, uint64_t offset) {
    return positionedIo(Scheduler::get().getCurrentProcess(), fileHandle, buf, count, offset, false);
}

uint64_t Syscall::sys_pwrite(uint64_t fileHandle, uint64_t buf, uint64_t count, uint64_t offset) {
    return positionedIo(Scheduler::get().getCurrentProcess(), fileHandle, buf, count, offset, true);
}

uint64_t Syscall::sys_fd_path(uint64_t handle, uint64_t buf, uint64_t size) {
    // Report the absolute canonical path an fd was opened with. libc uses this
    // to resolve the *at family (openat/unlinkat/...) and fchdir against a real
    // dirfd: it fetches the directory's path, composes dir/relative, and calls
    // the existing path-based syscalls. Writes a NUL-terminated string; returns
    // its length (excluding the NUL) on success.
    if (size == 0 || !isValidUserPointer(buf, size)) {
        return syscall_error(SysErrInvalid);
    }
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);

    FileDescriptor* fd = current->getFD(handle);
    if (!fd) return syscall_error(SysErrBadFile);

    const char* p = fd->getPath();
    if (!p || p[0] == '\0') {
        // Pathless fd (pipe/socket/stdio): nothing to resolve against.
        return syscall_error(SysErrInvalid);
    }
    size_t len = 0;
    while (p[len]) len++;
    if (len + 1 > size) return syscall_error(SysErrRange);
    if (!copyToUser(buf, p, len + 1)) return syscall_error(SysErrInvalid);
    return len;
}

uint64_t Syscall::sys_open(uint64_t path, uint64_t flags, uint64_t mode) {
    char pathname[256];
    uint64_t error = 0;
    bool requiresDirectory = false;
    if (!copyUserPathOrError(path, pathname, error, &requiresDirectory)) {
        return error;
    }

    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);

    // O_TMPFILE (an unnamed file, made visible later by linkat of
    // /proc/self/fd/N): no file system here has it. Linux answers such a file
    // system with EOPNOTSUPP, which Qt (QTemporaryFile, QSaveFile) and glib take
    // as "make a named temporary file instead"; EINVAL made Qt's saves fail
    // once /proc existed (it tries O_TMPFILE only when /proc is there).
    if ((flags & kOpenTmpFileBit) != 0) {
        return syscall_error(SysErrOperationNotSupported);
    }
    if ((flags & ~kOpenSupportedFlags) != 0 || (flags & kOpenAccessModeMask) == kOpenAccessModeMask) {
        return syscall_error(SysErrInvalid);
    }

    // PTY device nodes are synthesized per-open; bypass the generic VFS path so
    // each open gets a fresh, independently-tracked endpoint.
    if (pathEquals(pathname, "/dev/ptmx")) {
        return openPtyMaster(current, flags);
    }
    if (pathEquals(pathname, "/dev/dri/renderD128")) {
        return openRenderNode(current, flags);
    }
    // /dev/tty is the caller's own terminal (less, vim and ssh read keys from
    // it with stdin taken by a pipe). There are no sessions to name a
    // controlling terminal, so it is the PTY slave on stdin, stdout or stderr,
    // else the console. It used to open a node with no read op.
    if (pathEquals(pathname, "/dev/tty")) {
        for (int i = 0; i <= 2; ++i) {
            HandleEntry* e = current->getHandle(HandleTable::encodeHandle(HandleType::File, i));
            if (!e || e->type != HandleType::File) continue;
            auto* f = reinterpret_cast<FileDescriptor*>(e->object);
            if (PtyDevice* dev = f ? ptyDeviceFromSlaveNode(f->getNode()) : nullptr) {
                return openPtySlave(current, dev->getIndex(), flags);
            }
        }
        strncpy(pathname, "/dev/console", sizeof(pathname));
    }
    {
        uint32_t ptsIndex = 0;
        if (matchPtsPath(pathname, &ptsIndex)) {
            return openPtySlave(current, ptsIndex, flags);
        }
    }

    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }

    FileStats stats {};
    FileStats linkStats {};
    const bool linkExists = VFS::get().lstat(pathname, &linkStats) == 0;
    if ((flags & (kOpenCreate | kOpenExclusive)) == (kOpenCreate | kOpenExclusive) && linkExists) {
        return syscall_error(SysErrExists);
    }
    if ((flags & kOpenNoFollow) != 0 && linkExists && linkStats.type == FileType::Symlink) {
        return syscall_error(SysErrLoop);
    }
    const bool exists = VFS::get().stat(pathname, &stats) == 0;
    if (((flags & kOpenAccessModeMask) != 0 || (flags & kOpenTruncate) != 0 ||
         ((flags & kOpenCreate) != 0 && !exists)) &&
        !(exists && stats.type == FileType::Directory && (flags & kOpenAccessModeMask) != 0) &&
        readOnlyNode(pathname)) {
        return syscall_error(SysErrReadOnly);
    }
    if (trailingSlashRejectsNonDirectory(pathname, requiresDirectory)) {
        return syscall_error(SysErrNotDirectory);
    }
    if ((flags & kOpenTruncate) != 0 && (flags & kOpenAccessModeMask) == 0) {
        return syscall_error(SysErrInvalid);
    }
    if (exists) {
        if ((flags & (kOpenCreate | kOpenExclusive)) == (kOpenCreate | kOpenExclusive)) {
            return syscall_error(SysErrExists);
        }
        if ((flags & kOpenDirectory) != 0 && stats.type != FileType::Directory) {
            return syscall_error(SysErrNotDirectory);
        }
        if (stats.type == FileType::Directory &&
            ((flags & kOpenAccessModeMask) != 0 || (flags & kOpenTruncate) != 0)) {
            return syscall_error(SysErrIsDirectory);
        }
        if (stats.type == FileType::Directory && (stats.mode & kModeReadBits) == 0) {
            return syscall_error(SysErrAccess);
        }
        if (!openFlagsAllowedByMode(flags, stats.mode)) {
            return syscall_error(SysErrAccess);
        }
        // Named FIFO: route through the pipe machinery (shared ring buffer +
        // blocking open/read/write) rather than the generic file path.
        if (stats.type == FileType::Pipe) {
            VNode* fifoNode = VFS::get().lookup(pathname, (flags & kOpenNoFollow) == 0);
            if (fifoNode) {
                const uint64_t r = openFifo(current, fifoNode, flags);
                VFS::releaseNode(fifoNode);   // openFifo keeps only its fs and inode
                return r;
            }
        }
    } else {
        if (VFS::get().getLastError() == SysErrLoop) {
            return syscall_error(SysErrLoop);
        }
        char parent[256];
        if (parentPathOf(pathname, parent)) {
            FileStats parentStats {};
            if (VFS::get().stat(parent, &parentStats) != 0) {
                return syscall_error(SysErrNoEntry);
            }
            if (parentStats.type != FileType::Directory) {
                return syscall_error(SysErrNotDirectory);
            }
        }
        if ((flags & kOpenCreate) != 0 && pathParentDeniesWrite(pathname)) {
            return syscall_error(SysErrAccess);
        }
    }

    FileDescriptor* fd = nullptr;
    int result = VFS::get().open(pathname, flags, &fd, static_cast<uint32_t>(mode ? mode : 0666));

    if (result != 0 || !fd) {
        if (result == -static_cast<int>(SysErrExists)) {
            return syscall_error(SysErrExists);   // lost a create race (VFS::open)
        }
        if (result == -static_cast<int>(SysErrReadOnly)) {
            return syscall_error(SysErrReadOnly);
        }
        if (VFS::get().getLastError() == SysErrLoop) {
            return syscall_error(SysErrLoop);
        }
        return syscall_error(SysErrNoEntry);
    }

    uint64_t fileHandle = current->allocateFD(fd, fileRightsFromOpenFlags(flags), (flags & kOpenCloseOnExec) != 0);
    if (fileHandle == static_cast<uint64_t>(-1)) {
        VFS::get().close(fd);
        return syscall_error(SysErrNoMemory);
    }

    return fileHandle;
}

uint64_t Syscall::sys_close(uint64_t handle) {
    if (handle < 3) return syscall_error(SysErrBadFile);

    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);

    if (current->getFD(handle)) {
        current->closeFD(handle);
        return 0;
    }

    return current->closeHandle(handle) ? 0 : syscall_error(SysErrBadFile);
}

uint64_t Syscall::sys_chdir(uint64_t path) {
    char pathname[256];
    uint64_t error = 0;
    if (!copyUserPathOrError(path, pathname, error)) {
        return error;
    }

    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }

    FileStats stats {};
    if (VFS::get().stat(pathname, &stats) != 0) {
        char parent[256];
        if (parentPathOf(pathname, parent)) {
            FileStats parentStats {};
            if (VFS::get().stat(parent, &parentStats) == 0 && parentStats.type != FileType::Directory) {
                return syscall_error(SysErrNotDirectory);
            }
        }
        return syscall_error(SysErrNoEntry);
    }
    if (stats.type != FileType::Directory) {
        return syscall_error(SysErrNotDirectory);
    }
    if ((stats.mode & kModeExecBits) == 0) {
        return syscall_error(SysErrAccess);
    }

    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);

    current->setCwd(pathname);
    return 0;
}

uint64_t Syscall::sys_getcwd(uint64_t buf, uint64_t size) {
    if (!isValidUserPointer(buf, size)) {
        return syscall_error(SysErrInvalid);
    }

    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);

    const char* cwd = current->getCwd();
    size_t cwdLen = 0;
    while (cwd[cwdLen]) cwdLen++;

    if (cwdLen + 1 > size) {
        return syscall_error(SysErrRange);
    }

    if (!copyToUser(buf, cwd, cwdLen + 1)) {
        return syscall_error(SysErrInvalid);
    }

    return buf;
}

uint64_t Syscall::sys_mkdir(uint64_t path, uint64_t mode) {
    char pathname[256];
    uint64_t error = 0;
    if (!copyUserPathOrError(path, pathname, error)) {
        return error;
    }

    FileStats stats {};
    if (VFS::get().stat(pathname, &stats) == 0) {
        return syscall_error(SysErrExists);
    }
    if (readOnlyEntry(pathname)) {
        return syscall_error(SysErrReadOnly);
    }

    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }
    if (pathParentDeniesWrite(pathname)) {
        return syscall_error(SysErrAccess);
    }

    char parent[256];
    if (parentPathOf(pathname, parent)) {
        FileStats parentStats {};
        if (VFS::get().stat(parent, &parentStats) != 0) {
            return syscall_error(SysErrNoEntry);
        }
        if (parentStats.type != FileType::Directory) {
            return syscall_error(SysErrNotDirectory);
        }
    }

    int result = VFS::get().mkdir(pathname, mode);
    if (result == 0) {
        return 0;
    }
    // Another thread may have made it since the check above (create_dir_all
    // from several threads at once): that is EEXIST, not ENOENT.
    if (VFS::get().stat(pathname, &stats) == 0) {
        return syscall_error(SysErrExists);
    }
    if (result == -static_cast<int>(SysErrReadOnly)) {
        return syscall_error(SysErrReadOnly);
    }
    Cereal::get().write("[vfs] mkdir failed with its parent there: ");
    Cereal::get().write(pathname);
    Cereal::get().write("\n");
    return syscall_error(SysErrNoEntry);
}

uint64_t Syscall::sys_rmdir(uint64_t path) {
    char pathname[256];
    uint64_t error = 0;
    if (!copyUserPathOrError(path, pathname, error)) {
        return error;
    }
    if (readOnlyEntry(pathname)) {
        return syscall_error(SysErrReadOnly);
    }

    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }
    if (pathParentDeniesWrite(pathname)) {
        return syscall_error(SysErrAccess);
    }

    FileStats stats {};
    if (VFS::get().stat(pathname, &stats) != 0) {
        char parent[256];
        if (parentPathOf(pathname, parent)) {
            FileStats parentStats {};
            if (VFS::get().stat(parent, &parentStats) == 0 && parentStats.type != FileType::Directory) {
                return syscall_error(SysErrNotDirectory);
            }
        }
        return syscall_error(SysErrNoEntry);
    }
    if (stats.type != FileType::Directory) {
        return syscall_error(SysErrNotDirectory);
    }

    DirEntry entries[4] {};
    uint64_t readCount = 0;
    if (VFS::get().readdir(pathname, entries, 4, &readCount) == 0) {
        for (uint64_t i = 0; i < readCount; ++i) {
            if (!dirEntryIsDotOrDotDot(entries[i])) {
                return syscall_error(SysErrNotEmpty);
            }
        }
    }

    int result = VFS::get().rmdir(pathname);
    return result == 0 ? 0 : syscall_error(SysErrNoEntry);
}

// Inotify (199): (op, a, b, c), fs/inotify.hpp.
uint64_t Syscall::sys_inotify(uint64_t op, uint64_t a, uint64_t b, uint64_t c) {
    switch (op) {
        case Inotify::OpCreate: return Inotify::create(a);
        case Inotify::OpRemove: return Inotify::remove(a, static_cast<int32_t>(b));
        case Inotify::OpAdd: break;
        default: return syscall_error(SysErrInvalid);
    }
    if (const uint64_t error = Inotify::check(a)) return error;
    char pathname[256];
    uint64_t error = 0;
    bool requiresDirectory = false;
    if (!copyUserPathOrError(b, pathname, error, &requiresDirectory)) {
        return error;
    }
    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }
    if (trailingSlashRejectsNonDirectory(pathname, requiresDirectory)) {
        return syscall_error(SysErrNotDirectory);
    }
    VNode* node = VFS::get().lookup(pathname, (c & Inotify::DontFollow) == 0);
    if (!node) {
        return missingPathError(pathname);
    }
    FileStats stats {};
    const bool readable = !node->ops || !node->ops->stat || node->ops->stat(node, &stats) != 0 ||
                          (stats.mode & kModeReadBits) != 0;
    const uint64_t result = readable ? Inotify::add(a, node, static_cast<uint32_t>(c)) : syscall_error(SysErrAccess);
    VFS::releaseNode(node);
    return result;
}

uint64_t Syscall::sys_unlink(uint64_t path) {
    char pathname[256];
    uint64_t error = 0;
    bool requiresDirectory = false;
    if (!copyUserPathOrError(path, pathname, error, &requiresDirectory)) {
        return error;
    }
    if (readOnlyEntry(pathname)) {
        return syscall_error(SysErrReadOnly);
    }

    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }
    if (pathParentDeniesWrite(pathname)) {
        return syscall_error(SysErrAccess);
    }

    // lstat (not stat): unlink operates on the named entry itself, so a symlink
    // -- including a dangling one whose target is gone -- must be removable, and
    // a symlink-to-directory must not be mistaken for a directory (EISDIR).
    FileStats stats {};
    if (VFS::get().lstat(pathname, &stats) != 0) {
        return missingPathError(pathname);
    }
    if (requiresDirectory && stats.type != FileType::Directory) {
        return syscall_error(SysErrNotDirectory);
    }
    if (stats.type == FileType::Directory) {
        return syscall_error(SysErrIsDirectory);
    }

    int result = VFS::get().unlink(pathname);
    return result == 0 ? 0 : syscall_error(SysErrNoEntry);
}

uint64_t Syscall::sys_link(uint64_t oldPath, uint64_t newPath) {
    char oldPathname[256];
    char newPathname[256];
    uint64_t error = 0;
    if (!copyUserPathOrError(oldPath, oldPathname, error) ||
        !copyUserPathOrError(newPath, newPathname, error)) {
        return error;
    }

    if (readOnlyEntry(newPathname)) {
        return syscall_error(SysErrReadOnly);
    }
    if (pathParentDeniesSearch(oldPathname) || pathParentDeniesSearch(newPathname)) {
        return syscall_error(SysErrAccess);
    }
    if (pathParentDeniesWrite(newPathname)) {
        return syscall_error(SysErrAccess);
    }

    FileStats oldStats {};
    if (VFS::get().stat(oldPathname, &oldStats) != 0) {
        return syscall_error(SysErrNoEntry);
    }
    if (oldStats.type == FileType::Directory) {
        return syscall_error(SysErrInvalid);
    }

    FileStats newStats {};
    if (VFS::get().stat(newPathname, &newStats) == 0) {
        return syscall_error(SysErrExists);
    }

    char newParent[256];
    if (parentPathOf(newPathname, newParent)) {
        FileStats parentStats {};
        if (VFS::get().stat(newParent, &parentStats) != 0) {
            return syscall_error(SysErrNoEntry);
        }
        if (parentStats.type != FileType::Directory) {
            return syscall_error(SysErrNotDirectory);
        }
    }

    if (VFS::get().link(oldPathname, newPathname) == 0) {
        return 0;
    }
    switch (VFS::get().getLastError()) {
        case 18: return syscall_error(SysErrCrossDevice);
        case 30: return syscall_error(SysErrReadOnly);
        default: return syscall_error(SysErrNoEntry);
    }
}

uint64_t Syscall::sys_symlink(uint64_t target, uint64_t linkPath) {
    char targetPath[256];
    char linkPathname[256];
    uint64_t error = 0;
    if (!copyUserString(target, targetPath, sizeof(targetPath)) || targetPath[0] == '\0') {
        return syscall_error(SysErrInvalid);
    }
    if (!copyUserPathOrError(linkPath, linkPathname, error)) {
        return error;
    }

    if (readOnlyEntry(linkPathname)) {
        return syscall_error(SysErrReadOnly);
    }
    if (pathParentDeniesSearch(linkPathname) || pathParentDeniesWrite(linkPathname)) {
        return syscall_error(SysErrAccess);
    }

    FileStats existing {};
    if (VFS::get().lstat(linkPathname, &existing) == 0) {
        return syscall_error(SysErrExists);
    }

    char parent[256];
    if (parentPathOf(linkPathname, parent)) {
        FileStats parentStats {};
        if (VFS::get().stat(parent, &parentStats) != 0) {
            return syscall_error(SysErrNoEntry);
        }
        if (parentStats.type != FileType::Directory) {
            return syscall_error(SysErrNotDirectory);
        }
    }

    return VFS::get().symlink(targetPath, linkPathname) == 0 ? 0 : syscall_error(SysErrNoEntry);
}

uint64_t Syscall::sys_readlink(uint64_t path, uint64_t buffer, uint64_t size) {
    char pathname[256];
    uint64_t error = 0;
    if (!copyUserPathOrError(path, pathname, error, nullptr, false)) {
        return error;
    }
    if (size == 0) {
        return syscall_error(SysErrInvalid);
    }
    if (size > 0 && !isValidUserPointer(buffer, size)) {
        return syscall_error(SysErrInvalid);
    }
    if (isProcSelfExe(pathname)) {
        Process* current = Scheduler::get().getCurrentProcess();
        const char* exe = current ? current->getExePath() : "";
        uint64_t length = 0;
        while (exe[length]) length++;
        if (length == 0) return syscall_error(SysErrNoEntry);
        if (length > size) length = size;
        return copyToUser(buffer, exe, length) ? length : syscall_error(SysErrFault);
    }
    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }

    FileStats stats {};
    if (VFS::get().lstat(pathname, &stats) != 0) {
        return missingPathError(pathname);
    }
    if (stats.type != FileType::Symlink) {
        return syscall_error(SysErrInvalid);
    }

    char local[256];
    int64_t result = VFS::get().readlink(pathname, local, size < sizeof(local) ? size : sizeof(local));
    if (result < 0) {
        return VFS::get().getLastError() == SysErrLoop ? syscall_error(SysErrLoop) : syscall_error(SysErrInvalid);
    }
    if (result > 0 && !copyToUser(buffer, local, static_cast<size_t>(result))) {
        return syscall_error(SysErrInvalid);
    }
    return static_cast<uint64_t>(result);
}

uint64_t Syscall::sys_stat(uint64_t path, uint64_t statbuf) {
    char pathname[256];
    uint64_t error = 0;
    bool requiresDirectory = false;
    if (!copyUserPathOrError(path, pathname, error, &requiresDirectory)) {
        return error;
    }

    if (!isValidUserPointer(statbuf, sizeof(Stat))) {
        return syscall_error(SysErrInvalid);
    }

    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }

    FileStats fileStats {};
    if (VFS::get().stat(pathname, &fileStats) != 0) {
        if (VFS::get().getLastError() == SysErrLoop) {
            return syscall_error(SysErrLoop);
        }
        char parent[256];
        if (parentPathOf(pathname, parent)) {
            FileStats parentStats {};
            if (VFS::get().stat(parent, &parentStats) == 0 && parentStats.type != FileType::Directory) {
                return syscall_error(SysErrNotDirectory);
            }
        }
        return syscall_error(SysErrNoEntry);
    }
    if (requiresDirectory && fileStats.type != FileType::Directory) {
        return syscall_error(SysErrNotDirectory);
    }

    return copyStatToUser(fileStats, statbuf) ? 0 : syscall_error(SysErrInvalid);
}

uint64_t Syscall::sys_lstat(uint64_t path, uint64_t statbuf) {
    char pathname[256];
    uint64_t error = 0;
    bool requiresDirectory = false;
    if (!copyUserPathOrError(path, pathname, error, &requiresDirectory)) {
        return error;
    }

    if (!isValidUserPointer(statbuf, sizeof(Stat))) {
        return syscall_error(SysErrInvalid);
    }
    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }

    FileStats fileStats {};
    if (VFS::get().lstat(pathname, &fileStats) != 0) {
        return missingPathError(pathname);
    }
    if (requiresDirectory && fileStats.type != FileType::Directory) {
        return syscall_error(SysErrNotDirectory);
    }

    return copyStatToUser(fileStats, statbuf) ? 0 : syscall_error(SysErrInvalid);
}

uint64_t Syscall::sys_fstat(uint64_t handle, uint64_t statbuf) {
    if (!isValidUserPointer(statbuf, sizeof(Stat))) {
        return syscall_error(SysErrInvalid);
    }

    Process* current = Scheduler::get().getCurrentProcess();

    // Prefer a real file handle bound to a stdio slot.
    if ((handle == 0 || handle == 1 || handle == 2) && current) {
        uint64_t encoded = HandleTable::encodeHandle(HandleType::File, static_cast<int>(handle));
        if (current->getHandle(encoded) != nullptr) {
            handle = encoded;
        }
    }

    if (handle == 0 || handle == 1 || handle == 2) {
        FileStats stats {};
        stats.type = FileType::CharDevice;
        stats.mode = 0020000 | 0600;
        stats.links = 1;
        return copyStatToUser(stats, statbuf) ? 0 : syscall_error(SysErrInvalid);
    }

    if (!current) {
        return syscall_error(SysErrInvalid);
    }

    if (HandleEntry* entry = current->getHandle(handle); entry && entry->type == HandleType::Socket) {
        FileStats stats {};
        stats.type = FileType::Socket;
        stats.mode = 0777;
        stats.links = 1;
        stats.inode = reinterpret_cast<uint64_t>(entry->object);   // tells sockets apart
        return copyStatToUser(stats, statbuf) ? 0 : syscall_error(SysErrInvalid);
    }
    FileDescriptor* fileFd = current->getFD(handle);
    if (!fileFd || !fileFd->getNode() || !fileFd->getNode()->ops || !fileFd->getNode()->ops->stat) {
        return syscall_error(SysErrBadFile);
    }
    PinnedFd pin(fileFd);

    FileStats fileStats {};
    if (fileFd->getNode()->ops->stat(fileFd->getNode(), &fileStats) != 0) {
        return syscall_error(SysErrBadFile);
    }

    return copyStatToUser(fileStats, statbuf) ? 0 : syscall_error(SysErrInvalid);
}

uint64_t Syscall::sys_fsync(uint64_t handle) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);

    FileDescriptor* fileFd = current->getFD(handle);
    if (!fileFd || !fileFd->getNode()) {
        return syscall_error(SysErrBadFile);
    }
    PinnedFd pin(fileFd);

    VNode* node = fileFd->getNode();
    // Filesystems without an fsync hook (RamFS, devfs, ...) hold nothing on a
    // durability barrier, so fsync on a valid fd is a successful no-op.
    if (!node->ops || !node->ops->fsync) {
        return 0;
    }
    return node->ops->fsync(node) == 0 ? 0 : syscall_error(SysErrInvalid);
}

namespace {
// A copy of one of the console's own descriptors (0-2 with no handle behind
// them): a handle on /dev/console, which reads and writes the same console.
uint64_t duplicateConsole(Process* current, bool closeOnExec) {
    FileDescriptor* fd = nullptr;
    if (VFS::get().open("/dev/console", kOpenReadWrite, &fd, 0666) != 0 || !fd) {
        return syscall_error(SysErrBadFile);
    }
    const uint64_t handle = current->allocateFD(fd, fileRightsFromOpenFlags(kOpenReadWrite), closeOnExec);
    if (handle == static_cast<uint64_t>(-1)) {
        VFS::get().close(fd);
        return syscall_error(SysErrTooManyFiles);
    }
    return handle;
}
}

uint64_t Syscall::sys_dup(uint64_t handle) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);
    if (handle <= 2 && !current->getHandle(HandleTable::encodeHandle(HandleType::File, static_cast<int>(handle)))) {
        return duplicateConsole(current, false);
    }

    // Bare stdio fds 0/1/2 map to encoded File handles in the reserved slots
    // (mirrors sys_write/sys_seek/sys_ioctl/sys_fcntl). Without this, dup() of an
    // inherited stdin/stdout/stderr duplicates the null handle 0 and fails with
    // EPERM -- which breaks autoconf configure's `exec 7<&0` (dup fd 0).
    if (handle <= 2) {
        uint64_t encoded = HandleTable::encodeHandle(HandleType::File, static_cast<int>(handle));
        if (current->getHandle(encoded) != nullptr) {
            handle = encoded;
        }
    }

    const HandleEntry* entry = current->getHandle(handle);
    if (!entry) return syscall_error(SysErrBadFile);
    if (!(entry->rights & HandleRightDuplicate)) return syscall_error(SysErrPermission);
    const uint64_t copy = current->duplicateHandle(handle);
    // The table is full (HandleTable::MaxHandles) or out of memory.
    return copy == static_cast<uint64_t>(-1) ? syscall_error(SysErrTooManyFiles) : copy;
}

uint64_t Syscall::sys_dup2(uint64_t oldHandle, uint64_t newHandle) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);

    // Bare small integer fds (0/1/2) refer to reserved stdio slots. Translate
    // both the source (so dup2 of an inherited stdin/stdout/stderr reads the
    // bound device, not the null handle) and the target (so duplicateTo installs
    // into the right place). Mirrors sys_write/sys_ioctl.
    if (oldHandle <= 2) {
        uint64_t encodedOld = HandleTable::encodeHandle(HandleType::File, static_cast<int>(oldHandle));
        if (current->getHandle(encodedOld) != nullptr) {
            oldHandle = encodedOld;
        }
    }
    if (newHandle <= 2) {
        newHandle = HandleTable::encodeHandle(HandleType::File, static_cast<int>(newHandle));
    }

    if (!current->duplicateHandleTo(oldHandle, newHandle)) {
        return syscall_error(SysErrBadFile);
    }

    return newHandle;
}

uint64_t Syscall::sys_pipe(uint64_t pipeHandles) {
    return sys_pipe2(pipeHandles, 0);
}

uint64_t Syscall::sys_pipe2(uint64_t pipeHandles, uint64_t flags) {
    // pipe2 accepts O_CLOEXEC (mark both ends close-on-exec) and O_NONBLOCK
    // (both ends never block); any other flag is rejected.
    constexpr uint64_t kSupportedPipe2Flags = kOpenCloseOnExec | kOpenNonBlock;
    if ((flags & ~kSupportedPipe2Flags) != 0) {
        return syscall_error(SysErrInvalid);
    }
    const bool nonBlock = (flags & kOpenNonBlock) != 0;
    const bool closeOnExec = (flags & kOpenCloseOnExec) != 0;

    if (!isValidUserPointer(pipeHandles, sizeof(uint64_t) * 2)) {
        return syscall_error(SysErrInvalid);
    }

    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) {
        return syscall_error(SysErrInvalid);
    }

    PipeObject* pipe = new PipeObject {};
    PipeEndpoint* readEndpoint = new PipeEndpoint { pipe, false, nonBlock };
    PipeEndpoint* writeEndpoint = new PipeEndpoint { pipe, true, nonBlock };
    VNode* readNode = new VNode(nullptr, 0, FileType::Pipe);
    VNode* writeNode = new VNode(nullptr, 0, FileType::Pipe);
    if (!pipe || !readEndpoint || !writeEndpoint || !readNode || !writeNode) {
        delete readNode;
        delete writeNode;
        delete readEndpoint;
        delete writeEndpoint;
        delete pipe;
        return syscall_error(SysErrNoMemory);
    }

    pipe->refs = 2;
    pipe->readOpen = 1;
    pipe->writeOpen = 1;

    readNode->refCount = 0;
    readNode->ops = &pipeOps;
    readNode->setData(readEndpoint);
    writeNode->refCount = 0;
    writeNode->ops = &pipeOps;
    writeNode->setData(writeEndpoint);

    FileDescriptor* readFd = new FileDescriptor(readNode, 0);
    FileDescriptor* writeFd = new FileDescriptor(writeNode, 1);
    if (!readFd || !writeFd) {
        if (readFd) {
            VFS::get().close(readFd);
        } else {
            pipeClose(readNode);
            delete readNode;
        }
        if (writeFd) {
            VFS::get().close(writeFd);
        } else {
            pipeClose(writeNode);
            delete writeNode;
        }
        return syscall_error(SysErrNoMemory);
    }

    uint64_t handles[2];
    handles[0] = current->allocateFD(readFd, HandleRightRead | HandleRightDuplicate, closeOnExec);
    if (handles[0] == static_cast<uint64_t>(-1)) {
        VFS::get().close(readFd);
        VFS::get().close(writeFd);
        return syscall_error(SysErrNoSpace);
    }

    handles[1] = current->allocateFD(writeFd, HandleRightWrite | HandleRightDuplicate, closeOnExec);
    if (handles[1] == static_cast<uint64_t>(-1)) {
        current->closeHandle(handles[0]);
        VFS::get().close(writeFd);
        return syscall_error(SysErrNoSpace);
    }

    if (!copyToUser(pipeHandles, handles, sizeof(handles))) {
        current->closeHandle(handles[0]);
        current->closeHandle(handles[1]);
        return syscall_error(SysErrInvalid);
    }

    return 0;
}

namespace {
// struct flock (mlibc's fcntl.h).
struct UserFlock {
    int16_t type;
    int16_t whence;
    int64_t start;
    int64_t len;
    int32_t pid;
};

// Sets a lock, waiting for the ones in its way when asked to. Whoever unlocks
// may be a close without the big kernel lock, which cannot wake anyone, so a
// waiter looks again every 2 ms.
uint64_t setFileLock(uint64_t handle, FileDescriptor* fd, FileLocks::Kind kind, const void* owner, const FileLocks::Range& range, bool wait) {
    Process* current = Scheduler::get().getCurrentProcess();
    for (;;) {
        const int r = FileLocks::set(fd, kind, owner, range);
        if (r == -static_cast<int>(SysErrAgain) && wait) {
            if (current->hasDeliverableSignal()) {
                return syscall_error(SysErrInterrupted);
            }
            current->sleepUntil(time_deadline_after_ms(2), true);
            current->setState(ProcessState::Blocked);
            Scheduler::get().scheduleFromSyscall();
            current->clearSleep();
            if (current->getFD(handle) != fd) {
                return syscall_error(SysErrBadFile);   // closed meanwhile: its locks are gone
            }
            continue;
        }
        return r < 0 ? static_cast<uint64_t>(static_cast<int64_t>(r)) : 0;
    }
}

uint64_t recordLock(Process* current, uint64_t handle, uint64_t command, uint64_t arg) {
    FileDescriptor* fd = current->getFD(handle);
    if (!fd || !fd->getNode()) return syscall_error(SysErrBadFile);
    PinnedFd pin(fd);
    UserFlock lock{};
    if (!Syscall::copyFromUser(&lock, arg, sizeof(lock))) return syscall_error(SysErrFault);
    if (lock.type != FileLocks::kRead && lock.type != FileLocks::kWrite && lock.type != FileLocks::kUnlock) {
        return syscall_error(SysErrInvalid);
    }
    int64_t base = 0;
    if (lock.whence == 1) {
        base = static_cast<int64_t>(fd->getOffset());
    } else if (lock.whence == 2) {
        FileStats stats{};
        VNode* node = fd->getNode();
        if (!node->ops || !node->ops->stat || node->ops->stat(node, &stats) != 0) return syscall_error(SysErrInvalid);
        base = static_cast<int64_t>(stats.size);
    } else if (lock.whence != 0) {
        return syscall_error(SysErrInvalid);
    }
    // A length of 0 reaches to the end, however far that is; a negative one
    // goes back from the start.
    int64_t start, last;
    if (__builtin_add_overflow(base, lock.start, &start)) return syscall_error(SysErrInvalid);
    if (lock.len >= 0) {
        if (__builtin_add_overflow(start, lock.len - 1, &last)) return syscall_error(SysErrInvalid);
    } else {
        last = start - 1;
        if (__builtin_add_overflow(start, lock.len, &start)) return syscall_error(SysErrInvalid);
    }
    if (start < 0) return syscall_error(SysErrInvalid);
    FileLocks::Range range{static_cast<uint64_t>(start), lock.len == 0 ? ~0ULL : static_cast<uint64_t>(last), lock.type, 0};

    const bool ofd = command >= kFcntlOfdGetLk;
    const FileLocks::Kind kind = ofd ? FileLocks::Kind::Descriptor : FileLocks::Kind::Posix;
    const void* owner = ofd ? static_cast<const void*>(fd) : static_cast<const void*>(current->getHandleTable());
    if (command == kFcntlGetLk || command == kFcntlOfdGetLk) {
        FileLocks::test(fd, kind, owner, &range);
        lock.type = static_cast<int16_t>(range.type);
        if (range.type != FileLocks::kUnlock) {
            lock.whence = 0;
            lock.start = static_cast<int64_t>(range.start);
            lock.len = range.end == ~0ULL ? 0 : static_cast<int64_t>(range.end - range.start + 1);
            lock.pid = range.pid;
        }
        return Syscall::copyToUser(arg, &lock, sizeof(lock)) ? 0 : syscall_error(SysErrFault);
    }
    const uint64_t access = fd->getFlags() & kOpenAccessModeMask;
    if ((lock.type == FileLocks::kRead && access == kOpenWriteOnly) ||
        (lock.type == FileLocks::kWrite && access != kOpenWriteOnly && access != kOpenReadWrite)) {
        return syscall_error(SysErrBadFile);
    }
    return setFileLock(handle, fd, kind, owner, range, command == kFcntlSetLkW || command == kFcntlOfdSetLkW);
}

// flock: LOCK_SH 1, LOCK_EX 2, LOCK_NB 4, LOCK_UN 8.
uint64_t wholeFileLock(Process* current, uint64_t handle, uint64_t operation) {
    FileDescriptor* fd = current->getFD(handle);
    if (!fd || !fd->getNode()) return syscall_error(SysErrBadFile);
    PinnedFd pin(fd);
    int type;
    switch (operation & ~4ULL) {
        case 1: type = FileLocks::kRead; break;
        case 2: type = FileLocks::kWrite; break;
        case 8: type = FileLocks::kUnlock; break;
        default: return syscall_error(SysErrInvalid);
    }
    return setFileLock(handle, fd, FileLocks::Kind::Flock, fd, FileLocks::Range{0, ~0ULL, type, 0}, (operation & 4) == 0);
}
}

uint64_t Syscall::sys_fcntl(uint64_t handle, uint64_t command, uint64_t value) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) {
        return syscall_error(SysErrBadFile);
    }

    // Bare stdio fds 0/1/2 map to encoded File handles in the reserved slots.
    if (handle <= 2) {
        uint64_t encoded = HandleTable::encodeHandle(HandleType::File, static_cast<int>(handle));
        if (current->getHandle(encoded) != nullptr) {
            handle = encoded;
        }
    }

    if (!current->getHandle(handle)) {
        // The console's own descriptors (no handle behind them) are open
        // descriptors like any other: flags can be read and set (the console
        // is never close-on-exec), and a copy is a handle on /dev/console.
        // Node.js reads every stdio descriptor's flags at start and clears
        // close-on-exec on what a child inherits; bash saves a descriptor with
        // F_DUPFD before a redirection once F_GETFD says it is open.
        if (handle <= 2) {
            switch (command) {
                case kFcntlGetFL: return kOpenReadWrite;
                case kFcntlGetFD:
                case kFcntlSetFD:
                case kFcntlSetFL: return 0;
                case kFcntlDupFD: return duplicateConsole(current, false);
                case kFcntlDupFDCloExec: return duplicateConsole(current, true);
                default: break;
            }
        }
        return syscall_error(SysErrBadFile);
    }

    switch (command) {
        case kFcntlGetFD: {
            bool closeOnExec = false;
            if (!current->getHandleCloseOnExec(handle, &closeOnExec)) {
                return syscall_error(SysErrBadFile);
            }
            return closeOnExec ? kFdCloseOnExec : 0;
        }
        case kFcntlSetFD:
            if (!current->setHandleCloseOnExec(handle, (value & kFdCloseOnExec) != 0)) {
                return syscall_error(SysErrBadFile);
            }
            return 0;
        case kFcntlGetFL: {
            // The kernel does not track general per-fd status flags, but pipes,
            // FIFOs and sockets honor O_NONBLOCK, so report it for those. A
            // file reports the access mode it was opened with (Chromium checks
            // that a read-only shared memory descriptor is O_RDONLY).
            uint64_t flags = kOpenReadWrite;
            // Only files opened by path keep their open flags; pipes, eventfds,
            // dma-bufs and the like are made with other flags and stay O_RDWR.
            if (HandleEntry* entry = current->getHandle(handle); entry && entry->type == HandleType::File &&
                !pipeEndpointFromHandle(current, handle)) {
                if (FileDescriptor* fd = current->getFD(handle); fd && fd->getPath()[0] == '/') {
                    flags = static_cast<uint64_t>(fd->getFlags()) & kOpenAccessModeMask;
                }
            }
            if (PipeEndpoint* ep = pipeEndpointFromHandle(current, handle)) {
                if (ep->nonBlock) {
                    flags |= kOpenNonBlock;
                }
            }
            if (const bool* nonBlock = eventNonBlockFlag(current, handle); nonBlock && *nonBlock) {
                flags |= kOpenNonBlock;
            }
            HandleEntry* entry = current->getHandle(handle);
            if (unixsock::isUnixEntry(entry) ? unixsock::isNonBlocking(entry->object)
                                             : (entry && entry->type == HandleType::Socket && socketIsNonBlocking(entry->object))) {
                flags |= kOpenNonBlock;
            }
            return flags;
        }
        case kFcntlSetFL:
            // The only status flag the kernel tracks is O_NONBLOCK on pipes,
            // FIFOs and sockets; persist it there and accept/ignore the rest.
            if (PipeEndpoint* ep = pipeEndpointFromHandle(current, handle)) {
                ep->nonBlock = (value & kOpenNonBlock) != 0;
            }
            if (bool* nonBlock = eventNonBlockFlag(current, handle)) {
                *nonBlock = (value & kOpenNonBlock) != 0;
            }
            if (HandleEntry* entry = current->getHandle(handle); unixsock::isUnixEntry(entry)) {
                unixsock::setNonBlocking(entry->object, (value & kOpenNonBlock) != 0);
            } else if (entry && entry->type == HandleType::Socket) {
                socketSetNonBlocking(entry->object, (value & kOpenNonBlock) != 0);
            }
            return 0;
        case kFcntlDupFD:
        case kFcntlDupFDCloExec:
            // F_DUPFD[_CLOEXEC]: duplicate to a new handle. The kernel uses
            // encoded handles rather than lowest-numbered fds; the mlibc
            // userspace fd table maps the returned handle to a small fd.
            return current->duplicateHandle(handle);
        case kFcntlGetLk:
        case kFcntlSetLk:
        case kFcntlSetLkW:
        case kFcntlOfdGetLk:
        case kFcntlOfdSetLk:
        case kFcntlOfdSetLkW:
            return recordLock(current, handle, command, value);
        case kFcntlFlock:
            return wholeFileLock(current, handle, value);
        case kFcntlAddSeals:
        case kFcntlGetSeals:
            return memfdSeals(current, handle, command == kFcntlAddSeals, value);
        case kFcntlGetPipeSize:
            if (pipeEndpointFromHandle(current, handle)) {
                return kPipeBufferSize;
            }
            return syscall_error(SysErrInvalid);
        default:
            return syscall_error(SysErrInvalid);
    }
}

// Native pseudo-terminals (abi/abi.hpp PtyCreate/PtyControl): what the
// terminal did with /dev/ptmx, ioctl and kill.
uint64_t Syscall::abiPty(uint64_t op, uint64_t a1, uint64_t a2, uint64_t a3) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) return syscall_error(SysErrInvalid);
    if (op == 0) {   // create: a1 = uint64_t[2] for the master and the slave
        const uint64_t master = openPtyMaster(current, kOpenReadWrite | kOpenCloseOnExec);
        if (static_cast<int64_t>(master) < 0) return master;
        HandleEntry* entry = current->getHandle(master);
        auto* fd = entry ? reinterpret_cast<FileDescriptor*>(entry->object) : nullptr;
        PtyDevice* dev = fd ? ptyDeviceFromMasterNode(fd->getNode()) : nullptr;
        const uint64_t slave = dev ? openPtySlave(current, dev->getIndex(), kOpenReadWrite | kOpenCloseOnExec)
                                   : syscall_error(SysErrInvalid);
        if (static_cast<int64_t>(slave) < 0) {
            sys_close(master);
            return slave;
        }
        const uint64_t both[2] = {master, slave};
        if (!copyToUser(a1, both, sizeof(both))) {
            sys_close(master);
            sys_close(slave);
            return syscall_error(SysErrFault);
        }
        return 0;
    }
    HandleEntry* entry = current->getHandle(a1);
    if (!entry || entry->type != HandleType::File || !entry->object) return syscall_error(SysErrBadFile);
    auto* fd = reinterpret_cast<FileDescriptor*>(entry->object);
    PtyDevice* dev = ptyDeviceFromMasterNode(fd->getNode());
    if (!dev) return syscall_error(SysErrInvalid);   // the master only
    switch (op) {
    case 1: {   // size: a2 rows, a3 columns
        KernelWinsize ws{};
        dev->getWinsize(&ws);
        ws.ws_row = static_cast<uint16_t>(a2);
        ws.ws_col = static_cast<uint16_t>(a3);
        dev->setWinsize(&ws);
        return 0;
    }
    case 2: {   // foreground: a2 a Process handle
        const uint32_t pid = Abi::processPidOf(current, a2);
        if (!pid) return syscall_error(SysErrNoProcess);
        dev->setForegroundPgid(pid);
        return 0;
    }
    case 3: {   // hang up: SIGHUP to the foreground process, as a closed terminal
        const uint32_t pid = dev->getForegroundPgid();
        Process* target = pid ? Scheduler::get().getProcessByPID(pid) : nullptr;
        if (target && target->getState() != ProcessState::Terminated) {
            const SignalInfo info{SI_KERNEL, 0, 0, 0, 0};
            target->sendSignal(SIGHUP, &info);
        }
        return 0;
    }
    case 4:     // its number (the slave is /dev/pts/N for posix programs)
        return dev->getIndex();
    default:
        return syscall_error(SysErrInvalid);
    }
}

uint64_t Syscall::sys_ioctl(uint64_t handle, uint64_t request, uint64_t arg) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) {
        return syscall_error(SysErrInvalid);
    }

    // Bare stdio fds 0/1/2 map to encoded File handles in the reserved stdio
    // slots (e.g. a tty inherited from the parent). Translate so ioctls such as
    // isatty()/tcgetattr() on stdin reach the bound device.
    if (handle <= 2) {
        uint64_t encoded = HandleTable::encodeHandle(HandleType::File, static_cast<int>(handle));
        if (current->getHandle(encoded) != nullptr) {
            handle = encoded;
        }
    }

    HandleEntry* entry = current->getHandle(handle);
    if (!entry) {
        return syscall_error(SysErrBadFile);
    }

    // FIONREAD: how many bytes a read would find (Chromium's SyncSocket asks
    // before every read of the audio service's socket; failing, it read
    // nothing and the service played silence).
    constexpr uint64_t kFionread = 0x541B;
    if (request == kFionread) {
        uint64_t count = 0;
        bool known = false;
        if (entry->type == HandleType::Socket) {
            count = unixsock::isUnixEntry(entry) ? unixsock::readableBytes(entry->object)
                                                 : socketReadableBytes(entry->object);
            known = true;
        } else if (entry->type == HandleType::File) {
            auto* f = reinterpret_cast<FileDescriptor*>(entry->object);
            VNode* n = f ? f->getNode() : nullptr;
            if (n && n->getType() == FileType::Pipe) {
                PipeEndpoint* endpoint = pipeEndpoint(n);
                count = endpoint && endpoint->pipe ? endpoint->pipe->size : 0;
                known = true;
            } else if (Inotify::isNode(n)) {
                count = Inotify::readableBytes(n);
                known = true;
            } else if (PtyDevice* m = n ? ptyDeviceFromMasterNode(n) : nullptr) {
                count = m->readableBytes(true);
                known = true;
            } else if (PtyDevice* sl = n ? ptyDeviceFromSlaveNode(n) : nullptr) {
                count = sl->readableBytes(false);
                known = true;
            }
        }
        if (!known) {
            return syscall_error(SysErrInvalid);
        }
        const int32_t value = count > 0x7FFFFFFF ? 0x7FFFFFFF : static_cast<int32_t>(count);
        if (!copyToUser(arg, &value, sizeof(value))) {
            return syscall_error(SysErrInvalid);
        }
        return 0;
    }

    // SIOC* interface requests on any socket: interfaces of modules (wlan0 ...).
    if (entry->type == HandleType::Socket && (request & 0xFF00) == 0x8900) {
        const int64_t r = netlink::interfaceIoctl(request, arg);
        return r < 0 ? static_cast<uint64_t>(r) : 0;
    }
    if (entry->type != HandleType::File) {
        return syscall_error(SysErrBadFile);
    }
    auto* fileFd = reinterpret_cast<FileDescriptor*>(entry->object);
    VNode* node = fileFd ? fileFd->getNode() : nullptr;
    if (drm::isDrmNode(node)) {
        return drm::ioctl(node, request, arg);   // the render node, dma-bufs, sync_files
    }
    if (!node || node->getType() != FileType::CharDevice) {
        return syscall_error(SysErrInvalid);
    }

    PtyDevice* master = ptyDeviceFromMasterNode(node);
    PtyDevice* slave = ptyDeviceFromSlaveNode(node);
    PtyDevice* dev = master ? master : slave;
    if (!dev) {
        return syscall_error(SysErrInvalid);
    }

    switch (request) {
        case PTY_TCGETS: {
            KernelTermios t;
            dev->getTermios(&t);
            if (!copyToUser(arg, &t, sizeof(t))) {
                return syscall_error(SysErrInvalid);
            }
            return 0;
        }
        case PTY_TCSETS:
        case PTY_TCSETSW:
        case PTY_TCSETSF: {
            KernelTermios t;
            if (!copyFromUser(&t, arg, sizeof(t))) {
                return syscall_error(SysErrInvalid);
            }
            dev->setTermios(&t);
            return 0;
        }
        case PTY_TIOCGWINSZ: {
            KernelWinsize ws;
            dev->getWinsize(&ws);
            if (!copyToUser(arg, &ws, sizeof(ws))) {
                return syscall_error(SysErrInvalid);
            }
            return 0;
        }
        case PTY_TIOCSWINSZ: {
            KernelWinsize ws;
            if (!copyFromUser(&ws, arg, sizeof(ws))) {
                return syscall_error(SysErrInvalid);
            }
            dev->setWinsize(&ws);
            return 0;
        }
        case PTY_TIOCGPTN: {
            uint32_t n = dev->getIndex();
            if (!copyToUser(arg, &n, sizeof(n))) {
                return syscall_error(SysErrInvalid);
            }
            return 0;
        }
        case PTY_TIOCSPTLCK:
            return 0;  // we never lock the slave
        case PTY_TIOCGPGRP: {
            uint32_t pgrp = dev->getForegroundPgid();
            if (!copyToUser(arg, &pgrp, sizeof(pgrp))) {
                return syscall_error(SysErrInvalid);
            }
            return 0;
        }
        case PTY_TIOCSPGRP: {
            uint32_t pgrp = 0;
            if (!copyFromUser(&pgrp, arg, sizeof(pgrp))) {
                return syscall_error(SysErrInvalid);
            }
            dev->setForegroundPgid(pgrp);
            return 0;
        }
        case PTY_TIOCSCTTY:
            dev->setSession(current->getSessionID());
            dev->setForegroundPgid(current->getPID());
            return 0;
        default:
            return syscall_error(SysErrInvalid);
    }
}

uint64_t Syscall::sys_poll(uint64_t fds, uint64_t nfds, uint64_t timeoutMs) {
    if (nfds > HandleTable::MaxHandles) {
        return syscall_error(SysErrInvalid);
    }
    if (nfds != 0 && !isValidUserPointer(fds, nfds * sizeof(PollFD))) {
        return syscall_error(SysErrInvalid);
    }

    Process* current = Scheduler::get().getCurrentProcess();

    // One scan over all descriptors; returns the ready count and writes revents.
    // With `naming`, it also notes what each descriptor waits on.
    bool naming = false;
    auto scanOnce = [&](uint64_t* outReady) -> bool {
        PollFD local[64];
        uint64_t ready = 0;
        uint64_t index = 0;
        while (index < nfds) {
            uint64_t batch = nfds - index;
            if (batch > 64) {
                batch = 64;
            }
            const uint64_t bytes = batch * sizeof(PollFD);
            if (!copyFromUser(local, fds + index * sizeof(PollFD), bytes)) {
                return false;
            }

            for (uint64_t i = 0; i < batch; ++i) {
                // Named before it is looked at (see Process::addWaitChannel).
                if (naming && local[i].fd >= 0) {
                    current->addWaitChannel(pollChannel(current, local[i]));
                }
                local[i].revents = pollHandle(current, local[i]);
                if (local[i].revents != 0) {
                    ready++;
                }
            }

            if (!copyToUser(fds + index * sizeof(PollFD), local, bytes)) {
                return false;
            }
            index += batch;
        }
        *outReady = ready;
        return true;
    };

    // timeoutMs: 0 = non-blocking (single scan); kPollWaitForever blocks until
    // a descriptor is ready (or a signal arrives). A finite non-zero timeout
    // blocks but arms a sleep deadline so the scheduler's timer wakes us after
    // timeoutMs even if no descriptor becomes ready (required so callers like
    // the NetSurf event loop wake to re-run their own scheduler instead of
    // busy-spinning).
    constexpr uint64_t kPollWaitForever = static_cast<uint64_t>(-1);
    const uint64_t deadline = timeoutMs == kPollWaitForever ? 0 : time_deadline_after_ms(timeoutMs);

    for (;;) {
        uint64_t ready = 0;
        naming = timeoutMs != 0 && current;
        if (naming) {
            current->beginWaitChannels();
        }
        if (!scanOnce(&ready)) {
            if (current) current->endWaitChannels();
            return syscall_error(SysErrInvalid);
        }
        if (ready > 0 || timeoutMs == 0) {
            if (current) current->endWaitChannels();
            return ready;
        }

        // Block until woken by an I/O event, the sleep deadline, or a signal.
        current = Scheduler::get().getCurrentProcess();
        if (!current) {
            return 0;
        }
        if (timeoutMs != kPollWaitForever) {
            if (time_get_uptime_ms() >= deadline) {
                current->endWaitChannels();
                return 0;
            }
            // I/O wake-ups end the wait early (see Process::sleepUntil); one
            // for another descriptor just loops back to the re-scan above.
            current->sleepUntil(deadline, true);
        }
        // Not if a descriptor's object changed since it was looked at (its
        // waker may hold no big kernel lock): then the scan runs again.
        if (Scheduler::get().blockForChannels(current)) {
            Scheduler::get().scheduleFromSyscall();
        }
        current->clearSleep();
        current->endWaitChannels();
        if (current->hasDeliverableSignal()) {
            return syscall_error(SysErrInterrupted);
        }
    }
}

namespace {
const void* pollChannel(Process* current, const PollFD& fd) {
    uint64_t resolved = static_cast<uint64_t>(fd.fd);
    if (fd.fd <= 2) {
        resolved = HandleTable::encodeHandle(HandleType::File, fd.fd);
    }
    auto* entry = current->getHandle(resolved);
    if (!entry) {
        return nullptr;
    }
    if (unixsock::isUnixEntry(entry)) {
        return entry->object;   // its own socket: its peer's sends and reads wake it
    }
    if (entry->type == HandleType::Socket) {
        return socketWaitChannel(entry->object, fd.events);
    }
    if (entry->type == HandleType::File) {
        auto* fileFd = reinterpret_cast<FileDescriptor*>(entry->object);
        VNode* node = fileFd ? fileFd->getNode() : nullptr;
        if (node && node->getType() == FileType::Pipe) {
            PipeEndpoint* endpoint = pipeEndpoint(node);
            return endpoint ? endpoint->pipe : nullptr;
        }
        if (evt::isEventNode(node)) {
            return evt::channel(node);
        }
    }
    return nullptr;
}
}  // namespace

int16_t pollHandleFor(Process* current, int64_t handle, int16_t events) {
    return pollHandle(current, PollFD{handle, events, 0});
}

const void* pollChannelFor(Process* current, int64_t handle, int16_t events) {
    return pollChannel(current, PollFD{handle, events, 0});
}

uint64_t Syscall::sys_truncate(uint64_t target, uint64_t size, uint64_t byHandle) {
    if (byHandle) {
        Process* current = Scheduler::get().getCurrentProcess();
        if (!current) {
            return syscall_error(SysErrInvalid);
        }
        FileDescriptor* fileFd = current->getFD(target, HandleRightWrite);
        if (!fileFd) {
            fileFd = current->getFD(target);
            if (VFS::isReadOnly(fileFd)) {
                return syscall_error(SysErrReadOnly);
            }
            if (fileFd && fileFd->getNode() && fileFd->getNode()->getType() == FileType::Directory) {
                return syscall_error(SysErrIsDirectory);
            }
            return syscall_error(SysErrBadFile);
        }
        if (fileFd->getNode() && fileFd->getNode()->getType() == FileType::Directory) {
            return syscall_error(SysErrIsDirectory);
        }
        const int result = VFS::get().truncate(fileFd, size);
        if (result < -1 && sharedPagesOf(fileFd->getNode())) {
            return static_cast<uint64_t>(static_cast<int64_t>(result));   // -errno
        }
        return result == 0 ? 0 : syscall_error(sharedPagesMayResize(fileFd->getNode(), size) ? SysErrInvalid : SysErrPermission);
    }

    char pathname[256];
    uint64_t error = 0;
    bool requiresDirectory = false;
    if (!copyUserPathOrError(target, pathname, error, &requiresDirectory)) {
        return error;
    }

    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }

    FileStats stats {};
    if (VFS::get().stat(pathname, &stats) != 0) {
        return missingPathError(pathname);
    }
    if (requiresDirectory && stats.type != FileType::Directory) {
        return syscall_error(SysErrNotDirectory);
    }
    if (stats.type == FileType::Directory) {
        return syscall_error(SysErrIsDirectory);
    }
    if (readOnlyNode(pathname)) {
        return syscall_error(SysErrReadOnly);
    }

    return VFS::get().truncate(pathname, size) == 0 ? 0 : syscall_error(SysErrNoEntry);
}

uint64_t Syscall::sys_rename(uint64_t oldPath, uint64_t newPath) {
    char oldPathname[256];
    char newPathname[256];
    uint64_t error = 0;
    if (!copyUserPathOrError(oldPath, oldPathname, error) ||
        !copyUserPathOrError(newPath, newPathname, error)) {
        return error;
    }

    if (readOnlyEntry(oldPathname) || readOnlyEntry(newPathname)) {
        return syscall_error(SysErrReadOnly);
    }
    if (pathParentDeniesSearch(oldPathname) || pathParentDeniesSearch(newPathname)) {
        return syscall_error(SysErrAccess);
    }
    if (pathParentDeniesWrite(oldPathname) || pathParentDeniesWrite(newPathname)) {
        return syscall_error(SysErrAccess);
    }

    FileStats oldStats {};
    if (VFS::get().stat(oldPathname, &oldStats) != 0 && pathParentIsNonDirectory(oldPathname)) {
        return syscall_error(SysErrNotDirectory);
    }
    if (pathParentIsNonDirectory(newPathname)) {
        return syscall_error(SysErrNotDirectory);
    }

    // POSIX's cases, the same on every file system: the names are the same
    // file (nothing to do), a directory into itself, and replacing what is
    // there only with its own kind, a directory only when it is empty.
    FileStats from {};
    if (VFS::get().lstat(oldPathname, &from) != 0) {
        return syscall_error(SysErrNoEntry);
    }
    const bool fromDir = from.type == FileType::Directory;
    if (fromDir) {
        const size_t n = strlen(oldPathname);
        if (strncmp(newPathname, oldPathname, n) == 0 && newPathname[n] == '/') {
            return syscall_error(SysErrInvalid);
        }
    }
    FileStats to {};
    if (VFS::get().lstat(newPathname, &to) == 0) {
        if (to.dev == from.dev && to.inode == from.inode) {
            return 0;
        }
        const bool toDir = to.type == FileType::Directory;
        if (fromDir && !toDir) {
            return syscall_error(SysErrNotDirectory);
        }
        if (!fromDir && toDir) {
            return syscall_error(SysErrIsDirectory);
        }
        if (toDir) {
            DirEntry entries[4] {};
            uint64_t readCount = 0;
            if (VFS::get().readdir(newPathname, entries, 4, &readCount) == 0) {
                for (uint64_t i = 0; i < readCount; ++i) {
                    if (!dirEntryIsDotOrDotDot(entries[i])) {
                        return syscall_error(SysErrNotEmpty);
                    }
                }
            }
            // An empty directory gives way (file systems' rename ops replace
            // files only).
            if (VFS::get().rmdir(newPathname) != 0) {
                return syscall_error(SysErrNotEmpty);
            }
        }
    }

    if (VFS::get().rename(oldPathname, newPathname) == 0) {
        return 0;
    }
    // Map the VFS error to a meaningful errno instead of a blanket ENOENT.
    switch (VFS::get().getLastError()) {
        case 18: return syscall_error(SysErrCrossDevice);   // EXDEV
        case 30: return syscall_error(SysErrReadOnly);      // EROFS
        case 38: return syscall_error(SysErrNoSys);          // ENOSYS (fs lacks rename)
        default: return syscall_error(SysErrNoEntry);        // ENOENT
    }
}

uint64_t Syscall::sys_access(uint64_t path, uint64_t mode) {
    // POSIX access()/faccessat() permission probe.
    //   mode bits: F_OK=0, X_OK=1, W_OK=2, R_OK=4.
    // The kernel resolves the path (following symlinks), checks existence, then
    // verifies the requested permission bits against the file's mode. With a
    // single-owner model we test the owner permission bits (rwx = 0400/0200/0100).
    constexpr uint64_t kFOk = 0;
    constexpr uint64_t kXOk = 1;
    constexpr uint64_t kWOk = 2;
    constexpr uint64_t kROk = 4;

    if (mode & ~(kXOk | kWOk | kROk)) {
        return syscall_error(SysErrInvalid);
    }

    char pathname[256];
    uint64_t error = 0;
    bool requiresDirectory = false;
    if (!copyUserPathOrError(path, pathname, error, &requiresDirectory)) {
        return error;
    }

    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }

    FileStats stats {};
    if (VFS::get().stat(pathname, &stats) != 0) {
        return missingPathError(pathname);
    }
    if (requiresDirectory && stats.type != FileType::Directory) {
        return syscall_error(SysErrNotDirectory);
    }

    // F_OK: existence only.
    if (mode == kFOk) {
        return 0;
    }
    if ((mode & kWOk) && readOnlyNode(pathname)) {
        return syscall_error(SysErrReadOnly);
    }

    // Owner permission bits from the file mode.
    const bool canRead = (stats.mode & 0400) != 0;
    const bool canWrite = (stats.mode & 0200) != 0;
    const bool canExec = (stats.mode & 0100) != 0;

    if (((mode & kROk) && !canRead) ||
        ((mode & kWOk) && !canWrite) ||
        ((mode & kXOk) && !canExec)) {
        return syscall_error(SysErrAccess);
    }
    return 0;
}

uint64_t Syscall::sys_statfs(uint64_t target, uint64_t byHandle, uint64_t statbuf) {
    if (!isValidUserPointer(statbuf, sizeof(KernelStatfs))) {
        return syscall_error(SysErrInvalid);
    }

    FsStats fsStats {};
    if (byHandle) {
        Process* current = Scheduler::get().getCurrentProcess();
        if (!current) return syscall_error(SysErrInvalid);
        FileDescriptor* fileFd = current->getFD(target);
        if (!fileFd) return syscall_error(SysErrBadFile);
        if (VFS::get().statfs(fileFd, &fsStats) != 0) {
            return VFS::get().getLastError() == 38 ? syscall_error(SysErrNoSys)
                                                   : syscall_error(SysErrBadFile);
        }
    } else {
        char pathname[256];
        uint64_t error = 0;
        if (!copyUserPathOrError(target, pathname, error)) {
            return error;
        }
        if (pathParentDeniesSearch(pathname)) {
            return syscall_error(SysErrAccess);
        }
        if (VFS::get().statfs(pathname, &fsStats) != 0) {
            return VFS::get().getLastError() == 38 ? syscall_error(SysErrNoSys)
                                                   : missingPathError(pathname);
        }
    }

    KernelStatfs out {};
    out.blockSize = fsStats.blockSize;
    out.totalBlocks = fsStats.totalBlocks;
    out.freeBlocks = fsStats.freeBlocks;
    out.totalInodes = fsStats.totalInodes;
    out.freeInodes = fsStats.freeInodes;
    out.nameMax = fsStats.nameMax;
    out.fsType = fsStats.fsType;
    out.reserved = 0;
    return copyToUser(statbuf, &out, sizeof(out)) ? 0 : syscall_error(SysErrInvalid);
}

uint64_t Syscall::sys_chown(uint64_t target, uint64_t byHandle, uint64_t uid, uint64_t gid,
                            uint64_t flags) {
    const uint32_t newUid = static_cast<uint32_t>(uid);
    const uint32_t newGid = static_cast<uint32_t>(gid);

    if (byHandle) {
        Process* current = Scheduler::get().getCurrentProcess();
        if (!current) return syscall_error(SysErrInvalid);
        FileDescriptor* fileFd = current->getFD(target);
        if (!fileFd) return syscall_error(SysErrBadFile);
        if (VFS::isReadOnly(fileFd)) return syscall_error(SysErrReadOnly);
        if (VFS::get().chown(fileFd, newUid, newGid) != 0) {
            return VFS::get().getLastError() == 38 ? syscall_error(SysErrNoSys)
                                                   : syscall_error(SysErrBadFile);
        }
        return 0;
    }

    char pathname[256];
    uint64_t error = 0;
    if (!copyUserPathOrError(target, pathname, error)) {
        return error;
    }
    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }
    // AT_SYMLINK_NOFOLLOW (0x100) -> lchown semantics (do not follow final link).
    const bool followSymlink = (flags & 0x100) == 0;
    if (followSymlink ? readOnlyNode(pathname) : readOnlyEntry(pathname)) {
        return syscall_error(SysErrReadOnly);
    }
    if (VFS::get().chown(pathname, newUid, newGid, followSymlink) != 0) {
        return VFS::get().getLastError() == 38 ? syscall_error(SysErrNoSys)
                                               : missingPathError(pathname);
    }
    return 0;
}

uint64_t Syscall::sys_mknod(uint64_t path, uint64_t mode, uint64_t dev) {
    char pathname[256];
    uint64_t error = 0;
    if (!copyUserPathOrError(path, pathname, error)) {
        return error;
    }
    if (readOnlyEntry(pathname)) {
        return syscall_error(SysErrReadOnly);
    }
    if (pathParentDeniesSearch(pathname) || pathParentDeniesWrite(pathname)) {
        return syscall_error(SysErrAccess);
    }

    // Reject if the target already exists.
    FileStats existing {};
    if (VFS::get().lstat(pathname, &existing) == 0) {
        return syscall_error(SysErrExists);
    }

    if (VFS::get().mknod(pathname, static_cast<uint32_t>(mode), dev) != 0) {
        switch (VFS::get().getLastError()) {
            case 38: return syscall_error(SysErrNoSys);    // fs lacks mknod
            case 17: return syscall_error(SysErrExists);
            default: return syscall_error(SysErrNoEntry);
        }
    }
    return 0;
}

uint64_t Syscall::sys_chmod(uint64_t target, uint64_t mode, uint64_t byHandle) {
    if (byHandle) {
        Process* current = Scheduler::get().getCurrentProcess();
        if (!current) {
            return syscall_error(SysErrInvalid);
        }
        FileDescriptor* fileFd = current->getFD(target);
        if (!fileFd) {
            return syscall_error(SysErrBadFile);
        }
        if (VFS::isReadOnly(fileFd)) {
            return syscall_error(SysErrReadOnly);
        }
        return VFS::get().chmod(fileFd, static_cast<uint32_t>(mode)) == 0 ? 0 : syscall_error(SysErrInvalid);
    }

    char pathname[256];
    uint64_t error = 0;
    bool requiresDirectory = false;
    if (!copyUserPathOrError(target, pathname, error, &requiresDirectory)) {
        return error;
    }

    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }

    if (trailingSlashRejectsNonDirectory(pathname, requiresDirectory)) {
        return syscall_error(SysErrNotDirectory);
    }

    if (readOnlyNode(pathname)) {
        return syscall_error(SysErrReadOnly);
    }
    return VFS::get().chmod(pathname, static_cast<uint32_t>(mode)) == 0 ? 0 : missingPathError(pathname);
}

// byHandle: 1 = target is a handle; 2 = a path whose last symlink is not
// followed (utimensat's AT_SYMLINK_NOFOLLOW); 0 = a path.
uint64_t Syscall::sys_utime(uint64_t target, uint64_t atime, uint64_t mtime, uint64_t byHandle) {
    if (byHandle == 1) {
        Process* current = Scheduler::get().getCurrentProcess();
        if (!current) {
            return syscall_error(SysErrInvalid);
        }
        FileDescriptor* fileFd = current->getFD(target);
        if (!fileFd) {
            return syscall_error(SysErrBadFile);
        }
        if (VFS::isReadOnly(fileFd)) {
            return syscall_error(SysErrReadOnly);
        }
        return VFS::get().utime(fileFd, atime, mtime) == 0 ? 0 : syscall_error(SysErrInvalid);
    }

    char pathname[256];
    uint64_t error = 0;
    bool requiresDirectory = false;
    if (!copyUserPathOrError(target, pathname, error, &requiresDirectory)) {
        return error;
    }

    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }

    if (trailingSlashRejectsNonDirectory(pathname, requiresDirectory)) {
        return syscall_error(SysErrNotDirectory);
    }

    if (readOnlyNode(pathname)) {
        return syscall_error(SysErrReadOnly);
    }
    return VFS::get().utime(pathname, atime, mtime, byHandle != 2) == 0 ? 0 : missingPathError(pathname);
}

uint64_t Syscall::sys_seek(uint64_t handle, uint64_t offset, uint64_t whence) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current) {
        return syscall_error(SysErrInvalid);
    }

    // Bare stdio fds 0/1/2 map to encoded File handles in the reserved stdio
    // slots (e.g. a tty inherited from the parent). Translate so seek() (used by
    // mlibc to detect pipe-like vs file-like streams via SEEK_CUR) reaches the
    // bound device and returns ESPIPE for ttys/pipes instead of EBADF.
    if (handle <= 2) {
        uint64_t encoded = HandleTable::encodeHandle(HandleType::File, static_cast<int>(handle));
        if (current->getHandle(encoded) != nullptr) {
            handle = encoded;
        } else {
            // No File bound to this stdio slot: it is the kernel console, which
            // is not seekable. Report ESPIPE so libc treats it as a pipe-like
            // (non-seekable) stream rather than a hard EBADF error. Without this
            // mlibc's fd_file::determine_type() fails and stdio writes are lost.
            return syscall_error(SysErrPipe);
        }
    }

    FileDescriptor* fileFd = current->getFD(handle, HandleRightRead);
    if (!fileFd) {
        fileFd = current->getFD(handle, HandleRightWrite);
    }
    if (!fileFd) {
        // A socket (or another object that is no file): open, not seekable.
        // EBADF here made C stdio give up on a stream whose descriptor is a
        // socket, so a child given socket pairs as its stdio (Node.js's
        // spawnSync) wrote nothing with echo or printf.
        if (const HandleEntry* entry = current->getHandle(handle); entry && entry->type != HandleType::File) {
            return syscall_error(SysErrPipe);
        }
        return syscall_error(SysErrBadFile);
    }

    SeekMode mode = SeekMode::Set;
    switch (whence) {
        case 0:
            mode = SeekMode::Set;
            break;
        case 1:
            mode = SeekMode::Current;
            break;
        case 2:
            mode = SeekMode::End;
            break;
        default:
            return syscall_error(SysErrInvalid);
    }

    const int64_t signedOffset = static_cast<int64_t>(offset);
    const int64_t result = VFS::get().seek(fileFd, signedOffset, mode);
    return result < 0 ? syscall_error(SysErrPipe) : static_cast<uint64_t>(result);
}

// The native directory calls (abi/dir.cpp) on a path they resolved: the posix
// calls' own checks, with the path taken from the kernel.
uint64_t Syscall::abiFileCall(AbiFileOp op, const char* path, const char* path2, uint64_t a, uint64_t b) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current || !path) return syscall_error(SysErrInvalid);
    struct Scope {
        Process* p;
        ~Scope() { p->abiKernelPaths[0] = p->abiKernelPaths[1] = nullptr; }
    } scope{current};
    current->abiKernelPaths[0] = path;
    current->abiKernelPaths[1] = path2;
    const uint64_t p1 = reinterpret_cast<uint64_t>(path);
    switch (op) {
    case AbiFileOp::Open: return sys_open(p1, a, b);
    case AbiFileOp::Mkdir: return sys_mkdir(p1, a);
    case AbiFileOp::Unlink: return sys_unlink(p1);
    case AbiFileOp::Rmdir: return sys_rmdir(p1);
    case AbiFileOp::Rename: return path2 ? sys_rename(p1, reinterpret_cast<uint64_t>(path2)) : syscall_error(SysErrInvalid);
    case AbiFileOp::Stat:
    case AbiFileOp::Lstat: {
        if (pathParentDeniesSearch(path)) return syscall_error(SysErrAccess);
        auto* out = reinterpret_cast<FileStats*>(a);
        const int r = op == AbiFileOp::Stat ? VFS::get().stat(path, out) : VFS::get().lstat(path, out);
        return r == 0 ? 0 : missingPathError(path);
    }
    case AbiFileOp::Readdir: {
        if (pathParentDeniesSearch(path)) return syscall_error(SysErrAccess);
        FileStats stats {};
        if (VFS::get().stat(path, &stats) != 0) return missingPathError(path);
        if (stats.type != FileType::Directory) return syscall_error(SysErrNotDirectory);
        if ((stats.mode & kModeReadBits) == 0) return syscall_error(SysErrAccess);
        uint64_t readCount = 0;
        if (VFS::get().readdir(path, reinterpret_cast<::DirEntry*>(a), b, &readCount) != 0) {
            return syscall_error(SysErrNoEntry);
        }
        return readCount;
    }
    }
    return syscall_error(SysErrInvalid);
}

uint64_t Syscall::sys_readdir(uint64_t path, uint64_t entries, uint64_t count) {
    char pathname[256];
    uint64_t error = 0;
    if (!copyUserPathOrError(path, pathname, error)) {
        return error;
    }

    if (pathParentDeniesSearch(pathname)) {
        return syscall_error(SysErrAccess);
    }

    FileStats stats {};
    if (VFS::get().stat(pathname, &stats) != 0) {
        return missingPathError(pathname);
    }
    if (stats.type != FileType::Directory) {
        return syscall_error(SysErrNotDirectory);
    }
    if ((stats.mode & kModeReadBits) == 0) {
        return syscall_error(SysErrAccess);
    }

    if (count > (~0ULL / sizeof(DirEntry))) {
        return syscall_error(SysErrRange);
    }

    if (!isValidUserPointer(entries, count * sizeof(DirEntry))) {
        return syscall_error(SysErrInvalid);
    }

    ::DirEntry* vfsEntries = new ::DirEntry[count];
    if (!vfsEntries) {
        return syscall_error(SysErrNoMemory);
    }

    uint64_t readCount = 0;
    int result = VFS::get().readdir(pathname, vfsEntries, count, &readCount);

    if (result != 0) {
        delete[] vfsEntries;
        return syscall_error(SysErrNoEntry);
    }

    if (readCount == 0) {
        delete[] vfsEntries;
        return 0;
    }

    DirEntry* outEntries = new DirEntry[readCount];
    if (!outEntries) {
        delete[] vfsEntries;
        return syscall_error(SysErrNoMemory);
    }

    // A native program's "/" holds its namespace's names only (abi/dir.hpp).
    if (pathEquals(pathname, "/")) {
        Process* current = Scheduler::get().getCurrentProcess();
        uint64_t kept = 0;
        for (uint64_t i = 0; i < readCount; ++i) {
            if (Abi::rootEntryVisible(current, vfsEntries[i].name)) vfsEntries[kept++] = vfsEntries[i];
        }
        readCount = kept;
        if (readCount == 0) {
            delete[] vfsEntries;
            return 0;
        }
    }

    for (uint64_t i = 0; i < readCount; i++) {
        size_t j = 0;
        while (vfsEntries[i].name[j] && j < 255) {
            outEntries[i].name[j] = vfsEntries[i].name[j];
            j++;
        }
        outEntries[i].name[j] = '\0';

        outEntries[i].inode = vfsEntries[i].inode;
        outEntries[i].type = vfsEntries[i].type;
    }

    bool copied = copyToUser(entries, outEntries, readCount * sizeof(DirEntry));
    delete[] outEntries;
    delete[] vfsEntries;
    return copied ? readCount : syscall_error(SysErrInvalid);
}

// For the "[hang]" dump (Process::logStuckState): what a poll by `thread` on
// one descriptor would report now. A thread long blocked in poll with one of
// its descriptors ready missed its wake-up.
int16_t pollReadinessFor(Process* thread, int64_t fd, int16_t events) {
    if (fd <= 2) {
        return 0;   // the bare console fds poll the keyboard: no side effects here
    }
    const PollFD poll{fd, events, 0};
    return pollHandle(thread, poll);
}
