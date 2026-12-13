// Processes and jobs as objects (include/abi/task.hpp, plans/native-abi.md step 4).
//
// A Task is what a Process handle holds: it outlives the process (its exit
// status stays readable) and is made the first time someone asks for one
// (spawn, process_self). The live process holds a reference until it ends.
// A Job holds its member tasks and child jobs weakly; a task holds its job,
// a child job its parent, so a job lives while anything in it does.
#include <abi/task.hpp>
#include <abi/dir.hpp>
#include <abi/wait_loop.hpp>
#include <common/string.hpp>
#include <graphics/console.hpp>

namespace Abi {

struct Job;

struct Task {
  uint32_t refs = 1;
  uint64_t id = 0;
  uint32_t pid = 0;
  bool ended = false;
  int32_t exitCode = 0;
  int32_t signal = 0;
  Job* job = nullptr;
  void* exceptions = nullptr;   // the kernel's end of an exception channel
  StartupHandle startup[16] = {};
  uint32_t startupCount = 0;
};

struct Job {
  uint32_t refs = 1;
  uint64_t id = 0;
  Job* parent = nullptr;
  Task** members = nullptr;
  uint32_t memberCount = 0;
  uint32_t memberCapacity = 0;
  Job** children = nullptr;
  uint32_t childCount = 0;
  uint32_t childCapacity = 0;
  bool killed = false;
  void* exceptions = nullptr;
};

namespace {

constexpr uint32_t kTaskRights = HandleRightRead | HandleRightWait | HandleRightControl | HandleRightDuplicate |
                                 HandleRightTransfer;
constexpr uint32_t kJobRights = HandleRightRead | HandleRightWrite | HandleRightControl | HandleRightDuplicate |
                                HandleRightTransfer;
uint64_t gNextTaskId = 1ULL << 42;

template <typename T>
bool append(T*** array, uint32_t* count, uint32_t* capacity, T* item) {
  if (*count == *capacity) {
    const uint32_t grown = *capacity ? *capacity * 2 : 8;
    T** bigger = new T*[grown];
    if (!bigger) return false;
    for (uint32_t i = 0; i < *count; ++i) bigger[i] = (*array)[i];
    delete[] *array;
    *array = bigger;
    *capacity = grown;
  }
  (*array)[(*count)++] = item;
  return true;
}

template <typename T>
void removeFrom(T** array, uint32_t* count, T* item) {
  for (uint32_t i = 0; i < *count; ++i) {
    if (array[i] == item) {
      array[i] = array[--*count];
      return;
    }
  }
}

void releaseJob(Job* job);

void retainJob(void* object) { static_cast<Job*>(object)->refs++; }
void releaseJobHandle(void* object) { releaseJob(static_cast<Job*>(object)); }

void releaseJob(Job* job) {
  if (!job || --job->refs != 0) return;
  for (uint32_t i = 0; i < job->memberCount; ++i) job->members[i]->job = nullptr;   // none left by now
  for (uint32_t i = 0; i < job->childCount; ++i) job->children[i]->parent = nullptr;
  if (job->parent) {
    removeFrom(job->parent->children, &job->parent->childCount, job);
    releaseJob(job->parent);
  }
  if (job->exceptions) channelKernelRelease(job->exceptions);
  delete[] job->members;
  delete[] job->children;
  delete job;
}

void retainTask(void* object) { static_cast<Task*>(object)->refs++; }

void releaseTask(void* object) {
  auto* task = static_cast<Task*>(object);
  if (--task->refs != 0) return;
  if (task->job) {
    removeFrom(task->job->members, &task->job->memberCount, task);
    releaseJob(task->job);
  }
  if (task->exceptions) channelKernelRelease(task->exceptions);
  delete task;
}

// The task of a live process, made if it has none yet.
Task* taskOf(Process* process) {
  if (!process) return nullptr;
  if (auto* task = static_cast<Task*>(process->abiTask())) return task;
  auto* task = new Task{};
  if (!task) return nullptr;
  task->id = gNextTaskId++;
  task->pid = process->getGroupPID();
  process->setAbiTask(task);   // the process's reference
  return task;
}

bool joinJob(Task* task, Job* job) {
  if (!job) return true;
  if (job->killed) return false;
  if (!append(&job->members, &job->memberCount, &job->memberCapacity, task)) return false;
  job->refs++;
  task->job = job;
  return true;
}

void killTask(Task* task) {
  if (task->ended) return;
  Process* process = Scheduler::get().getProcessByPID(task->pid);
  if (!process || process->getState() == ProcessState::Terminated) return;
  const SignalInfo info{SI_USER, 0, 0, 0, 0};
  process->sendSignal(SIGKILL, &info);
}

void killJob(Job* job, int depth) {
  job->killed = true;
  for (uint32_t i = 0; i < job->memberCount; ++i) killTask(job->members[i]);
  if (depth < 32) {
    for (uint32_t i = 0; i < job->childCount; ++i) killJob(job->children[i], depth + 1);
  }
}

HandleEntry* entryOfType(Process* current, uint64_t handle, HandleType type, uint32_t rights, uint64_t* error) {
  HandleEntry* entry = current ? current->getHandle(handle) : nullptr;
  if (!entry || entry->type != type || !entry->object) {
    *error = syscall_error(entry ? SysErrInvalid : SysErrBadFile);
    return nullptr;
  }
  if ((entry->rights & rights) != rights) {
    *error = syscall_error(SysErrAccess);
    return nullptr;
  }
  return entry;
}

uint64_t installTask(Process* into, Task* task) {
  task->refs++;
  const uint64_t handle = into->allocateHandle(HandleType::Process, kTaskRights, task, retainTask, releaseTask);
  if (handle == static_cast<uint64_t>(-1)) {
    releaseTask(task);
    return syscall_error(SysErrNoSpace);
  }
  return handle;
}

bool movable(const HandleEntry* entry) {
  switch (entry->type) {
    case HandleType::File:
    case HandleType::Pipe:
    case HandleType::Socket:
      return true;
    case HandleType::Vmo:
    case HandleType::Event:
    case HandleType::Channel:
    case HandleType::Process:
    case HandleType::Job:
    case HandleType::Directory:
      return (entry->rights & HandleRightTransfer) != 0;
    default:
      return false;
  }
}

}  // namespace

bool taskSignals(void* object, uint32_t* signals, const void** channel) {
  auto* task = static_cast<Task*>(object);
  *signals = task->ended ? SignalTerminated : 0;
  *channel = task;
  return true;
}

uint64_t taskObjectId(HandleType type, const void* object) {
  if (!object) return 0;
  if (type == HandleType::Process) return static_cast<const Task*>(object)->id;
  if (type == HandleType::Job) return static_cast<const Job*>(object)->id;
  return 0;
}

// mlibc's posix_spawn (plans/native-abi.md step 7): a posix child of the
// caller (wait() and SIGCHLD as after fork), its descriptors given by number
// (role = the child's fd) and copied, not moved; the child's libc finds its
// fd table in its stash (FdTableFetch). Returns the pid.
static uint64_t posixSpawn(Process* current, const SpawnArgs& args) {
  if (args.handleCount > kPosixMaxFds || args.names) return syscall_error(SysErrInvalid);
  StartupHandle* map = new StartupHandle[args.handleCount ? args.handleCount : 1];
  if (!map) return syscall_error(SysErrNoMemory);
  struct Free {
    StartupHandle* p;
    ~Free() { delete[] p; }
  } freeMap{map};
  if (args.handleCount && !Syscall::copyFromUser(map, args.handles, args.handleCount * sizeof(StartupHandle))) {
    return syscall_error(SysErrFault);
  }
  uint32_t top = 3;
  for (uint32_t i = 0; i < args.handleCount; ++i) {
    const uint32_t fd = map[i].role;
    map[i].reserved = 0;
    if (fd >= 65536) return syscall_error(SysErrInvalid);
    for (uint32_t j = 0; j < i; ++j) {
      if (map[j].role == fd) return syscall_error(SysErrInvalid);
    }
    uint64_t h = map[i].handle;
    if (h <= 2) {
      // libc's convention for its fds 0-2: the stdio slot, which may hold a
      // file or nothing (the bare console, only as the same fd).
      const uint64_t slot = HandleTable::encodeHandle(HandleType::File, static_cast<int>(h));
      if (current->getHandle(slot)) {
        map[i].handle = slot;
      } else if (h != fd) {
        return syscall_error(SysErrOperationNotSupported);
      } else {
        map[i].reserved = 1;   // the bare console: nothing to copy
        continue;
      }
      h = map[i].handle;
    }
    HandleEntry* entry = current->getHandle(h);
    if (!entry || !entry->object) return syscall_error(SysErrBadFile);
    if (entry->type != HandleType::File && entry->type != HandleType::Pipe && entry->type != HandleType::Socket) {
      return syscall_error(SysErrOperationNotSupported);
    }
    if (fd + 1 > top) top = fd + 1;
  }
  char cwd[256] = {};
  if (args.cwd) {
    char raw[256];
    if (!Syscall::copyUserString(args.cwd, raw, sizeof(raw)) || !Syscall::makeAbsolutePath(raw, cwd)) {
      return syscall_error(SysErrInvalid);
    }
  }

  uint64_t error = 0;
  Process* child = loadProgram(args.path, args.argv, args.envp, &error);
  if (!child) return error;
  child->setParentPID(current->getGroupPID());
  child->setUID(current->getUID());
  child->setGID(current->getGID());
  child->setSessionID(current->getSessionID());
  child->setCwd(cwd[0] ? cwd : current->getCwd());
  child->setCpuAffinity(current->getCpuAffinity());
  if (auto* own = static_cast<Task*>(current->abiTask()); own && own->job && !own->job->killed) {
    if (Task* task = taskOf(child)) joinJob(task, own->job);
  }

  uint64_t* stash = child->makeFdStash(static_cast<int>(top));
  if (!stash) {
    if (child->abiTask()) {
      releaseTask(child->abiTask());
      child->setAbiTask(nullptr);
    }
    delete child;
    return syscall_error(SysErrNoMemory);
  }
  for (uint32_t i = 0; i < top; ++i) stash[i] = i < 3 ? i : 0;
  for (uint32_t i = 0; i < args.handleCount; ++i) {
    if (map[i].reserved) continue;
    const uint32_t fd = map[i].role;
    HandleEntry* entry = current->getHandle(map[i].handle);
    if (entry->retain) entry->retain(entry->object);
    uint64_t value;
    if (fd < 3 && entry->type == HandleType::File) {
      value = child->getHandleTable()->allocateAt(HandleTable::encodeHandle(HandleType::File, static_cast<int>(fd)),
                                                  entry->type, entry->rights, entry->object, entry->retain,
                                                  entry->release);
      if (value != static_cast<uint64_t>(-1)) value = fd;   // libc's convention
    } else {
      value = child->allocateHandle(entry->type, entry->rights, entry->object, entry->retain, entry->release);
    }
    if (value == static_cast<uint64_t>(-1)) {
      if (entry->release) entry->release(entry->object);
      value = 0;
    }
    stash[fd] = value;
  }
  child->setFdStashCount(static_cast<int>(top));
  const uint64_t pid = child->getPID();
  Scheduler::get().addProcess(child);
  return pid;
}

uint64_t processSpawn(uint64_t argsPtr) {
  Process* current = Scheduler::get().getCurrentProcess();
  if (!current) return syscall_error(SysErrInvalid);
  SpawnArgs args;
  if (!Syscall::copyFromUser(&args, argsPtr, sizeof(args))) return syscall_error(SysErrFault);
  if (args.flags & SpawnPosixChild) return posixSpawn(current, args);
  if (args.flags != 0 || args.handleCount > 16) return syscall_error(SysErrInvalid);

  StartupHandle startup[16];
  if (args.handleCount &&
      !Syscall::copyFromUser(startup, args.handles, args.handleCount * sizeof(StartupHandle))) {
    return syscall_error(SysErrFault);
  }
  // Every handle checked before anything is done.
  for (uint32_t i = 0; i < args.handleCount; ++i) {
    HandleEntry* entry = current->getHandle(startup[i].handle);
    if (!entry || !entry->object) return syscall_error(SysErrBadFile);
    if (!movable(entry)) return syscall_error(SysErrAccess);
    if (startup[i].role >= RoleStdin && startup[i].role <= RoleStderr && entry->type != HandleType::File &&
        entry->type != HandleType::Pipe && entry->type != HandleType::Socket) {
      return syscall_error(SysErrInvalid);
    }
    if (startup[i].role == RoleNamespace && entry->type != HandleType::Directory) return syscall_error(SysErrInvalid);
    for (uint32_t j = 0; j < i; ++j) {
      const bool stdioBoth = startup[i].role >= RoleStdin && startup[i].role <= RoleStderr &&
                             startup[j].role >= RoleStdin && startup[j].role <= RoleStderr;
      if ((startup[j].handle == startup[i].handle && !stdioBoth) ||
          (startup[j].role == startup[i].role && startup[i].role != RoleNamespace)) {
        return syscall_error(SysErrInvalid);
      }
    }
  }
  // The namespace paths, copied now.
  char names[16][128] = {};
  for (uint32_t i = 0; i < args.handleCount; ++i) {
    if (startup[i].role != RoleNamespace) continue;
    uint64_t name = 0;
    if (!args.names || !Syscall::copyFromUser(&name, args.names + i * sizeof(uint64_t), sizeof(name)) ||
        !name || !Syscall::copyUserString(name, names[i], sizeof(names[i])) || names[i][0] != '/') {
      return syscall_error(SysErrInvalid);
    }
  }
  char cwd[256] = {};
  if (args.cwd) {
    char raw[256];
    if (!Syscall::copyUserString(args.cwd, raw, sizeof(raw)) || !Syscall::makeAbsolutePath(raw, cwd)) {
      return syscall_error(SysErrInvalid);
    }
  }
  Job* job = nullptr;
  if (args.job) {
    uint64_t error = 0;
    HandleEntry* entry = entryOfType(current, args.job, HandleType::Job, HandleRightWrite, &error);
    if (!entry) return error;
    job = static_cast<Job*>(entry->object);
  } else if (auto* own = static_cast<Task*>(current->abiTask())) {
    job = own->job;
  }
  if (job && job->killed) return syscall_error(SysErrBadFile);

  uint64_t error = 0;
  Process* child = loadProgram(args.path, args.argv, args.envp, &error);
  if (!child) return error;
  child->setParentPID(0);   // nobody's posix child: its Process handle tells
  child->setUID(current->getUID());
  child->setGID(current->getGID());
  child->setSessionID(current->getSessionID());
  child->setCwd(cwd[0] ? cwd : current->getCwd());   // a posix child's working directory
  child->setCpuAffinity(current->getCpuAffinity());

  Task* task = taskOf(child);
  if (!task || !joinJob(task, job)) {
    if (task) {
      child->setAbiTask(nullptr);
      releaseTask(task);
    }
    delete child;   // never scheduled: nothing else knows it
    return syscall_error(task ? SysErrBadFile : SysErrNoMemory);
  }

  // The handles move: the child's table gets each (descriptors 0-2 for the
  // stdio roles), the caller's is closed.
  bool firstBinding = true;
  for (uint32_t i = 0; i < args.handleCount; ++i) {
    HandleEntry* entry = current->getHandle(startup[i].handle);
    if (startup[i].role == RoleNamespace) {
      if (namespaceBindForSpawn(child, names[i], entry->object, entry->rights, firstBinding)) {
        firstBinding = false;
      }
      continue;
    }
    if (entry->retain) entry->retain(entry->object);
    uint64_t value;
    const uint32_t role = startup[i].role;
    if (role >= RoleStdin && role <= RoleStderr && entry->type == HandleType::File) {
      value = child->getHandleTable()->allocateAt(HandleTable::encodeHandle(HandleType::File, static_cast<int>(role - 1)),
                                                  entry->type, entry->rights, entry->object, entry->retain,
                                                  entry->release);
    } else {
      value = child->allocateHandle(entry->type, entry->rights, entry->object, entry->retain, entry->release);
    }
    if (value == static_cast<uint64_t>(-1)) {
      if (entry->release) entry->release(entry->object);
      continue;   // the child goes without it
    }
    task->startup[task->startupCount++] = StartupHandle{value, role, 0};
  }
  // The caller's handles go (once each: one may stand for several stdio roles).
  for (uint32_t i = 0; i < args.handleCount; ++i) {
    bool seen = false;
    for (uint32_t j = 0; j < i; ++j) seen = seen || startup[j].handle == startup[i].handle;
    if (!seen) current->closeHandle(startup[i].handle);
  }

  const uint64_t handle = installTask(current, task);
  Scheduler::get().addProcess(child);
  return handle;
}

uint64_t processOpen(uint64_t pid) {
  Process* current = Scheduler::get().getCurrentProcess();
  if (!current || pid == 0 || pid > UINT32_MAX) return syscall_error(SysErrInvalid);
  Process* target = Scheduler::get().getProcessByPID(static_cast<uint32_t>(pid));
  if (target && target->isThread()) target = Scheduler::get().getProcessByPID(target->getGroupPID());
  if (!target || target->getState() == ProcessState::Terminated) return syscall_error(SysErrNoProcess);
  Task* task = taskOf(target);
  if (!task) return syscall_error(SysErrNoMemory);
  uint32_t rights = HandleRightRead | HandleRightWait | HandleRightDuplicate | HandleRightTransfer;
  if (current->isPrivileged() || current->getUID() == target->getUID()) rights |= HandleRightControl;
  task->refs++;
  const uint64_t handle = current->allocateHandle(HandleType::Process, rights, task, retainTask, releaseTask);
  if (handle == static_cast<uint64_t>(-1)) {
    releaseTask(task);
    return syscall_error(SysErrNoSpace);
  }
  return handle;
}

uint32_t processPidOf(Process* current, uint64_t handle) {
  HandleEntry* entry = current ? current->getHandle(handle) : nullptr;
  if (!entry || entry->type != HandleType::Process || !entry->object) return 0;
  auto* task = static_cast<Task*>(entry->object);
  return task->ended ? 0 : task->pid;
}

uint64_t startupTake(uint64_t role) {
  Process* current = Scheduler::get().getCurrentProcess();
  auto* task = current ? static_cast<Task*>(current->abiTask()) : nullptr;
  if (!task) return syscall_error(SysErrNoEntry);
  for (uint32_t i = 0; i < task->startupCount; ++i) {
    if (task->startup[i].role == role) {
      const uint64_t value = task->startup[i].handle;
      task->startup[i] = task->startup[--task->startupCount];
      return value;
    }
  }
  return syscall_error(SysErrNoEntry);
}

uint64_t taskKill(uint64_t handle) {
  Process* current = Scheduler::get().getCurrentProcess();
  HandleEntry* entry = current ? current->getHandle(handle) : nullptr;
  if (!entry || !entry->object) return syscall_error(SysErrBadFile);
  if (!(entry->rights & HandleRightControl)) return syscall_error(SysErrAccess);
  if (entry->type == HandleType::Process) {
    killTask(static_cast<Task*>(entry->object));
    return 0;
  }
  if (entry->type == HandleType::Job) {
    killJob(static_cast<Job*>(entry->object), 0);
    return 0;
  }
  return syscall_error(SysErrInvalid);
}

uint64_t processInfo(uint64_t handle, uint64_t infoPtr) {
  Process* current = Scheduler::get().getCurrentProcess();
  uint64_t error = 0;
  HandleEntry* entry = entryOfType(current, handle, HandleType::Process, HandleRightRead, &error);
  if (!entry) return error;
  auto* task = static_cast<Task*>(entry->object);
  ProcessInfo info{task->pid, task->ended ? 1u : 0u, task->exitCode, task->signal};
  return Syscall::copyToUser(infoPtr, &info, sizeof(info)) ? 0 : syscall_error(SysErrFault);
}

uint64_t processSelf() {
  Process* current = Scheduler::get().getCurrentProcess();
  Process* main = current ? Scheduler::get().getProcessByPID(current->getGroupPID()) : nullptr;
  Task* task = taskOf(main ? main : current);
  if (!task) return syscall_error(SysErrNoMemory);
  return installTask(current, task);
}

uint64_t jobCreate(uint64_t parentHandle) {
  Process* current = Scheduler::get().getCurrentProcess();
  if (!current) return syscall_error(SysErrInvalid);
  Job* parent = nullptr;
  if (parentHandle) {
    uint64_t error = 0;
    HandleEntry* entry = entryOfType(current, parentHandle, HandleType::Job, HandleRightWrite, &error);
    if (!entry) return error;
    parent = static_cast<Job*>(entry->object);
    if (parent->killed) return syscall_error(SysErrBadFile);
  }
  auto* job = new Job{};
  if (!job) return syscall_error(SysErrNoMemory);
  job->id = gNextTaskId++;
  if (parent) {
    if (!append(&parent->children, &parent->childCount, &parent->childCapacity, job)) {
      delete job;
      return syscall_error(SysErrNoMemory);
    }
    parent->refs++;
    job->parent = parent;
  }
  const uint64_t handle = current->allocateHandle(HandleType::Job, kJobRights, job, retainJob, releaseJobHandle);
  if (handle == static_cast<uint64_t>(-1)) {
    releaseJob(job);
    return syscall_error(SysErrNoSpace);
  }
  return handle;
}

uint64_t taskCreateExceptionChannel(uint64_t handle) {
  Process* current = Scheduler::get().getCurrentProcess();
  HandleEntry* entry = current ? current->getHandle(handle) : nullptr;
  if (!entry || !entry->object) return syscall_error(SysErrBadFile);
  if (!(entry->rights & HandleRightControl)) return syscall_error(SysErrAccess);
  void** slot = nullptr;
  if (entry->type == HandleType::Process) {
    slot = &static_cast<Task*>(entry->object)->exceptions;
  } else if (entry->type == HandleType::Job) {
    slot = &static_cast<Job*>(entry->object)->exceptions;
  } else {
    return syscall_error(SysErrInvalid);
  }
  if (*slot && channelKernelPeerOpen(*slot)) return syscall_error(SysErrBusy);
  uint64_t userEnd = 0;
  void* kernelEnd = channelPairForKernel(current, &userEnd);
  if (!kernelEnd) return syscall_error(SysErrNoMemory);
  if (*slot) channelKernelRelease(*slot);
  *slot = kernelEnd;
  return userEnd;
}

void taskTerminated(Process* process) {
  auto* task = process ? static_cast<Task*>(process->abiTask()) : nullptr;
  if (!task) return;
  task->ended = true;
  task->signal = process->termSignal;
  task->exitCode = process->getExitCode();
  process->setAbiTask(nullptr);
  Scheduler::get().wakeChannel(task);
  releaseTask(task);   // the process's reference
}

void reportException(Process* process, uint64_t vector, uint64_t rip, uint64_t errorCode) {
  if (!process) return;
  Process* main = Scheduler::get().getProcessByPID(process->getGroupPID());
  auto* task = static_cast<Task*>((main ? main : process)->abiTask());
  void* channel = nullptr;
  if (task && task->exceptions && channelKernelPeerOpen(task->exceptions)) {
    channel = task->exceptions;
  } else {
    for (Job* job = task ? task->job : nullptr; job && !channel; job = job->parent) {
      if (job->exceptions && channelKernelPeerOpen(job->exceptions)) channel = job->exceptions;
    }
  }
  if (!channel) return;
  ExceptionReport report{static_cast<uint32_t>(vector), process->getGroupPID(), rip, 0, errorCode};
  if (vector == 14) asm volatile("mov %%cr2, %0" : "=r"(report.address));
  channelKernelWrite(channel, &report, sizeof(report));
}

}  // namespace Abi
