#pragma once

// Processes and jobs as objects (plans/native-abi.md step 4; programs use
// <zandex/process.h>).
//
// process_spawn starts a program with exactly the handles it is given, each
// with a role the child asks for (startup_take); nothing else is inherited,
// and the child is nobody's posix child (no wait(), no SIGCHLD): its Process
// handle says when it ended (the Terminated signal) and how (process_info).
// task_kill ends a process, or every process in a job and the jobs under it.
// A crash of a process whose process or job has an exception channel (the
// nearest one wins) is reported there as a message before it ends.

#include <stdint.h>

class Process;

namespace Abi {

enum StartupRole : uint32_t {
  RoleStdin = 1,     // a file, pipe or socket; also the child's descriptor 0
  RoleStdout = 2,    // ... descriptor 1
  RoleStderr = 3,    // ... descriptor 2
  RoleJob = 4,       // the job it runs in
  RoleServices = 5,  // a channel to whoever offers it services
  RoleNamespace = 6, // a Directory bound in its namespace at SpawnArgs::names[i]; any number
  RoleUser = 0x100,  // and up: the program's own
};

struct StartupHandle {
  uint64_t handle;
  uint32_t role;
  uint32_t reserved;
};

enum SpawnFlag : uint32_t {
  // A posix child (mlibc's posix_spawn): the caller is its parent (wait(),
  // SIGCHLD), handles[i] are copied to the child's fd handles[i].role (up to
  // kPosixMaxFds), and the call returns its pid.
  SpawnPosixChild = 1,
};
constexpr uint32_t kPosixMaxFds = 1024;

struct SpawnArgs {        // as zdex_spawn_args
  uint64_t path;          // the program (absolute, or from the caller's directory)
  uint64_t argv;          // char*[] ending in null
  uint64_t envp;          // char*[] ending in null, or 0
  uint64_t handles;       // StartupHandle[handleCount]: they move to the child
  uint32_t handleCount;   // up to 16
  uint32_t flags;         // SpawnFlag
  uint64_t job;           // a Job handle (Write), or 0 for the caller's job
  uint64_t names;         // char*[handleCount]: the namespace paths of RoleNamespace handles, or 0.
                          // With any, the child's namespace is exactly those; else the default one
  uint64_t cwd;           // a posix child's working directory, or 0 for the caller's
};

struct ProcessInfo {      // as zdex_process_info
  uint32_t pid;
  uint32_t ended;         // 1 once it has ended
  int32_t exitCode;
  int32_t signal;         // the signal it died of, 0 if it exited
};

struct ExceptionReport {  // the message an exception channel gets, as zdex_exception_report
  uint32_t vector;        // the CPU exception (14 page fault, 13 general protection ...)
  uint32_t pid;
  uint64_t rip;
  uint64_t address;       // the faulting address of a page fault
  uint64_t errorCode;
};

uint64_t processSpawn(uint64_t argsPtr);
uint64_t startupTake(uint64_t role);
uint64_t taskKill(uint64_t handle);
uint64_t processInfo(uint64_t handle, uint64_t infoPtr);
uint64_t processSelf();
uint64_t jobCreate(uint64_t parentJob);
uint64_t taskCreateExceptionChannel(uint64_t handle);
// A Process handle for a running process (Read, Wait, Duplicate; Control too
// when the caller could kill it: the same user, or privileged).
uint64_t processOpen(uint64_t pid);
// The pid of a Process handle's process, or 0.
uint32_t processPidOf(Process* current, uint64_t handle);

// The scheduler's: a process ended (its main thread, once).
void taskTerminated(Process* process);
// isr.cpp's: a user fault no handler takes; reported if a channel listens.
void reportException(Process* process, uint64_t vector, uint64_t rip, uint64_t errorCode);

// proc.cpp's: loads a program as sys_spawn does (path, argv, envp from the
// caller), not yet scheduled; nullptr and *error on failure.
Process* loadProgram(uint64_t path, uint64_t argv, uint64_t envp, uint64_t* error);

}  // namespace Abi
