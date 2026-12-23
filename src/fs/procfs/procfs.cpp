#include <fs/procfs/procfs.hpp>

#include <common/string.hpp>
#include <cpu/percpu.hpp>
#include <cpu/process/process.hpp>
#include <cpu/process/scheduler.hpp>
#include <cpu/smp.hpp>
#include <cpu/syscall/syscall.hpp>
#include <memory/file_cache.hpp>
#include <memory/heap.hpp>
#include <memory/pmm.hpp>
#include <time/time.hpp>
#include <time/tsc_timer.hpp>

namespace {

// A node's inode: what it is in the low byte, the process above it.
enum Kind : uint32_t {
    KRoot = 1,
    KSelf,
    KCpuInfo,
    KMemInfo,
    KStat,
    KUptime,
    KLoadAvg,
    KMounts,
    KVersion,
    KFilesystems,
    KNetDir,
    KNetUnix,
    KPidDir = 32,
    KPidExe,
    KPidCwd,
    KPidCmdline,
    KPidComm,
    KPidStatus,
    KPidStat,
    KPidMounts,
    KPidMaps,
};

struct Name {
    const char* name;
    Kind kind;
};

constexpr Name kRootNames[] = {
    { "self", KSelf },         { "cpuinfo", KCpuInfo }, { "meminfo", KMemInfo }, { "stat", KStat },
    { "uptime", KUptime },     { "loadavg", KLoadAvg }, { "mounts", KMounts },   { "version", KVersion },
    { "filesystems", KFilesystems }, { "net", KNetDir },
};
// /proc/net: only what the Widevine CDM reads (plans/widevine.md).
constexpr Name kNetNames[] = {
    { "unix", KNetUnix },
};
constexpr Name kPidNames[] = {
    { "exe", KPidExe },       { "cwd", KPidCwd },   { "cmdline", KPidCmdline }, { "comm", KPidComm },
    { "status", KPidStatus }, { "stat", KPidStat }, { "mounts", KPidMounts }, { "maps", KPidMaps },
};

uint64_t inodeOf(Kind kind, uint32_t pid) { return (static_cast<uint64_t>(pid) << 8) | kind; }
Kind kindOf(VNode* node) { return static_cast<Kind>(node->getInode() & 0xff); }
uint32_t pidOf(VNode* node) { return static_cast<uint32_t>(node->getInode() >> 8); }

FileType typeOf(Kind kind) {
    switch (kind) {
    case KRoot:
    case KNetDir:
    case KPidDir: return FileType::Directory;
    case KSelf:
    case KPidExe:
    case KPidCwd: return FileType::Symlink;
    default: return FileType::Regular;
    }
}

bool same(const char* a, const char* b) {
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

// Text made up for a read, on the heap (cpuinfo grows with the CPUs).
struct Text {
    char* buf = nullptr;
    uint64_t len = 0;
    uint64_t cap = 0;
    ~Text() {
        if (buf) kfree(buf);
    }
    Text& ch(char c) {
        if (len + 1 >= cap) {
            const uint64_t want = cap ? cap * 2 : 4096;
            char* bigger = static_cast<char*>(kmalloc(want));
            if (!bigger) return *this;
            if (buf) {
                memcpy(bigger, buf, len);
                kfree(buf);
            }
            buf = bigger;
            cap = want;
        }
        buf[len++] = c;
        return *this;
    }
    Text& s(const char* text) {
        while (text && *text) ch(*text++);
        return *this;
    }
    Text& n(uint64_t value) {
        char digits[24];
        int count = 0;
        do {
            digits[count++] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value);
        while (count) ch(digits[--count]);
        return *this;
    }
    // value / 10^places with that many decimals ("3.14").
    Text& fixed(uint64_t value, int places) {
        uint64_t scale = 1;
        for (int i = 0; i < places; ++i) scale *= 10;
        n(value / scale);
        if (places) {
            ch('.');
            uint64_t rest = value % scale;
            for (uint64_t div = scale / 10; div; div /= 10) {
                ch(static_cast<char>('0' + rest / div % 10));
            }
        }
        return *this;
    }
    // Lower-case hex, at least `width` digits.
    Text& hex(uint64_t value, int width) {
        char digits[16];
        int count = 0;
        do {
            digits[count++] = "0123456789abcdef"[value & 15];
            value >>= 4;
        } while (value);
        while (count < width) digits[count++] = '0';
        while (count) ch(digits[--count]);
        return *this;
    }
    Text& kb(const char* key, uint64_t bytes) {
        s(key).s(":");
        char digits[24];
        int count = 0;
        uint64_t value = bytes / 1024;
        do {
            digits[count++] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value);
        for (int pad = static_cast<int>(16 - __builtin_strlen(key)) + 8 - count; pad > 0; --pad) ch(' ');
        while (count) ch(digits[--count]);
        return s(" kB\n");
    }
};

void cpuid(uint32_t leaf, uint32_t sub, uint32_t r[4]) {
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(sub));
}

struct Flag {
    uint8_t reg;   // 0 eax, 1 ebx, 2 ecx, 3 edx
    uint8_t bit;
    const char* name;
};
// Linux's names (arch/x86/include/asm/cpufeatures.h), the ones programs look for.
constexpr Flag kLeaf1[] = {
    { 3, 0, "fpu" },   { 3, 1, "vme" },     { 3, 2, "de" },      { 3, 3, "pse" },     { 3, 4, "tsc" },
    { 3, 5, "msr" },   { 3, 6, "pae" },     { 3, 7, "mce" },     { 3, 8, "cx8" },     { 3, 9, "apic" },
    { 3, 11, "sep" },  { 3, 12, "mtrr" },   { 3, 13, "pge" },    { 3, 14, "mca" },    { 3, 15, "cmov" },
    { 3, 16, "pat" },  { 3, 17, "pse36" },  { 3, 19, "clflush" }, { 3, 23, "mmx" },   { 3, 24, "fxsr" },
    { 3, 25, "sse" },  { 3, 26, "sse2" },   { 3, 27, "ss" },     { 3, 28, "ht" },     { 2, 0, "pni" },
    { 2, 1, "pclmulqdq" }, { 2, 3, "monitor" }, { 2, 9, "ssse3" }, { 2, 12, "fma" }, { 2, 13, "cx16" },
    { 2, 19, "sse4_1" }, { 2, 20, "sse4_2" }, { 2, 21, "x2apic" }, { 2, 22, "movbe" }, { 2, 23, "popcnt" },
    { 2, 25, "aes" },  { 2, 26, "xsave" },  { 2, 28, "avx" },    { 2, 29, "f16c" },   { 2, 30, "rdrand" },
    { 2, 31, "hypervisor" },
};
constexpr Flag kExt1[] = {
    { 3, 11, "syscall" }, { 3, 20, "nx" }, { 3, 26, "pdpe1gb" }, { 3, 27, "rdtscp" }, { 3, 29, "lm" },
    { 2, 0, "lahf_lm" },  { 2, 5, "abm" }, { 2, 6, "sse4a" },    { 2, 8, "3dnowprefetch" },
};
constexpr Flag kLeaf7[] = {
    { 1, 0, "fsgsbase" }, { 1, 3, "bmi1" },  { 1, 4, "hle" },     { 1, 5, "avx2" },     { 1, 7, "smep" },
    { 1, 8, "bmi2" },     { 1, 9, "erms" },  { 1, 10, "invpcid" }, { 1, 11, "rtm" },    { 1, 16, "avx512f" },
    { 1, 17, "avx512dq" }, { 1, 18, "rdseed" }, { 1, 19, "adx" },  { 1, 20, "smap" },   { 1, 23, "clflushopt" },
    { 1, 28, "avx512cd" }, { 1, 29, "sha_ni" }, { 1, 30, "avx512bw" }, { 1, 31, "avx512vl" },
    { 2, 1, "avx512vbmi" }, { 2, 8, "gfni" }, { 2, 9, "vaes" }, { 2, 10, "vpclmulqdq" },
};

void flags(Text& t, const Flag* table, uint64_t count, const uint32_t r[4]) {
    for (uint64_t i = 0; i < count; ++i) {
        if (r[table[i].reg] & (1u << table[i].bit)) t.s(" ").s(table[i].name);
    }
}

uint32_t cpuCount() {
    uint32_t count = 0;
    while (count < SMP::kMaxCPUs && SMP::cpu(count)) ++count;
    return count ? count : 1;
}

void cpuInfo(Text& t) {
    uint32_t r[4];
    cpuid(0, 0, r);
    const uint32_t maxLeaf = r[0];
    char vendor[13];
    memcpy(vendor, &r[1], 4);
    memcpy(vendor + 4, &r[3], 4);
    memcpy(vendor + 8, &r[2], 4);
    vendor[12] = 0;
    uint32_t l1[4];
    cpuid(1, 0, l1);
    uint32_t stepping = l1[0] & 0xf, model = (l1[0] >> 4) & 0xf, family = (l1[0] >> 8) & 0xf;
    if (family == 0xf) family += (l1[0] >> 20) & 0xff;
    if (family == 6 || family >= 0xf) model += ((l1[0] >> 16) & 0xf) << 4;
    uint32_t ext[4];
    cpuid(0x80000000u, 0, ext);
    const uint32_t maxExt = ext[0];
    char brand[49] = {};
    if (maxExt >= 0x80000004u) {
        for (uint32_t i = 0; i < 3; ++i) cpuid(0x80000002u + i, 0, reinterpret_cast<uint32_t*>(brand + i * 16));
    }
    const char* name = brand;
    while (*name == ' ') ++name;
    uint32_t e1[4] = {};
    if (maxExt >= 0x80000001u) cpuid(0x80000001u, 0, e1);
    uint32_t l7[4] = {};
    if (maxLeaf >= 7) cpuid(7, 0, l7);
    uint64_t bootTsc = 0, cyclesPerMs = 0;
    time_tsc_parameters(&bootTsc, &cyclesPerMs);
    const uint32_t cpus = cpuCount();
    for (uint32_t i = 0; i < cpus; ++i) {
        PerCPUData* cpu = SMP::cpu(i);
        t.s("processor\t: ").n(i).s("\nvendor_id\t: ").s(vendor).s("\ncpu family\t: ").n(family);
        t.s("\nmodel\t\t: ").n(model).s("\nmodel name\t: ").s(*name ? name : "Unknown CPU");
        t.s("\nstepping\t: ").n(stepping).s("\ncpu MHz\t\t: ").fixed(cyclesPerMs, 3);
        t.s("\nphysical id\t: 0\nsiblings\t: ").n(cpus).s("\ncore id\t\t: ").n(i).s("\ncpu cores\t: ").n(cpus);
        t.s("\napicid\t\t: ").n(cpu ? cpu->lapicId : i).s("\nfpu\t\t: yes\nfpu_exception\t: yes\ncpuid level\t: ").n(maxLeaf);
        t.s("\nwp\t\t: yes\nflags\t\t:");
        flags(t, kLeaf1, sizeof(kLeaf1) / sizeof(kLeaf1[0]), l1);
        flags(t, kExt1, sizeof(kExt1) / sizeof(kExt1[0]), e1);
        flags(t, kLeaf7, sizeof(kLeaf7) / sizeof(kLeaf7[0]), l7);
        t.s("\nbogomips\t: ").fixed(cyclesPerMs * 2, 3).s("\nclflush size\t: 64\ncache_alignment\t: 64");
        t.s("\naddress sizes\t: 48 bits physical, 48 bits virtual\npower management:\n\n");
    }
}

void memInfo(Text& t) {
    const uint64_t total = PMM::UsableFrames() * PAGE_SIZE;
    const uint64_t free = PMM::FreeFrameCount() * PAGE_SIZE;
    const uint64_t cached = FileCache::pages() * PAGE_SIZE;
    t.kb("MemTotal", total).kb("MemFree", free).kb("MemAvailable", free + cached).kb("Buffers", 0);
    t.kb("Cached", cached).kb("SwapCached", 0).kb("Active", total - free).kb("Inactive", cached);
    t.kb("SwapTotal", 0).kb("SwapFree", 0).kb("Shmem", 0).kb("Slab", heap_size());
    t.kb("CommitLimit", total).kb("Committed_AS", total - free);
}

// Clock ticks (USER_HZ, 100 a second) from TSC cycles.
uint64_t ticks(uint64_t cycles, uint64_t cyclesPerMs) { return cyclesPerMs ? cycles / cyclesPerMs / 10 : 0; }

void stat(Text& t) {
    uint64_t bootTsc = 0, cyclesPerMs = 0;
    time_tsc_parameters(&bootTsc, &cyclesPerMs);
    const uint32_t cpus = cpuCount();
    uint64_t busy[SMP::kMaxCPUs] = {}, idle[SMP::kMaxCPUs] = {}, busyAll = 0, idleAll = 0;
    for (uint32_t i = 0; i < cpus; ++i) {
        if (PerCPUData* cpu = SMP::cpu(i)) {
            busy[i] = ticks(__atomic_load_n(&cpu->statBusyCycles, __ATOMIC_RELAXED), cyclesPerMs);
            idle[i] = ticks(__atomic_load_n(&cpu->statIdleCycles, __ATOMIC_RELAXED), cyclesPerMs);
        }
        busyAll += busy[i];
        idleAll += idle[i];
    }
    t.s("cpu  ").n(busyAll).s(" 0 0 ").n(idleAll).s(" 0 0 0 0 0 0\n");
    for (uint32_t i = 0; i < cpus; ++i) t.s("cpu").n(i).s(" ").n(busy[i]).s(" 0 0 ").n(idle[i]).s(" 0 0 0 0 0 0\n");
    uint32_t processes = 0, running = 0, blocked = 0;
    for (Process* p = Scheduler::get().getAllProcessesHead(); p; p = p->allNext) {
        if (p->getState() == ProcessState::Terminated) continue;
        if (!p->isThread()) ++processes;
        if (p->getState() == ProcessState::Running || p->getState() == ProcessState::Ready) ++running;
        else ++blocked;
    }
    const uint64_t boot = time_get_unix() - time_get_uptime_ns() / 1000000000ULL;
    t.s("intr 0\nctxt 0\nbtime ").n(boot).s("\nprocesses ").n(processes).s("\nprocs_running ").n(running);
    t.s("\nprocs_blocked 0\n");
    (void)blocked;
}

void uptime(Text& t) {
    uint64_t bootTsc = 0, cyclesPerMs = 0;
    time_tsc_parameters(&bootTsc, &cyclesPerMs);
    uint64_t idleCs = 0;
    for (uint32_t i = 0; i < cpuCount(); ++i) {
        if (PerCPUData* cpu = SMP::cpu(i)) idleCs += ticks(__atomic_load_n(&cpu->statIdleCycles, __ATOMIC_RELAXED), cyclesPerMs);
    }
    t.fixed(time_get_uptime_ns() / 10000000ULL, 2).s(" ").fixed(idleCs, 2).s("\n");
}

void loadAvg(Text& t) {
    uint32_t running = 0, total = 0, last = 0;
    for (Process* p = Scheduler::get().getAllProcessesHead(); p; p = p->allNext) {
        if (p->getState() == ProcessState::Terminated) continue;
        ++total;
        if (p->getState() == ProcessState::Running || p->getState() == ProcessState::Ready) ++running;
        if (p->getPID() > last) last = p->getPID();
    }
    // No load average is kept: the threads that want a CPU now, for all three.
    t.fixed(running * 100, 2).s(" ").fixed(running * 100, 2).s(" ").fixed(running * 100, 2);
    t.s(" ").n(running).s("/").n(total).s(" ").n(last).s("\n");
}

void mounts(Text& t) {
    if (FileSystem* root = VFS::get().rootFileSystem()) {
        t.s("/dev/root / ").s(root->getName()).s(root->isReadOnly() ? " ro 0 0\n" : " rw 0 0\n");
    }
    VFS::get().forEachMountDetailed([&](const char* path, const char* type, const char* source, bool readOnly) {
        t.s(source && source[0] ? source : type).s(" ").s(path).s(" ").s(type).s(readOnly ? " ro 0 0\n" : " rw 0 0\n");
    });
}

Process* processOf(uint32_t pid) {
    Process* p = pid ? Scheduler::get().getProcessByPID(pid) : nullptr;
    return p && p->getState() != ProcessState::Terminated ? p : nullptr;
}

const char* baseName(const char* path) {
    const char* base = path;
    for (const char* c = path; c && *c; ++c) {
        if (*c == '/' && c[1]) base = c + 1;
    }
    return base ? base : "";
}

char stateLetter(Process* p) {
    return p->getState() == ProcessState::Blocked ? 'S' : 'R';
}

uint32_t threadsOf(Process* p) {
    uint32_t count = 0;
    for (Process* t = Scheduler::get().getAllProcessesHead(); t; t = t->allNext) {
        if (t->sharesStateWith(p) && t->getState() != ProcessState::Terminated) ++count;
    }
    return count ? count : 1;
}

void comm(Text& t, Process* p) {
    const char* base = baseName(p->getName());
    for (int i = 0; i < 15 && base[i] && base[i] != '/'; ++i) t.ch(base[i]);
}

void pidStatus(Text& t, Process* p) {
    t.s("Name:\t");
    comm(t, p);
    t.s("\nState:\t").ch(stateLetter(p));
    t.s(p->getState() == ProcessState::Blocked ? " (sleeping)" : " (running)");
    t.s("\nTgid:\t").n(p->getGroupPID()).s("\nPid:\t").n(p->getPID()).s("\nPPid:\t").n(p->getParentPID());
    t.s("\nUid:\t").n(p->getUID()).s("\t").n(p->getUID()).s("\t").n(p->getUID()).s("\t").n(p->getUID());
    t.s("\nGid:\t").n(p->getGID()).s("\t").n(p->getGID()).s("\t").n(p->getGID()).s("\t").n(p->getGID());
    t.s("\n").kb("VmRSS", p->residentBytes()).s("Threads:\t").n(threadsOf(p)).s("\n");
}

void pidStat(Text& t, Process* p) {
    uint64_t bootTsc = 0, cyclesPerMs = 0;
    time_tsc_parameters(&bootTsc, &cyclesPerMs);
    t.n(p->getPID()).s(" (");
    comm(t, p);
    t.s(") ").ch(stateLetter(p)).s(" ").n(p->getParentPID()).s(" ").n(p->getGroupPID()).s(" ").n(p->getGroupPID());
    t.s(" 0 -1 0 0 0 0 0 ").n(ticks(p->cpuCycles(), cyclesPerMs)).s(" 0 0 0 20 0 ").n(threadsOf(p));
    t.s(" 0 0 0 ").n(p->residentBytes() / PAGE_SIZE);
    // the rest of Linux's 52 fields
    t.s(" 18446744073709551615 0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n");
}

// Linux's format, which Chromium's stack traces, sanitizers and debuggers parse:
// "start-end perms offset dev inode   path".
void pidMaps(Text& t, Process* p) {
    p->forEachRegion(
        [](void* ctx, uint64_t start, uint64_t end, uint64_t prot, bool shared, const char* path, uint64_t offset,
           uint64_t inode) {
            Text& t = *static_cast<Text*>(ctx);
            const bool none = prot & MemoryProtNone;
            const uint64_t before = t.len;
            t.hex(start, 8).ch('-').hex(end, 8).ch(' ');
            t.ch(!none && (prot & MemoryProtRead) ? 'r' : '-');
            t.ch(!none && (prot & MemoryProtWrite) ? 'w' : '-');
            t.ch(!none && (prot & MemoryProtExecute) ? 'x' : '-');
            // A file's device is shown as 08:01 (Linux's first disk), as
            // programs that read their own mappings expect one.
            t.ch(shared ? 's' : 'p').ch(' ').hex(offset, 8).s(path ? " 08:01 " : " 00:00 ").n(inode);
            if (path) {
                while (t.len - before < 73) t.ch(' ');
                t.s(path);
            }
            t.ch('\n');
        },
        &t);
}

bool render(Kind kind, uint32_t pid, Text& t) {
    switch (kind) {
    case KCpuInfo: cpuInfo(t); return true;
    case KMemInfo: memInfo(t); return true;
    case KStat: stat(t); return true;
    case KUptime: uptime(t); return true;
    case KLoadAvg: loadAvg(t); return true;
    case KMounts:
    case KPidMounts: mounts(t); return true;
    case KVersion: t.s("Zandex version 0.1.0 (InstantOS kernel) #1 SMP\n"); return true;
    case KFilesystems: t.s("nodev\tproc\nnodev\tramfs\nnodev\tdevfs\n\text4\n\tvfat\n\tntfs\n"); return true;
    // AF_UNIX sockets are bound in a kernel table, not the file system: the
    // header alone, as a system with none would show.
    case KNetUnix: t.s("Num       RefCount Protocol Flags    Type St Inode Path\n"); return true;
    default: break;
    }
    Process* p = processOf(pid);
    if (!p) return false;
    switch (kind) {
    case KPidCmdline: t.s(p->getExePath()[0] ? p->getExePath() : p->getName()).ch(0); return true;
    case KPidComm: comm(t, p); t.ch('\n'); return true;
    case KPidStatus: pidStatus(t, p); return true;
    case KPidStat: pidStat(t, p); return true;
    case KPidMaps: pidMaps(t, p); return true;
    default: return false;
    }
}

VNodeOps gOps = {};

VNode* makeNode(VNode* parent, Kind kind, uint32_t pid) {
    VNode* node = new VNode(parent->getFS(), inodeOf(kind, pid), typeOf(kind));
    if (node) node->ops = &gOps;
    return node;
}

int procOpen(VNode*, int) { return 0; }
int procClose(VNode*) { return 0; }

int64_t procRead(VNode* node, void* buffer, uint64_t size, uint64_t offset) {
    if (typeOf(kindOf(node)) != FileType::Regular) return -1;
    Text t;
    if (!render(kindOf(node), pidOf(node), t)) return -1;
    if (offset >= t.len) return 0;
    const uint64_t n = t.len - offset < size ? t.len - offset : size;
    memcpy(buffer, t.buf + offset, n);
    return static_cast<int64_t>(n);
}

int procStat(VNode* node, FileStats* stats) {
    *stats = {};
    const Kind kind = kindOf(node);
    stats->type = typeOf(kind);
    stats->mode = stats->type == FileType::Directory ? 0040555 : stats->type == FileType::Symlink ? 0120777 : 0100444;
    stats->inode = node->getInode();
    stats->links = stats->type == FileType::Directory ? 2 : 1;
    stats->dev = reinterpret_cast<uint64_t>(node->getFS());
    if (kind >= KPidDir) {
        if (Process* p = processOf(pidOf(node))) {
            stats->uid = p->getUID();
            stats->gid = p->getGID();
        }
    }
    return 0;
}

int procStatfs(VNode*, FsStats* stats) {
    *stats = {};
    stats->blockSize = 4096;
    stats->nameMax = 255;
    stats->fsType = 0x9fa0;   // Linux's PROC_SUPER_MAGIC
    return 0;
}

void addEntry(DirEntry* entries, uint64_t count, uint64_t* used, const char* name, uint64_t inode, FileType type) {
    if (*used >= count) return;
    DirEntry& e = entries[(*used)++];
    uint64_t i = 0;
    for (; name[i] && i + 1 < sizeof(e.name); ++i) e.name[i] = name[i];
    e.name[i] = 0;
    e.inode = inode;
    e.type = type;
}

int procReaddir(VNode* node, DirEntry* entries, uint64_t count, uint64_t* read) {
    uint64_t used = 0;
    const Kind kind = kindOf(node);
    addEntry(entries, count, &used, ".", node->getInode(), FileType::Directory);
    addEntry(entries, count, &used, "..", inodeOf(KRoot, 0), FileType::Directory);
    if (kind == KRoot) {
        for (const Name& n : kRootNames) addEntry(entries, count, &used, n.name, inodeOf(n.kind, 0), typeOf(n.kind));
        for (Process* p = Scheduler::get().getAllProcessesHead(); p; p = p->allNext) {
            if (p->isThread() || p->getState() == ProcessState::Terminated) continue;
            Text t;
            t.n(p->getPID());
            t.ch('\0');
            if (t.buf) addEntry(entries, count, &used, t.buf, inodeOf(KPidDir, p->getPID()), FileType::Directory);
        }
    } else if (kind == KNetDir) {
        for (const Name& n : kNetNames) addEntry(entries, count, &used, n.name, inodeOf(n.kind, 0), typeOf(n.kind));
    } else if (kind == KPidDir) {
        if (!processOf(pidOf(node))) return -1;
        for (const Name& n : kPidNames) {
            addEntry(entries, count, &used, n.name, inodeOf(n.kind, pidOf(node)), typeOf(n.kind));
        }
    } else {
        return -1;
    }
    *read = used;
    return 0;
}

VNode* procLookup(VNode* node, const char* name) {
    const Kind kind = kindOf(node);
    if (kind == KRoot) {
        for (const Name& n : kRootNames) {
            if (same(name, n.name)) return makeNode(node, n.kind, 0);
        }
        uint32_t pid = 0;
        for (const char* c = name; *c; ++c) {
            if (*c < '0' || *c > '9' || pid > 100000000) return nullptr;
            pid = pid * 10 + static_cast<uint32_t>(*c - '0');
        }
        return processOf(pid) ? makeNode(node, KPidDir, pid) : nullptr;
    }
    if (kind == KNetDir) {
        for (const Name& n : kNetNames) {
            if (same(name, n.name)) return makeNode(node, n.kind, 0);
        }
        return nullptr;
    }
    if (kind == KPidDir && processOf(pidOf(node))) {
        for (const Name& n : kPidNames) {
            if (same(name, n.name)) return makeNode(node, n.kind, pidOf(node));
        }
    }
    return nullptr;
}

int64_t procReadlink(VNode* node, char* buffer, uint64_t size) {
    Text t;
    const Kind kind = kindOf(node);
    if (kind == KSelf) {
        Process* me = Scheduler::get().getCurrentProcess();
        if (!me) return -1;
        t.n(me->getGroupPID());
    } else {
        Process* p = processOf(pidOf(node));
        if (!p) return -1;
        t.s(kind == KPidExe ? (p->getExePath()[0] ? p->getExePath() : p->getName()) : p->getCwd());
    }
    const uint64_t n = t.len < size ? t.len : size;
    memcpy(buffer, t.buf, n);
    return static_cast<int64_t>(n);
}

}  // namespace

ProcFS::ProcFS() : FileSystem("proc"), root_(this, inodeOf(KRoot, 0), FileType::Directory) {
    gOps.open = procOpen;
    gOps.close = procClose;
    gOps.read = procRead;
    gOps.stat = procStat;
    gOps.readdir = procReaddir;
    gOps.lookup = procLookup;
    gOps.readlink = procReadlink;
    gOps.statfs = procStatfs;
    root_.ops = &gOps;
}

int ProcFS::mount(const char*) { return 0; }

void ProcFS::releaseNode(VNode* node) {
    if (node && node != &root_) delete node;
}

// /sys/devices/system/cpu: the CPUs, where runtimes count them (online,
// possible, present, cpuN/topology).
void publishCpuSysfs() {
    VFS& vfs = VFS::get();
    const char* dirs[] = { "/sys/devices", "/sys/devices/system", "/sys/devices/system/cpu" };
    for (const char* d : dirs) vfs.mkdir(d, 0755);
    const uint32_t cpus = cpuCount();
    Text range;
    range.s("0");
    if (cpus > 1) range.s("-").n(cpus - 1);
    range.s("\n");
    auto write = [&](const char* path, const char* text, uint64_t bytes) {
        FileDescriptor* fd = nullptr;
        if (vfs.open(path, 0100 | 0x1, &fd, 0444) != 0 || !fd) return;   // O_CREAT | O_WRONLY
        vfs.write(fd, text, bytes);
        vfs.close(fd);
    };
    const char* names[] = { "online", "possible", "present" };
    for (const char* name : names) {
        Text path;
        path.s("/sys/devices/system/cpu/").s(name).ch('\0');
        write(path.buf, range.buf, range.len);
    }
    for (uint32_t i = 0; i < cpus; ++i) {
        Text dir;
        dir.s("/sys/devices/system/cpu/cpu").n(i);
        dir.ch('\0');
        vfs.mkdir(dir.buf, 0755);
        Text topo;
        topo.s(dir.buf).s("/topology").ch('\0');
        vfs.mkdir(topo.buf, 0755);
        Text value;
        value.n(i).s("\n");
        Text path;
        path.s(topo.buf).s("/core_id").ch('\0');
        write(path.buf, value.buf, value.len);
        Text pkg;
        pkg.s(topo.buf).s("/physical_package_id").ch('\0');
        write(pkg.buf, "0\n", 2);
        Text online;
        online.s(dir.buf).s("/online").ch('\0');
        write(online.buf, "1\n", 2);
    }
}
