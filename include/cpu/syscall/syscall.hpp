#pragma once

#include <stdint.h>

struct OSInfo {
    char     osname[10];
    char     loggedOnUser[32];
    char     cpuname[64];
    char     maxRamGB[8];
    char     usedRamGB[8];
    uint8_t  major;
    uint8_t  minor;
    uint8_t  patch;
    uint64_t buildnum;
};

// One CPU, as reported by the CpuInfo syscall.
struct CpuInfoEntry {
    uint32_t index;         // SMP index (0 = boot CPU)
    uint32_t lapicId;
    uint64_t deviceIrqs;    // device interrupts this CPU served
    uint32_t currentPid;    // 0 while idle
    uint32_t reserved;
};

// Interface configuration, read with NetGetConfig and set with NetSetConfig.
// Addresses are IPv4 in network byte order, as in sockaddr_in.
constexpr uint32_t NET_CONFIG_MAX_DNS = 3;
constexpr uint32_t NET_CONFIG_DOMAIN_SIZE = 64;

enum NetConfigFlags : uint32_t {
    NetConfigUp = 1u << 0,      // an address is configured
    NetConfigDhcp = 1u << 1,    // ... and it came from a DHCP lease
};

// NetSetConfig modes.
enum NetConfigMode : uint64_t {
    NetConfigStatic = 0,        // use address/netmask/gateway/dns from the struct
    NetConfigDhcpStart = 1,     // drop the address and ask DHCP from scratch
    NetConfigDhcpRenew = 2,     // renew the current lease now
    NetConfigDown = 3,          // no address, DHCP off
};

struct NetConfig {
    uint32_t flags;           // NetConfigFlags
    uint32_t address;
    uint32_t netmask;
    uint32_t gateway;
    uint32_t dns[NET_CONFIG_MAX_DNS];
    uint32_t dnsCount;
    uint32_t dhcpServer;      // 0 unless from DHCP
    uint32_t leaseSeconds;    // granted lease, 0xFFFFFFFF = infinite
    uint32_t leaseRemaining;  // seconds left on it
    uint32_t ntpServer;       // NTP server (DHCP option 42), 0 if none
    uint64_t generation;      // changes whenever the configuration does
    char domain[NET_CONFIG_DOMAIN_SIZE];   // DHCP domain name, "" if none
    uint32_t linkUp;          // 1 while the NIC has a link
    char device[16];          // driver of the NIC in use ("e1000", "rtl8168h", ...), "" if none
};

// A NIC's driver and link, read with NetLinkInfo (from the driver's answers to
// Linux's SIOCETHTOOL where it gives them, else what every NIC can say).
struct NetLinkInfo {
    char ifname[16];       // "eth0", "wlan0"
    char driver[32];       // "e1000", "virtio-net" ...
    char version[32];      // the driver's version, "" if it gives none
    char firmware[32];     // the NIC's firmware, "" if none
    char bus[32];          // "0000:00:03.0", "" if unknown
    uint32_t linkUp;       // 1 with a link
    uint32_t speedMbps;    // 0 when unknown (no link, or the driver does not say)
    uint8_t duplex;        // 0 half, 1 full, 0xff unknown
    uint8_t autoneg;       // 1 when the speed was negotiated
    uint8_t port;          // Linux's PORT_*: 0 twisted pair, 3 fibre ..., 0xff unknown
    uint8_t reserved;
    uint8_t mac[6];
    uint8_t reserved2[2];
};

struct ProcInfoEntry {
    uint32_t pid;
    uint32_t parentPID;
    uint32_t uid;
    uint32_t gid;
    uint32_t sessionID;
    uint32_t state;
    uint32_t priority;
    uint32_t flags;
    int32_t exitCode;
    char name[64];
};

enum StorageInfoFlags : uint32_t {
    StorageInfoPresent = 1 << 0,
    StorageInfoReadable = 1 << 1,
    StorageInfoWritable = 1 << 2,
    StorageInfoMounted = 1 << 3,
    StorageInfoFormatted = 1 << 4,
};

struct StorageInfo {
    uint64_t totalSize;
    uint32_t sectorSize;
    uint32_t flags;
    int32_t mountError;
    uint32_t reserved;
    char deviceName[32];
    char fsType[16];
    char mountPath[64];
};

struct SigActionInfo {
    uint64_t handler;
    uint64_t mask;
    uint64_t flags;
    uint64_t restorer;
};

struct SignalStackInfo {
    uint64_t sp;
    uint64_t size;
    uint32_t flags;
    uint32_t reserved;
};

struct LoginInfo {
    char     username[32];
    char     password[64];
};

struct SessionInfo {
    uint32_t sessionID;
    uint32_t uid;
    uint32_t gid;
    uint32_t leaderPID;
    uint64_t loginTime;
    uint8_t  state;
};

struct Stat {
    uint64_t st_dev;
    uint64_t st_ino;
    uint32_t st_mode;
    uint32_t st_nlink;
    uint32_t st_uid;
    uint32_t st_gid;
    uint64_t st_rdev;
    uint64_t st_size;
    uint64_t st_blksize;
    uint64_t st_blocks;
    uint64_t st_atime;
    uint64_t st_mtime;
    uint64_t st_ctime;
};

// Filesystem statistics written back by the Statfs syscall. The mlibc sysdep
// translates this into struct statvfs / struct statfs.
struct KernelStatfs {
    uint64_t blockSize;
    uint64_t totalBlocks;
    uint64_t freeBlocks;
    uint64_t totalInodes;
    uint64_t freeInodes;
    uint64_t nameMax;
    uint32_t fsType;
    uint32_t reserved;
};

struct PollFD {
    int64_t fd;
    int16_t events;
    int16_t revents;
};

struct UserInfo {
    uint32_t uid;
    uint32_t gid;
    char     username[32];
    char     homeDir[256];
    char     shell[256];
};

struct SurfaceInfo {
    uint64_t id;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t pitch;
    uint32_t dirtyX;
    uint32_t dirtyY;
    uint32_t dirtyWidth;
    uint32_t dirtyHeight;
    uint64_t address;
};

enum WindowStateFlags : uint32_t {
    WindowStateNone = 0,
    WindowStateFocused = 1 << 0,
    WindowStateMinimized = 1 << 1,
    WindowStateMaximized = 1 << 2,
    WindowStateClosed = 1 << 3,
    // The window covers the whole screen without a frame (the compositor put
    // it there for a RequestFullscreen of its owner's), and the taskbar hides
    // while it is on top.
    WindowStateFullscreen = 1 << 4,
    // Its owner asked for fullscreen (RequestFullscreen) and has not left it.
    WindowStateWantsFullscreen = 1 << 5,
    // Its owner asked for the pointer (RequestPointerLock): while the window
    // has the focus the compositor hides the pointer and sends it every
    // pointer event (deltaX/deltaY are the motion; x, y stay put).
    WindowStateWantsPointerLock = 1 << 6,
    // Its owner asked for it maximized (RequestMaximize); the compositor
    // maximizes it into the work area, which clears this.
    WindowStateWantsMaximize = 1 << 7
};

// CompositorCreateWindow's flags.
enum WindowCreateFlags : uint32_t {
    // A popup (a menu, a drop-down list, a tooltip): no frame, no taskbar
    // tile, never focused (the keys stay with its owner's focused window),
    // always over the ordinary windows. It starts hidden; its owner places it
    // in screen coordinates (its x, y are its content's) and shows and hides
    // it (PopupPlace, PopupShow, PopupHide).
    WindowFlagPopup = 1 << 0
};

enum class WindowControlAction : uint32_t {
    Restore = 0,
    Minimize = 1,
    Maximize = 2,
    Close = 3,
    // Compositor only, the window id unused: keys stop going to the focused
    // window (the compositor still gets them) until released or it exits.
    GrabKeyboard = 4,
    ReleaseKeyboard = 5,
    // The window's owner may ask for these two on its own windows: they set or
    // clear WindowStateWantsFullscreen, and the compositor acts on it.
    RequestFullscreen = 6,
    RequestWindowed = 7,
    // Compositor only: the window's content at (x, y), width x height (the
    // screen), and back to where it was.
    Fullscreen = 8,
    ExitFullscreen = 9,
    // The owner, on a popup of its own: its content at (x, y) of the screen
    // (maxXY = x | y << 32), maxWidth x maxHeight; shown over everything;
    // hidden. No window events follow.
    PopupPlace = 10,
    PopupShow = 11,
    PopupHide = 12,
    // The owner, on any window of its own: as Minimize.
    RequestMinimize = 13,
    // The owner, on a window of its own: set or clear
    // WindowStateWantsPointerLock (relative mouse for games).
    RequestPointerLock = 14,
    ReleasePointerLock = 15,
    // The owner (or the compositor), on a focused window: the pointer to
    // (x, y) of its content (maxXY = x | y << 32); a Move event follows.
    WarpPointer = 16,
    // The owner, on an ordinary window of its own that is neither maximized
    // nor fullscreen: its content becomes maxWidth x maxHeight (1 to 8192);
    // a Resized event follows. Programs whose windows size themselves (Qt).
    RequestResize = 17,
    // The owner, on an ordinary window of its own: maximized (sets
    // WindowStateWantsMaximize; the compositor knows the work area), and back
    // from maximized (as Restore). Electron and Chromium's windows.
    RequestMaximize = 18,
    RequestRestore = 19
};

struct WindowInfo {
    uint64_t id;
    uint32_t ownerPID;
    uint32_t flags;
    uint32_t state;
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
    uint64_t surfaceID;
    uint32_t zOrder;
    char title[64];
};

struct IPCMessage {
    uint64_t id;
    uint32_t senderPID;
    uint16_t flags;
    uint16_t reserved;
    uint64_t size;
    uint8_t  data[256];
};

inline constexpr uint16_t IPC_MESSAGE_REQUEST = 1 << 0;
inline constexpr uint16_t IPC_MESSAGE_EVENT = 1 << 1;

enum class EventType : uint16_t {
    None = 0,
    Key,
    Pointer,
    Window
};

enum class KeyEventAction : uint16_t {
    Press = 0,
    Release,
    Repeat
};

enum KeyModifiers : uint16_t {
    KeyModifierNone = 0,
    KeyModifierShift = 1 << 0,
    KeyModifierControl = 1 << 1,
    KeyModifierAlt = 1 << 2,
    KeyModifierCapsLock = 1 << 3,
    KeyModifierSuper = 1 << 4,
    KeyModifierNumLock = 1 << 5
};

// Key codes: the USB HID keyboard usage (page 0x07) of the physical key,
// whichever keyboard it came from (PS/2 scancodes are translated). They name
// keys, not characters: KeyEvent.text carries what the key typed.
enum KeyCode : uint16_t {
    KeyNone = 0x00,
    KeyA = 0x04, KeyB, KeyC, KeyD, KeyE, KeyF, KeyG, KeyH, KeyI, KeyJ, KeyK, KeyL, KeyM,
    KeyN, KeyO, KeyP, KeyQ, KeyR, KeyS, KeyT, KeyU, KeyV, KeyW, KeyX, KeyY, KeyZ,
    Key1 = 0x1E, Key2, Key3, Key4, Key5, Key6, Key7, Key8, Key9, Key0,
    KeyEnter = 0x28, KeyEscape, KeyBackspace, KeyTab, KeySpace,
    KeyMinus = 0x2D, KeyEqual, KeyLeftBracket, KeyRightBracket, KeyBackslash,
    KeySemicolon = 0x33, KeyApostrophe, KeyGrave, KeyComma, KeyPeriod, KeySlash,
    KeyCapsLock = 0x39,
    KeyF1 = 0x3A, KeyF2, KeyF3, KeyF4, KeyF5, KeyF6, KeyF7, KeyF8, KeyF9, KeyF10, KeyF11, KeyF12,
    KeyPrintScreen = 0x46, KeyScrollLock, KeyPause, KeyInsert, KeyHome, KeyPageUp,
    KeyDelete, KeyEnd, KeyPageDown, KeyRight, KeyLeft, KeyDown, KeyUp,
    KeyNumLock = 0x53, KeypadSlash, KeypadAsterisk, KeypadMinus, KeypadPlus, KeypadEnter,
    Keypad1 = 0x59, Keypad2, Keypad3, Keypad4, Keypad5, Keypad6, Keypad7, Keypad8, Keypad9, Keypad0,
    KeypadPeriod = 0x63, KeyNonUsBackslash, KeyApplication,
    // The HID keyboard page's volume keys; consumer-page keys (0x0C: 0xE2, 0xE9,
    // 0xEA) and PS/2's E0 20/30/2E are reported as these.
    KeyMute = 0x7F, KeyVolumeUp, KeyVolumeDown,
    KeyLeftControl = 0xE0, KeyLeftShift, KeyLeftAlt, KeyLeftSuper,
    KeyRightControl, KeyRightShift, KeyRightAlt, KeyRightSuper,
};

enum class PointerEventAction : uint16_t {
    Move = 0,
    Button,
    Scroll
};

enum class WindowEventAction : uint16_t {
    None = 0,
    FocusGained,
    FocusLost,
    CloseRequested,
    Resized,
    Moved,
    // The compositor: the theme (light/dark) changed; reread it and repaint.
    ThemeChanged
};

// action: Press, Release, or Repeat while held. keycode: a KeyCode.
// modifiers: KeyModifiers held or locked at the time. text: the UTF-8 the key
// typed, NUL-terminated, "" for keys that type nothing printable (Enter,
// Backspace, Tab and Escape included: tell those by keycode). With Control
// held, text is still the plain character ("c" for Ctrl+C).
struct KeyEvent {
    KeyEventAction action;
    uint16_t modifiers;
    uint16_t keycode;
    uint16_t reserved;
    char text[8];
};

struct PointerEvent {
    PointerEventAction action;
    uint16_t buttons;
    int32_t x;
    int32_t y;
    int32_t deltaX;
    int32_t deltaY;
};

struct WindowEvent {
    WindowEventAction action;
    uint16_t reserved0;
    uint32_t windowId;
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
};

struct Event {
    EventType type;
    uint16_t reserved0;
    uint32_t reserved1;
    union {
        KeyEvent key;
        PointerEvent pointer;
        WindowEvent window;
        uint8_t raw[48];
    };
};

struct GPUCapsetInfo {
    uint32_t index;
    uint32_t capsetId;
    uint32_t capsetMaxVersion;
    uint32_t capsetMaxSize;
};

struct GPUCapsetData {
    uint32_t capsetId;
    uint32_t capsetVersion;
    uint32_t bufferSize;
    uint32_t actualSize;
    uint64_t buffer;
};

struct GPUContextCreate {
    uint32_t ctxId;
    uint32_t capsetId;
    uint32_t contextInit;
    uint8_t ringIdx;
    uint8_t useRingIdx;
    uint8_t reserved[2];
    char debugName[64];
};

struct GPUResourceCreate3D {
    uint32_t ctxId;
    uint32_t resourceId;
    uint32_t target;
    uint32_t format;
    uint32_t bind;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t arraySize;
    uint32_t lastLevel;
    uint32_t nrSamples;
    uint32_t flags;
};

struct GPUResourceDestroy {
    uint32_t ctxId;
    uint32_t resourceId;
    uint8_t hasBacking;
    uint8_t reserved[3];
};

struct GPUResourceUUID {
    uint32_t resourceId;
    uint8_t uuid[16];
};

struct GPUSubmit3D {
    uint32_t ctxId;
    uint32_t size;
    uint64_t commands;
    uint8_t transportOk;
    uint8_t responseOk;
    uint8_t reserved[6];
    uint32_t responseType;
    uint64_t submittedFence;
    uint64_t completedFence;
};

struct GPUWaitFence {
    uint64_t fenceId;
    uint64_t timeoutIterations;
    uint64_t completedFence;
    uint32_t responseType;
    uint8_t completed;
    uint8_t reserved[3];
};

// Result of the Venus (Vulkan over virtio-gpu) availability + round-trip probe
// exposed to userspace. See Syscall::sys_gpu_venus_probe.
struct GPUVenusProbe {
    uint8_t available;        // out: host advertises a compatible Venus capset
    uint8_t replyOk;          // out: vkEnumerateInstanceVersion round trip ok
    uint8_t reserved[2];
    uint32_t capsetVersion;   // out: VK_MESA_venus_protocol spec version
    uint32_t wireFormatVersion;
    uint32_t vkXmlVersion;
    uint32_t instanceVersion; // out: Vulkan instance version (if replyOk)
    uint32_t responseType;    // out: virtio-gpu response type of the submission
};

// Result of a fuller Venus Vulkan bring-up over the async ring (instance +
// physical device enumeration + properties + logical device). See
// Syscall::sys_gpu_venus_vulkan.
struct GPUVenusVulkan {
    uint8_t ringOk;           // out: async command ring created
    uint8_t instanceOk;       // out: vkCreateInstance succeeded
    uint8_t physDevOk;        // out: >=1 physical device enumerated
    uint8_t propsOk;          // out: device 0 properties read
    uint8_t deviceOk;         // out: vkCreateDevice succeeded
    uint8_t computeOk;        // out: compute dispatch ran + readback verified
    uint8_t reserved[2];
    uint32_t physDevCount;    // out: number of physical devices
    uint32_t apiVersion;      // out: device 0 apiVersion
    uint32_t driverVersion;   // out: device 0 driverVersion
    uint32_t vendorId;        // out: device 0 vendorID
    uint32_t deviceId;        // out: device 0 deviceID
    uint32_t deviceType;      // out: device 0 VkPhysicalDeviceType
    uint32_t computeElements; // out: elements dispatched/verified
    uint32_t computeMismatches; // out: readback mismatches (0 = success)
    uint64_t instanceHandle;  // out: Venus VkInstance object id
    uint64_t deviceHandle;    // out: Venus VkDevice object id
    char deviceName[256];     // out: device 0 name
};
#include <fs/vfs/vfs.hpp>

// Arguments for the file-backed mmap syscall (SyscallNumber::MmapFile). Passed
// by pointer because the value set (six 64-bit words) exceeds the 5-argument
// syscall convention. The field order is shared verbatim with the mlibc sysdep
// (VmMap), so it must not be reordered.
struct MmapFileArgs {
    uint64_t addr;    // requested address (0 = kernel chooses)
    uint64_t length;  // mapping length in bytes
    uint64_t prot;    // MemoryProt* bits
    uint64_t flags;   // MAP_* bits (MAP_SHARED/MAP_PRIVATE/MAP_ANONYMOUS/...)
    uint64_t fd;      // kernel file handle to back the mapping
    uint64_t offset;  // byte offset into the file (page-aligned)
};

enum class SyscallNumber : uint64_t {
    OSInfo,
    ProcInfo,
    Exit,
    Write,
    Read,
    Open,
    Close,
    GetPID,
    Fork,
    Exec,
    Wait,
    Kill,
    Mmap,
    Munmap,
    Yield,
    Sleep,
    GetTime,
    Clear,
    FBInfo,
    FBMap,
    Signal,
    SigReturn,
    Login,
    Logout,
    GetUID,
    GetGID,
    SetUID,
    SetGID,
    GetSessionID,
    GetSessionInfo,
    Chdir,
    Getcwd,
    Mkdir,
    Rmdir,
    Unlink,
    Stat,
    Dup,
    Dup2,
    Pipe,
    Getppid,
    Spawn,
    GetUserInfo,
    Readdir,
    FBFlush,
    SharedAlloc,
    SharedMap,
    SharedFree,
    SurfaceCreate,
    SurfaceMap,
    SurfaceCommit,
    SurfacePoll,
    CompositorCreateWindow,
    WindowEventQueue,
    WindowSetTitle,
    WindowAttachSurface,
    WindowList,
    WindowFocus,
    WindowMove,
    WindowResize,
    WindowControl,
    QueueCreate,
    QueueSend,
    QueueReceive,
    QueueReply,
    QueueRequest,
    ServiceRegister,
    ServiceConnect,
    NetGetMAC,
    NetSend,
    NetRecv,
    NetLinkStatus,
    NetPing,
    NetProcessPackets,
    NetGetPingReply,
    ThreadCreate,
    ThreadExit,
    ThreadJoin,
    Seek,
    GPUCapsetInfo,
    GPUCapset,
    GPUContextCreate,
    GPUContextDestroy,
    GPUResourceCreate3D,
    GPUResourceDestroy,
    GPUResourceAssignUUID,
    GPUSubmit3D,
    GPUWaitFence,
    GetUnixTime,
    SerialWrite,
    Fcntl,
    Mprotect,
    Poll,
    Truncate,
    Rename,
    Chmod,
    Utime,
    Fstat,
    Link,
    Symlink,
    Readlink,
    Lstat,
    Sigprocmask,
    Socket,
    Bind,
    Connect,
    Listen,
    Accept,
    Send,
    Recv,
    Shutdown,
    GetSockOpt,
    SetSockOpt,
    StorageInfo,
    StorageFormat,
    StorageMount,
    Sigaction,
    Sigaltstack,
    ThreadSignal,
    SetThreadPointer,
    Ioctl,
    Access,
    Statfs,
    Chown,
    Mknod,
    GetEntropy,
    GetSockName,
    GetPeerName,
    GPUVenusProbeCall,
    GPUVenusVulkanCall,
    Pipe2,
    Fsync,
    MmapFile,
    Msync,
    FdPath,
    FdTableStash,
    FdTableFetch,
    ThreadClone,
    SchedSetAffinity,
    SchedGetAffinity,
    GetCpu,
    CpuInfo,
    NetGetConfig,
    NetSetConfig,
    SendTo,
    RecvFrom,
    GetTimeNs,
    SetItimer,
    GetItimer,
    GetUnixTimeNs,
    SetUnixTime,
    WindowPostEvent,
    KernelLog,
    GpuTest,
    Reboot,
    Display,
    SocketPair,
    SocketSendMsg,
    SocketRecvMsg,
    SurfaceFromBuffer,
    SurfaceWaitIdle,
    SurfaceExportBuffer,   // 160 (compositor): (surface id) a GPU-buffer surface's dma-buf as a File handle
    StorageSync,           // 161: (mode) commit the ext4 volumes' running transactions; mode 1: only those due
    MemBench,              // 162 (root): (spec, size, reps) time one memcpy/memset/memset32/memcmp variant
    ModuleList,            // 163: (ModuleInfo* buffer, capacity) the loaded driver modules; returns how many there are
    ModuleLoad,            // 164 (root): (path) load an .idrv driver module for the devices it matches
    PartitionList,         // 165: (PartitionRecord* buffer, capacity) every disk's GPT partitions; returns how many
    PartitionSetType,      // 166 (root): (disk, index, flags) give a partition the InstantOS data GPT type (PartitionClaim: any)
    PartitionMount,        // 167 (root): (disk, index, path) mount an InstantOS partition's ext4 at path
    FutexWait,             // 168: (u32* address, expected, timeout ns or kFutexNoTimeout) sleep until woken
    FutexWake,             // 169: (u32* address, count) wake up to count waiters; returns how many
    GetTgid,               // 170: the process's id (GetPID is the calling thread's)
    ThreadExitNotify,      // 171: (u32* word) ThreadExit(0) that then stores 0 in word and wakes its waiters
    MemfdCreate,           // 172: (name, flags) a file of shared memory without a name; a File handle
    Sigsuspend,            // 173: (maskPtr) waits with that mask until a handler has run; -EINTR
    Sigpending,            // 174: (setPtr) the pending signals that are blocked
    Sigtimedwait,          // 175: (setPtr, siginfoPtr, timeoutNs; ~0 = none) takes a pending one of the set
    Tgkill,                // 176: (tgid, tid, sig) to one thread (si_code SI_TKILL); tgid 0 = any
    GetRlimit,             // 177: (resource, {cur, max}*) RLIMIT_NOFILE is kept; others unlimited
    SetRlimit,             // 178: (resource, const {cur, max}*) RLIMIT_NOFILE checked and kept
    Madvise,               // 179: (addr, length, advice) MADV_DONTNEED/MADV_FREE drop private pages
    Profile,               // 180: (op, arg1, arg2) root: the sampling profiler (cpu/profiler.hpp)
    AudioTest,             // 181: (AudioTestCommand, a, b, c, d) root: play PCM on the audio device (/bin/audio-test)
    Audio,                 // 182: (AudioCommand, a, b, c) audio devices: info, open a stream (root), wait, volume
    SharedGrant,           // 183: (handle, pid) give a process a handle to the same shared memory; its handle value
    SysStats,              // 184: (op, a, b, c) the Task Manager's figures: SysStatsInfo, ProcStatsEntry records
    Clipboard,             // 185: (op, a, b, c, d) the system's clipboard and its history: ClipboardOp
    Accounts,              // 186: (op, a, b, c) who can sign in: AccountsOp
    EfiVariable,           // 187: (EfiVariableOp, EfiVariableRequest*) UEFI variables: the boot menu (set: root)
    PartitionInfo,         // 188: (disk, index, PartitionDetails*) a partition's file system, label and mount
    SleepNs,               // 189: (ns) sleep at least this long, to the tick (nanosleep)
    Epoll,                 // 190: (op, a, b, c, d) Linux's epoll: 0 create(flags), 1 ctl(ep, op, handle, event*), 2 wait(ep, events*, max, ms)
    EventFd,               // 191: (initial, flags) Linux's eventfd: a counter read and written as 8 bytes
    WindowShare,           // 192: (op, arg) 0: the id of the caller's window handle arg; 1: a drawing handle to window id arg (its owner process or a descendant)
    Vmo,                   // 193: (op, a, b, c, d) virtual memory objects (VmoOp; plans/objects.md)
    Handle,                // 194: (op, a, b, c) handles themselves (HandleOp): duplicate with fewer rights, replace, send, info
    PRead,                 // 195: (handle, buffer, count, offset) read at offset; the handle's own offset stays (pread)
    PWrite,                // 196: (handle, buffer, count, offset) write at offset; the handle's own offset stays (pwrite)
    NetLinkInfo,           // 197: (name, NetLinkInfo*) a NIC's driver, speed and duplex; name null or "" for the one in use
    PosixTimer,            // 198: (op, a, b, c, d) POSIX timers: 0 create(clock, sigevent*) -> id, 1 settime(id, flags, new*, old*), 2 gettime(id, out*), 3 getoverrun(id), 4 delete(id)
    Inotify,               // 199: (op, a, b, c) Linux's inotify: 0 create(flags) -> handle, 1 add(handle, path, mask) -> wd, 2 remove(handle, wd)
};

// Vmo (193): memory as an object held by handle (<instantos/vmo.h>). A new
// VMO's handle has every right; Read/Write/Map/Execute/Resize/Duplicate/
// Transfer limit what a handle may do, and a mapping's protection is limited
// by its handle's rights, also later (mprotect answers EACCES). Errors are
// -errno: EBADF (not a VMO), EACCES (a right missing), EPERM (a memfd's seal),
// EINVAL, ENOMEM.
enum class VmoOp : uint64_t {
    Create = 0,    // (size, flags 0) -> handle
    Read = 1,      // (handle, buffer, count, offset) -> bytes read (short at the end)
    Write = 2,     // (handle, buffer, count, offset) -> bytes written (grows it)
    GetSize = 3,   // (handle) -> size
    SetSize = 4,   // (handle, size): Write and Resize; a mapping past the end reads zeros
    Map = 5,       // (handle, VmoMapArgs*) -> address; unmap with Munmap
    FromFd = 6,    // (fd) -> a memfd's or RamFS file's pages, or a regular file's (read-only)
    Info = 7,      // (handle, VmoInfo*)
    SetName = 8,   // (handle, name, length): Write
    CreateChild = 9,   // (handle, VmoChildArgs*) -> handle: Read and Duplicate
    OpRange = 10,      // (handle, VmoRangeOp, offset, length): Write
};

// A child (step 2). A snapshot (kVmoChildSnapshot) is copy-on-write: it reads
// as the parent until a page of its own is made, by a write or a mapping
// touching it (what the parent writes later may or may not show: Zircon's
// "snapshot at least on write"); its handle gets Write and Resize. A slice
// (kVmoChildSlice) is a window onto the same memory that cannot change size
// and must lie inside the parent. Offsets page-aligned, sizes rounded up.
constexpr uint64_t kVmoChildSnapshot = 1;
constexpr uint64_t kVmoChildSlice = 2;
// A strict snapshot: the parent's contents at this moment exactly (step 4).
constexpr uint64_t kVmoChildSnapshotStrict = 4;
// VmoInfo::flags: a file's pages (VmoOp::FromFd of a regular file, step 3).
constexpr uint32_t kVmoInfoFile = 4;
struct VmoChildArgs {
    uint64_t flags;
    uint64_t offset;
    uint64_t size;
};
// Commit makes the pages now; Decommit gives them back (they read as zeros;
// not on a snapshot); Zero zeroes them.
enum class VmoRangeOp : uint64_t {
    Commit = 1,
    Decommit = 2,
    Zero = 3,
};

// Protection is MemoryProtRead/Write/Execute (at least one) or MemoryProtNone;
// 0 is refused. Without kVmoMapFixed, addr is ignored.
constexpr uint64_t kVmoMapFixed = 1;
struct VmoMapArgs {
    uint64_t addr;
    uint64_t offset;   // page-aligned, into the VMO
    uint64_t length;   // rounded up to pages
    uint64_t prot;
    uint64_t flags;
};

struct VmoInfo {
    uint64_t id;          // the object's id, as HandleInfo's
    uint64_t size;
    uint64_t committed;   // bytes of memory it holds now
    uint32_t rights;      // the handle's
    uint32_t flags;       // kVmoChildSnapshot, kVmoChildSlice: what kind of child it is
    char name[32];
    uint64_t mappings;    // regions of any process that map its pages
};

// Handle (194). Only VMO handles may be duplicated, replaced or sent for now;
// Info answers for any handle.
enum class HandleOp : uint64_t {
    Duplicate = 0,   // (handle, rights) -> a new handle with those rights (a subset; kHandleSameRights)
    Replace = 1,     // (handle, rights) -> a new handle, the old one closed
    Send = 2,        // (handle, pid, flags kHandleSendMove) -> its value in process pid (needs Transfer)
    Info = 3,        // (handle, HandleInfo*)
};
constexpr uint64_t kHandleSameRights = 0xFFFFFFFFULL;
constexpr uint64_t kHandleSendMove = 1;
struct HandleInfo {
    uint32_t type;     // HandleType
    uint32_t rights;
    uint64_t id;       // the object's id, 0 for objects without one yet
};

// WindowShare (192): another process draws into a window. Op 1 gives the
// owner's process or one it started (Chromium's GPU process) a handle that
// can attach and commit surfaces to window `arg` (by the id op 0 told the
// owner); it never keeps the window open: the window goes when its owner's
// handles do, and the drawing handle then fails. -ENOENT, -EPERM.
enum class WindowShareOp : uint64_t {
    Id = 0,
    OpenForDrawing = 1,
};

// Clipboard (185): the system's clipboard and its history (cpu/clipboard.hpp,
// <instantos/clipboard.h>). An entry is up to kClipboardMaxFormats
// representations of one thing (a MIME type and its bytes: "text/plain"
// UTF-8, "image/png"); the newest is the clipboard, the rest its history
// (Super+V). Any program may read and write it.
constexpr uint32_t kClipboardMaxFormats = 4;
constexpr uint32_t kClipboardMaxHistory = 25;
constexpr uint64_t kClipboardMaxEntryBytes = 64ULL << 20;

enum ClipboardOp : uint64_t {
    ClipboardSet = 0,       // (const ClipboardFormatIn*, count) a new entry on top; its id (a text already there moves up)
    ClipboardGet = 1,       // (id (0: the top), mime (0/"": its first), buffer, capacity) the size; copies up to capacity
    ClipboardList = 2,      // (ClipboardEntryInfo*, capacity) the entries, newest first; how many there are
    ClipboardSelect = 3,    // (id) that entry goes on top
    ClipboardRemove = 4,    // (id) forgets it; 0: every entry
    ClipboardSequence = 5,  // () a number that changes whenever the clipboard does
};

struct ClipboardFormatIn {
    uint64_t mime;   // a NUL-terminated MIME type, at most 47 characters
    uint64_t data;
    uint64_t size;
};

struct ClipboardEntryInfo {
    uint64_t id;
    uint64_t timeNs;                     // Unix time it was copied
    uint32_t sourcePID;
    uint32_t formatCount;
    char source[32];                     // the copying program's name
    char mimes[kClipboardMaxFormats][48];
    uint64_t sizes[kClipboardMaxFormats];
    char preview[160];                   // the start of its "text/plain" (whole characters), or ""
};

// Accounts (186): who can sign in (cpu/user/user.hpp, <instantos/accounts.h>).
// (op, a, b, c). List: (AccountInfo* out, capacity) the count. Add: (const
// AccountRequest*) an administrator's: the new uid. Remove: (uid) an
// administrator's, not yourself, not root, not the last administrator.
// SetPassword: (const AccountRequest*: uid, password, oldPassword) your own
// with the old one, anyone's as an administrator; "" is none.
// SetDisplayName: (const AccountRequest*: uid, displayName). SetFlags: (uid,
// flags, mask) AccountAdmin and AccountHidden an administrator's,
// AccountAutoLogin your own too. Verify: (const AccountRequest*: name,
// password) root only: 0 or -EACCES. Status: (AccountsStatus*).
enum AccountFlags : uint32_t {
    AccountAdmin = 1u << 0,
    AccountAutoLogin = 1u << 1,
    AccountHidden = 1u << 2,
    AccountNoPassword = 1u << 3,
};

enum AccountsOp : uint64_t {
    AccountsList = 0,
    AccountsAdd = 1,
    AccountsRemove = 2,
    AccountsSetPassword = 3,
    AccountsSetDisplayName = 4,
    AccountsSetFlags = 5,
    AccountsVerify = 6,
    AccountsStatusOp = 7,
    // (const AccountRequest*: name, password): with that account's password
    // the calling process becomes it (uid and gid): su. -EACCES otherwise.
    AccountsBecome = 8,
};

struct AccountInfo {
    uint32_t uid;
    uint32_t gid;
    uint32_t flags;                      // AccountFlags
    uint32_t reserved;
    uint64_t createdUnix;
    uint64_t passwordChangedUnix;
    char name[32];
    char displayName[64];
    char home[128];
};

struct AccountRequest {
    uint32_t uid;
    uint32_t flags;
    char name[32];
    char displayName[64];
    char password[128];
    char oldPassword[128];
};

enum AccountsStatusFlags : uint32_t {
    AccountsPersistent = 1u << 0,        // kept in /config/users.db
    AccountsNeedsSetup = 1u << 1,        // installed, no account but root yet
    AccountsLive = 1u << 2,              // the live image
};

struct AccountsStatus {
    uint32_t flags;                      // AccountsStatusFlags
    uint32_t count;
    char forcedAutoLogin[32];            // the tests' (QEMU fw_cfg opt/instantos/autologin), or ""
};


// SysStats (184): what the Task Manager shows. Op 0 (SysStatsSystem): the
// system, into a SysStatsInfo; op 1 (SysStatsProcesses): (entries, capacity,
// total*) one ProcStatsEntry per process, its threads folded in. CPU times
// are nanoseconds since boot; a rate is the difference of two readings.
constexpr uint32_t kSysStatsMaxCpus = 16;

enum SysStatsOp : uint64_t {
    SysStatsSystem = 0,
    SysStatsProcesses = 1,
    // (tid, which): a CPU-time clock in nanoseconds, for clock_gettime's
    // CPU-time clocks. which 0: the thread tid (0: the caller); 1: the
    // process (all its threads) of tid (0: the caller's). Any thread of the
    // caller's process, or of a process of the same user (root: any).
    SysStatsCpuTime = 2,
};

struct SysStatsInfo {
    uint64_t uptimeNs;
    uint32_t cpuCount;
    uint32_t tscKhz;                     // the TSC's rate (about the CPU's base clock)
    uint64_t cpuBusyNs[kSysStatsMaxCpus];
    uint64_t cpuIdleNs[kSysStatsMaxCpus];
    uint64_t memTotalBytes;              // usable RAM
    uint64_t memFreeBytes;
    uint64_t memCachedBytes;             // file pages kept in memory (FileCache)
    uint64_t kernelHeapBytes;
    uint64_t netRxBytes;
    uint64_t netTxBytes;
    uint64_t netRxPackets;
    uint64_t netTxPackets;
    uint64_t diskReadBytes;
    uint64_t diskWriteBytes;
    uint64_t diskReads;
    uint64_t diskWrites;
    uint32_t processCount;
    uint32_t threadCount;
    char cpuName[48];                    // CPUID's brand string
};

struct ProcStatsEntry {
    uint32_t pid;                        // the process (its main thread's id)
    uint32_t parentPID;
    uint32_t uid;
    uint32_t state;                      // the main thread's ProcessState
    uint32_t threads;
    uint32_t priority;
    uint64_t cpuNs;                      // all its threads, since it started
    uint64_t residentBytes;              // user pages present in its address space
    char name[64];
};

// FutexWait's timeout: none.
constexpr uint64_t kFutexNoTimeout = ~0ULL;

// PartitionList's records: the GPT partitions of every disk (DiskRegistry).
struct PartitionRecord {
    uint32_t disk;          // the disk's number (AHCI port order), from 0
    uint32_t index;         // the GPT entry, from 1 (/dev/disk<disk>p<index>)
    uint64_t startByte;
    uint64_t lengthByte;
    uint8_t typeGuid[16];   // as GPT stores them
    uint8_t uniqueGuid[16];
    char name[40];          // the GPT name, ASCII
    uint32_t flags;         // PartitionFlags
    uint32_t reserved;
};

enum PartitionFlags : uint32_t {
    PartitionInstantOS = 1u << 0,   // InstantOS's: /dev node, re-type and mount allowed
    PartitionEsp = 1u << 1,         // the EFI system partition
    PartitionMounted = 1u << 2,     // the root, or mounted by PartitionMount
    PartitionReadOnlyMount = 1u << 3,   // mounted read-only under /XTDrives
};

// PartitionSetType's flags (third argument).
enum PartitionSetTypeFlags : uint64_t {
    PartitionClaim = 1,   // also another system's partition: the installer erases it next
};

// PartitionInfo (188): what a partition holds. fsType: "ext4", "fat32",
// "ntfs", "bitlocker", "luks", "btrfs", "swap", "unknown".
struct PartitionDetails {
    char fsType[24];
    char label[64];        // the volume's label, when it is mounted
    char mountPath[96];    // where it is mounted, "" nowhere
    uint32_t flags;        // PartitionDetailFlags
    uint32_t reserved;
};

enum PartitionDetailFlags : uint32_t {
    PartitionDetailReadOnly = 1u << 0,   // mounted read-only (under /XTDrives)
};

// EfiVariable (187): the firmware's variables (boot/efi_runtime.hpp). Status
// returns 1 when the runtime services are there. Get: size is the buffer's
// capacity in and the variable's size out (-ERANGE when it does not fit).
// Set (root): size 0 deletes. NextName: name in (empty to start) and out with
// its guid; -ENOENT after the last. Data up to 64 KiB.
enum EfiVariableOp : uint64_t {
    EfiVarStatus = 0,
    EfiVarGet = 1,
    EfiVarSet = 2,
    EfiVarNextName = 3,
};

struct EfiVariableRequest {
    uint16_t name[128];    // UTF-16, ends with 0
    uint8_t guid[16];      // as EFI_GUID lays it out
    uint32_t attributes;
    uint32_t reserved;
    uint64_t data;         // the bytes (a user pointer)
    uint64_t size;
};


// ModuleList's records (one per loaded .idrv driver module, docs/idrv.md).
struct ModuleInfo {
    char name[32];
    char version[16];
    char description[80];
    char source[96];        // the file it was loaded from
    uint64_t base;          // where its image runs
    uint32_t imageSize;
    uint32_t devices;       // PCI devices it took
    uint32_t relocations;
    uint32_t flags;         // ModuleInfoFlags
};

enum ModuleInfoFlags : uint32_t {
    ModuleInitFailed = 1u << 0,   // init returned an error (it stays loaded)
    ModuleAtBoot = 1u << 1,       // loaded by the boot scan, not ModuleLoad
};


// StorageSync's argument.
enum class StorageSyncMode : uint64_t {
    All = 0,    // everything now (sync(2))
    Due = 1,    // only transactions at least Ext4FS::kCommitMs old (storage-manager's periodic call)
};

// SocketSendMsg/SocketRecvMsg (AF_UNIX only; other sockets: -EOPNOTSUPP):
// one flat buffer plus the handles passed with it (SCM_RIGHTS). mlibc's
// sendmsg/recvmsg gather and scatter the iovecs and translate the fds.
struct SocketMessage {
    uint64_t buffer;
    uint64_t length;
    uint64_t handles;       // uint64_t[]: send: the handles to pass; recv: room for them
    uint32_t handleCount;   // send: how many; recv: capacity in, received out
    uint32_t flags;         // recv, out: kSocketMsgTrunc, kSocketMsgCtrunc; in: kSocketMsgHasName
    // Only read and written with kSocketMsgHasName in flags (programs built
    // before these fields pass the 32-byte struct): a sockaddr_un, send: where
    // to (AF_UNIX datagrams), recv: who sent it (nameLength: room in, full out).
    uint64_t name;
    uint32_t nameLength;
    uint32_t reserved;
    // recv, out: the sender's credentials (SCM_CREDENTIALS) when the socket
    // has SO_PASSCRED; credValid says whether they are there.
    int32_t credPid;
    uint32_t credUid;
    uint32_t credGid;
    uint32_t credValid;
};

constexpr uint64_t kSocketMessageBaseSize = 32;
constexpr uint32_t kSocketMsgHasName = 0x80000000u;

constexpr uint32_t kSocketMsgTrunc = 0x20;    // MSG_TRUNC: a record was longer than the buffer
constexpr uint32_t kSocketMsgCtrunc = 0x08;   // MSG_CTRUNC: handles were dropped
constexpr uint32_t kSocketMaxRights = 253;    // SCM_MAX_FD

// Reboot's argument.
enum class RebootMode : uint64_t {
    Restart = 0,
    PowerOff = 1,
};

// GpuTest commands: hardware experiments on the Intel Gen9 GPU, run on request
// by /bin/gpu-test (root only), never at boot.
enum class GpuTestCommand : uint64_t {
    Info = 0,       // map the GGTT and report it (firmware ranges, free space)
    Gtt = 1,        // buffer objects: bind, CPU access both ways, unbind
    FlipOn = 2,     // show a test pattern from a buffer object on plane A
    FlipOff = 3,    // back to the firmware's framebuffer
    Engine = 4,     // the blitter runs commands that store values to memory
    Hang = 5,       // a blitter hang is detected, reset, and the engine works again
    Render = 6,     // the render engine runs commands that store values to memory
    Irq = 7,        // both engines raise MI_USER_INTERRUPT; the caller sleeps until the MSI
    Ppgtt = 8,      // a 48-bit per-process address space: a batch in it stores, read back unflushed
    DrmWithoutGpu = 9, // let /dev/dri/renderD128 open with no Intel GPU (QEMU checks; execbuffer: ENODEV)
    DrmState = 10,     // the request queue, the engines and what the requests took (gpu-test state)
    ClockAuto = 11,    // the GPU's clock follows the work (the default), then as DrmState
    ClockMax = 12,     // the GPU's clock held at its maximum
    ClockMin = 13,     // ... at its minimum
};

// AudioTest commands (root only, /bin/audio-test): the first audio device
// (drivers/audio/audio.hpp) with a fixed stream of 48000 Hz, 2 channels,
// s16le, 8 periods of 1920 bytes (10 ms each).
enum class AudioTestCommand : uint64_t {
    Info = 0,   // a = AudioTestResult*: the device and the stream Play would use; counters 0
    Play = 1,   // a = PCM (interleaved s16le stereo), b = bytes (a multiple of 4), c = AudioTestResult*
};

// AudioTest's result (the same 96 bytes in the userland mirror: 4 counters,
// 6 stream fields, the name, then the wake count; no padding).
struct AudioTestResult {
    uint64_t framesPlayed;   // frames of the caller's PCM the device read
    uint64_t interrupts;     // periodsDone() at stop
    uint64_t underruns;      // times the hardware passed what was written
    uint64_t elapsedUs;      // start .. stop
    uint32_t rate;
    uint32_t channels;
    uint32_t bits;
    uint32_t periodBytes;
    uint32_t periods;
    uint32_t ringBytes;
    char device[32];         // the driver's name, NUL-terminated
    uint64_t wakes;          // period interrupts that woke the writer
};
static_assert(sizeof(AudioTestResult) == 96, "AudioTestResult is shared with userland");

// Audio commands (audio plan step 4; src/cpu/syscall/audio.cpp). A device's
// stream has one owner at a time, normally audio-manager: Open maps the
// device's ring (48000 Hz, 2 channels, s16le interleaved) into the caller and
// gives an Audio handle; the stream ends when the handle and the mapping are
// both gone. The owner writes ahead of the hardware and tells the kernel how
// far (`written`, unwrapped bytes since Start); the kernel follows the
// hardware's position at every period interrupt, and when it passes what was
// written (an underrun) counts it, logs it and silences the ring, so stale
// audio is not looped. The writer then picks up past `played`.
enum class AudioCommand : uint64_t {
    Info = 0,       // a = device index, b = AudioDeviceInfo*; -ENODEV past the last device
    Open = 1,       // root: a = device index, b = AudioOpenArgs* (in/out); -EBUSY when owned
    Start = 2,      // a = handle, b = bytes already written into the ring
    Stop = 3,       // a = handle
    Wait = 4,       // a = handle, b = AudioWaitArgs* (in/out)
    SetVolume = 5,  // a = handle, b = step (0 .. volumeSteps-1), c = mute (0/1)
};

struct AudioDeviceInfo {
    char name[32];                // the driver's, NUL-terminated
    uint32_t rate;                // the device's preferred format (48000, 2, 16 for HDA)
    uint32_t channels;
    uint32_t bits;
    uint32_t busy;                // a stream owner has it
    uint32_t volumeSteps;         // 0: no hardware volume
    int32_t volumeStepCentiDb;    // each step, in 1/100 dB
    uint32_t volumeZeroDbStep;    // the step at 0 dB
    uint32_t hasMute;
    uint32_t volumeStep;          // the current setting
    uint32_t muted;
    uint32_t jacks;               // AudioJack* bits: what is plugged in
    uint32_t present;             // 0: unplugged (its slot stays, so indices are stable)
    char label[64];               // for people: "Speakers (Realtek ALC221)"
    uint32_t index;               // the slot asked for
    uint32_t reserved;
};
static_assert(sizeof(AudioDeviceInfo) == 152, "AudioDeviceInfo is shared with userland");

enum AudioJackBits : uint32_t {
    AudioJackHeadphone = 1u << 0,
    AudioJackLineOut = 1u << 1,
};

struct AudioOpenArgs {
    uint32_t periodBytes;         // in: a multiple of 128 (0: 10 ms)
    uint32_t periods;             // in: 2..32 (0: 8)
    uint32_t rate;                // in/out: 0 for the device's preferred (Info's rate)
    uint32_t channels;            // in/out: 0 for its preferred; s16le interleaved
    uint64_t handle;              // out: the Audio handle
    uint64_t ring;                // out: where the ring is mapped, read+write
    uint32_t ringBytes;           // out: periodBytes * periods
    uint32_t reserved;
};
static_assert(sizeof(AudioOpenArgs) == 40, "AudioOpenArgs is shared with userland");

struct AudioWaitArgs {
    // In.
    uint64_t written;             // stream bytes written into the ring since Start
    uint64_t timeoutMs;           // 0: do not block
    uint64_t jackEvents;          // the count last seen: a different one returns at once
    // Out. Wait returns after a period interrupt since the handle's last Wait,
    // a jack change, the timeout, or a signal (-EINTR); these are filled in
    // each time.
    uint64_t played;              // stream bytes the hardware has read since Start
    uint64_t periods;             // period interrupts since Start
    uint64_t underruns;           // since Start
    uint64_t jackEventsNow;       // jack changes since boot
    uint32_t jacks;               // AudioJack* bits
    uint32_t running;
};
static_assert(sizeof(AudioWaitArgs) == 64, "AudioWaitArgs is shared with userland");

// Display commands (the graphics-compositor only): tear-free presentation on
// the Intel Gen9 display. The kernel owns two scanout buffers the size of the
// screen, mapped write-combining into the caller; the compositor draws into
// the one not shown, then flips to it (the display takes it at the next
// vertical blank).
enum class DisplayCommand : uint64_t {
    Acquire = 0,    // arg: DisplayBuffersInfo*; maps the buffers, fills it in (flags = kDisplayEmulated on
                    // the way in also accepts the emulation)
    Flip = 1,       // arg: buffer index; arms the flip and returns at once
    Wait = 2,       // arg: timeout in ms; sleeps until the last flip is on screen (-ETIMEDOUT)
    Release = 3,    // the firmware's framebuffer goes back on screen
    ExportBuffer = 4,   // arg: buffer index; the buffer as an uncached dma-buf (a File handle) to render into on the
                        // GPU (step 8b); -ENODEV with the emulation
    Modes = 5,      // arg: DisplayModesInfo*; the screen's size now and the largest one (anyone may ask)
    SetMode = 6,    // arg: width | height << 32; any size from kDisplayMinWidth x kDisplayMinHeight to the largest,
                    // scaled up to the monitor's mode. Before FbMap and Acquire (-EBUSY after Acquire); -ENODEV
                    // where the size cannot change
};

constexpr uint64_t kDisplayMaxBuffers = 2;

struct DisplayBuffersInfo {
    uint64_t address[kDisplayMaxBuffers];   // where each buffer is mapped in the caller
    uint32_t count;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;                          // bytes per row (XRGB8888)
    uint32_t flags;                          // kDisplayEmulated
    uint32_t reserved;
};

// Without the Intel display (QEMU) the kernel emulates the buffers: a flip
// copies the buffer to the framebuffer. Only for testing the compositor.
constexpr uint32_t kDisplayEmulated = 1;

struct DisplayModesInfo {
    uint32_t width;       // now
    uint32_t height;
    uint32_t maxWidth;    // the largest; 0 when the size cannot change
    uint32_t maxHeight;
};
constexpr uint32_t kDisplayMinWidth = 1024;
constexpr uint32_t kDisplayMinHeight = 576;

enum MemoryProtection : uint64_t {
    MemoryProtRead = 1ULL << 0,
    MemoryProtWrite = 1ULL << 1,
    MemoryProtExecute = 1ULL << 2,
    // No access (PROT_NONE): pages not there yet fault. Protection 0 means
    // read and write, as it always has for native programs.
    MemoryProtNone = 1ULL << 8,
};

enum SyscallErrno : int {
    SysErrPermission = 1,
    SysErrArgListTooLong = 7,
    SysErrNoEntry = 2,
    SysErrNoProcess = 3,
    SysErrInterrupted = 4,
    SysErrIO = 5,
    SysErrBadFile = 9,
    SysErrNoChild = 10,
    SysErrAgain = 11,
    SysErrNoMemory = 12,
    SysErrAccess = 13,
    SysErrFault = 14,
    SysErrBusy = 16,
    SysErrExists = 17,
    SysErrCrossDevice = 18,
    SysErrNoDevice = 19,
    SysErrNotDirectory = 20,
    SysErrIsDirectory = 21,
    SysErrInvalid = 22,
    SysErrTooManyFiles = 24,
    SysErrNoSpace = 28,
    SysErrReadOnly = 30,
    SysErrPipe = 29,
    SysErrBrokenPipe = 32,
    SysErrRange = 34,
    SysErrNameTooLong = 36,
    SysErrNoSys = 38,
    SysErrNotEmpty = 39,
    SysErrLoop = 40,
    SysErrNotSocket = 88,
    SysErrMessageSize = 90,
    SysErrProtoOpt = 92,
    SysErrProtocolNotSupported = 93,
    SysErrOperationNotSupported = 95,
    SysErrAddressFamilyNotSupported = 97,
    SysErrWrongProtocolType = 91,
    SysErrAddressInUse = 98,
    SysErrAddressNotAvailable = 99,
    SysErrNetUnreachable = 101,
    SysErrConnectionReset = 104,
    SysErrIsConnected = 106,
    SysErrTimedOut = 110,
    SysErrConnectionRefused = 111,
    SysErrHostDown = 112,
    SysErrHostUnreachable = 113,
    SysErrAlready = 114,
    SysErrInProgress = 115,
    SysErrNotConnected = 107,
    SysErrCanceled = 125,
};

constexpr uint64_t syscall_error(SyscallErrno error) {
    return static_cast<uint64_t>(-static_cast<int64_t>(error));
}

struct SyscallFrame {
    uint64_t rax;
    uint64_t rbx;
    uint64_t rcx;
    uint64_t rdx;
    uint64_t rsi;
    uint64_t rdi;
    uint64_t rbp;
    uint64_t r8;
    uint64_t r9;
    uint64_t r10;
    uint64_t r11;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;
} __attribute__((packed));

class Syscall {
public:
    Syscall() : initialized(false) {}
    
    static Syscall& get();
    
    void initialize();
    // Programs the syscall MSRs (EFER.SCE, STAR, LSTAR, SFMASK) on the
    // executing CPU; initialize() does this for the boot CPU.
    void initializeCpu();
    void setKernelStack(uint64_t stack);
    uint64_t handle(uint64_t syscall_num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4, uint64_t arg5);
    
private:
    bool initialized;
    
public:
    static bool isValidUserPointer(uint64_t ptr, size_t size);
    static bool isWritableUserRange(uint64_t ptr, size_t size);
    static bool copyFromUser(void* dest, uint64_t src, size_t size);
    static bool copyToUser(uint64_t dest, const void* src, size_t size);
    static bool copyStringFromUser(uint64_t src, char* dest, size_t destSize);
    static bool copyUserString(uint64_t ptr, char* dest, size_t destSize);
    // Joins a relative path to the cwd and normalizes it (out: 512 bytes).
    static bool makeAbsolutePath(const char* path, char* out);
    // The native directory calls (abi/dir.cpp): a posix file call on an
    // absolute path in kernel memory. Stat/Lstat fill a FileStats* (a),
    // Readdir a ::DirEntry[b] (a); Open takes flags (a) and mode (b), Mkdir the mode (a).
    enum class AbiFileOp { Open, Mkdir, Unlink, Rmdir, Rename, Stat, Lstat, Readdir };
    uint64_t abiFileCall(AbiFileOp op, const char* path, const char* path2, uint64_t a, uint64_t b);
    // Native pseudo-terminals: op 0 create (a1: uint64_t[2] out), on a master
    // (a1): 1 size (a2 rows, a3 columns), 2 foreground (a2 Process handle),
    // 3 hang up, 4 its number.
    uint64_t abiPty(uint64_t op, uint64_t a1, uint64_t a2, uint64_t a3);
    // A Linux clone(CLONE_THREAD): a thread resuming as the caller does, with
    // rax 0, on `newStack` with the FS base `fsBase` (abi/linux.cpp).
    uint64_t linuxCloneThread(uint64_t newStack, uint64_t fsBase);
    friend struct LinuxCalls;
    friend struct NativeLibcCalls;
    
private:
    uint64_t sys_exit(uint64_t code);
    uint64_t sys_write(uint64_t fileHandle, uint64_t buf, uint64_t count);
    uint64_t sys_serial_write(uint64_t buf, uint64_t count);
    uint64_t sys_read(uint64_t fileHandle, uint64_t buf, uint64_t count);
    uint64_t sys_pread(uint64_t fileHandle, uint64_t buf, uint64_t count, uint64_t offset);
    uint64_t sys_pwrite(uint64_t fileHandle, uint64_t buf, uint64_t count, uint64_t offset);
    uint64_t sys_open(uint64_t path, uint64_t flags, uint64_t mode);
    uint64_t sys_close(uint64_t handle);
    uint64_t sys_getpid();
    uint64_t sys_fork();
    uint64_t sys_exec(uint64_t path, uint64_t argv, uint64_t envp);
    uint64_t sys_wait(uint64_t pid, uint64_t status, uint64_t options);
    uint64_t sys_kill(uint64_t pid, uint64_t sig);
    uint64_t sys_mmap(uint64_t addr, uint64_t length, uint64_t prot);
    uint64_t sys_mmap_file(uint64_t argsPtr);
    uint64_t sys_msync(uint64_t addr, uint64_t length, uint64_t flags);
    uint64_t sys_fd_path(uint64_t handle, uint64_t buf, uint64_t size);
    uint64_t sys_fdtable_stash(uint64_t ptr, uint64_t count);
    uint64_t sys_fdtable_fetch(uint64_t ptr, uint64_t count);
    uint64_t sys_munmap(uint64_t addr, uint64_t length);
    uint64_t sys_mprotect(uint64_t addr, uint64_t length, uint64_t prot);
    uint64_t sys_yield();
    uint64_t sys_sched_setaffinity(uint64_t pid, uint64_t size, uint64_t maskPtr);
    uint64_t sys_sched_getaffinity(uint64_t pid, uint64_t size, uint64_t maskPtr);
    uint64_t sys_getcpu();
    uint64_t sys_cpu_info(uint64_t index, uint64_t entryPtr);
    uint64_t sys_sleep(uint64_t ms);
    uint64_t sys_gettime();
    uint64_t sys_getunixtime();
    uint64_t sys_clear();
    uint64_t sys_fb_info(uint64_t info_ptr);
    uint64_t sys_fb_map();
    uint64_t sys_signal(uint64_t sig, uint64_t handler);
    uint64_t sys_sigreturn();
    uint64_t sys_sigprocmask(uint64_t how, uint64_t set, uint64_t oldset);
    uint64_t sys_sigaction(uint64_t sig, uint64_t act, uint64_t oldact);
    uint64_t sys_sigaltstack(uint64_t stack, uint64_t oldstack);
    uint64_t sys_thread_signal(uint64_t handle, uint64_t sig);
    uint64_t sys_set_thread_pointer(uint64_t pointer);
    uint64_t sys_osinfo(uint64_t info_ptr);
    uint64_t sys_procinfo(uint64_t entriesPtr, uint64_t capacity, uint64_t totalPtr);
    uint64_t sys_storage_info(uint64_t infoPtr);
    uint64_t sys_storage_format();
    uint64_t sys_storage_mount();

    uint64_t sys_login(uint64_t);
    uint64_t sys_logout(uint64_t);
    uint64_t sys_getuid();
    uint64_t sys_getgid();
    uint64_t sys_setuid(uint64_t);
    uint64_t sys_setgid(uint64_t);
    uint64_t sys_getsessionid();
    uint64_t sys_getsessioninfo(uint64_t, uint64_t);
    
    uint64_t sys_chdir(uint64_t path);
    uint64_t sys_getcwd(uint64_t buf, uint64_t size);
    uint64_t sys_mkdir(uint64_t path, uint64_t mode);
    uint64_t sys_rmdir(uint64_t path);
    uint64_t sys_unlink(uint64_t path);
    uint64_t sys_stat(uint64_t path, uint64_t statbuf);
    uint64_t sys_fstat(uint64_t handle, uint64_t statbuf);
    uint64_t sys_fsync(uint64_t handle);
    uint64_t sys_lstat(uint64_t path, uint64_t statbuf);
    uint64_t sys_dup(uint64_t handle);
    uint64_t sys_dup2(uint64_t oldHandle, uint64_t newHandle);
    uint64_t sys_pipe(uint64_t pipeHandles);
    uint64_t sys_pipe2(uint64_t pipeHandles, uint64_t flags);
    uint64_t sys_fcntl(uint64_t handle, uint64_t command, uint64_t value);
    uint64_t sys_ioctl(uint64_t handle, uint64_t request, uint64_t arg);
    uint64_t sys_access(uint64_t path, uint64_t mode);
    uint64_t sys_statfs(uint64_t target, uint64_t byHandle, uint64_t statbuf);
    uint64_t sys_chown(uint64_t target, uint64_t byHandle, uint64_t uid, uint64_t gid, uint64_t flags);
    uint64_t sys_mknod(uint64_t path, uint64_t mode, uint64_t dev);
    uint64_t sys_get_entropy(uint64_t buffer, uint64_t length);
    uint64_t sys_poll(uint64_t fds, uint64_t nfds, uint64_t timeoutMs);
    uint64_t sys_truncate(uint64_t target, uint64_t size, uint64_t byHandle);
    uint64_t sys_rename(uint64_t oldPath, uint64_t newPath);
    uint64_t sys_chmod(uint64_t target, uint64_t mode, uint64_t byHandle);
    uint64_t sys_utime(uint64_t target, uint64_t atime, uint64_t mtime, uint64_t byHandle);
    uint64_t sys_link(uint64_t oldPath, uint64_t newPath);
    uint64_t sys_symlink(uint64_t target, uint64_t linkPath);
    uint64_t sys_readlink(uint64_t path, uint64_t buffer, uint64_t size);
    uint64_t sys_socket(uint64_t domain, uint64_t type, uint64_t protocol);
    uint64_t sys_bind(uint64_t socketHandle, uint64_t address, uint64_t addressLength);
    uint64_t sys_connect(uint64_t socketHandle, uint64_t address, uint64_t addressLength);
    uint64_t sys_listen(uint64_t socketHandle, uint64_t backlog);
    uint64_t sys_accept(uint64_t socketHandle, uint64_t address, uint64_t addressLength);
    uint64_t sys_send(uint64_t socketHandle, uint64_t buffer, uint64_t length, uint64_t flags);
    uint64_t sys_recv(uint64_t socketHandle, uint64_t buffer, uint64_t length, uint64_t flags);
    uint64_t sys_shutdown(uint64_t socketHandle, uint64_t how);
    uint64_t sys_getsockopt(uint64_t socketHandle, uint64_t level, uint64_t optionName, uint64_t optionValue, uint64_t optionLength);
    uint64_t sys_setsockopt(uint64_t socketHandle, uint64_t level, uint64_t optionName, uint64_t optionValue, uint64_t optionLength);
    uint64_t sys_getsockname(uint64_t socketHandle, uint64_t addrPtr, uint64_t addrLenPtr);
    uint64_t sys_getpeername(uint64_t socketHandle, uint64_t addrPtr, uint64_t addrLenPtr);
    uint64_t sys_getppid();
    uint64_t sys_spawn(uint64_t path, uint64_t argv, uint64_t envp);
    uint64_t sys_thread_create(uint64_t entry, uint64_t arg, uint64_t stackSize);
    uint64_t sys_thread_clone(uint64_t entry, uint64_t userStack);
    uint64_t sys_thread_exit(uint64_t code);
    uint64_t sys_thread_join(uint64_t handle, uint64_t statusPtr);
    uint64_t sys_seek(uint64_t handle, uint64_t offset, uint64_t whence);
    uint64_t sys_gpu_capset_info(uint64_t infoPtr);
    uint64_t sys_gpu_capset(uint64_t dataPtr);
    uint64_t sys_gpu_context_create(uint64_t createPtr);
    uint64_t sys_gpu_context_destroy(uint64_t ctxId);
    uint64_t sys_gpu_resource_create_3d(uint64_t createPtr);
    uint64_t sys_gpu_resource_destroy(uint64_t destroyPtr);
    uint64_t sys_gpu_resource_assign_uuid(uint64_t uuidPtr);
    uint64_t sys_gpu_submit_3d(uint64_t submitPtr);
    uint64_t sys_gpu_wait_fence(uint64_t waitPtr);
    uint64_t sys_gpu_venus_probe(uint64_t probePtr);
    uint64_t sys_gpu_venus_vulkan(uint64_t resultPtr);
    uint64_t sys_getuserinfo(uint64_t uid, uint64_t info_ptr);
    uint64_t sys_accounts(uint64_t op, uint64_t a, uint64_t b, uint64_t c);
    uint64_t sys_efi_variable(uint64_t op, uint64_t request);
    uint64_t sys_sleep_ns(uint64_t ns);
    uint64_t sys_partition_info(uint64_t disk, uint64_t index, uint64_t details);
    uint64_t sys_readdir(uint64_t path, uint64_t entries, uint64_t count);
    uint64_t sys_fb_flush(uint64_t x, uint64_t y, uint64_t w, uint64_t h);
    uint64_t sys_shared_alloc(uint64_t size);
    uint64_t sys_shared_map(uint64_t handle);
    uint64_t sys_shared_free(uint64_t handle);
    uint64_t sys_shared_grant(uint64_t handle, uint64_t pid);
    uint64_t sys_surface_create(uint64_t width, uint64_t height, uint64_t format);
    uint64_t sys_surface_map(uint64_t handle);
    uint64_t sys_surface_commit(uint64_t handle, uint64_t x, uint64_t y, uint64_t packedWH);
    uint64_t sys_surface_poll(uint64_t infoPtr);
    uint64_t sys_compositor_create_window(uint64_t compositorHandle, uint64_t width, uint64_t height, uint64_t flags);
    uint64_t sys_window_event_queue(uint64_t windowHandle);
    uint64_t sys_window_set_title(uint64_t windowHandle, uint64_t titlePtr);
    uint64_t sys_window_attach_surface(uint64_t windowHandle, uint64_t surfaceHandle);
    uint64_t sys_window_list(uint64_t entriesPtr, uint64_t capacity);
    uint64_t sys_window_focus(uint64_t windowId);
    uint64_t sys_window_move(uint64_t windowId, uint64_t x, uint64_t y);
    uint64_t sys_window_resize(uint64_t windowId, uint64_t width, uint64_t height);
    uint64_t sys_window_control(uint64_t windowId, uint64_t action, uint64_t maxXY, uint64_t maxWidth,
                                uint64_t maxHeight);
    uint64_t sys_queue_create();
    uint64_t sys_queue_send(uint64_t handle, uint64_t message, uint64_t wait);
    uint64_t sys_queue_receive(uint64_t handle, uint64_t message, uint64_t wait);
    uint64_t sys_queue_reply(uint64_t handle, uint64_t requestID, uint64_t data, uint64_t size);
    uint64_t sys_queue_request(uint64_t handle, uint64_t request, uint64_t response, uint64_t responseCapacity, uint64_t responseSize);
    uint64_t sys_service_register(uint64_t name, uint64_t queueHandle);
    uint64_t sys_service_connect(uint64_t name);
    
    uint64_t sys_net_get_mac(uint64_t mac_ptr);
    uint64_t sys_net_send(uint64_t data, uint64_t len);
    uint64_t sys_net_recv(uint64_t buffer, uint64_t maxlen);
    uint64_t sys_net_link_status();
    uint64_t sys_net_ping(uint64_t dest_ip, uint64_t id, uint64_t seq);
    uint64_t sys_net_process_packets();
    uint64_t sys_net_get_ping_reply(uint64_t reply_ptr);
    uint64_t sys_net_get_config(uint64_t config_ptr, uint64_t known_generation, uint64_t timeout_ms);
    uint64_t sys_net_link_info(uint64_t name_ptr, uint64_t info_ptr);
    uint64_t sys_net_set_config(uint64_t config_ptr, uint64_t mode);
    uint64_t sys_sendto(uint64_t socket, uint64_t buffer, uint64_t length, uint64_t flags, uint64_t address);
    uint64_t sys_recvfrom(uint64_t socket, uint64_t buffer, uint64_t length, uint64_t flags, uint64_t address_out);
    uint64_t sys_gettime_ns();
    uint64_t sys_setitimer(uint64_t which, uint64_t new_value, uint64_t old_value);
    uint64_t sys_inotify(uint64_t op, uint64_t a, uint64_t b, uint64_t c);
    uint64_t sys_posix_timer(uint64_t op, uint64_t a, uint64_t b, uint64_t c, uint64_t d);
    uint64_t sys_getitimer(uint64_t which, uint64_t value);
    uint64_t sys_get_unix_time_ns();
    uint64_t sys_set_unix_time(uint64_t unix_ns);
    uint64_t sys_window_post_event(uint64_t window_id, uint64_t event_ptr);
    uint64_t sys_window_share(uint64_t op, uint64_t arg);
    uint64_t sys_vmo(uint64_t op, uint64_t a, uint64_t b, uint64_t c, uint64_t d);
    uint64_t sys_handle(uint64_t op, uint64_t a, uint64_t b, uint64_t c);
    uint64_t sys_kernel_log(uint64_t buffer, uint64_t length);
    uint64_t sys_gpu_test(uint64_t command, uint64_t buffer, uint64_t length);
    uint64_t sys_audio_test(uint64_t command, uint64_t a, uint64_t b, uint64_t c, uint64_t d);
    uint64_t sys_audio(uint64_t command, uint64_t a, uint64_t b, uint64_t c);
    uint64_t sys_mem_bench(uint64_t spec, uint64_t size, uint64_t reps);
    uint64_t sys_module_list(uint64_t buffer, uint64_t capacity);
    uint64_t sys_module_load(uint64_t path);
    uint64_t sys_partition_list(uint64_t buffer, uint64_t capacity);
    uint64_t sys_partition_set_type(uint64_t disk, uint64_t index, uint64_t flags);
    uint64_t sys_partition_mount(uint64_t disk, uint64_t index, uint64_t path);
    uint64_t sys_futex_wait(uint64_t address, uint64_t expected, uint64_t timeoutNs);
    uint64_t sys_futex_wake(uint64_t address, uint64_t count);
    uint64_t sys_gettgid();
    uint64_t sys_thread_exit_notify(uint64_t word);
    uint64_t sys_memfd_create(uint64_t name, uint64_t flags);
    uint64_t sys_sigsuspend(uint64_t maskPtr);
    uint64_t sys_sigpending(uint64_t setPtr);
    uint64_t sys_sigtimedwait(uint64_t setPtr, uint64_t infoPtr, uint64_t timeoutNs);
    uint64_t sys_tgkill(uint64_t tgid, uint64_t tid, uint64_t sig);
    uint64_t sys_getrlimit(uint64_t resource, uint64_t limitPtr);
    uint64_t sys_setrlimit(uint64_t resource, uint64_t limitPtr);
    uint64_t sys_madvise(uint64_t addr, uint64_t length, uint64_t advice);
    uint64_t sys_reboot(uint64_t mode);
    uint64_t sys_storage_sync(uint64_t mode);
    uint64_t sys_display(uint64_t command, uint64_t arg);
    uint64_t sys_socketpair(uint64_t domain, uint64_t type, uint64_t protocol, uint64_t handlesOut);
    uint64_t sys_socket_sendmsg(uint64_t socket, uint64_t message, uint64_t flags);
    uint64_t sys_socket_recvmsg(uint64_t socket, uint64_t message, uint64_t flags);
    uint64_t sys_surface_from_buffer(uint64_t bufferHandle, uint64_t packedSize, uint64_t packedPitchFormat);
    uint64_t sys_surface_wait_idle(uint64_t surfaceHandle, uint64_t timeoutMs);
    uint64_t sys_surface_export_buffer(uint64_t surfaceId);
};

extern "C" void syscallEntry();
extern "C" uint64_t syscallHandler(uint64_t syscall_num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4, uint64_t arg5);
