// The Linux personality: unmodified Linux x86-64 programs (glibc's, from an
// Ubuntu tree at /Linux) run on Linux's syscall numbers and structures, each
// translated here onto the kernel's own calls. Plan: plans/native-abi.md, step 8.
//
// A process is Linux when its program names glibc's loader (or has a GNU ABI
// note and no Zandex one; exec.cpp). Its descriptors are a table of its own
// (fd -> kernel handle, in the process's shared state), set up from the libc
// fd stash of whoever exec'd it and handed back the same way when it execs a
// posix program. Absolute paths resolve under /Linux except for the system's
// own trees (see linuxHostPath). Translated arguments are built in a per-thread
// kernel buffer that the kernel's calls accept as user memory for the call's
// duration (Process::kernelArgLo/Hi).
//
// A posix process's Linux code ranges (plans/widevine.md: a glibc library in
// an mlibc program) come here too. Their table starts with 0-2 only (the fd
// stash is the posix libc's), and their paths are the system's as they are:
// no /Linux.

#include <abi/abi.hpp>
#include <common/krandom.hpp>
#include <common/string.hpp>
#include <cpu/process/handles.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/syscall/syscall.hpp>
#include <cpu/tty/pty.hpp>
#include <cpu/syscall/epoll.hpp>
#include <fs/vfs/vfs.hpp>
#include <graphics/console.hpp>
#include <memory/heap.hpp>
#include <memory/vmm.hpp>

namespace Abi {

namespace {

constexpr uint64_t kFree = ~0ULL;
constexpr int kMaxFds = 65536;
constexpr uint64_t kScratchBytes = 32 * 1024;

struct LinuxFd {
  uint64_t handle;    // kFree when unused
  uint32_t dirPos;    // getdents64's place
};

struct LinuxState {
  LinuxFd* fds;
  int cap;
  uint32_t umask;
  // Set before exec: a successful exec never comes back to the caller (the
  // new image starts at once), so the new program's first call finishes it.
  bool execPending;
};

int64_t err(int e) { return -static_cast<int64_t>(e); }
uint64_t uerr(int e) { return static_cast<uint64_t>(err(e)); }
bool isErr(uint64_t r) { return r > static_cast<uint64_t>(-4096); }

bool startsWithDir(const char* path, const char* dir) {
  size_t i = 0;
  while (dir[i] && path[i] == dir[i]) ++i;
  return !dir[i] && (path[i] == '\0' || path[i] == '/');
}

// The system's own trees a Linux program sees as they are.
const char* const kHostTrees[] = {"/proc", "/dev", "/sys", "/tmp", "/Users", "/XTDrives", "/Apps", "/Linux",
                                  // the network's, kept by network-manager
                                  "/etc/resolv.conf", "/etc/hosts", "/etc/hostname"};

bool growFds(LinuxState* st, int need) {
  if (need <= st->cap) return true;
  if (need > kMaxFds) return false;
  int cap = st->cap ? st->cap : 64;
  while (cap < need) cap *= 2;
  if (cap > kMaxFds) cap = kMaxFds;
  auto* fds = static_cast<LinuxFd*>(kmalloc(sizeof(LinuxFd) * cap));
  if (!fds) return false;
  for (int i = 0; i < cap; ++i) fds[i] = {kFree, 0};
  for (int i = 0; i < st->cap; ++i) fds[i] = st->fds[i];
  if (st->fds) kfree(st->fds);
  st->fds = fds;
  st->cap = cap;
  return true;
}

LinuxState* newState() {
  auto* st = static_cast<LinuxState*>(kmalloc(sizeof(LinuxState)));
  if (!st) return nullptr;
  st->fds = nullptr;
  st->cap = 0;
  st->umask = 022;
  st->execPending = false;
  if (!growFds(st, 64)) {
    kfree(st);
    return nullptr;
  }
  return st;
}

bool handleAlive(Process* p, uint64_t h) {
  return h < 3 || p->getHandle(h) != nullptr;
}

// The process's table, made at its first call: from the fd stash of the libc
// that exec'd it (or posix_spawn's), else stdin/stdout/stderr.
LinuxState* stateOf(Process* p) {
  auto* st = static_cast<LinuxState*>(p->linuxState());
  if (st && st->execPending) {
    // After a Linux program exec'd another: the table goes on, less what
    // close-on-exec closed; the stash made for the exec is not needed.
    st->execPending = false;
    p->dropFdStash();
    p->linuxClearTid = 0;
    for (int i = 0; i < st->cap; ++i) {
      if (st->fds[i].handle != kFree && !handleAlive(p, st->fds[i].handle)) st->fds[i] = {kFree, 0};
      st->fds[i].dirPos = 0;
    }
  }
  if (st) return st;
  st = newState();
  if (!st) return nullptr;
  const int count = p->getFdStashCount();
  if (p->abiKind() == KindLinux && count >= 0 && p->getFdStash()) {
    const uint64_t* stash = p->getFdStash();
    if (growFds(st, count < 3 ? 3 : count)) {
      for (int i = 0; i < count && i < st->cap; ++i) {
        const uint64_t h = stash[i];
        if ((i < 3 || h != 0) && handleAlive(p, h)) st->fds[i].handle = h;
      }
    }
    p->dropFdStash();
  } else {
    for (int i = 0; i < 3; ++i) st->fds[i].handle = static_cast<uint64_t>(i);
  }
  p->setLinuxState(st);
  return st;
}

int64_t fdHandle(LinuxState* st, int64_t fd) {
  if (fd < 0 || fd >= st->cap || st->fds[fd].handle == kFree) return -1;
  return static_cast<int64_t>(st->fds[fd].handle);
}

int64_t fdInstall(LinuxState* st, uint64_t handle, int64_t minFd = 0) {
  if (minFd < 0) return err(SysErrInvalid);
  for (int64_t fd = minFd; fd < kMaxFds; ++fd) {
    if (fd >= st->cap && !growFds(st, static_cast<int>(fd) + 1)) break;
    if (st->fds[fd].handle == kFree) {
      st->fds[fd] = {handle, 0};
      return fd;
    }
  }
  return err(SysErrTooManyFiles);
}

// Writes a translated path's text; true if it fit.
bool copyText(char* out, uint64_t size, const char* a, const char* b = "") {
  uint64_t n = 0;
  for (const char* s = a; *s; ++s) {
    if (n + 1 >= size) return false;
    out[n++] = *s;
  }
  for (const char* s = b; *s; ++s) {
    if (n + 1 >= size) return false;
    out[n++] = *s;
  }
  out[n] = '\0';
  return true;
}

// A host path as the program sees it: /Linux/usr/bin -> /usr/bin.
const char* guestPath(const char* host) {
  if (startsWithDir(host, kLinuxRoot)) {
    const char* rest = host + 6;
    return *rest ? rest : "/";
  }
  return host;
}

} // namespace

bool linuxHostPath(const char* path, char* out, uint64_t size) {
  if (path[0] != '/') return copyText(out, size, path);
  for (const char* tree : kHostTrees) {
    if (startsWithDir(path, tree)) return copyText(out, size, path);
  }
  if (path[1] == '\0') return copyText(out, size, kLinuxRoot);
  return copyText(out, size, kLinuxRoot, path);
}

bool linuxPathsActive() {
  Process* p = Scheduler::get().getCurrentProcess();
  return p && (p->linuxPaths > 0 || p->abiKind() == KindLinux);
}

void linuxRelease(void* state) {
  auto* st = static_cast<LinuxState*>(state);
  if (!st) return;
  if (st->fds) kfree(st->fds);
  kfree(st);
}

} // namespace Abi

// The calls themselves: a friend of Syscall, so they reach its sys_* calls.
struct LinuxCalls {
  using LinuxState = Abi::LinuxState;

  Syscall& s;
  Process* p;
  LinuxState* st;
  uint8_t* scratch;      // kScratchBytes, taken as user memory for the call
  uint64_t used = 0;
  // Absolute paths are in the Linux tree: a Linux program's. A posix
  // process's Linux code range sees the system's paths as they are.
  bool guestTree;

  LinuxCalls(Syscall& sys, Process* proc, LinuxState* state, uint8_t* buffer)
      : s(sys), p(proc), st(state), scratch(buffer), guestTree(proc->abiKind() == Abi::KindLinux) {}

  // A piece of the scratch buffer; nullptr when it is used up.
  void* take(uint64_t bytes) {
    bytes = (bytes + 15) & ~15ULL;
    if (used + bytes > Abi::kScratchBytes) return nullptr;
    void* at = scratch + used;
    used += bytes;
    return at;
  }
  static uint64_t ptr(const void* p) { return reinterpret_cast<uint64_t>(p); }

  int64_t handleOf(int64_t fd) { return Abi::fdHandle(st, fd); }

  bool fromUser(void* dst, uint64_t src, uint64_t n) { return Syscall::copyFromUser(dst, src, n); }
  bool toUser(uint64_t dst, const void* src, uint64_t n) { return Syscall::copyToUser(dst, src, n); }

  // The kernel's path for (dirfd, path): absolute ones in the Linux tree,
  // relative ones against dirfd's directory (or the cwd). Empty paths are
  // ENOENT unless `empty` takes them.
  int64_t path(int64_t dirfd, uint64_t user, char** out, bool* empty = nullptr) {
    char* raw = static_cast<char*>(take(256));
    char* res = static_cast<char*>(take(512));
    if (!raw || !res) return Abi::err(SysErrNoMemory);
    if (!user) return Abi::err(SysErrFault);
    if (!Syscall::copyStringFromUser(user, raw, 256)) {
      if (raw[0] == '\0') {
        if (empty) {
          *empty = true;
          *out = res;
          res[0] = '\0';
          return 0;
        }
        return Abi::err(SysErrNoEntry);
      }
      return Abi::err(SysErrNameTooLong);
    }
    if (empty) *empty = false;
    if (raw[0] == '/') {
      if (guestTree ? !Abi::linuxHostPath(raw, res, 512) : !Abi::copyText(res, 512, raw)) {
        return Abi::err(SysErrNameTooLong);
      }
    } else if (dirfd == -100) {   // AT_FDCWD
      Abi::copyText(res, 512, raw);
    } else {
      const int64_t h = handleOf(dirfd);
      if (h < 0) return Abi::err(SysErrBadFile);
      const uint64_t n = s.sys_fd_path(static_cast<uint64_t>(h), ptr(res), 512);
      if (Abi::isErr(n)) return static_cast<int64_t>(n);
      if (!Abi::copyText(res + n, 512 - n, "/", raw)) return Abi::err(SysErrNameTooLong);
    }
    *out = res;
    return 0;
  }

  // Descriptor-making calls: the handle goes into the lowest free fd.
  uint64_t install(uint64_t r, int64_t minFd = 0) {
    if (Abi::isErr(r)) return r;
    const int64_t fd = Abi::fdInstall(st, r, minFd);
    if (fd < 0) s.sys_close(r);
    return static_cast<uint64_t>(fd);
  }

  uint64_t close(int64_t fd) {
    const int64_t h = handleOf(fd);
    if (h < 0) return Abi::uerr(SysErrBadFile);
    st->fds[fd] = {Abi::kFree, 0};
    // A handle another fd still names (raw stdio 0-2 copied by the stash)
    // stays open.
    for (int i = 0; i < st->cap; ++i) {
      if (st->fds[i].handle == static_cast<uint64_t>(h)) return 0;
    }
    s.sys_close(static_cast<uint64_t>(h));
    return 0;
  }

  // ---- stat ----
  struct LinuxStat {
    uint64_t dev, ino, nlink;
    uint32_t mode, uid, gid, pad0;
    uint64_t rdev;
    int64_t size, blksize, blocks;
    uint64_t atime, atimeNs, mtime, mtimeNs, ctime, ctimeNs;
    int64_t reserved[3];
  };
  static_assert(sizeof(LinuxStat) == 144);

  uint64_t statOut(uint64_t r, const Stat* k, uint64_t user) {
    if (Abi::isErr(r)) return r;
    LinuxStat l{};
    l.dev = k->st_dev;
    l.ino = k->st_ino;
    l.nlink = k->st_nlink;
    l.mode = k->st_mode;
    l.uid = k->st_uid;
    l.gid = k->st_gid;
    l.rdev = k->st_rdev;
    l.size = static_cast<int64_t>(k->st_size);
    l.blksize = static_cast<int64_t>(k->st_blksize);
    l.blocks = static_cast<int64_t>(k->st_blocks);
    l.atime = k->st_atime;
    l.mtime = k->st_mtime;
    l.ctime = k->st_ctime;
    return toUser(user, &l, sizeof(l)) ? 0 : Abi::uerr(SysErrFault);
  }

  // stat of (dirfd, path, flags) into a kernel Stat.
  uint64_t statAt(int64_t dirfd, uint64_t userPath, uint64_t flags, Stat* k) {
    char* host;
    bool empty = false;
    const bool allowEmpty = (flags & 0x1000) != 0;   // AT_EMPTY_PATH
    int64_t e = path(dirfd, userPath, &host, allowEmpty ? &empty : nullptr);
    if (e) return static_cast<uint64_t>(e);
    if (empty) {
      if (dirfd == -100) {
        Abi::copyText(host, 512, ".");
        return s.sys_stat(ptr(host), ptr(k));
      }
      const int64_t h = handleOf(dirfd);
      if (h < 0) return Abi::uerr(SysErrBadFile);
      return s.sys_fstat(static_cast<uint64_t>(h), ptr(k));
    }
    return (flags & 0x100) ? s.sys_lstat(ptr(host), ptr(k)) : s.sys_stat(ptr(host), ptr(k));
  }

  uint64_t statx(int64_t dirfd, uint64_t userPath, uint64_t flags, uint64_t user) {
    auto* k = static_cast<Stat*>(take(sizeof(Stat)));
    if (!k) return Abi::uerr(SysErrNoMemory);
    const uint64_t r = statAt(dirfd, userPath, flags, k);
    if (Abi::isErr(r)) return r;
    uint8_t out[256] = {};
    auto put32 = [&](int at, uint32_t v) { memcpy(out + at, &v, 4); };
    auto put64 = [&](int at, uint64_t v) { memcpy(out + at, &v, 8); };
    put32(0, 0x7ff);                                  // STATX_BASIC_STATS
    put32(4, static_cast<uint32_t>(k->st_blksize));
    put32(16, k->st_nlink);
    put32(20, k->st_uid);
    put32(24, k->st_gid);
    const uint16_t mode = static_cast<uint16_t>(k->st_mode);
    memcpy(out + 28, &mode, 2);
    put64(32, k->st_ino);
    put64(40, k->st_size);
    put64(48, k->st_blocks);
    put64(64, k->st_atime);
    put64(80, k->st_ctime);    // btime: what we have
    put64(96, k->st_ctime);
    put64(112, k->st_mtime);
    put32(128, static_cast<uint32_t>((k->st_rdev >> 8) & 0xfff));
    put32(132, static_cast<uint32_t>((k->st_rdev & 0xff) | ((k->st_rdev >> 12) & 0xfff00)));
    put32(136, static_cast<uint32_t>((k->st_dev >> 8) & 0xfff));
    put32(140, static_cast<uint32_t>((k->st_dev & 0xff) | ((k->st_dev >> 12) & 0xfff00)));
    return toUser(user, out, sizeof(out)) ? 0 : Abi::uerr(SysErrFault);
  }

  // ---- directories ----
  uint64_t getdents64(int64_t fd, uint64_t user, uint64_t size) {
    const int64_t h = handleOf(fd);
    if (h < 0) return Abi::uerr(SysErrBadFile);
    char* dir = static_cast<char*>(take(512));
    if (!dir) return Abi::uerr(SysErrNoMemory);
    uint64_t n = s.sys_fd_path(static_cast<uint64_t>(h), ptr(dir), 512);
    if (Abi::isErr(n)) return n;
    uint32_t& pos = st->fds[fd].dirPos;
    const uint64_t want = pos + 128;
    auto* entries = new ::DirEntry[want];
    if (!entries) return Abi::uerr(SysErrNoMemory);
    // The descriptor's path is the canonical one it was opened with.
    uint64_t count = 0;
    if (VFS::get().readdir(dir, entries, want, &count) != 0) {
      delete[] entries;
      return Abi::uerr(SysErrNotDirectory);
    }
    if (count > want) count = want;
    // "." and ".." come first from us, whether the file system lists them or not.
    {
      uint64_t kept = 0;
      for (uint64_t i = 0; i < count; ++i) {
        const char* nm = entries[i].name;
        if (nm[0] == '.' && (nm[1] == '\0' || (nm[1] == '.' && nm[2] == '\0'))) continue;
        entries[kept++] = entries[i];
      }
      count = kept;   // a full read is read further at the next call (want grows with pos)
    }
    uint8_t* out = static_cast<uint8_t*>(take(4096));
    if (!out) {
      delete[] entries;
      return Abi::uerr(SysErrNoMemory);
    }
    uint64_t written = 0;
    const uint64_t room = size < 4096 ? size : 4096;
    uint64_t total = count + 2;   // "." and ".." first
    while (pos < total) {
      const char* name;
      uint64_t ino = 1;
      uint8_t type = 4;
      if (pos == 0) {
        name = ".";
      } else if (pos == 1) {
        name = "..";
      } else {
        const ::DirEntry& e = entries[pos - 2];
        name = e.name;
        ino = e.inode ? e.inode : pos;
        switch (e.type) {
          case FileType::Regular: type = 8; break;
          case FileType::Directory: type = 4; break;
          case FileType::CharDevice: type = 2; break;
          case FileType::BlockDevice: type = 6; break;
          case FileType::Symlink: type = 10; break;
          case FileType::Pipe: type = 1; break;
          case FileType::Socket: type = 12; break;
        }
      }
      uint64_t len = 0;
      while (name[len]) ++len;
      const uint64_t rec = (19 + len + 1 + 7) & ~7ULL;
      if (written + rec > room) break;
      uint8_t* r = out + written;
      memset(r, 0, rec);
      const int64_t off = pos + 1;
      const uint16_t reclen = static_cast<uint16_t>(rec);
      memcpy(r, &ino, 8);
      memcpy(r + 8, &off, 8);
      memcpy(r + 16, &reclen, 2);
      r[18] = type;
      memcpy(r + 19, name, len);
      written += rec;
      ++pos;
    }
    delete[] entries;
    if (written == 0 && pos < total) return Abi::uerr(SysErrInvalid);   // buffer too small
    return toUser(user, out, written) ? written : Abi::uerr(SysErrFault);
  }

  // ---- signals: the kernel keeps signal N at bit N, Linux at bit N-1 ----
  static uint64_t toKernelMask(uint64_t m) { return m << 1; }
  static uint64_t toLinuxMask(uint64_t m) { return m >> 1; }

  uint64_t sigaction(uint64_t sig, uint64_t act, uint64_t oldact) {
    struct LinuxSigaction {
      uint64_t handler, flags, restorer, mask;
    };
    auto* k = static_cast<SigActionInfo*>(take(sizeof(SigActionInfo)));
    auto* ko = static_cast<SigActionInfo*>(take(sizeof(SigActionInfo)));
    if (!k || !ko) return Abi::uerr(SysErrNoMemory);
    if (act) {
      LinuxSigaction l;
      if (!fromUser(&l, act, sizeof(l))) return Abi::uerr(SysErrFault);
      k->handler = l.handler;
      k->flags = l.flags;
      k->restorer = l.restorer;
      k->mask = toKernelMask(l.mask);
    }
    const uint64_t r = s.sys_sigaction(sig, act ? ptr(k) : 0, oldact ? ptr(ko) : 0);
    if (Abi::isErr(r) || !oldact) return r;
    LinuxSigaction l{ko->handler, ko->flags, ko->restorer, toLinuxMask(ko->mask)};
    return toUser(oldact, &l, sizeof(l)) ? 0 : Abi::uerr(SysErrFault);
  }

  uint64_t sigprocmask(uint64_t how, uint64_t set, uint64_t oldset) {
    auto* k = static_cast<uint64_t*>(take(16));
    if (!k) return Abi::uerr(SysErrNoMemory);
    if (set) {
      uint64_t m;
      if (!fromUser(&m, set, 8)) return Abi::uerr(SysErrFault);
      k[0] = toKernelMask(m);
    }
    const uint64_t r = s.sys_sigprocmask(how, set ? ptr(&k[0]) : 0, oldset ? ptr(&k[1]) : 0);
    if (Abi::isErr(r) || !oldset) return r;
    const uint64_t m = toLinuxMask(k[1]);
    return toUser(oldset, &m, 8) ? 0 : Abi::uerr(SysErrFault);
  }

  uint64_t sigsetCall(uint64_t (Syscall::*call)(uint64_t), uint64_t user, bool in) {
    auto* k = static_cast<uint64_t*>(take(8));
    if (!k) return Abi::uerr(SysErrNoMemory);
    *k = 0;
    if (in) {
      uint64_t m;
      if (!fromUser(&m, user, 8)) return Abi::uerr(SysErrFault);
      *k = toKernelMask(m);
    }
    const uint64_t r = (s.*call)(ptr(k));
    if (!in && !Abi::isErr(r)) {
      const uint64_t m = toLinuxMask(*k);
      if (!toUser(user, &m, 8)) return Abi::uerr(SysErrFault);
    }
    return r;
  }

  // ---- time ----
  struct Timespec {
    int64_t sec, nsec;
  };

  uint64_t clockNs(uint64_t clock) {
    return clock == 0 || clock == 5 || clock == 8 ? s.sys_get_unix_time_ns()   // REALTIME, _COARSE, _ALARM
                                                  : s.sys_gettime_ns();
  }

  uint64_t clockGettime(uint64_t clock, uint64_t user) {
    const uint64_t ns = clockNs(clock);
    Timespec t{static_cast<int64_t>(ns / 1000000000ULL), static_cast<int64_t>(ns % 1000000000ULL)};
    return toUser(user, &t, sizeof(t)) ? 0 : Abi::uerr(SysErrFault);
  }

  uint64_t sleepFor(uint64_t clock, uint64_t flags, uint64_t req) {
    Timespec t;
    if (!fromUser(&t, req, sizeof(t))) return Abi::uerr(SysErrFault);
    if (t.sec < 0 || t.nsec < 0 || t.nsec >= 1000000000) return Abi::uerr(SysErrInvalid);
    uint64_t ns = static_cast<uint64_t>(t.sec) * 1000000000ULL + static_cast<uint64_t>(t.nsec);
    if (flags & 1) {   // TIMER_ABSTIME
      const uint64_t now = clockNs(clock);
      ns = ns > now ? ns - now : 0;
    }
    return ns ? s.sys_sleep_ns(ns) : 0;
  }

  // ---- futexes ----
  uint64_t futex(uint64_t addr, uint64_t op, uint64_t val, uint64_t timeout, uint64_t addr2, uint64_t val3) {
    const uint64_t cmd = op & 0x7f;
    switch (cmd) {
      case 0:     // FUTEX_WAIT: a relative timeout
      case 9: {   // FUTEX_WAIT_BITSET: an absolute one
        uint64_t ns = ~0ULL;
        if (timeout) {
          Timespec t;
          if (!fromUser(&t, timeout, sizeof(t))) return Abi::uerr(SysErrFault);
          if (t.sec < 0 || t.nsec < 0 || t.nsec >= 1000000000) return Abi::uerr(SysErrInvalid);
          ns = static_cast<uint64_t>(t.sec) * 1000000000ULL + static_cast<uint64_t>(t.nsec);
          if (cmd == 9) {
            const uint64_t now = (op & 256) ? s.sys_get_unix_time_ns() : s.sys_gettime_ns();
            if (ns <= now) return Abi::uerr(SysErrTimedOut);
            ns -= now;
          }
        }
        return s.sys_futex_wait(addr, val & 0xffffffffULL, ns);
      }
      case 1:     // FUTEX_WAKE
      case 10:    // FUTEX_WAKE_BITSET
        return s.sys_futex_wake(addr, val);
      case 3:     // FUTEX_REQUEUE
      case 4: {   // FUTEX_CMP_REQUEUE: waking the requeued too is allowed (spurious)
        if (cmd == 4) {
          uint32_t now;
          if (!fromUser(&now, addr, 4)) return Abi::uerr(SysErrFault);
          if (now != static_cast<uint32_t>(val3)) return Abi::uerr(SysErrAgain);
        }
        const uint64_t a = s.sys_futex_wake(addr, val);
        const uint64_t b = s.sys_futex_wake(addr2, ~0ULL);
        return (Abi::isErr(a) ? 0 : a) + (Abi::isErr(b) ? 0 : b);
      }
      case 5: {   // FUTEX_WAKE_OP
        uint32_t old;
        if (!fromUser(&old, addr2, 4)) return Abi::uerr(SysErrFault);
        const uint32_t opKind = (val3 >> 28) & 7, cmp = (val3 >> 24) & 15;
        uint32_t oparg = (val3 >> 12) & 0xfff, cmparg = val3 & 0xfff;
        if ((val3 >> 28) & 8) oparg = 1U << (oparg & 31);
        uint32_t nv = old;
        switch (opKind) {
          case 0: nv = oparg; break;
          case 1: nv = old + oparg; break;
          case 2: nv = old | oparg; break;
          case 3: nv = old & ~oparg; break;
          case 4: nv = old ^ oparg; break;
        }
        if (!toUser(addr2, &nv, 4)) return Abi::uerr(SysErrFault);
        uint64_t woke = s.sys_futex_wake(addr, val);
        if (Abi::isErr(woke)) woke = 0;
        bool hit = false;
        const int32_t o = static_cast<int32_t>(old), c = static_cast<int32_t>(cmparg);
        switch (cmp) {
          case 0: hit = o == c; break;
          case 1: hit = o != c; break;
          case 2: hit = o < c; break;
          case 3: hit = o <= c; break;
          case 4: hit = o > c; break;
          case 5: hit = o >= c; break;
        }
        if (hit) {
          const uint64_t b = s.sys_futex_wake(addr2, timeout);   // val2 rides in the timeout slot
          if (!Abi::isErr(b)) woke += b;
        }
        return woke;
      }
      default:
        return Abi::uerr(SysErrNoSys);
    }
  }

  // ---- poll and select ----
  struct LinuxPollFd {
    int32_t fd;
    int16_t events, revents;
  };

  uint64_t poll(uint64_t user, uint64_t n, uint64_t timeoutMs) {
    if (n > 1024) return Abi::uerr(SysErrInvalid);
    auto* lp = static_cast<LinuxPollFd*>(take(n * sizeof(LinuxPollFd) + 8));
    auto* kp = static_cast<PollFD*>(take(n * sizeof(PollFD) + 16));
    if (!lp || !kp) return Abi::uerr(SysErrNoMemory);
    if (n && !fromUser(lp, user, n * sizeof(LinuxPollFd))) return Abi::uerr(SysErrFault);
    for (uint64_t i = 0; i < n; ++i) {
      const int64_t h = lp[i].fd < 0 ? -1 : handleOf(lp[i].fd);
      kp[i].fd = h;
      kp[i].events = lp[i].events;
      kp[i].revents = 0;
    }
    // Descriptors with no handle: POLLNVAL, as Linux.
    uint64_t bad = 0;
    for (uint64_t i = 0; i < n; ++i) {
      if (lp[i].fd >= 0 && kp[i].fd < 0) ++bad;
    }
    uint64_t r = bad ? 0 : s.sys_poll(ptr(kp), n, timeoutMs);
    if (bad) {
      // Report the bad ones at once with what else is ready now.
      r = s.sys_poll(ptr(kp), n, 0);
      if (!Abi::isErr(r)) r += bad;
    }
    if (Abi::isErr(r)) return r;
    for (uint64_t i = 0; i < n; ++i) {
      lp[i].revents = (lp[i].fd >= 0 && kp[i].fd < 0) ? 0x20 : kp[i].revents;
    }
    return n && !toUser(user, lp, n * sizeof(LinuxPollFd)) ? Abi::uerr(SysErrFault) : r;
  }

  uint64_t select(uint64_t nfds, uint64_t rd, uint64_t wr, uint64_t ex, uint64_t timeoutMs) {
    if (nfds > 1024) nfds = 1024;
    const uint64_t words = (nfds + 63) / 64;
    uint64_t sets[3][16] = {};
    const uint64_t users[3] = {rd, wr, ex};
    for (int k = 0; k < 3; ++k) {
      if (users[k] && words && !fromUser(sets[k], users[k], words * 8)) return Abi::uerr(SysErrFault);
    }
    auto* kp = static_cast<PollFD*>(take(nfds * sizeof(PollFD) + 16));
    auto* idx = static_cast<int32_t*>(take(nfds * 4 + 16));
    if (!kp || !idx) return Abi::uerr(SysErrNoMemory);
    uint64_t n = 0;
    for (uint64_t fd = 0; fd < nfds; ++fd) {
      const uint64_t bit = 1ULL << (fd & 63);
      const bool r = sets[0][fd >> 6] & bit, w = sets[1][fd >> 6] & bit, e = sets[2][fd >> 6] & bit;
      if (!r && !w && !e) continue;
      const int64_t h = handleOf(static_cast<int64_t>(fd));
      if (h < 0) return Abi::uerr(SysErrBadFile);
      kp[n].fd = h;
      kp[n].events = static_cast<int16_t>((r ? 1 : 0) | (w ? 4 : 0) | (e ? 2 : 0));
      kp[n].revents = 0;
      idx[n++] = static_cast<int32_t>(fd);
    }
    const uint64_t r = s.sys_poll(ptr(kp), n, timeoutMs);
    if (Abi::isErr(r)) return r;
    uint64_t outSets[3][16] = {};
    uint64_t count = 0;
    for (uint64_t i = 0; i < n; ++i) {
      const int fd = idx[i];
      const uint64_t bit = 1ULL << (fd & 63);
      const int16_t ev = kp[i].revents;
      if ((sets[0][fd >> 6] & bit) && (ev & (1 | 0x10 | 8))) { outSets[0][fd >> 6] |= bit; ++count; }
      if ((sets[1][fd >> 6] & bit) && (ev & (4 | 8))) { outSets[1][fd >> 6] |= bit; ++count; }
      if ((sets[2][fd >> 6] & bit) && (ev & 2)) { outSets[2][fd >> 6] |= bit; ++count; }
    }
    for (int k = 0; k < 3; ++k) {
      if (users[k] && words && !toUser(users[k], outSets[k], words * 8)) return Abi::uerr(SysErrFault);
    }
    return count;
  }

  uint64_t msFromTimespec(uint64_t user) {
    if (!user) return ~0ULL;
    Timespec t;
    if (!fromUser(&t, user, sizeof(t))) return ~0ULL;
    if (t.sec < 0) return 0;
    return static_cast<uint64_t>(t.sec) * 1000 + static_cast<uint64_t>(t.nsec + 999999) / 1000000;
  }

  // ---- ioctl: termios has 19 control characters in the kernel ABI ----
  uint64_t ioctl(int64_t fd, uint64_t req, uint64_t arg) {
    const int64_t h = handleOf(fd);
    if (h < 0) return Abi::uerr(SysErrBadFile);
    struct LinuxTermios {
      uint32_t iflag, oflag, cflag, lflag;
      uint8_t line;
      uint8_t cc[19];
    };
    switch (req) {
      case PTY_TCGETS: {
        auto* k = static_cast<KernelTermios*>(take(sizeof(KernelTermios)));
        if (!k) return Abi::uerr(SysErrNoMemory);
        const uint64_t r = s.sys_ioctl(static_cast<uint64_t>(h), req, ptr(k));
        if (Abi::isErr(r)) return r;
        LinuxTermios l{};
        l.iflag = k->c_iflag;
        l.oflag = k->c_oflag;
        l.cflag = k->c_cflag;
        l.lflag = k->c_lflag;
        l.line = k->c_line;
        memcpy(l.cc, k->c_cc, sizeof(l.cc));
        return toUser(arg, &l, sizeof(l)) ? 0 : Abi::uerr(SysErrFault);
      }
      case PTY_TCSETS:
      case PTY_TCSETSW:
      case PTY_TCSETSF: {
        auto* k = static_cast<KernelTermios*>(take(sizeof(KernelTermios)));
        if (!k) return Abi::uerr(SysErrNoMemory);
        // Keep what the kernel has beyond Linux's 19 characters.
        const uint64_t g = s.sys_ioctl(static_cast<uint64_t>(h), PTY_TCGETS, ptr(k));
        if (Abi::isErr(g)) return g;
        LinuxTermios l;
        if (!fromUser(&l, arg, sizeof(l))) return Abi::uerr(SysErrFault);
        k->c_iflag = l.iflag;
        k->c_oflag = l.oflag;
        k->c_cflag = l.cflag;
        k->c_lflag = l.lflag;
        k->c_line = l.line;
        memcpy(k->c_cc, l.cc, sizeof(l.cc));
        return s.sys_ioctl(static_cast<uint64_t>(h), req, ptr(k));
      }
      case 0x5421: {   // FIONBIO
        int32_t on;
        if (!fromUser(&on, arg, 4)) return Abi::uerr(SysErrFault);
        const uint64_t fl = s.sys_fcntl(static_cast<uint64_t>(h), 3, 0);
        if (Abi::isErr(fl)) return fl;
        return s.sys_fcntl(static_cast<uint64_t>(h), 4, on ? (fl | 04000) : (fl & ~04000ULL));
      }
      case 0x5451:     // FIOCLEX
      case 0x5450:     // FIONCLEX
        return s.sys_fcntl(static_cast<uint64_t>(h), 2, req == 0x5451 ? 1 : 0);
      default:
        return s.sys_ioctl(static_cast<uint64_t>(h), req, arg);
    }
  }

  // ---- processes ----
  // fork, vfork (as fork: a valid vfork), and clone without CLONE_VM.
  uint64_t forkLike(uint64_t flags, uint64_t newStack, uint64_t childTid, uint64_t tls) {
    ProcessContext* ctx = p->getContext();
    const uint64_t savedRsp = ctx->rsp;
    if (newStack) ctx->rsp = newStack;
    // CLONE_CHILD_SETTID: the child's copy of the word holds its tid. Written
    // into the parent's memory before the copy is made and put back after.
    const bool setTid = (flags & 0x01000000) && childTid;
    uint32_t oldWord = 0;
    const uint32_t predicted = Scheduler::get().peekNextPID();
    if (setTid && (!fromUser(&oldWord, childTid, 4) || !toUser(childTid, &predicted, 4))) {
      ctx->rsp = savedRsp;
      return Abi::uerr(SysErrFault);
    }
    const uint64_t pid = s.sys_fork();
    ctx->rsp = savedRsp;
    if (setTid) toUser(childTid, &oldWord, 4);
    if (Abi::isErr(pid)) return pid;
    Process* child = Scheduler::get().getProcessByPID(static_cast<uint32_t>(pid));
    if (!child) return pid;
    if (setTid && pid != predicted) {
      Console::get().drawText("[linux] fork: the child's tid was not the one written\n");
    }
    // Its own copy of the descriptor table (fork copied the handles slot for slot).
    if (LinuxState* copy = Abi::newState()) {
      if (Abi::growFds(copy, st->cap)) {
        for (int i = 0; i < st->cap; ++i) copy->fds[i] = st->fds[i];
        copy->umask = st->umask;
        if (void* old = child->linuxState()) Abi::linuxRelease(old);
        child->setLinuxState(copy);
      } else {
        Abi::linuxRelease(copy);
      }
    }
    if (flags & 0x00200000) child->linuxClearTid = childTid;   // CLONE_CHILD_CLEARTID
    if (flags & 0x00080000) child->setUserFsBase(tls);         // CLONE_SETTLS
    return pid;
  }

  uint64_t clone(uint64_t flags, uint64_t newStack, uint64_t parentTid, uint64_t childTid, uint64_t tls) {
    if (!(flags & 0x00010000)) return forkLike(flags, newStack, childTid, tls);   // no CLONE_THREAD
    if (!(flags & 0x100)) return Abi::uerr(SysErrInvalid);                         // threads share memory
    const uint64_t fs = (flags & 0x00080000) ? tls : p->getUserFsBase();
    const uint64_t tid = s.linuxCloneThread(newStack, fs);
    if (Abi::isErr(tid)) return tid;
    Process* thread = Scheduler::get().getProcessByPID(static_cast<uint32_t>(tid));
    const uint32_t t32 = static_cast<uint32_t>(tid);
    if ((flags & 0x00100000) && parentTid) toUser(parentTid, &t32, 4);   // CLONE_PARENT_SETTID
    if ((flags & 0x01000000) && childTid) toUser(childTid, &t32, 4);     // CLONE_CHILD_SETTID
    if (thread && (flags & 0x00200000)) thread->linuxClearTid = childTid;
    return tid;
  }

  uint64_t execve(uint64_t userPath, uint64_t argv, uint64_t envp, int64_t dirfd = -100, uint64_t flags = 0) {
    char* host;
    bool empty = false;
    int64_t e = path(dirfd, userPath, &host, (flags & 0x1000) ? &empty : nullptr);
    if (e) return static_cast<uint64_t>(e);
    if (empty) {
      const int64_t h = handleOf(dirfd);
      if (h < 0) return Abi::uerr(SysErrBadFile);
      const uint64_t n = s.sys_fd_path(static_cast<uint64_t>(h), ptr(host), 512);
      if (Abi::isErr(n)) return n;
    }
    // A posix program after us gets our descriptors through the fd stash,
    // as libc hands them over (taken back below if exec fails).
    int top = 0;
    for (int i = 0; i < st->cap; ++i) {
      if (st->fds[i].handle != Abi::kFree) top = i + 1;
    }
    if (top < 3) top = 3;
    // Handles close-on-exec will close are left out.
    if (uint64_t* stash = p->makeFdStash(top)) {
      for (int i = 0; i < top; ++i) {
        const uint64_t h = st->fds[i].handle;
        bool cloexec = false;
        if (h != Abi::kFree && h >= 3 && p->getHandleCloseOnExec(h, &cloexec) && cloexec) {
          stash[i] = 0;
          continue;
        }
        stash[i] = h == Abi::kFree ? (i < 3 ? static_cast<uint64_t>(i) : 0) : h;
      }
      p->setFdStashCount(top);
    }
    // Success does not return here: the new image starts at once. A Linux
    // program finishes the table at its first call (stateOf); for a posix or
    // native one the table is dropped there too (linuxSyscall is never
    // reached, so releaseSharedState frees it at the end).
    st->execPending = true;
    const uint64_t r = s.sys_exec(ptr(host), argv, envp);
    st->execPending = false;
    p->dropFdStash();
    return r;
  }

  uint64_t wait4(int64_t pid, uint64_t status, uint64_t options, uint64_t rusage) {
    if (pid == 0 || pid < -1) pid = -1;   // no process groups here
    auto* k = static_cast<int32_t*>(take(8));
    if (!k) return Abi::uerr(SysErrNoMemory);
    *k = 0;
    const uint64_t r = s.sys_wait(static_cast<uint64_t>(pid), ptr(k), options & 0xf);
    if (Abi::isErr(r)) return r;
    if (status && r != 0 && !toUser(status, k, 4)) return Abi::uerr(SysErrFault);
    if (rusage) {
      uint8_t zero[144] = {};
      toUser(rusage, zero, sizeof(zero));
    }
    return r;
  }

  uint64_t exitThread(uint64_t code) {
    if (p->linuxClearTid && p->isThread()) return s.sys_thread_exit_notify(p->linuxClearTid);
    if (p->isThread()) return s.sys_thread_exit(code & 0xff);
    return s.sys_exit(code & 0xff);
  }

  // ---- the rest ----
  uint64_t readv(int64_t fd, uint64_t iov, uint64_t count, bool write, int64_t offset = -1) {
    const int64_t h = handleOf(fd);
    if (h < 0) return Abi::uerr(SysErrBadFile);
    if (count > 1024) return Abi::uerr(SysErrInvalid);
    uint64_t total = 0;
    for (uint64_t i = 0; i < count; ++i) {
      uint64_t v[2];
      if (!fromUser(v, iov + i * 16, 16)) return total ? total : Abi::uerr(SysErrFault);
      if (v[1] == 0) continue;
      uint64_t r;
      if (offset >= 0) {
        r = write ? s.sys_pwrite(static_cast<uint64_t>(h), v[0], v[1], static_cast<uint64_t>(offset) + total)
                  : s.sys_pread(static_cast<uint64_t>(h), v[0], v[1], static_cast<uint64_t>(offset) + total);
      } else {
        r = write ? s.sys_write(static_cast<uint64_t>(h), v[0], v[1]) : s.sys_read(static_cast<uint64_t>(h), v[0], v[1]);
      }
      if (Abi::isErr(r)) return total ? total : r;
      total += r;
      if (r < v[1]) break;
    }
    return total;
  }

  uint64_t uname(uint64_t user) {
    char u[6][65] = {};
    Abi::copyText(u[0], 65, "Linux");
    Abi::copyText(u[1], 65, "zandex");
    Abi::copyText(u[2], 65, "6.8.0-zandex");
    Abi::copyText(u[3], 65, "#1 SMP Zandex");
    Abi::copyText(u[4], 65, "x86_64");
    Abi::copyText(u[5], 65, "(none)");
    return toUser(user, u, sizeof(u)) ? 0 : Abi::uerr(SysErrFault);
  }

  uint64_t getcwd(uint64_t user, uint64_t size) {
    const char* g = guestTree ? Abi::guestPath(p->getCwd()) : p->getCwd();
    uint64_t n = 0;
    while (g[n]) ++n;
    if (n + 1 > size) return Abi::uerr(SysErrRange);
    return toUser(user, g, n + 1) ? n + 1 : Abi::uerr(SysErrFault);
  }

  uint64_t readlink(int64_t dirfd, uint64_t userPath, uint64_t buf, uint64_t size) {
    char* host;
    int64_t e = path(dirfd, userPath, &host);
    if (e) return static_cast<uint64_t>(e);
    char* out = static_cast<char*>(take(512));
    if (!out || size == 0) return Abi::uerr(size ? SysErrNoMemory : SysErrInvalid);
    const uint64_t n = s.sys_readlink(ptr(host), ptr(out), 511);
    if (Abi::isErr(n)) return n;
    out[n] = '\0';
    // Paths of ours (/proc/self/exe) as the program knows them.
    const char* g = guestTree && out[0] == '/' ? Abi::guestPath(out) : out;
    uint64_t len = 0;
    while (g[len]) ++len;
    if (len > size) len = size;
    return toUser(buf, g, len) ? len : Abi::uerr(SysErrFault);
  }

  uint64_t statfs(uint64_t target, bool byHandle, uint64_t user) {
    auto* k = static_cast<KernelStatfs*>(take(sizeof(KernelStatfs)));
    if (!k) return Abi::uerr(SysErrNoMemory);
    const uint64_t r = s.sys_statfs(target, byHandle ? 1 : 0, ptr(k));
    if (Abi::isErr(r)) return r;
    uint64_t l[15] = {};
    l[0] = k->fsType;
    l[1] = k->blockSize;
    l[2] = k->totalBlocks;
    l[3] = k->freeBlocks;
    l[4] = k->freeBlocks;
    l[5] = k->totalInodes;
    l[6] = k->freeInodes;
    l[8] = k->nameMax;
    l[9] = k->blockSize;
    return toUser(user, l, 120) ? 0 : Abi::uerr(SysErrFault);
  }

  uint64_t pipe(uint64_t user, uint64_t flags) {
    auto* h = static_cast<uint64_t*>(take(16));
    if (!h) return Abi::uerr(SysErrNoMemory);
    const uint64_t r = s.sys_pipe2(ptr(h), flags);
    if (Abi::isErr(r)) return r;
    const int64_t a = Abi::fdInstall(st, h[0]);
    const int64_t b = a >= 0 ? Abi::fdInstall(st, h[1]) : -1;
    if (a < 0 || b < 0) {
      if (a >= 0) st->fds[a] = {Abi::kFree, 0};
      s.sys_close(h[0]);
      s.sys_close(h[1]);
      return Abi::uerr(SysErrTooManyFiles);
    }
    const int32_t fds[2] = {static_cast<int32_t>(a), static_cast<int32_t>(b)};
    return toUser(user, fds, 8) ? 0 : Abi::uerr(SysErrFault);
  }

  uint64_t dupTo(int64_t oldFd, int64_t newFd, bool cloexec) {
    const int64_t h = handleOf(oldFd);
    if (h < 0) return Abi::uerr(SysErrBadFile);
    if (newFd < 0 || newFd >= Abi::kMaxFds) return Abi::uerr(SysErrBadFile);
    if (oldFd == newFd) return static_cast<uint64_t>(newFd);
    const uint64_t d = s.sys_dup(static_cast<uint64_t>(h));
    if (Abi::isErr(d)) return d;
    if (handleOf(newFd) >= 0) close(newFd);
    if (!Abi::growFds(st, static_cast<int>(newFd) + 1)) {
      s.sys_close(d);
      return Abi::uerr(SysErrTooManyFiles);
    }
    st->fds[newFd] = {d, 0};
    s.sys_fcntl(d, 2, cloexec ? 1 : 0);
    return static_cast<uint64_t>(newFd);
  }

  uint64_t fcntl(int64_t fd, uint64_t cmd, uint64_t arg) {
    const int64_t h = handleOf(fd);
    if (h < 0) return Abi::uerr(SysErrBadFile);
    switch (cmd) {
      case 0:        // F_DUPFD
      case 1030: {   // F_DUPFD_CLOEXEC
        const uint64_t d = s.sys_dup(static_cast<uint64_t>(h));
        if (Abi::isErr(d)) return d;
        s.sys_fcntl(d, 2, cmd == 1030 ? 1 : 0);
        return install(d, static_cast<int64_t>(arg));
      }
      case 5: case 6: case 7:          // F_GETLK, F_SETLK, F_SETLKW
      case 36: case 37: case 38:       // the OFD locks
        return s.sys_fcntl(static_cast<uint64_t>(h), cmd, arg);
      case 1033:                       // F_GET_SEALS
      case 1034:                       // F_ADD_SEALS
        return 0;
      default:
        return s.sys_fcntl(static_cast<uint64_t>(h), cmd, arg);
    }
  }

  uint64_t prlimit(uint64_t pid, uint64_t resource, uint64_t newLimit, uint64_t oldLimit) {
    (void)pid;
    auto* k = static_cast<uint64_t*>(take(16));
    if (!k) return Abi::uerr(SysErrNoMemory);
    if (oldLimit) {
      const uint64_t r = s.sys_getrlimit(resource, ptr(k));
      if (Abi::isErr(r)) return r;
      if (!toUser(oldLimit, k, 16)) return Abi::uerr(SysErrFault);
    }
    if (newLimit) {
      if (!fromUser(k, newLimit, 16)) return Abi::uerr(SysErrFault);
      const uint64_t r = s.sys_setrlimit(resource, ptr(k));
      if (Abi::isErr(r) && resource != 7) return 0;   // only NOFILE is kept; the rest are accepted
      return r;
    }
    return 0;
  }

  uint64_t sysinfo(uint64_t user) {
    uint64_t info[14] = {};
    info[0] = s.sys_gettime_ns() / 1000000000ULL;   // uptime
    info[4] = 0;
    uint8_t* b = reinterpret_cast<uint8_t*>(info);
    const uint16_t procs = 1;
    memcpy(b + 80, &procs, 2);
    const uint32_t unit = 1;
    memcpy(b + 104, &unit, 4);
    return toUser(user, info, 112) ? 0 : Abi::uerr(SysErrFault);
  }

  // Socket calls with an address the kernel takes as an IPv4 sockaddr_in.
  // ---- sendmsg/recvmsg: AF_UNIX ones carry descriptors (SCM_RIGHTS) ----
  struct LinuxMsghdr {
    uint64_t name;
    uint32_t nameLen, pad0;
    uint64_t iov, iovLen, control, controlLen;
    int32_t flags, pad1;
  };

  // The data of an iovec array: one piece as it is, several gathered into
  // scratch (up to 16 KiB: a short send, as a stream socket may make).
  bool gather(const LinuxMsghdr& m, uint64_t* buf, uint64_t* len) {
    if (m.iovLen == 0) { *buf = 0; *len = 0; return true; }
    if (m.iovLen == 1) {
      uint64_t v[2];
      if (!fromUser(v, m.iov, 16)) return false;
      *buf = v[0];
      *len = v[1];
      return true;
    }
    uint8_t* out = static_cast<uint8_t*>(take(16384));
    if (!out || m.iovLen > 1024) return false;
    uint64_t n = 0;
    for (uint64_t i = 0; i < m.iovLen && n < 16384; ++i) {
      uint64_t v[2];
      if (!fromUser(v, m.iov + i * 16, 16)) return false;
      const uint64_t part = v[1] < 16384 - n ? v[1] : 16384 - n;
      if (part && !fromUser(out + n, v[0], part)) return false;
      n += part;
    }
    *buf = ptr(out);
    *len = n;
    return true;
  }

  uint64_t sendmsg(int64_t fd, uint64_t user, uint64_t flags) {
    const int64_t h = handleOf(fd);
    if (h < 0) return Abi::uerr(SysErrBadFile);
    LinuxMsghdr m;
    if (!fromUser(&m, user, sizeof(m))) return Abi::uerr(SysErrFault);
    uint64_t buf, len;
    if (!gather(m, &buf, &len)) return Abi::uerr(SysErrFault);
    // SCM_RIGHTS descriptors as handles.
    auto* handles = static_cast<uint64_t*>(take(kSocketMaxRights * 8));
    if (!handles) return Abi::uerr(SysErrNoMemory);
    uint32_t count = 0;
    if (m.control && m.controlLen >= 16) {
      uint8_t* c = static_cast<uint8_t*>(take(m.controlLen > 4096 ? 4096 : m.controlLen));
      const uint64_t cl = m.controlLen > 4096 ? 4096 : m.controlLen;
      if (!c || !fromUser(c, m.control, cl)) return Abi::uerr(SysErrFault);
      for (uint64_t at = 0; at + 16 <= cl;) {
        uint64_t clen;
        int32_t level, type;
        memcpy(&clen, c + at, 8);
        memcpy(&level, c + at + 8, 4);
        memcpy(&type, c + at + 12, 4);
        if (clen < 16 || at + clen > cl) break;
        if (level == 1 && type == 1) {   // SOL_SOCKET, SCM_RIGHTS
          for (uint64_t o = 16; o + 4 <= clen && count < kSocketMaxRights; o += 4) {
            int32_t f;
            memcpy(&f, c + at + o, 4);
            const int64_t fh = handleOf(f);
            if (fh < 0) return Abi::uerr(SysErrBadFile);
            handles[count++] = static_cast<uint64_t>(fh);
          }
        }
        at += (clen + 7) & ~7ULL;
      }
    }
    auto* k = static_cast<SocketMessage*>(take(sizeof(SocketMessage)));
    if (!k) return Abi::uerr(SysErrNoMemory);
    *k = SocketMessage{buf, len, ptr(handles), count, 0};
    const uint64_t r = s.sys_socket_sendmsg(static_cast<uint64_t>(h), ptr(k), flags);
    if (r != Abi::uerr(SysErrOperationNotSupported)) return r;
    // Not AF_UNIX: plain send/sendto.
    if (count) return Abi::uerr(SysErrOperationNotSupported);
    if (m.name && m.nameLen) {
      auto* addr = static_cast<uint8_t*>(take(128));
      if (!addr || !fromUser(addr, m.name, m.nameLen > 128 ? 128 : m.nameLen)) return Abi::uerr(SysErrFault);
      return s.sys_sendto(static_cast<uint64_t>(h), buf, len, flags, ptr(addr));
    }
    return s.sys_send(static_cast<uint64_t>(h), buf, len, flags);
  }

  uint64_t recvmsg(int64_t fd, uint64_t user, uint64_t flags) {
    const int64_t h = handleOf(fd);
    if (h < 0) return Abi::uerr(SysErrBadFile);
    LinuxMsghdr m;
    if (!fromUser(&m, user, sizeof(m))) return Abi::uerr(SysErrFault);
    // One piece: read straight into it; several: into scratch, then scattered.
    uint64_t buf = 0, len = 0;
    uint8_t* bounce = nullptr;
    if (m.iovLen == 1) {
      uint64_t v[2];
      if (!fromUser(v, m.iov, 16)) return Abi::uerr(SysErrFault);
      buf = v[0];
      len = v[1];
    } else if (m.iovLen > 1) {
      if (m.iovLen > 1024) return Abi::uerr(SysErrInvalid);
      for (uint64_t i = 0; i < m.iovLen; ++i) {
        uint64_t v[2];
        if (!fromUser(v, m.iov + i * 16, 16)) return Abi::uerr(SysErrFault);
        len += v[1];
      }
      if (len > 16384) len = 16384;
      bounce = static_cast<uint8_t*>(take(16384));
      if (!bounce) return Abi::uerr(SysErrNoMemory);
      buf = ptr(bounce);
    }
    const uint32_t room = m.control && m.controlLen > 16 ? static_cast<uint32_t>((m.controlLen - 16) / 4) : 0;
    const uint32_t cap = room < kSocketMaxRights ? room : kSocketMaxRights;
    auto* handles = static_cast<uint64_t*>(take(kSocketMaxRights * 8));
    auto* k = static_cast<SocketMessage*>(take(sizeof(SocketMessage)));
    if (!handles || !k) return Abi::uerr(SysErrNoMemory);
    *k = SocketMessage{buf, len, ptr(handles), cap, 0};
    uint64_t r = s.sys_socket_recvmsg(static_cast<uint64_t>(h), ptr(k), flags);
    uint32_t got = 0, outFlags = 0;
    if (r == Abi::uerr(SysErrOperationNotSupported)) {
      r = recvfrom(h, buf, len, flags, m.name, m.name ? user + 8 : 0);
      if (Abi::isErr(r)) return r;
    } else {
      if (Abi::isErr(r)) return r;
      got = k->handleCount;
      outFlags = k->flags;
      if (m.name) {   // AF_UNIX peers have no names here
        const uint32_t zero = 0;
        toUser(user + 8, &zero, 4);
      }
    }
    if (bounce) {
      uint64_t done = 0;
      for (uint64_t i = 0; i < m.iovLen && done < r; ++i) {
        uint64_t v[2];
        if (!fromUser(v, m.iov + i * 16, 16)) return Abi::uerr(SysErrFault);
        const uint64_t part = v[1] < r - done ? v[1] : r - done;
        if (part && !toUser(v[0], bounce + done, part)) return Abi::uerr(SysErrFault);
        done += part;
      }
    }
    // Received handles become descriptors in one SCM_RIGHTS message.
    uint64_t controlLen = 0;
    if (got) {
      uint8_t* c = static_cast<uint8_t*>(take(16 + got * 4 + 8));
      if (!c) return Abi::uerr(SysErrNoMemory);
      const uint64_t clen = 16 + got * 4;
      const int32_t level = 1, type = 1;
      memcpy(c, &clen, 8);
      memcpy(c + 8, &level, 4);
      memcpy(c + 12, &type, 4);
      for (uint32_t i = 0; i < got; ++i) {
        int64_t nfd = Abi::fdInstall(st, handles[i]);
        if (nfd >= 0 && (flags & 0x40000000)) s.sys_fcntl(handles[i], 2, 1);   // MSG_CMSG_CLOEXEC
        const int32_t f = static_cast<int32_t>(nfd);
        memcpy(c + 16 + i * 4, &f, 4);
      }
      controlLen = (clen + 7) & ~7ULL;
      if (controlLen > m.controlLen) controlLen = clen;
      if (!toUser(m.control, c, clen)) return Abi::uerr(SysErrFault);
    }
    const int32_t mflags = static_cast<int32_t>(outFlags);
    toUser(user + 40, &controlLen, 8);
    toUser(user + 48, &mflags, 4);
    return r;
  }

  // mremap: shrink in place, else (MREMAP_MAYMOVE) a new anonymous mapping
  // with the contents copied. Fine for malloc's chunks and private copies.
  uint64_t mremap(uint64_t old, uint64_t oldLen, uint64_t newLen, uint64_t flags) {
    oldLen = (oldLen + 4095) & ~4095ULL;
    newLen = (newLen + 4095) & ~4095ULL;
    if (newLen == 0 || (old & 4095)) return Abi::uerr(SysErrInvalid);
    if (newLen <= oldLen) {
      if (newLen < oldLen) s.sys_munmap(old + newLen, oldLen - newLen);
      return old;
    }
    if (!(flags & 1)) return Abi::uerr(SysErrNoMemory);
    const uint64_t to = s.sys_mmap(0, newLen, 0);
    if (Abi::isErr(to)) return to;
    for (uint64_t off = 0; off < oldLen; off += 16384) {
      const uint64_t part = oldLen - off < 16384 ? oldLen - off : 16384;
      uint8_t* b = scratch + Abi::kScratchBytes - 16384;
      if (!fromUser(b, old + off, part) || !toUser(to + off, b, part)) {
        s.sys_munmap(to, newLen);
        return Abi::uerr(SysErrFault);
      }
    }
    s.sys_munmap(old, oldLen);
    return to;
  }

  uint64_t recvfrom(int64_t h, uint64_t buf, uint64_t len, uint64_t flags, uint64_t addr, uint64_t addrLen) {
    if (!addr || !addrLen) return s.sys_recv(static_cast<uint64_t>(h), buf, len, flags);
    auto* src = static_cast<uint8_t*>(take(16));
    if (!src) return Abi::uerr(SysErrNoMemory);
    memset(src, 0, 16);
    const uint64_t r = s.sys_recvfrom(static_cast<uint64_t>(h), buf, len, flags, ptr(src));
    if (Abi::isErr(r)) return r;
    uint32_t cap;
    if (!fromUser(&cap, addrLen, 4)) return Abi::uerr(SysErrFault);
    toUser(addr, src, cap < 16 ? cap : 16);
    const uint32_t full = 16;
    toUser(addrLen, &full, 4);
    return r;
  }

  uint64_t dispatch(uint64_t n, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);
};

uint64_t LinuxCalls::dispatch(uint64_t n, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5,
                              uint64_t a6) {
  const int64_t i1 = static_cast<int64_t>(static_cast<int32_t>(a1));   // an fd or dirfd argument
  char* host = nullptr;
  char* host2 = nullptr;
  int64_t e = 0;
  auto H = [&](int64_t fd) -> int64_t { return handleOf(fd); };
#define LX_FD(fd, var)                                    \
  const int64_t var = H(fd);                              \
  if (var < 0) return Abi::uerr(SysErrBadFile)
#define LX_PATH(dirfd, user, var)                         \
  if ((e = path((dirfd), (user), &var)) != 0) return static_cast<uint64_t>(e)

  switch (n) {
    case 0: { LX_FD(i1, h); return s.sys_read(h, a2, a3); }
    case 1: { LX_FD(i1, h); return s.sys_write(h, a2, a3); }
    case 2: { LX_PATH(-100, a1, host); return install(s.sys_open(ptr(host), a2, a3)); }
    case 3: return close(i1);
    case 4: { auto* k = static_cast<Stat*>(take(sizeof(Stat))); LX_PATH(-100, a1, host); return statOut(s.sys_stat(ptr(host), ptr(k)), k, a2); }
    case 5: { LX_FD(i1, h); auto* k = static_cast<Stat*>(take(sizeof(Stat))); return statOut(s.sys_fstat(h, ptr(k)), k, a2); }
    case 6: { auto* k = static_cast<Stat*>(take(sizeof(Stat))); LX_PATH(-100, a1, host); return statOut(s.sys_lstat(ptr(host), ptr(k)), k, a2); }
    case 7: return poll(a1, a2, static_cast<int32_t>(a3) < 0 ? ~0ULL : static_cast<uint32_t>(a3));
    case 8: {
      LX_FD(i1, h);
      if (a3 == 0 && a2 == 0) st->fds[i1].dirPos = 0;
      return s.sys_seek(h, a2, a3);
    }
    case 9: {   // mmap(addr, len, prot, flags, fd, off)
      const uint64_t prot = a3 == 0 ? 0x100 : a3;
      const uint64_t flags = a4 & (0x01 | 0x02 | 0x10 | 0x20);
      const uint64_t hint = (a4 & 0x10) ? a1 : 0;
      const bool anonymous = (a4 & 0x20) != 0;
      if (anonymous && !(a4 & 0x01)) return s.sys_mmap(hint, a2, prot);
      int64_t h = -1;
      if (!anonymous) {
        h = H(static_cast<int32_t>(a5));
        if (h < 0) return Abi::uerr(SysErrBadFile);
      }
      auto* args = static_cast<uint64_t*>(take(48));
      if (!args) return Abi::uerr(SysErrNoMemory);
      args[0] = hint;
      args[1] = a2;
      args[2] = prot;
      args[3] = flags;
      args[4] = static_cast<uint64_t>(h);
      args[5] = a6;
      return s.sys_mmap_file(ptr(args));
    }
    case 10: return s.sys_mprotect(a1, a2, a3 == 0 ? 0x100 : a3);
    case 11: return s.sys_munmap(a1, a2);
    case 12: return 0x10000000;   // brk: none to grow, so glibc's malloc maps
    case 13: return sigaction(a1, a2, a3);
    case 14: return sigprocmask(a1, a2, a3);
    case 15: return s.sys_sigreturn();
    case 16: return ioctl(i1, a2, a3);
    case 17: { LX_FD(i1, h); return s.sys_pread(h, a2, a3, a4); }
    case 18: { LX_FD(i1, h); return s.sys_pwrite(h, a2, a3, a4); }
    case 19: return readv(i1, a2, a3, false);
    case 20: return readv(i1, a2, a3, true);
    case 21: { LX_PATH(-100, a1, host); return s.sys_access(ptr(host), a2); }
    case 22: return pipe(a1, 0);
    case 23: {   // select
      uint64_t ms = ~0ULL;
      if (a5) {
        int64_t tv[2];
        if (!fromUser(tv, a5, 16)) return Abi::uerr(SysErrFault);
        ms = tv[0] < 0 ? 0 : static_cast<uint64_t>(tv[0]) * 1000 + static_cast<uint64_t>(tv[1] + 999) / 1000;
      }
      return select(a1, a2, a3, a4, ms);
    }
    case 24: return s.sys_yield();
    case 25: return mremap(a1, a2, a3, a4);
    case 46: return sendmsg(i1, a2, a3);
    case 307: case 299: {   // sendmmsg, recvmmsg: one message at a time (struct mmsghdr is 64 bytes)
      const uint64_t max = a3 > 1024 ? 1024 : a3;
      uint64_t done = 0;
      for (; done < max; ++done) {
        const uint64_t mark = used;
        const uint64_t r = n == 307 ? sendmsg(i1, a2 + done * 64, a4)
                                    : recvmsg(i1, a2 + done * 64, done ? (a4 | 0x40) : a4);   // MSG_DONTWAIT after the first
        used = mark;
        if (Abi::isErr(r)) {
          if (done) break;
          return r;
        }
        const uint32_t len = static_cast<uint32_t>(r);
        if (!toUser(a2 + done * 64 + 56, &len, 4)) return Abi::uerr(SysErrFault);
      }
      return done;
    }
    case 47: return recvmsg(i1, a2, a3);
    case 213: return install(evt::sysEpoll(0, 0, 0, 0, 0));
    case 291: return install(evt::sysEpoll(0, a1, 0, 0, 0));
    case 233: {   // epoll_ctl(epfd, op, fd, event)
      LX_FD(i1, ep);
      int64_t fh = H(static_cast<int32_t>(a3));
      if (fh < 0) return Abi::uerr(SysErrBadFile);
      return evt::sysEpoll(1, ep, a2, fh, a4);
    }
    case 232: case 281: {   // epoll_wait, epoll_pwait (the mask is not applied)
      LX_FD(i1, ep);
      const int32_t t = static_cast<int32_t>(a4);
      return evt::sysEpoll(2, ep, a2, a3, t < 0 ? ~0ULL : static_cast<uint64_t>(t));
    }
    case 441: {   // epoll_pwait2: a timespec
      LX_FD(i1, ep);
      return evt::sysEpoll(2, ep, a2, a3, msFromTimespec(a4));
    }
    case 253: return install(s.sys_inotify(0, 0, 0, 0));
    case 294: return install(s.sys_inotify(0, a1, 0, 0));
    case 254: { LX_FD(i1, h); LX_PATH(-100, a2, host); return s.sys_inotify(1, h, ptr(host), a3); }
    case 255: { LX_FD(i1, h); return s.sys_inotify(2, h, a2, 0); }
    case 284: return install(evt::sysEventFd(a1, 0));
    case 290: return install(evt::sysEventFd(a1, a2));
    case 322: return execve(a2, a3, a4, i1, a5);   // execveat
    case 277: return 0;                            // sync_file_range
    case 285: return 0;                            // fallocate: files grow as written
    case 26: return s.sys_msync(a1, a2, a3);
    case 27: {   // mincore: ENOMEM unless every page is mapped; mapped ones count as resident
      if (a1 & 4095) return Abi::uerr(SysErrInvalid);
      const uint64_t pages = (a2 + 4095) / 4096;
      for (uint64_t at = a1, end = a1 + pages * 4096; at < end;) {
        uint64_t regionEnd = 0;
        if (p->mmapRegionAt(at, nullptr, &regionEnd) && regionEnd > at) {
          at = regionEnd;
          continue;
        }
        if (!(VMM::LeafEntryIn(p->getPageTable(), at) & Present)) return Abi::uerr(SysErrNoMemory);
        at += 4096;
      }
      uint8_t* v = static_cast<uint8_t*>(take(4096));
      if (!v) return Abi::uerr(SysErrNoMemory);
      memset(v, 1, 4096);
      for (uint64_t at = 0; at < pages; at += 4096)
        if (!toUser(a3 + at, v, pages - at < 4096 ? pages - at : 4096)) return Abi::uerr(SysErrFault);
      return 0;
    }
    case 28: return 0;                           // madvise
    case 32: { LX_FD(i1, h); const uint64_t d = s.sys_dup(h); if (!Abi::isErr(d)) s.sys_fcntl(d, 2, 0); return install(d); }
    case 33: return dupTo(i1, static_cast<int32_t>(a2), false);
    case 34: {   // pause: sigsuspend with the mask as it is
      auto* k = static_cast<uint64_t*>(take(8));
      if (!k) return Abi::uerr(SysErrNoMemory);
      const uint64_t r = s.sys_sigprocmask(0, 0, ptr(k));
      return Abi::isErr(r) ? r : s.sys_sigsuspend(ptr(k));
    }
    case 35: return sleepFor(1, 0, a1);
    case 37: {   // alarm
      uint64_t v[4] = {0, 0, a1, 0};   // it_interval, it_value (timeval)
      auto* k = static_cast<uint64_t*>(take(64));
      if (!k) return Abi::uerr(SysErrNoMemory);
      memcpy(k, v, 32);
      const uint64_t r = s.sys_setitimer(0, ptr(k), ptr(k + 4));
      return Abi::isErr(r) ? r : k[6] + (k[7] ? 1 : 0);
    }
    case 38: return s.sys_setitimer(a1, a2, a3);
    case 222: {   // timer_create: the id goes to *a3 (an int)
      const uint64_t r = s.sys_posix_timer(0, a1, a2, 0, 0);
      if (Abi::isErr(r)) return r;
      const int32_t id = static_cast<int32_t>(r);
      if (!toUser(a3, &id, sizeof(id))) { s.sys_posix_timer(4, r, 0, 0, 0); return Abi::uerr(SysErrFault); }
      return 0;
    }
    case 223: return s.sys_posix_timer(1, a1, a2, a3, a4);   // timer_settime
    case 224: return s.sys_posix_timer(2, a1, a2, 0, 0);     // timer_gettime
    case 225: return s.sys_posix_timer(3, a1, 0, 0, 0);      // timer_getoverrun
    case 226: return s.sys_posix_timer(4, a1, 0, 0, 0);      // timer_delete
    case 36: return s.sys_getitimer(a1, a2);
    case 39: return s.sys_gettgid();
    case 41: return install(s.sys_socket(a1, a2, a3));
    case 42: { LX_FD(i1, h); return s.sys_connect(h, a2, a3); }
    case 43: case 288: {   // accept, accept4
      LX_FD(i1, h);
      const uint64_t r = s.sys_accept(h, a2, a3);
      if (Abi::isErr(r)) return r;
      if (n == 288 && (a4 & 04000)) {
        const uint64_t fl = s.sys_fcntl(r, 3, 0);
        if (!Abi::isErr(fl)) s.sys_fcntl(r, 4, fl | 04000);
      }
      s.sys_fcntl(r, 2, (n == 288 && (a4 & 02000000)) ? 1 : 0);
      return install(r);
    }
    case 44: { LX_FD(i1, h); return a5 && a6 ? s.sys_sendto(h, a2, a3, a4, a5) : s.sys_send(h, a2, a3, a4); }
    case 45: { LX_FD(i1, h); return recvfrom(h, a2, a3, a4, a5, a6); }
    case 48: { LX_FD(i1, h); return s.sys_shutdown(h, a2); }
    case 49: { LX_FD(i1, h); return s.sys_bind(h, a2, a3); }
    case 50: { LX_FD(i1, h); return s.sys_listen(h, a2); }
    case 51: { LX_FD(i1, h); return s.sys_getsockname(h, a2, a3); }
    case 52: { LX_FD(i1, h); return s.sys_getpeername(h, a2, a3); }
    case 53: {   // socketpair
      auto* hs = static_cast<uint64_t*>(take(16));
      if (!hs) return Abi::uerr(SysErrNoMemory);
      const uint64_t r = s.sys_socketpair(a1, a2, a3, ptr(hs));
      if (Abi::isErr(r)) return r;
      const int64_t a = Abi::fdInstall(st, hs[0]);
      const int64_t b = a >= 0 ? Abi::fdInstall(st, hs[1]) : -1;
      if (a < 0 || b < 0) {
        if (a >= 0) st->fds[a] = {Abi::kFree, 0};
        s.sys_close(hs[0]);
        s.sys_close(hs[1]);
        return Abi::uerr(SysErrTooManyFiles);
      }
      const int32_t fds[2] = {static_cast<int32_t>(a), static_cast<int32_t>(b)};
      return toUser(a4, fds, 8) ? 0 : Abi::uerr(SysErrFault);
    }
    case 54: {
      LX_FD(i1, h);
      const uint64_t r = s.sys_setsockopt(h, a2, a3, a4, a5);
      // Options Linux has and this stack does not (IP_RECVERR, which glibc's
      // resolver needs, TCP_* tuning): taken, as if set.
      if (r == Abi::uerr(SysErrProtoOpt) && (a2 == 0 || a2 == 6 || a2 == 41)) return 0;
      return r;
    }
    case 55: { LX_FD(i1, h); return s.sys_getsockopt(h, a2, a3, a4, a5); }
    case 56: return clone(a1, a2, a3, a4, a5);
    case 57: case 58: return forkLike(17, 0, 0, 0);
    case 59: return execve(a1, a2, a3);
    case 60: return exitThread(a1);
    case 61: return wait4(static_cast<int32_t>(a1), a2, a3, a4);
    case 62: return s.sys_kill(static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(a1))), a2);
    case 63: return uname(a1);
    case 72: return fcntl(i1, a2, a3);
    case 73: return 0;   // flock
    case 74: case 75: { LX_FD(i1, h); return s.sys_fsync(h); }
    case 76: { LX_PATH(-100, a1, host); return s.sys_truncate(ptr(host), a2, 0); }
    case 77: { LX_FD(i1, h); return s.sys_truncate(h, a2, 1); }
    case 79: return getcwd(a1, a2);
    case 80: { LX_PATH(-100, a1, host); return s.sys_chdir(ptr(host)); }
    case 81: {   // fchdir
      LX_FD(i1, h);
      char* dir = static_cast<char*>(take(512));
      if (!dir) return Abi::uerr(SysErrNoMemory);
      const uint64_t r = s.sys_fd_path(h, ptr(dir), 512);
      return Abi::isErr(r) ? r : s.sys_chdir(ptr(dir));
    }
    case 82: { LX_PATH(-100, a1, host); LX_PATH(-100, a2, host2); return s.sys_rename(ptr(host), ptr(host2)); }
    case 83: { LX_PATH(-100, a1, host); return s.sys_mkdir(ptr(host), a2 & ~static_cast<uint64_t>(st->umask)); }
    case 84: { LX_PATH(-100, a1, host); return s.sys_rmdir(ptr(host)); }
    case 85: { LX_PATH(-100, a1, host); return install(s.sys_open(ptr(host), 01101, a2 & ~static_cast<uint64_t>(st->umask))); }
    case 86: { LX_PATH(-100, a1, host); LX_PATH(-100, a2, host2); return s.sys_link(ptr(host), ptr(host2)); }
    case 87: { LX_PATH(-100, a1, host); return s.sys_unlink(ptr(host)); }
    case 88: {   // symlink(target, linkpath): the target is kept as written
      char* target = static_cast<char*>(take(256));
      if (!target || !Syscall::copyStringFromUser(a1, target, 256)) return Abi::uerr(SysErrFault);
      LX_PATH(-100, a2, host2);
      return s.sys_symlink(ptr(target), ptr(host2));
    }
    case 89: return readlink(-100, a1, a2, a3);
    case 90: { LX_PATH(-100, a1, host); return s.sys_chmod(ptr(host), a2, 0); }
    case 91: { LX_FD(i1, h); return s.sys_chmod(h, a2, 1); }
    case 92: case 94: { LX_PATH(-100, a1, host); return s.sys_chown(ptr(host), 0, a2, a3, n == 94 ? 0x100 : 0); }
    case 93: { LX_FD(i1, h); return s.sys_chown(h, 1, a2, a3, 0); }
    case 95: { const uint64_t old = st->umask; st->umask = a1 & 0777; return old; }
    case 96: {   // gettimeofday
      if (!a1) return 0;
      const uint64_t ns = s.sys_get_unix_time_ns();
      const int64_t tv[2] = {static_cast<int64_t>(ns / 1000000000ULL), static_cast<int64_t>((ns % 1000000000ULL) / 1000)};
      return toUser(a1, tv, 16) ? 0 : Abi::uerr(SysErrFault);
    }
    case 97: return prlimit(0, a1, 0, a2);
    case 98: { uint8_t z[144] = {}; return toUser(a2, z, sizeof(z)) ? 0 : Abi::uerr(SysErrFault); }
    case 99: return sysinfo(a1);
    case 100: {   // times
      if (a1) { uint64_t z[4] = {}; toUser(a1, z, 32); }
      return s.sys_gettime_ns() / 10000000ULL;
    }
    case 102: case 107: return s.sys_getuid();
    case 104: case 108: return s.sys_getgid();
    case 105: return s.sys_setuid(a1);
    case 106: return s.sys_setgid(a1);
    case 109: return 0;                         // setpgid
    case 110: return s.sys_getppid();
    case 111: case 121: case 124: return s.sys_gettgid();   // getpgrp, getpgid, getsid
    case 112: return s.sys_gettgid();           // setsid
    case 115: return 0;                         // getgroups: none
    case 116: return 0;
    case 117: case 119: return 0;               // setresuid, setresgid
    case 118: case 120: {                       // getresuid, getresgid
      const uint32_t id = static_cast<uint32_t>(n == 118 ? s.sys_getuid() : s.sys_getgid());
      toUser(a1, &id, 4);
      toUser(a2, &id, 4);
      toUser(a3, &id, 4);
      return 0;
    }
    case 127: return sigsetCall(&Syscall::sys_sigpending, a1, false);
    case 128: {   // rt_sigtimedwait(set, info, timeout)
      auto* k = static_cast<uint64_t*>(take(8));
      uint64_t m;
      if (!k || !fromUser(&m, a1, 8)) return Abi::uerr(SysErrFault);
      *k = toKernelMask(m);
      uint64_t ns = ~0ULL;
      if (a3) {
        Timespec t;
        if (!fromUser(&t, a3, sizeof(t))) return Abi::uerr(SysErrFault);
        ns = static_cast<uint64_t>(t.sec) * 1000000000ULL + static_cast<uint64_t>(t.nsec);
      }
      return s.sys_sigtimedwait(ptr(k), a2, ns);
    }
    case 130: return sigsetCall(&Syscall::sys_sigsuspend, a1, true);
    case 131: return s.sys_sigaltstack(a1, a2);
    case 137: { LX_PATH(-100, a1, host); return statfs(ptr(host), false, a2); }
    case 138: { LX_FD(i1, h); return statfs(h, true, a2); }
    case 157: {   // prctl
      if (a1 == 15) {   // PR_SET_NAME
        char name[17] = {};
        Syscall::copyStringFromUser(a2, name, 16);
        return 0;
      }
      if (a1 == 16) {   // PR_GET_NAME
        char name[16] = {};
        Abi::copyText(name, 16, p->getName());
        return toUser(a2, name, 16) ? 0 : Abi::uerr(SysErrFault);
      }
      return a1 == 38 || a1 == 4 || a1 == 1 ? 0 : Abi::uerr(SysErrInvalid);   // NO_NEW_PRIVS, SET_DUMPABLE, PDEATHSIG
    }
    case 158: {   // arch_prctl
      if (a1 == 0x1002) return s.sys_set_thread_pointer(a2);
      if (a1 == 0x1003) { const uint64_t fs = p->getUserFsBase(); return toUser(a2, &fs, 8) ? 0 : Abi::uerr(SysErrFault); }
      return Abi::uerr(SysErrInvalid);
    }
    case 160: return prlimit(0, a1, a2, 0);
    case 186: return s.sys_getpid();             // gettid: the thread's own
    case 200: {   // tkill
      Process* t = Scheduler::get().getProcessByPID(static_cast<uint32_t>(a1));
      if (!t) return Abi::uerr(SysErrNoProcess);
      return s.sys_tgkill(t->getGroupPID(), a1, a2);
    }
    case 201: {   // time
      const uint64_t secs = s.sys_get_unix_time_ns() / 1000000000ULL;
      if (a1) toUser(a1, &secs, 8);
      return secs;
    }
    case 202: return futex(a1, a2, a3, a4, a5, a6);
    case 203: return s.sys_sched_setaffinity(a1, a2, a3);
    case 204: {
      const uint64_t r = s.sys_sched_getaffinity(a1, a2, a3);
      if (Abi::isErr(r)) return r;
      return r ? r : (a2 < 8 ? a2 : 8);   // Linux returns the bytes written
    }
    case 217: return getdents64(i1, a2, a3);
    case 218: p->linuxClearTid = a1; return s.sys_getpid();   // set_tid_address
    case 228: return clockGettime(a1, a2);
    case 229: {   // clock_getres
      if (!a2) return 0;
      const Timespec t{0, 1};
      return toUser(a2, &t, sizeof(t)) ? 0 : Abi::uerr(SysErrFault);
    }
    case 230: return sleepFor(a1, a2, a3);
    case 231: {
      s.sys_exit(a1 & 0xff);
      // Never back here; if it is, say so and end it again.
      auto& con = Console::get();
      con.drawText("[linux] pid ");
      con.drawNumber(static_cast<int64_t>(p->getPID()));
      con.drawText(" came back from exit_group (thread ");
      con.drawNumber(p->isThread() ? 1 : 0);
      con.drawText(", state ");
      con.drawNumber(static_cast<int64_t>(p->getState()));
      con.drawText(")\n");
      for (;;) s.sys_exit(a1 & 0xff);
    }
    case 234: return s.sys_tgkill(a1, a2, a3);
    case 235: { LX_PATH(-100, a1, host); const uint64_t now = s.sys_getunixtime(); return s.sys_utime(ptr(host), now, now, 0); }
    case 257: { LX_PATH(i1, a2, host); return install(s.sys_open(ptr(host), a3, a4)); }
    case 258: { LX_PATH(i1, a2, host); return s.sys_mkdir(ptr(host), a3 & ~static_cast<uint64_t>(st->umask)); }
    case 259: { LX_PATH(i1, a2, host); return s.sys_mknod(ptr(host), a3, a4); }
    case 260: { LX_PATH(i1, a2, host); return s.sys_chown(ptr(host), 0, a3, a4, a5); }
    case 262: {   // newfstatat
      auto* k = static_cast<Stat*>(take(sizeof(Stat)));
      if (!k) return Abi::uerr(SysErrNoMemory);
      return statOut(statAt(i1, a2, a4, k), k, a3);
    }
    case 263: { LX_PATH(i1, a2, host); return (a3 & 0x200) ? s.sys_rmdir(ptr(host)) : s.sys_unlink(ptr(host)); }
    case 264: case 316: { LX_PATH(i1, a2, host); LX_PATH(static_cast<int32_t>(a3), a4, host2); return s.sys_rename(ptr(host), ptr(host2)); }
    case 265: { LX_PATH(i1, a2, host); LX_PATH(static_cast<int32_t>(a3), a4, host2); return s.sys_link(ptr(host), ptr(host2)); }
    case 266: {
      char* target = static_cast<char*>(take(256));
      if (!target || !Syscall::copyStringFromUser(a1, target, 256)) return Abi::uerr(SysErrFault);
      LX_PATH(static_cast<int32_t>(a2), a3, host2);
      return s.sys_symlink(ptr(target), ptr(host2));
    }
    case 267: return readlink(i1, a2, a3, a4);
    case 268: { LX_PATH(i1, a2, host); return s.sys_chmod(ptr(host), a3, 0); }
    case 269: case 439: { LX_PATH(i1, a2, host); return s.sys_access(ptr(host), a3); }
    case 270: {   // pselect6
      return select(a1, a2, a3, a4, msFromTimespec(a5));
    }
    case 271: return poll(a1, a2, msFromTimespec(a3));
    case 273: return 0;                            // set_robust_list
    case 280: {   // utimensat(dirfd, path, times, flags)
      if (a2 && (a4 & 0x100)) {
        // AT_SYMLINK_NOFOLLOW on a symlink: its own times are not kept, and
        // following it would touch (or miss) its target.
        auto* k = static_cast<Stat*>(take(sizeof(Stat)));
        if (k && !Abi::isErr(statAt(i1, a2, 0x100, k)) && (k->st_mode & 0170000) == 0120000) return 0;
      }
      const uint64_t now = s.sys_getunixtime();
      uint64_t at = now, mt = now;
      if (a3) {
        Timespec t[2];
        if (!fromUser(t, a3, sizeof(t))) return Abi::uerr(SysErrFault);
        if (t[0].nsec != (1 << 30) - 1) at = t[0].nsec == (1 << 30) - 2 ? 0 : static_cast<uint64_t>(t[0].sec);   // UTIME_NOW, UTIME_OMIT
        if (t[1].nsec != (1 << 30) - 1) mt = t[1].nsec == (1 << 30) - 2 ? 0 : static_cast<uint64_t>(t[1].sec);
        if (t[0].nsec == (1 << 30) - 2 || t[1].nsec == (1 << 30) - 2) {
          // UTIME_OMIT: keep the file's own time.
          auto* k = static_cast<Stat*>(take(sizeof(Stat)));
          if (k && !Abi::isErr(a2 ? statAt(i1, a2, a4, k) : s.sys_fstat(static_cast<uint64_t>(H(i1)), ptr(k)))) {
            if (t[0].nsec == (1 << 30) - 2) at = k->st_atime;
            if (t[1].nsec == (1 << 30) - 2) mt = k->st_mtime;
          }
        }
      }
      if (!a2) { LX_FD(i1, h); return s.sys_utime(h, at, mt, 1); }
      LX_PATH(i1, a2, host);
      return s.sys_utime(ptr(host), at, mt, 0);
    }
    case 292: return dupTo(i1, static_cast<int32_t>(a2), (a3 & 02000000) != 0);
    case 293: return pipe(a1, a2);
    case 302: return prlimit(a1, a2, a3, a4);
    case 318: {   // getrandom
      const uint64_t len = a2 > 256 ? 256 : a2;
      uint8_t buf[256];
      kernel_fill_entropy(buf, len);
      return toUser(a1, buf, len) ? len : Abi::uerr(SysErrFault);
    }
    case 319: return install(s.sys_memfd_create(a1, a2));
    case 332: return statx(i1, a2, a3, a5);
    case 188: case 189: case 190: case 191: case 192: case 193:   // the xattr calls: none here
    case 194: case 195: case 196: case 197: case 198: case 199:
      return Abi::uerr(SysErrOperationNotSupported);
    case 221: return 0;                          // fadvise64
    case 326: return Abi::uerr(SysErrCrossDevice);   // copy_file_range: callers copy by hand
    case 436: {   // close_range(first, last, flags)
      const uint64_t last = a2 >= static_cast<uint64_t>(st->cap) ? static_cast<uint64_t>(st->cap) - 1 : a2;
      for (uint64_t fd = a1; fd <= last && fd < static_cast<uint64_t>(st->cap); ++fd) {
        if (st->fds[fd].handle == Abi::kFree) continue;
        if (a3 & 4) s.sys_fcntl(st->fds[fd].handle, 2, 1);   // CLOSE_RANGE_CLOEXEC
        else close(static_cast<int64_t>(fd));
      }
      return 0;
    }
    case 334: return Abi::uerr(SysErrNoSys);     // rseq
    case 435: return Abi::uerr(SysErrNoSys);     // clone3: glibc falls back to clone
    default: return Abi::uerr(SysErrNoSys);
  }
#undef LX_FD
#undef LX_PATH
}

namespace Abi {

uint64_t linuxSyscall(Process* process) {
  LinuxState* st = stateOf(process);
  if (!st) return uerr(SysErrNoMemory);
  if (!process->linuxScratch) {
    process->linuxScratch = static_cast<uint8_t*>(kmalloc_raw(kScratchBytes));
    if (!process->linuxScratch) return uerr(SysErrNoMemory);
  }
  ProcessContext* c = process->getContext();
  const uint64_t number = c->rax;
  // The kernel's calls take the scratch buffer as the program's memory.
  const uint64_t lo = process->kernelArgLo, hi = process->kernelArgHi;
  process->kernelArgLo = reinterpret_cast<uint64_t>(process->linuxScratch);
  process->kernelArgHi = process->kernelArgLo + kScratchBytes;
  LinuxCalls calls(Syscall::get(), process, st, process->linuxScratch);
  const uint64_t r = calls.dispatch(number, c->rdi, c->rsi, c->rdx, c->r10, c->r8, c->r9);
  process->kernelArgLo = lo;
  process->kernelArgHi = hi;

  static uint32_t unknownLeft = 40;
  if (r == uerr(SysErrNoSys) && number != 334 && number != 435 && number != 291 && number != 213 && unknownLeft) {
    --unknownLeft;
    auto& con = Console::get();
    con.drawText("[linux] pid ");
    con.drawNumber(process->getGroupPID());
    con.drawText(" (");
    con.drawText(process->getName());
    con.drawText("): syscall ");
    con.drawNumber(number);
    con.drawText(" not there (ENOSYS)\n");
  }
  return r;
}

} // namespace Abi
