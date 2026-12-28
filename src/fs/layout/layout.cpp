#include <fs/layout/layout.hpp>

#include <common/string.hpp>
#include <cpu/cereal/cereal.hpp>
#include <fs/initrd/initrd.hpp>
#include <fs/procfs/procfs.hpp>
#include <fs/vfs/vfs.hpp>

namespace {

bool exists(const char* path) {
    FileStats stats = {};
    return VFS::get().lstat(path, &stats) == 0;
}

void log(const char* a, const char* b = "", const char* c = "") {
    char line[256];
    size_t n = 0;
    const char* parts[3] = {a, b, c};
    for (const char* part : parts) {
        for (const char* p = part; *p && n + 2 < sizeof(line); ++p) line[n++] = *p;
    }
    line[n++] = '\n';
    line[n] = '\0';
    Cereal::get().write(line);
}

void join(char* out, size_t size, const char* a, const char* b, const char* c = "") {
    size_t n = 0;
    const char* parts[3] = {a, b, c};
    for (const char* part : parts) {
        for (const char* p = part; *p && n + 1 < size; ++p) out[n++] = *p;
    }
    out[n] = '\0';
}

// Old name -> new one. `always`: even when something is at the old name.
struct Moved {
    const char* from;
    const char* to;
    bool always;
};
constexpr Moved kMoved[] = {
    {"/mnt", "/XTDrives", true},
    {"/lib/drivers", "/System/Drivers", false},
    {"/bin/icons", "/System/Assets/icons", false},
    {"/bin/cursors", "/System/Assets/cursors", false},
    {"/bin/backgrounds", "/System/Assets/backgrounds", false},
    {"/bin/images", "/System/Assets/images", false},
    {"/bin/terminal", "/Apps/Terminal/terminal.app", false},
    {"/bin/file-browser", "/Apps/Files/files.app", false},
    {"/bin/background-switcher", "/Apps/Wallpapers/wallpapers.app", false},
    {"/bin/cube", "/Apps/Cube/cube.app", false},
    {"/bin/notepad", "/Apps/Notepad/notepad.app", false},
    {"/bin/netsurf", "/Apps/NetSurf/netsurf.app", false},
    {"/opt/ladybird", "/Apps/Ladybird/stuff", false},
    // Not a moved path: scripts everywhere start with "#!/usr/bin/env NAME"
    // (every npm package's command), and env is in /bin.
    {"/usr/bin/env", "/bin/env", false},
    // The time zones where libcs, ICU and Python look for them
    // (tools/gen-zoneinfo.sh); /etc/localtime, settings-manager's link, names one.
    {"/usr/share/zoneinfo", "/System/Assets/zoneinfo", false},
};

int gAliases = 0;

void alias(const char* from, const char* to, bool always) {
    if (!always && exists(from)) {
        return;   // an installed system's own copy, until instant-install --update moves it
    }
    if (VFS::get().addAlias(from, to)) {
        gAliases++;
    }
}

}  // namespace

void Layout::mountSystemTrees(void* initrd, size_t initrdSize, bool installedRoot) {
    VFS& vfs = VFS::get();
    if (!installedRoot || !exists("/System")) {
        static InitrdFS systemFs(initrd, initrdSize, "System");
        if (vfs.mount(&systemFs, "/System") == 0) {
            log("[layout] /System from the initrd", installedRoot ? " (the installed system has none yet)" : "");
        }
    }

    if (!exists("/Apps")) {
        vfs.mount(VFS::newMountDirectory(), "/Apps", true);
    }
    static InitrdFS appsFs(initrd, initrdSize, "Apps");
    // Every bundle in the image (there were 16 at most: the 17th and later,
    // NetSurf among them, went missing).
    constexpr int kMaxBundles = 48;
    static char bundles[kMaxBundles][64];
    const int count = appsFs.childDirectories("Apps", bundles, kMaxBundles);
    int mounted = 0;
    for (int i = 0; i < count; i++) {
        char at[96];
        join(at, sizeof(at), "/Apps/", bundles[i]);
        if (installedRoot && exists(at)) {
            continue;   // installed: the disk's own bundle
        }
        char prefix[64];
        join(prefix, sizeof(prefix), "Apps/", bundles[i]);
        InitrdFS* bundle = new InitrdFS(initrd, initrdSize, prefix);
        if (bundle && vfs.mount(bundle, at) == 0) {
            mounted++;
        }
    }
    if (mounted > 0) {
        char number[8] = {};
        number[0] = static_cast<char>('0' + mounted / 10 % 10);
        number[1] = static_cast<char>('0' + mounted % 10);
        log("[layout] app bundles from the initrd: ", mounted >= 10 ? number : number + 1);
    }

    if (!exists("/Users")) {
        // The home folders (/Users/<name>, cpu/user/user.cpp): made on a root
        // disk we may write; else (the live image) an empty listing.
        FileSystem* rootFs = vfs.rootFileSystem();
        if (!(rootFs && !rootFs->isReadOnly() && vfs.mkdir("/Users", 0755) == 0)) {
            vfs.mount(VFS::newMountDirectory(), "/Users", true);
        }
    }

    // /proc (fs/procfs): what Linux programs read there (cpuinfo, meminfo,
    // mounts, self ...), over whatever an installed disk has at /proc.
    // Chromium's GPU process stops at start when open("/proc") fails
    // (sandbox_linux.cc's proc_fd check, even without the sandbox).
    if (vfs.mount(new ProcFS, "/proc", true, "proc") != 0 && !exists("/proc")) {
        vfs.mount(VFS::newMountDirectory(), "/proc", true);
    }
}

void Layout::addCompatibilityAliases() {
    for (const Moved& moved : kMoved) {
        alias(moved.from, moved.to, moved.always);
    }
    // The fonts were /bin/NAME.ttf.
    static DirEntry fonts[32];
    uint64_t found = 0;
    if (VFS::get().readdir("/System/Assets/fonts", fonts, 32, &found) == 0) {
        for (uint64_t i = 0; i < found; i++) {
            if (fonts[i].type != FileType::Regular) continue;
            char from[96];
            char to[128];
            join(from, sizeof(from), "/bin/", fonts[i].name);
            join(to, sizeof(to), "/System/Assets/fonts/", fonts[i].name);
            alias(from, to, false);
        }
    }
    char number[8] = {};
    number[0] = static_cast<char>('0' + gAliases / 10 % 10);
    number[1] = static_cast<char>('0' + gAliases % 10);
    log("[layout] old paths kept as aliases: ", gAliases >= 10 ? number : number + 1,
        " (/mnt, /lib/drivers, /bin/icons, /bin/<app>, /opt/ladybird, ...)");
}
