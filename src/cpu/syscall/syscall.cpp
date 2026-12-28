#include <abi/abi.hpp>
#include <cpu/stats.hpp>
#include <cpu/klock.hpp>
#include <cpu/clipboard.hpp>
#include <cpu/profiler.hpp>
#include <cpu/syscall/syscall.hpp>
#include <cpu/syscall/epoll.hpp>
#include <cpu/gdt/gdt.hpp>
#include <cpu/percpu.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <debug/diag.hpp>
#include <memory/vmm.hpp>
#include <fs/storage/storage_lock.hpp>
#include <common/ports.hpp>
#include <cpu/cpuid.hpp>
extern "C" void atexit(){
    return;
}
constexpr uint32_t MSR_STAR   = 0xC0000081;
constexpr uint32_t MSR_EFER   = 0xC0000080;
constexpr uint32_t MSR_LSTAR  = 0xC0000082;
constexpr uint32_t MSR_SFMASK = 0xC0000084;

Syscall syscallInstance;

extern "C" void saveSyscallState(uint64_t* stack);
extern "C" uint64_t restoreSyscallState(uint64_t* stack, uint64_t result);

// Returns by sysretq, or by iretq when restoreSyscallState says the context is
// a whole one (after sigreturn): sysret takes rip from rcx and rflags from
// r11, so a program stopped anywhere by an interrupt would lose them.
extern "C" __attribute__((naked)) void syscallEntry()
{
    asm volatile (
        ".intel_syntax noprefix\n\t"

        "swapgs\n\t"
        "mov gs:[8], rsp\n\t"
        "mov rsp, gs:[0]\n\t"

        "push rax\n\t"
        "push rbx\n\t"
        "push rcx\n\t"
        "push rdx\n\t"
        "push rsi\n\t"
        "push rdi\n\t"
        "push rbp\n\t"
        "push r8\n\t"
        "push r9\n\t"
        "push r10\n\t"
        "push r11\n\t"
        "push r12\n\t"
        "push r13\n\t"
        "push r14\n\t"
        "push r15\n\t"

        "mov rbp, rsp\n\t"
        "mov rcx, rbp\n\t"
        "sub rsp, 0x28\n\t"
        "call saveSyscallState\n\t"
        "add rsp, 0x28\n\t"

        "mov rcx, [rbp + 14*8]\n\t"
        "mov rdx, [rbp + 13*8]\n\t"
        "mov r8,  [rbp + 5*8]\n\t"
        "mov r9,  [rbp + 11*8]\n\t"
        "sub rsp, 0x38\n\t"
        "mov rax, [rbp + 7*8]\n\t"
        "mov [rsp + 0x20], rax\n\t"
        "mov rax, [rbp + 6*8]\n\t"
        "mov [rsp + 0x28], rax\n\t"
        "call syscallHandler\n\t"
        "add rsp, 0x38\n\t"

        "mov rcx, rbp\n\t"
        "mov rdx, rax\n\t"
        "sub rsp, 0x28\n\t"
        "call restoreSyscallState\n\t"
        "add rsp, 0x28\n\t"
        "mov rsp, rbp\n\t"
        "test rax, rax\n\t"

        "pop r15\n\t"
        "pop r14\n\t"
        "pop r13\n\t"
        "pop r12\n\t"
        "pop r11\n\t"
        "pop r10\n\t"
        "pop r9\n\t"
        "pop r8\n\t"
        "pop rbp\n\t"
        "pop rdi\n\t"
        "pop rsi\n\t"
        "pop rdx\n\t"
        "pop rcx\n\t"
        "pop rbx\n\t"
        "pop rax\n\t"
        "jnz 1f\n\t"   // the flags of the test above (pop changes none)

        "mov rsp, gs:[8]\n\t"
        "swapgs\n\t"
        "sysretq\n\t"

        // iretq frame on the kernel stack the pops just emptied.
        "1:\n\t"
        "push 0x1b\n\t"
        "push qword ptr gs:[8]\n\t"
        "push qword ptr gs:[120]\n\t"
        "push 0x23\n\t"
        "push qword ptr gs:[112]\n\t"
        "swapgs\n\t"
        "iretq\n\t"
        ".att_syntax prefix\n\t"
    );
}

bool hasSyscall(){
    uint32_t eax = 0x80000001, ebx = 0, ecx = 0, edx = 0;
    cpuid(&eax, &ebx, &ecx, &edx);
    return (edx >> 11) & 1;
}

Syscall& Syscall::get() {
    return syscallInstance;
}

void Syscall::initialize() {
    if (initialized) return;
    initialized = true;

    if(!hasSyscall()){
        asm volatile("cli");
        while(1);
    }

    initializeCpu();
}

void Syscall::initializeCpu() {
    uint64_t efer = rdmsr(MSR_EFER);
    wrmsr(MSR_EFER, efer | 0x1);

    // SYSRET takes SS = base + 8 and CS = base + 16. Intel forces their RPL to 3;
    // AMD takes SS's from the base, so it carries it (0x10 | 3): with a 0 the
    // program ran with SS 0x18 and the return from its first interrupt faulted.
    uint64_t star = (static_cast<uint64_t>(0x08) << 32) |
                    (static_cast<uint64_t>(0x13) << 48);
    wrmsr(MSR_STAR, star);

    wrmsr(MSR_LSTAR, reinterpret_cast<uint64_t>(&syscallEntry));

    // Cleared on entry, as Linux does: IF, and TF, DF, IOPL, NT and AC, so the
    // kernel's string copies never run backwards for a program that set DF.
    wrmsr(MSR_SFMASK, 0x47700);
}

void Syscall::setKernelStack(uint64_t stack) {
    getPerCPU()->kernelStack = stack;
    GDT::get().setKernelStack(stack);
}

uint64_t Syscall::handle(uint64_t syscall_num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4, uint64_t arg5) {
    // Zandex's own calls (plans/native-abi.md); the posix numbers below stay.
    if (syscall_num >= Abi::kNativeBase) {
        return Abi::handleNative(Scheduler::get().getCurrentProcess(), syscall_num, arg1, arg2, arg3, arg4, arg5);
    }
    if (!Abi::posixCallAllowed(Scheduler::get().getCurrentProcess(), syscall_num)) {
        return syscall_error(SysErrNoSys);
    }
    switch ((SyscallNumber)syscall_num) {
        using enum SyscallNumber;
        case OSInfo:
            return sys_osinfo(arg1);
        case ProcInfo:
            return sys_procinfo(arg1, arg2, arg3);
        case Exit:
            return sys_exit(arg1);
        case Write:
            return sys_write(arg1, arg2, arg3);
        case SerialWrite:
            return sys_serial_write(arg1, arg2);
        case Read:
            return sys_read(arg1, arg2, arg3);
        case PRead:
            return sys_pread(arg1, arg2, arg3, arg4);
        case PWrite:
            return sys_pwrite(arg1, arg2, arg3, arg4);
        case Open: {
            if (!Profiler::active()) {
                return sys_open(arg1, arg2, arg3);
            }
            const uint64_t start = Profiler::cycles();
            const uint64_t r = sys_open(arg1, arg2, arg3);
            char path[200] = {};
            copyStringFromUser(arg1, path, sizeof(path));
            Profiler::addEvent("open", Profiler::cycles() - start, static_cast<int64_t>(r), path);
            return r;
        }
        case Close:
            return sys_close(arg1);
        case GetPID:
            return sys_getpid();
        case Fork:
            return sys_fork();
        case Exec:
            return sys_exec(arg1, arg2, arg3);
        case Wait:
            return sys_wait(arg1, arg2, arg3);
        case Kill:
            return sys_kill(arg1, arg2);
        case Mmap:
            return sys_mmap(arg1, arg2, arg3);
        case Munmap:
            return sys_munmap(arg1, arg2);
        case Mprotect:
            return sys_mprotect(arg1, arg2, arg3);
        case Yield:
            return sys_yield();
        case SchedSetAffinity:
            return sys_sched_setaffinity(arg1, arg2, arg3);
        case SchedGetAffinity:
            return sys_sched_getaffinity(arg1, arg2, arg3);
        case GetCpu:
            return sys_getcpu();
        case CpuInfo:
            return sys_cpu_info(arg1, arg2);
        case Sleep:
            return sys_sleep(arg1);
        case GetTime:
            return sys_gettime();
        case Clear:
            return sys_clear();
        case FBInfo:
            return sys_fb_info(arg1);
        case FBMap:
            return sys_fb_map();
        case Signal:
            return sys_signal(arg1, arg2);
        case SigReturn:
            return sys_sigreturn();
        case Sigprocmask:
            return sys_sigprocmask(arg1, arg2, arg3);
        case Sigaction:
            return sys_sigaction(arg1, arg2, arg3);
        case Sigaltstack:
            return sys_sigaltstack(arg1, arg2);
        case ThreadSignal:
            return sys_thread_signal(arg1, arg2);
        case SetThreadPointer:
            return sys_set_thread_pointer(arg1);
        case Ioctl:
            return sys_ioctl(arg1, arg2, arg3);
        case Access:
            return sys_access(arg1, arg2);
        case Statfs:
            return sys_statfs(arg1, arg2, arg3);
        case Chown:
            return sys_chown(arg1, arg2, arg3, arg4, arg5);
        case Mknod:
            return sys_mknod(arg1, arg2, arg3);
        case GetEntropy:
            return sys_get_entropy(arg1, arg2);
        case Socket:
            return sys_socket(arg1, arg2, arg3);
        case Bind:
            return sys_bind(arg1, arg2, arg3);
        case Connect:
            return sys_connect(arg1, arg2, arg3);
        case Listen:
            return sys_listen(arg1, arg2);
        case Accept:
            return sys_accept(arg1, arg2, arg3);
        case Send:
            return sys_send(arg1, arg2, arg3, arg4);
        case Recv:
            return sys_recv(arg1, arg2, arg3, arg4);
        case Shutdown:
            return sys_shutdown(arg1, arg2);
        case GetSockOpt:
            return sys_getsockopt(arg1, arg2, arg3, arg4, arg5);
        case SetSockOpt:
            return sys_setsockopt(arg1, arg2, arg3, arg4, arg5);
        case GetSockName:
            return sys_getsockname(arg1, arg2, arg3);
        case GetPeerName:
            return sys_getpeername(arg1, arg2, arg3);
        case Login:
            return sys_login(arg1);
        case Logout:
            return sys_logout(arg1);
        case GetUID:
            return sys_getuid();
        case GetGID:
            return sys_getgid();
        case SetUID:
            return sys_setuid(arg1);
        case SetGID:
            return sys_setgid(arg1);
        case GetSessionID:
            return sys_getsessionid();
        case GetSessionInfo:
            return sys_getsessioninfo(arg1, arg2);
        case Chdir:
            return sys_chdir(arg1);
        case Getcwd:
            return sys_getcwd(arg1, arg2);
        case Mkdir:
            return sys_mkdir(arg1, arg2);
        case Rmdir:
            return sys_rmdir(arg1);
        case Unlink:
            return sys_unlink(arg1);
        case Stat:
            return sys_stat(arg1, arg2);
        case Fstat:
            return sys_fstat(arg1, arg2);
        case Link:
            return sys_link(arg1, arg2);
        case Symlink:
            return sys_symlink(arg1, arg2);
        case Readlink:
            return sys_readlink(arg1, arg2, arg3);
        case Lstat:
            return sys_lstat(arg1, arg2);
        case Dup:
            return sys_dup(arg1);
        case Dup2:
            return sys_dup2(arg1, arg2);
        case Pipe:
            return sys_pipe(arg1);
        case Pipe2:
            return sys_pipe2(arg1, arg2);
        case Fsync:
            return sys_fsync(arg1);
        case MmapFile:
            return sys_mmap_file(arg1);
        case Msync:
            return sys_msync(arg1, arg2, arg3);
        case FdPath:
            return sys_fd_path(arg1, arg2, arg3);
        case FdTableStash:
            return sys_fdtable_stash(arg1, arg2);
        case FdTableFetch:
            return sys_fdtable_fetch(arg1, arg2);
        case Fcntl:
            return sys_fcntl(arg1, arg2, arg3);
        case Poll:
            return sys_poll(arg1, arg2, arg3);
        case Truncate:
            return sys_truncate(arg1, arg2, arg3);
        case Rename:
            return sys_rename(arg1, arg2);
        case Chmod:
            return sys_chmod(arg1, arg2, arg3);
        case Utime:
            return sys_utime(arg1, arg2, arg3, arg4);
        case Getppid:
            return sys_getppid();
        case Spawn:
            return sys_spawn(arg1, arg2, arg3);
        case GetUserInfo:
            return sys_getuserinfo(arg1, arg2);
        case Readdir:
            return sys_readdir(arg1, arg2, arg3);
        case FBFlush:
            return sys_fb_flush(arg1, arg2, arg3, arg4);
        case SharedAlloc:
            return sys_shared_alloc(arg1);
        case SharedMap:
            return sys_shared_map(arg1);
        case SharedFree:
            return sys_shared_free(arg1);
        case SurfaceCreate:
            return sys_surface_create(arg1, arg2, arg3);
        case SurfaceMap:
            return sys_surface_map(arg1);
        case SurfaceCommit:
            return sys_surface_commit(arg1, arg2, arg3, arg4);
        case SurfacePoll:
            return sys_surface_poll(arg1);
        case CompositorCreateWindow:
            return sys_compositor_create_window(arg1, arg2, arg3, arg4);
        case WindowEventQueue:
            return sys_window_event_queue(arg1);
        case WindowSetTitle:
            return sys_window_set_title(arg1, arg2);
        case WindowAttachSurface:
            return sys_window_attach_surface(arg1, arg2);
        case WindowList:
            return sys_window_list(arg1, arg2);
        case WindowFocus:
            return sys_window_focus(arg1);
        case WindowMove:
            return sys_window_move(arg1, arg2, arg3);
        case WindowResize:
            return sys_window_resize(arg1, arg2, arg3);
        case WindowControl:
            return sys_window_control(arg1, arg2, arg3, arg4, arg5);
        case QueueCreate:
            return sys_queue_create();
        case QueueSend:
            return sys_queue_send(arg1, arg2, arg3);
        case QueueReceive:
            return sys_queue_receive(arg1, arg2, arg3);
        case QueueReply:
            return sys_queue_reply(arg1, arg2, arg3, arg4);
        case QueueRequest:
            return sys_queue_request(arg1, arg2, arg3, arg4, arg5);
        case ServiceRegister:
            return sys_service_register(arg1, arg2);
        case ServiceConnect:
            return sys_service_connect(arg1);
        case NetGetMAC:
            return sys_net_get_mac(arg1);
        case NetSend:
            return sys_net_send(arg1, arg2);
        case NetRecv:
            return sys_net_recv(arg1, arg2);
        case NetLinkStatus:
            return sys_net_link_status();
        case NetPing:
            return sys_net_ping(arg1, arg2, arg3);
        case NetProcessPackets:
            return sys_net_process_packets();
        case NetGetPingReply:
            return sys_net_get_ping_reply(arg1);
        case NetGetConfig:
            return sys_net_get_config(arg1, arg2, arg3);
        case NetSetConfig:
            return sys_net_set_config(arg1, arg2);
        case NetLinkInfo:
            return sys_net_link_info(arg1, arg2);
        case SendTo:
            return sys_sendto(arg1, arg2, arg3, arg4, arg5);
        case RecvFrom:
            return sys_recvfrom(arg1, arg2, arg3, arg4, arg5);
        case GetTimeNs:
            return sys_gettime_ns();
        case SetItimer:
            return sys_setitimer(arg1, arg2, arg3);
        case GetItimer:
            return sys_getitimer(arg1, arg2);
        case PosixTimer:
            return sys_posix_timer(arg1, arg2, arg3, arg4, arg5);
        case Inotify:
            return sys_inotify(arg1, arg2, arg3, arg4);
        case GetUnixTimeNs:
            return sys_get_unix_time_ns();
        case SetUnixTime:
            return sys_set_unix_time(arg1);
        case WindowPostEvent:
            return sys_window_post_event(arg1, arg2);
        case WindowShare:
            return sys_window_share(arg1, arg2);
        case Vmo:
            return sys_vmo(arg1, arg2, arg3, arg4, arg5);
        case Handle:
            return sys_handle(arg1, arg2, arg3, arg4);
        case KernelLog:
            return sys_kernel_log(arg1, arg2);
        case GpuTest:
            return sys_gpu_test(arg1, arg2, arg3);
        case MemBench:
            return sys_mem_bench(arg1, arg2, arg3);
        case ModuleList:
            return sys_module_list(arg1, arg2);
        case ModuleLoad:
            return sys_module_load(arg1);
        case PartitionList:
            return sys_partition_list(arg1, arg2);
        case PartitionSetType:
            return sys_partition_set_type(arg1, arg2, arg3);
        case PartitionMount:
            return sys_partition_mount(arg1, arg2, arg3);
        case FutexWait:
            return sys_futex_wait(arg1, arg2, arg3);
        case FutexWake:
            return sys_futex_wake(arg1, arg2);
        case GetTgid:
            return sys_gettgid();
        case ThreadExitNotify:
            return sys_thread_exit_notify(arg1);
        case MemfdCreate:
            return sys_memfd_create(arg1, arg2);
        case Sigsuspend:
            return sys_sigsuspend(arg1);
        case Sigpending:
            return sys_sigpending(arg1);
        case Sigtimedwait:
            return sys_sigtimedwait(arg1, arg2, arg3);
        case Tgkill:
            return sys_tgkill(arg1, arg2, arg3);
        case GetRlimit:
            return sys_getrlimit(arg1, arg2);
        case SetRlimit:
            return sys_setrlimit(arg1, arg2);
        case Madvise:
            return sys_madvise(arg1, arg2, arg3);
        case Profile:
            return Profiler::syscall(arg1, arg2, arg3);
        case AudioTest:
            return sys_audio_test(arg1, arg2, arg3, arg4, arg5);
        case Audio:
            return sys_audio(arg1, arg2, arg3, arg4);
        case SharedGrant:
            return sys_shared_grant(arg1, arg2);
        case SysStats:
            return Stats::syscall(arg1, arg2, arg3, arg4);
        case Clipboard:
            return SystemClipboard::syscall(arg1, arg2, arg3, arg4, arg5);
        case Accounts:
            return sys_accounts(arg1, arg2, arg3, arg4);
        case EfiVariable:
            return sys_efi_variable(arg1, arg2);
        case SleepNs:
            return sys_sleep_ns(arg1);
        case Epoll:
            return evt::sysEpoll(arg1, arg2, arg3, arg4, arg5);
        case EventFd:
            return evt::sysEventFd(arg1, arg2);
        case PartitionInfo:
            return sys_partition_info(arg1, arg2, arg3);
        case Reboot:
            return sys_reboot(arg1);
        case Display:
            return sys_display(arg1, arg2);
        case SocketPair:
            return sys_socketpair(arg1, arg2, arg3, arg4);
        case SocketSendMsg:
            return sys_socket_sendmsg(arg1, arg2, arg3);
        case SocketRecvMsg:
            return sys_socket_recvmsg(arg1, arg2, arg3);
        case SurfaceFromBuffer:
            return sys_surface_from_buffer(arg1, arg2, arg3);
        case SurfaceWaitIdle:
            return sys_surface_wait_idle(arg1, arg2);
        case SurfaceExportBuffer:
            return sys_surface_export_buffer(arg1);
        case StorageSync:
            return sys_storage_sync(arg1);
        case ThreadCreate:
            return sys_thread_create(arg1, arg2, arg3);
        case ThreadClone:
            return sys_thread_clone(arg1, arg2);
        case ThreadExit:
            return sys_thread_exit(arg1);
        case ThreadJoin:
            return sys_thread_join(arg1, arg2);
        case Seek:
            return sys_seek(arg1, arg2, arg3);
        case GPUCapsetInfo:
            return sys_gpu_capset_info(arg1);
        case GPUCapset:
            return sys_gpu_capset(arg1);
        case GPUContextCreate:
            return sys_gpu_context_create(arg1);
        case GPUContextDestroy:
            return sys_gpu_context_destroy(arg1);
        case GPUResourceCreate3D:
            return sys_gpu_resource_create_3d(arg1);
        case GPUResourceDestroy:
            return sys_gpu_resource_destroy(arg1);
        case GPUResourceAssignUUID:
            return sys_gpu_resource_assign_uuid(arg1);
        case GPUSubmit3D:
            return sys_gpu_submit_3d(arg1);
        case GPUWaitFence:
            return sys_gpu_wait_fence(arg1);
        case GPUVenusProbeCall:
            return sys_gpu_venus_probe(arg1);
        case GPUVenusVulkanCall:
            return sys_gpu_venus_vulkan(arg1);
        case GetUnixTime:
            return sys_getunixtime();
        case StorageInfo:
            return sys_storage_info(arg1);
        case StorageFormat:
            return sys_storage_format();
        case StorageMount:
            return sys_storage_mount();
        default:
            return syscall_error(SysErrNoSys);
    }
}

extern "C" uint64_t user_copy(void* dst, const void* src, uint64_t n);

// A Linux call's translated arguments (abi/linux.cpp) live in a kernel buffer
// the calls it makes take as the program's own memory.
static inline bool inKernelArgs(uint64_t ptr, size_t size) {
    Process* p = Scheduler::get().getCurrentProcess();
    return p && p->kernelArgHi && ptr >= p->kernelArgLo && ptr + size >= ptr && ptr + size <= p->kernelArgHi;
}

bool Syscall::isValidUserPointer(uint64_t ptr, size_t size) {
    if (inKernelArgs(ptr, size)) {
        return true;
    }
    if (size == 0) {
        return ptr < 0x0000800000000000ULL;
    }
    if (ptr >= 0xFFFF800000000000) {
        return false;
    }
    if (ptr == 0) {
        return false;
    }

    if (ptr + size < ptr) {
        return false;
    }
    if (ptr + size >= 0x0000800000000000) {
        return false;
    }

    Process* current = Scheduler::get().getCurrentProcess();

    uint64_t firstPage = ptr & ~0xFFFULL;
    uint64_t lastPage = (ptr + size - 1) & ~0xFFFULL;
    for (uint64_t page = firstPage; page <= lastPage;) {
        // A page is acceptable if it falls inside a mmap region (populated on
        // first access by the page-fault handler, so syscalls accept
        // lazily-reserved buffers without pre-faulting every page here), or is
        // mapped without one (the program's image, its stack). A region is
        // looked at once, not once per page.
        uint64_t prot = 0, end = 0;
        if (current && current->mmapRegionAt(page, &prot, &end)) {
            if (prot & MemoryProtNone) {
                return false;
            }
            page = end;
            continue;
        }
        if (!VMM::IsUserMapped(page)) {
            return false;
        }
        page += PAGE_SIZE;
    }

    return true;
}

// Whether the program may write [ptr, ptr + size): its mmap region's
// protection where one holds the page (protection 0 is read and write), else
// the page table entry (writable, or copy-on-write). A syscall writing into a
// read-only page then fails with EFAULT, as on Linux, instead of faulting in
// the kernel (CR0.WP): Chromium checks that its protected memory is read-only
// with getrlimit() into it. Pages in 2 MiB mappings are taken as writable.
bool Syscall::isWritableUserRange(uint64_t ptr, size_t size) {
    Process* current = Scheduler::get().getCurrentProcess();
    if (!current || size == 0) return true;
    if (inKernelArgs(ptr, size)) return true;
    PageTable* pml4 = current->getPageTable();
    const uint64_t lastPage = (ptr + size - 1) & ~0xFFFULL;
    for (uint64_t page = ptr & ~0xFFFULL; page <= lastPage;) {
        uint64_t prot = 0, end = 0;
        if (current->mmapRegionAt(page, &prot, &end)) {
            if (prot & MemoryProtNone) return false;
            const uint64_t access = prot & (MemoryProtRead | MemoryProtWrite | MemoryProtExecute);
            if (access != 0 && !(access & MemoryProtWrite)) return false;
            page = end;   // the whole region at once
            continue;
        }
        if (pml4) {
            const uint64_t leaf = VMM::LeafEntryIn(pml4, page);
            if ((leaf & Present) && !(leaf & ReadWrite) && !(leaf & kCowPage)) return false;
        }
        page += PAGE_SIZE;
    }
    return true;
}

bool Syscall::copyFromUser(void* dest, uint64_t src, size_t size) {
    if (size == 0) {
        return true;
    }
    if (!dest || !isValidUserPointer(src, size)) {
        return false;
    }
    // Fails instead of faulting in the kernel if the program unmaps the
    // memory meanwhile (user_copy.asm).
    return user_copy(dest, reinterpret_cast<const void*>(src), size) == 0;
}

bool Syscall::copyToUser(uint64_t dest, const void* src, size_t size) {
    if (size == 0) {
        return true;
    }
    if (!src || !isValidUserPointer(dest, size) || !isWritableUserRange(dest, size)) {
        return false;
    }
    return user_copy(reinterpret_cast<void*>(dest), src, size) == 0;
}

bool Syscall::copyStringFromUser(uint64_t ptr, char* dest, size_t destSize) {
    if (!dest || destSize == 0) {
        return false;
    }

    for (size_t i = 0; i < destSize; i++) {
        char c = 0;
        if (!copyFromUser(&c, ptr + i, 1)) {
            dest[0] = '\0';
            return false;
        }

        dest[i] = c;
        if (c == '\0') {
            return i > 0;
        }
    }

    dest[destSize - 1] = '\0';
    return false;
}

bool Syscall::copyUserString(uint64_t ptr, char* dest, size_t destSize) {
    return copyStringFromUser(ptr, dest, destSize);
}

namespace {
// Syscalls whose disk I/O may run without the big kernel lock (StorageLock).
// Each keeps only stack copies across its VFS calls, plus fds it pins itself,
// so other CPUs may run kernel code while it waits for the disk.
bool storageMayRunUnlocked(uint64_t syscallNum) {
    switch (static_cast<SyscallNumber>(syscallNum)) {
        using enum SyscallNumber;
        case Read:
        case Write:
        case PRead:
        case PWrite:
        case Open:
        case Stat:
        case Lstat:
        case Fstat:
        case Access:
        case Unlink:
        case Mkdir:
        case Rmdir:
        case Rename:
        case Readdir:
        case Readlink:
        case Fsync:
        case StorageSync:
            return true;
        default:
            return false;
    }
}
} // namespace

// Syscalls that run without the big kernel lock (saveSyscallState). Each
// touches only what has a lock of its own; one that finds it needs the big
// lock takes it for that stretch (KernelLock::enter/leave), never while
// holding another lock.
bool syscallRunsWithoutBkl(uint64_t syscallNum) {
    switch (static_cast<SyscallNumber>(syscallNum)) {
        using enum SyscallNumber;
        case FutexWait:
        case FutexWake:
            return true;
        default:
            return false;
    }
}

extern "C" uint64_t syscallHandler(uint64_t syscall_num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4, uint64_t arg5) {
    Process* current = Scheduler::get().getCurrentProcess();

    if (current && current->userFpuState) {
        CPU::saveExtendedState(current->userFpuState);
    }

    Debug::beginSyscallTrace(current, syscall_num, arg1, arg2, arg3, arg4, arg5);
    uint64_t result;
    // A Linux program's, or one from a posix process's Linux code range.
    const bool linuxCall = current && current->linuxCallFrom(current->getContext()->rip);
    {
        StorageLock::AllowUnlocked unlocked(!linuxCall && storageMayRunUnlocked(syscall_num));
        getPerCPU()->currentSyscall = syscall_num;
        const uint64_t profileStart = Profiler::active() ? Profiler::cycles() : 0;
        result = linuxCall ? Abi::linuxSyscall(current)
                           : Syscall::get().handle(syscall_num, arg1, arg2, arg3, arg4, arg5);
        getPerCPU()->currentSyscall = ~0ULL;   // this thread may have moved CPUs
        if (profileStart) {
            Profiler::noteSyscall(syscall_num, Profiler::cycles() - profileStart);
        }
    }
    Debug::endSyscallTrace(current);

    if (current && current->syscallUnlocked &&
        (current->killPending() || current->signalMayBeDeliverable() ||
         current->getState() == ProcessState::Terminated)) {
        // Something to act on before going back: with the lock, as any syscall.
        KernelLock::enter(KernelLock::kSiteOther);
        current->syscallUnlocked = false;
    }

    if (current) {
        current->lastSyscall = syscall_num;
        current->getContext()->rax = result;
        if (current->hasValidUserState() && !current->syscallUnlocked) {
            current->handlePendingSignals();
            if (current->getState() == ProcessState::Terminated) {
                // A fatal signal (e.g. SIGKILL) terminated us while returning
                // from the syscall. We must NOT sysret back to user mode: the
                // dead task would keep running and resurrect itself (its next
                // syscall/scheduling would overwrite the Terminated state), with
                // the signal already consumed -- stranding a wait()ing parent.
                // Hand off to the scheduler, which notifies the parent via
                // onProcessTerminated() and switches away for good (never returns).
                Scheduler::get().scheduleFromSyscall();
            }
        }
    }

    if (current && current->userFpuState) {
        CPU::restoreExtendedState(current->userFpuState);
    }

    return result;
}
