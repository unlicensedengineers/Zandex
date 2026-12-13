#include <abi/abi.hpp>
#include <boot/boot_config.hpp>
#include <common/string.hpp>
#include <abi/wait.hpp>
#include <abi/channel.hpp>
#include <abi/task.hpp>
#include <abi/dir.hpp>
#include <time/tsc_timer.hpp>
#include <cpu/process/process.hpp>
#include <cpu/syscall/syscall.hpp>
#include <graphics/console.hpp>

namespace Abi {

namespace {

// Calls that have no place in the native ABI: fork and exec (spawn only),
// Unix signals, the process-wide working directory, fd juggling, Linux's
// epoll/eventfd/ioctl. The rest of the posix numbers either are used by native
// code today and get native replacements step by step (poll -> ports, open ->
// dir_open, the service queues -> channels), or are shared.
const char* posixOnlyName(uint64_t number) {
  switch (static_cast<SyscallNumber>(number)) {
    using enum SyscallNumber;
    case Fork: return "fork";
    case Exec: return "exec";
    case Kill: return "kill";
    case Signal: return "signal";
    case SigReturn: return "sigreturn";
    case Sigprocmask: return "sigprocmask";
    case Sigaction: return "sigaction";
    case Sigaltstack: return "sigaltstack";
    case ThreadSignal: return "thread-signal";
    case Sigsuspend: return "sigsuspend";
    case Sigpending: return "sigpending";
    case Sigtimedwait: return "sigtimedwait";
    case Tgkill: return "tgkill";
    case SetItimer: return "setitimer";
    case GetItimer: return "getitimer";
    case Chdir: return "chdir";
    case Getcwd: return "getcwd";
    case Getppid: return "getppid";
    case Dup: return "dup";
    case Dup2: return "dup2";
    case Fcntl: return "fcntl";
    case Ioctl: return "ioctl";
    case Epoll: return "epoll";
    case EventFd: return "eventfd";
    case FdTableStash: return "fd-table-stash";
    case FdTableFetch: return "fd-table-fetch";
    default: return nullptr;
  }
}

uint32_t gLinesLeft = 200;   // per boot

} // namespace

const char* kindName(Kind kind) {
  return kind == KindNative ? "native" : kind == KindLinux ? "linux" : "posix";
}

Kind kindFromNotes(const uint8_t* notes, uint64_t size) {
  // A posix note wins: a program built on libinstant carries its start-up
  // code's native note and may add ZDEX_POSIX_NOTE to stay posix.
  Kind kind = KindPosix;
  bool sawPosix = false;
  bool sawGnu = false;
  uint64_t at = 0;
  while (at + 12 <= size) {
    uint32_t nameSize, descSize, type;
    __builtin_memcpy(&nameSize, notes + at, 4);
    __builtin_memcpy(&descSize, notes + at + 4, 4);
    __builtin_memcpy(&type, notes + at + 8, 4);
    const uint64_t nameAt = at + 12;
    const uint64_t descAt = nameAt + ((static_cast<uint64_t>(nameSize) + 3) & ~3ULL);
    const uint64_t next = descAt + ((static_cast<uint64_t>(descSize) + 3) & ~3ULL);
    if (next > size || next <= at) {
      break;
    }
    if (type == 1 && nameSize == 4 && __builtin_memcmp(notes + nameAt, "GNU", 4) == 0) {
      sawGnu = true;   // NT_GNU_ABI_TAG: built for Linux by a GNU toolchain
    }
    if (type == kNoteTypeAbi && nameSize == sizeof(kNoteName) && descSize >= 4 &&
        __builtin_memcmp(notes + nameAt, kNoteName, sizeof(kNoteName)) == 0) {
      uint32_t value;
      __builtin_memcpy(&value, notes + descAt, 4);
      if (value == KindNative) {
        kind = KindNative;
      } else {
        sawPosix = true;
      }
    }
    at = next;
  }
  if (sawPosix) return KindPosix;
  if (kind == KindPosix && sawGnu) return KindLinux;
  return kind;
}

bool posixCallAllowed(Process* process, uint64_t number) {
  if (!process || process->abiKind() != KindNative || number >= 256) {
    return true;
  }
  const char* name = posixOnlyName(number);
  if (!name) {
    return true;
  }
  // zandex.abi=log (iboot.cfg or the load options) only logs, as before step 6.
  static int enforce = -1;
  if (enforce < 0) {
    char mode[16] = {};
    enforce = (BootConfig::get("zandex.abi", mode, sizeof(mode)) && strcmp(mode, "log") == 0) ? 0 : 1;
  }
  if (process->markPosixCallSeen(static_cast<uint32_t>(number)) && gLinesLeft != 0) {
    --gLinesLeft;
    auto& con = Console::get();
    con.drawText("[abi] pid ");
    con.drawNumber(process->getGroupPID());
    con.drawText(" (");
    con.drawText(process->getName());
    con.drawText(enforce ? ") is native: posix " : ") is native and calls posix ");
    con.drawText(name);
    con.drawText(enforce ? " refused (ENOSYS)\n" : "\n");
  }
  return !enforce;
}

uint64_t handleNative(Process* process, uint64_t number, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4,
                      uint64_t a5) {
  switch (static_cast<NativeCall>(number)) {
    case NativeCall::AbiInfo: {
      AbiInfo info{kNativeVersion, process ? static_cast<uint32_t>(process->abiKind()) : 0u};
      if (!Syscall::copyToUser(a1, &info, sizeof(info))) {
        return syscall_error(SysErrFault);
      }
      return 0;
    }
    case NativeCall::EventCreate: return eventCreate(a1);
    case NativeCall::ObjectSignal: return objectSignal(a1, a2, a3);
    case NativeCall::ObjectWaitOne: return objectWaitOne(a1, a2, a3, a4);
    case NativeCall::ObjectWaitMany: return objectWaitMany(a1, a2, a3);
    case NativeCall::PortCreate: return portCreate(a1);
    case NativeCall::PortQueue: return portQueue(a1, a2);
    case NativeCall::PortWait: return portWait(a1, a2, a3);
    case NativeCall::ObjectWaitAsync: return objectWaitAsync(a1, a2, a3, a4, a5);
    case NativeCall::PortCancel: return portCancel(a1, a2, a3);
    case NativeCall::ClockMonotonic: return time_get_uptime_ns();
    case NativeCall::ChannelCreate: return channelCreate(a1, a2);
    case NativeCall::ChannelWrite: return channelWrite(a1, a2, a3, a4, a5);
    case NativeCall::ChannelRead: return channelRead(a1, a2);
    case NativeCall::ChannelCall: return channelCall(a1, a2, a3);
    case NativeCall::ProcessSpawn: return processSpawn(a1);
    case NativeCall::StartupTake: return startupTake(a1);
    case NativeCall::TaskKill: return taskKill(a1);
    case NativeCall::ProcessInfo: return processInfo(a1, a2);
    case NativeCall::ProcessSelf: return processSelf();
    case NativeCall::JobCreate: return jobCreate(a1);
    case NativeCall::TaskExceptionChannel: return taskCreateExceptionChannel(a1);
    case NativeCall::DirOpen: return dirOpen(a1, a2, a3, a4);
    case NativeCall::DirRead: return dirRead(a1, a2, a3, a4);
    case NativeCall::DirStat: return dirStat(a1, a2, a3);
    case NativeCall::DirMake: return dirMake(a1, a2);
    case NativeCall::DirRemove: return dirRemove(a1, a2);
    case NativeCall::DirRename: return dirRename(a1, a2, a3, a4);
    case NativeCall::NsBind: return nsBind(a1, a2);
    case NativeCall::NsUnbind: return nsUnbind(a1);
    case NativeCall::NsOpen: return nsOpen(a1, a2, a3);
    case NativeCall::DirFromPath: return dirFromPath(a1, a2);
    case NativeCall::ProcessOpen: return processOpen(a1);
    case NativeCall::PtyCreate: return Syscall::get().abiPty(0, a1, 0, 0);
    case NativeCall::PtyControl: return a2 == 0 ? syscall_error(SysErrInvalid) : Syscall::get().abiPty(a2, a1, a3, a4);
  }
  return syscall_error(SysErrNoSys);
}

} // namespace Abi
