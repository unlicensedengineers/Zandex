#include <fs/vfs/vfs.hpp>
#include <fs/file_locks.hpp>
#include <fs/inotify.hpp>
#include <abi/abi.hpp>
#include <common/string.hpp>
#include <graphics/console.hpp>
#include <memory/heap.hpp>
#include <fs/storage/storage_lock.hpp>
#include <memory/file_cache.hpp>

namespace {
constexpr int kOpenCreate = 0100;
constexpr int kOpenExclusive = 0200;
constexpr int kOpenTruncate = 01000;
constexpr int kOpenAppend = 02000;
constexpr int kOpenNoFollow = 0400000;
constexpr int kOpenAccessModeMask = 0x3;
constexpr int kOpenWriteOnly = 0x1;
constexpr int kOpenReadWrite = 0x2;
constexpr int kMaxSymlinkDepth = 40;
constexpr int kErrNoEntry = 2;
constexpr int kErrLoop = 40;
constexpr int kErrExists = 17;      // EEXIST (VFS::open returns -kErrExists)

// Releases a node the VFS got from a filesystem when it goes out of scope.
// ext4 makes a fresh VNode for every lookup; before this nothing freed them,
// and a P7.1 build leaked ~58 KB of kernel heap per exec until it ran out.
struct NodeRef {
    VNode* node;
    explicit NodeRef(VNode* n) : node(n) {}
    ~NodeRef() { VFS::releaseNode(node); }
    NodeRef(const NodeRef&) = delete;
    NodeRef& operator=(const NodeRef&) = delete;
};
constexpr int kErrCrossDevice = 18;  // EXDEV
constexpr int kErrNoSys = 38;        // ENOSYS
constexpr int kErrReadOnly = 30;     // EROFS

// Every write path checks the file system it would change: a read-only mount
// (another system's partition) must never see a write, whatever the driver
// would do with it.
bool onReadOnlyFs(VNode* node) {
    return node && node->getFS() && node->getFS()->isReadOnly();
}

// ---- inotify: what is reported, and by whom it is named ----

uint32_t dirFlag(VNode* node) {
    return node->getType() == FileType::Directory ? static_cast<uint32_t>(Inotify::IsDir) : 0;
}

// Something happened to a file: its own watches hear it, and its directory's
// with the entry's name.
void report(VNode* node, FileSystem* dirFS, uint64_t dirInode, const char* name, uint32_t events) {
    if (!Inotify::wants(events) || !node || !node->getFS()) return;
    events |= dirFlag(node);
    if (dirFS && name) Inotify::post(dirFS, dirInode, events, name);
    Inotify::post(node->getFS(), node->getInode(), events);
}

void report(FileDescriptor* fd, uint32_t events) {
    if (Inotify::wants(events)) report(fd->getNode(), fd->dirFS, fd->dirInode, fd->entryName, events);
}

void report(VNode* node, const PathPlace& place, uint32_t events) {
    report(node, place.fs, place.inode, place.name, events);
}

void reportEntry(VNode* directory, const char* name, uint32_t events, uint32_t cookie = 0) {
    Inotify::post(directory->getFS(), directory->getInode(), events, name, cookie);
}

// A directory's entry as it was before it is renamed, replaced or removed;
// only looked up while something is watched.
struct EntryBefore {
    FileSystem* fs = nullptr;
    uint64_t inode = 0;
    uint32_t links = 0;
    bool directory = false;

    EntryBefore(VNode* parent, const char* name) {
        if (!Inotify::wants(~0u) || !parent->ops || !parent->ops->lookup) return;
        NodeRef node(parent->ops->lookup(parent, name));
        if (!node.node) return;
        FileStats stats {};
        if (node.node->ops && node.node->ops->stat && node.node->ops->stat(node.node, &stats) == 0) links = stats.links;
        fs = node.node->getFS();
        inode = node.node->getInode();
        directory = node.node->getType() == FileType::Directory;
    }
    uint32_t flag() const { return directory ? static_cast<uint32_t>(Inotify::IsDir) : 0; }
    // This name of it went.
    void unlinked() const {
        if (!fs) return;
        if (!directory) Inotify::post(fs, inode, Inotify::Attrib);
        if (directory || links <= 1) Inotify::gone(fs, inode);
    }
};

bool pathIsRoot(const char* path) {
    return path && path[0] == '/' && path[1] == '\0';
}

uint64_t pathLength(const char* path) {
    uint64_t len = 0;
    while (path && path[len]) len++;
    return len;
}

bool copyPath(char* dest, const char* src) {
    uint64_t i = 0;
    while (src && src[i] && i < 255) {
        dest[i] = src[i];
        i++;
    }
    if (src && src[i]) return false;
    dest[i] = '\0';
    return true;
}

bool appendPath(char* dest, const char* suffix) {
    uint64_t len = pathLength(dest);
    uint64_t i = 0;
    while (suffix && suffix[i]) {
        if (len >= 255) return false;
        dest[len++] = suffix[i++];
    }
    dest[len] = '\0';
    return true;
}

}

VFS vfsInstance;

VFS& VFS::get() {
    return vfsInstance;
}

void VFS::initialize() {
    if (initialized) return;
    
    rootFS = nullptr;
    initialized = true;
}

VNode::VNode(FileSystem* fs, uint64_t inode, FileType type) 
    : fs(fs), inode(inode), type(type), data(nullptr), refCount(1), ops(nullptr) {
}

VNode::~VNode() {
}

FileSystem::FileSystem(const char* name) {
    // NUL-terminated: a file system made with new (the other partitions'
    // mounts) does not start out zeroed as the static ones do.
    int i = 0;
    for (; i < 63 && name[i]; i++) {
        this->name[i] = name[i];
    }
    this->name[i] = '\0';
}

FileSystem::~FileSystem() {
}

FileDescriptor::FileDescriptor(VNode* node, int flags, const char* fdPath) 
    : node(node), flags(flags), offset(0), refCount(1) {
    if (node) {
        node->refCount++;
    }
    // Record the (absolute, canonical) open path so the fd->path syscall can
    // support the *at family and fchdir. Callers with no path (pipes/sockets)
    // leave it empty.
    size_t i = 0;
    if (fdPath) {
        for (; fdPath[i] != '\0' && i + 1 < sizeof(path); ++i) {
            path[i] = fdPath[i];
        }
    }
    path[i] = '\0';
}

void FileDescriptor::setPlace(const PathPlace& place) {
    if (!place.fs) return;
    uint64_t start = 0;
    for (uint64_t i = 0; path[i]; ++i) {
        if (path[i] == '/') start = i + 1;
    }
    uint64_t length = 0;
    while (place.name[length]) length++;
    if (memcmp(path + start, place.name, length + 1) == 0) {
        entryName = path + start;
    } else {
        auto* copy = static_cast<char*>(kmalloc(length + 1));
        if (!copy) return;
        memcpy(copy, place.name, length + 1);
        entryName = copy;
    }
    dirFS = place.fs;
    dirInode = place.inode;
}

FileDescriptor::~FileDescriptor() {
    if (entryName && (entryName < path || entryName >= path + sizeof(path))) {
        kfree(const_cast<char*>(entryName));
    }
    if (node) {
        node->refCount--;
        if (node->refCount == 0) {
            delete node;
        }
    }
}

namespace {
// Adds to a listing of directory `dir` the next component of every mount
// point below it that the listing does not have yet (as directories).
void addMountNames(VFS* vfs, const char* dir, DirEntry* entries, uint64_t count, uint64_t* used) {
    const uint64_t dirLen = pathLength(dir);
    vfs->forEachMount([&](const char* path, const char*) {
        uint64_t start = 0;
        if (dirLen == 1) {
            start = 1;   // "/"
        } else {
            for (uint64_t i = 0; i < dirLen; ++i) {
                if (path[i] != dir[i]) return;
            }
            if (path[dirLen] != '/') return;
            start = dirLen + 1;
        }
        const char* name = path + start;
        int length = 0;
        while (name[length] && name[length] != '/') length++;
        if (length <= 0 || length > 255) return;
        for (uint64_t i = 0; i < *used; ++i) {
            int j = 0;
            while (j < length && entries[i].name[j] == name[j]) j++;
            if (j == length && entries[i].name[j] == '\0') return;   // listed already
        }
        if (*used >= count) return;
        DirEntry& entry = entries[(*used)++];
        for (int j = 0; j < length; ++j) entry.name[j] = name[j];
        entry.name[length] = '\0';
        entry.inode = 0x7fff0000u + *used;
        entry.type = FileType::Directory;
    });
}

// What "/" is when no filesystem is mounted there (the ISO without a disk):
// a read-only directory listing the first component of each mount point, so
// /bin, /dev, /tmp ... show up under it. Paths below a mount never get here
// (findMount matches the mount first), so its lookup finds nothing.
class MountRootFS : public FileSystem {
public:
    MountRootFS() : FileSystem("mountroot"), root(this, 1, FileType::Directory) {
        ops.stat = rootStat;
        ops.readdir = rootReaddir;
        ops.lookup = rootLookup;
        root.ops = &ops;
    }
    int mount(const char*) override { return 0; }
    int unmount() override { return -1; }
    VNode* getRoot() override { return &root; }

private:
    static int rootStat(VNode*, FileStats* stats) {
        *stats = {};
        stats->type = FileType::Directory;
        stats->mode = 0040555;
        stats->inode = 1;
        stats->links = 2;
        return 0;
    }

    static VNode* rootLookup(VNode*, const char*) {
        return nullptr;
    }

    static void addEntry(DirEntry* entries, uint64_t count, uint64_t* used, const char* name, int length) {
        if (length <= 0 || length > 255) {
            return;
        }
        for (uint64_t i = 0; i < *used; ++i) {
            int j = 0;
            while (j < length && entries[i].name[j] == name[j]) j++;
            if (j == length && entries[i].name[j] == '\0') {
                return;   // two mounts under the same top-level name
            }
        }
        if (*used >= count) {
            return;
        }
        DirEntry& entry = entries[(*used)++];
        for (int j = 0; j < length; ++j) entry.name[j] = name[j];
        entry.name[length] = '\0';
        entry.inode = *used + 1;
        entry.type = FileType::Directory;
    }

    static int rootReaddir(VNode*, DirEntry* entries, uint64_t count, uint64_t* read) {
        uint64_t used = 0;
        addEntry(entries, count, &used, ".", 1);
        addEntry(entries, count, &used, "..", 2);
        VFS::get().forEachMount([&](const char* path, const char*) {
            const char* name = path[0] == '/' ? path + 1 : path;
            int length = 0;
            while (name[length] && name[length] != '/') length++;
            addEntry(entries, count, &used, name, length);
        });
        *read = used;
        return 0;
    }

    VNodeOps ops = {};
    VNode root;
};

// Function-local: the kernel does not run global constructors.
MountRootFS& mountRoot() {
    static MountRootFS fs;
    return fs;
}

// /mnt: a read-only directory of its own listing the mounts below it, so it
// exists without writing a directory to the root partition (an installed
// ext4 root, which has none) and nothing can be created beside the mounts.
class MountDirFS : public FileSystem {
public:
    MountDirFS() : FileSystem("mntdir"), root(this, 1, FileType::Directory) {
        ops.stat = dirStat;
        ops.readdir = dirReaddir;
        ops.lookup = dirLookup;
        ops.statfs = dirStatfs;
        root.ops = &ops;
        path[0] = '\0';
    }
    int mount(const char* at) override {
        copyPath(path, at);
        return 0;
    }
    int unmount() override { return -1; }
    VNode* getRoot() override { return &root; }

private:
    static MountDirFS* of(VNode* node) { return static_cast<MountDirFS*>(node->getFS()); }
    static int dirStat(VNode*, FileStats* stats) {
        *stats = {};
        stats->type = FileType::Directory;
        stats->mode = 0040555;
        stats->inode = 1;
        stats->links = 2;
        stats->dev = 0x6d6e74;
        return 0;
    }
    static int dirStatfs(VNode*, FsStats* stats) {
        *stats = {};
        stats->blockSize = 4096;
        stats->nameMax = 255;
        return 0;
    }
    static VNode* dirLookup(VNode*, const char*) { return nullptr; }   // the mounts match first
    static int dirReaddir(VNode* node, DirEntry* entries, uint64_t count, uint64_t* read) {
        uint64_t used = 0;
        const char* dots[2] = {".", ".."};
        for (int i = 0; i < 2 && used < count; ++i) {
            DirEntry& e = entries[used++];
            copyPath(e.name, dots[i]);
            e.inode = 1;
            e.type = FileType::Directory;
        }
        addMountNames(&VFS::get(), of(node)->path, entries, count, &used);
        *read = used;
        return 0;
    }

    VNodeOps ops = {};
    VNode root;
    char path[256];
};

// Mounts fs; a block-backed one is mounted under the storage lock and gets its
// VNode ops wrapped so that every later operation takes the lock too.
int mountFileSystem(FileSystem* fs, const char* path) {
    if (!fs->isBlockBacked()) {
        return fs->mount(path);
    }
    StorageLock::Section section;
    const int result = fs->mount(path);
    if (result == 0 && fs->getRoot()) {
        StorageLock::wrapOps(fs->getRoot()->ops);
    }
    return result;
}
} // namespace

FileSystem* VFS::mountDirectory() {
    static MountDirFS fs;
    fs.setReadOnly(true);
    return &fs;
}

FileSystem* VFS::newMountDirectory() {
    MountDirFS* fs = new MountDirFS;
    if (fs) fs->setReadOnly(true);
    return fs;
}

bool VFS::addAlias(const char* from, const char* to) {
    if (aliasCount >= kMaxAliases || !from || !to || from[0] != '/' || to[0] != '/' || pathIsRoot(from)) {
        return false;
    }
    Alias& alias = aliases[aliasCount];
    const uint64_t fromLength = pathLength(from);
    if (fromLength >= sizeof(alias.from) || pathLength(to) >= sizeof(alias.to)) {
        return false;
    }
    copyPath(alias.from, from);
    copyPath(alias.to, to);
    alias.fromLength = static_cast<int>(fromLength);
    aliasCount++;
    return true;
}

const char* VFS::dealias(const char* path, char* buffer) const {
    if (!path || path[0] != '/' || aliasCount == 0) return path;
    for (int a = 0; a < aliasCount; ++a) {
        const Alias& alias = aliases[a];
        const int n = alias.fromLength;
        int i = 0;
        while (i < n && path[i] == alias.from[i]) i++;
        if (i != n || (path[n] != '\0' && path[n] != '/')) continue;
        uint64_t length = 0;
        for (const char* c = alias.to; *c; ++c) buffer[length++] = *c;
        for (const char* c = path + n; *c; ++c) {
            if (length >= 255) return path;   // too long: the old name as it is
            buffer[length++] = *c;
        }
        buffer[length] = '\0';
        return buffer;
    }
    return path;
}

bool VFS::isReadOnly(FileDescriptor* fd) {
    return fd && onReadOnlyFs(fd->getNode());
}

bool VFS::isReadOnly(const char* path, bool entryInParent) {
    if (!initialized || !path || path[0] != '/') return false;
    if (!entryInParent) {
        VNode* node = resolvePath(path, nullptr);
        if (node) {
            const bool ro = onReadOnlyFs(node);
            releaseNode(node);
            return ro;
        }
    }
    if (pathIsRoot(path)) return rootFS && rootFS->isReadOnly();
    char parent[256];
    char name[256];
    splitPath(path, parent, name);
    VNode* parentNode = resolvePath(parent, nullptr);
    const bool ro = onReadOnlyFs(parentNode);
    releaseNode(parentNode);
    return ro;
}

int VFS::mount(FileSystem* fs, const char* path, bool readOnly, const char* source) {
    if (!initialized || !fs) return -1;
    if (readOnly) {
        fs->setReadOnly(true);   // before mount(): the driver must not write while mounting
    }

    if (path[0] == '/' && path[1] == '\0') {
        int result = mountFileSystem(fs, path);
        if (result == 0) {
            rootFS = fs;
        }
        return result;
    }
    
    MountPoint* mp = (MountPoint*)kmalloc(sizeof(MountPoint));
    if (!mp) return -1;
    
    int i = 0;
    while (path[i] && i < 255) {
        mp->path[i] = path[i];
        i++;
    }
    mp->path[i] = '\0';
    i = 0;
    while (source && source[i] && i < static_cast<int>(sizeof(mp->source)) - 1) {
        mp->source[i] = source[i];
        i++;
    }
    mp->source[i] = '\0';
    int result = mountFileSystem(fs, path);
    if (result != 0) {
        kfree(mp);
        return result;
    }

    mp->fs = fs;
    mp->next = mountPoints;
    mountPoints = mp;

    return 0;
}

int VFS::attach(FileSystem* fs, const char* path, const char* source) {
    if (!initialized || !fs || !path || path[0] != '/' || pathIsRoot(path)) return -1;
    MountPoint* mp = (MountPoint*)kmalloc(sizeof(MountPoint));
    if (!mp) return -1;
    if (!copyPath(mp->path, path)) {
        kfree(mp);
        return -1;
    }
    int i = 0;
    while (source && source[i] && i < static_cast<int>(sizeof(mp->source)) - 1) {
        mp->source[i] = source[i];
        i++;
    }
    mp->source[i] = '\0';
    if (fs->isBlockBacked() && fs->getRoot()) {
        StorageLock::Section section;
        StorageLock::wrapOps(fs->getRoot()->ops);
    }
    mp->fs = fs;
    mp->next = mountPoints;
    mountPoints = mp;
    return 0;
}

int VFS::detach(const char* path) {
    if (!path || pathIsRoot(path)) return -1;
    for (MountPoint** link = &mountPoints; *link; link = &(*link)->next) {
        MountPoint* mp = *link;
        int i = 0;
        while (mp->path[i] && mp->path[i] == path[i]) i++;
        if (mp->path[i] == '\0' && path[i] == '\0') {
            *link = mp->next;
            Inotify::unmounted(mp->fs);
            kfree(mp);
            return 0;
        }
    }
    return -1;
}

bool VFS::isMountPoint(const char* path) {
    for (MountPoint* mp = mountPoints; mp; mp = mp->next) {
        int i = 0;
        while (mp->path[i] && mp->path[i] == path[i]) i++;
        if (mp->path[i] == '\0' && path[i] == '\0') return true;
    }
    return false;
}

int VFS::unmount(const char* path) {
    if (!initialized || !rootFS) return -1;
    
    if (path[0] == '/' && path[1] == '\0') {
        int result = rootFS->unmount();
        if (result == 0) {
            rootFS = nullptr;
        }
        return result;
    }
    
    return -1;
}

void VFS::splitPath(const char* path, char* parent, char* name) {
    int len = 0;
    while (path[len]) len++;
    
    int lastSlash = -1;
    for (int i = len - 1; i >= 0; i--) {
        if (path[i] == '/') {
            lastSlash = i;
            break;
        }
    }
    
    if (lastSlash == -1) {
        parent[0] = '.';
        parent[1] = '\0';
        for (int i = 0; i <= len; i++) {
            name[i] = path[i];
        }
    } else if (lastSlash == 0) {
        parent[0] = '/';
        parent[1] = '\0';
        for (int i = 0; i < len - 1; i++) {
            name[i] = path[i + 1];
        }
        name[len - 1] = '\0';
    } else {
        for (int i = 0; i < lastSlash; i++) {
            parent[i] = path[i];
        }
        parent[lastSlash] = '\0';
        
        for (int i = lastSlash + 1; i <= len; i++) {
            name[i - lastSlash - 1] = path[i];
        }
    }
}

FileSystem* VFS::findMount(const char* path, char* relativePath) {
    MountPoint* mp = mountPoints;
    MountPoint* bestMatch = nullptr;
    int bestLen = 0;
    
    while (mp) {
        int len = 0;
        while (mp->path[len]) len++;
        
        bool match = true;
        for (int i = 0; i < len; i++) {
            if (path[i] != mp->path[i]) {
                match = false;
                break;
            }
        }
        
        if (match && (path[len] == '/' || path[len] == '\0') && len > bestLen) {
            bestMatch = mp;
            bestLen = len;
        }
        
        mp = mp->next;
    }
    
    if (bestMatch) {
        int i = 0;
        if (path[bestLen] == '/') {
            while (path[bestLen + i]) {
                relativePath[i] = path[bestLen + i];
                i++;
            }
        } else {
            relativePath[0] = '/';
            i = 1;
        }
        relativePath[i] = '\0';
        return bestMatch->fs;
    }
    
    int i = 0;
    while (path[i]) {
        relativePath[i] = path[i];
        i++;
    }
    relativePath[i] = '\0';
    return rootFS ? rootFS : &mountRoot();
}

VNode* VFS::resolvePath(const char* path, char* lastComponent, bool followFinal, int symlinkDepth,
                        PathPlace* place) {
    if (symlinkDepth == 0) setLastError(0);
    // A symlink restarts the walk here with its target rather than recursing:
    // each level held ~1.5 KiB of path buffers, so a loop of links overflowed
    // the 16 KiB kernel stack (into the heap block below it) long before
    // kMaxSymlinkDepth.
    char walk[256];
restart:
    if (place) place->fs = nullptr;
    if (!initialized) {
        setLastError(kErrNoEntry);
        return nullptr;
    }
    if (symlinkDepth > kMaxSymlinkDepth) {
        setLastError(kErrLoop);
        return nullptr;
    }
    
    if (!path || path[0] != '/') {
        setLastError(kErrNoEntry);
        return nullptr;
    }
    char dealiased[256];
    path = dealias(path, dealiased);
    
    char relativePath[256];
    FileSystem* fs = findMount(path, relativePath);
    if (!fs) {
        setLastError(kErrNoEntry);
        return nullptr;
    }
    
    VNode* current = fs->getRoot();
    if (!current) {
        setLastError(kErrNoEntry);
        return nullptr;
    }
    
    if (relativePath[1] == '\0') {
        if (lastComponent) lastComponent[0] = '\0';
        return current;
    }
    
    char pathCopy[256];
    int i = 0;
    while (relativePath[i] && i < 255) {
        pathCopy[i] = relativePath[i];
        i++;
    }
    pathCopy[i] = '\0';
    
    char* token = pathCopy + 1;
    char* next = nullptr;
    
    while (token && *token) {
        next = token;
        while (*next && *next != '/') next++;
        
        bool isLast = (*next == '\0');
        if (!isLast) {
            *next = '\0';
            next++;
        }
        
        if (isLast && lastComponent) {
            i = 0;
            while (token[i]) {
                lastComponent[i] = token[i];
                i++;
            }
            lastComponent[i] = '\0';
            return current;
        }
        
        if (!current->ops || !current->ops->lookup) {
            releaseNode(current);
            setLastError(kErrNoEntry);
            return nullptr;
        }

        if (isLast && place) {
            place->fs = current->getFS();
            place->inode = current->getInode();
            copyPath(place->name, token);
        }
        VNode* child = current->ops->lookup(current, token);
        releaseNode(current);   // each component is the previous lookup's node
        current = nullptr;
        if (!child) {
            setLastError(kErrNoEntry);
            return nullptr;
        }
        NodeRef childRef(child);   // released unless it becomes `current`

        if (child->getType() == FileType::Symlink && (followFinal || !isLast)) {
            if (!child->ops || !child->ops->readlink) {
                setLastError(kErrNoEntry);
                return nullptr;
            }
            char target[256];
            int64_t targetLen = child->ops->readlink(child, target, sizeof(target) - 1);
            if (targetLen < 0 || targetLen >= 256) {
                setLastError(kErrNoEntry);
                return nullptr;
            }
            target[targetLen] = '\0';

            char resolved[256];
            if (target[0] == '/') {
                // A Linux program's absolute links point into its own tree.
                char linuxTarget[256];
                if (Abi::linuxPathsActive() && Abi::linuxHostPath(target, linuxTarget, sizeof(linuxTarget))) {
                    if (!copyPath(target, linuxTarget)) {
                        setLastError(kErrNoEntry);
                        return nullptr;
                    }
                }
                if (!copyPath(resolved, target)) {
                    setLastError(kErrNoEntry);
                    return nullptr;
                }
            } else {
                char parent[256];
                // The link's directory: the path up to this component. (Taken
                // from the path's end before, which is right only for the last
                // component: /proc/self/status looked for /proc/self/st/123.)
                // relativePath is the path's tail below the mount.
                uint64_t end = pathLength(path) - pathLength(relativePath) + static_cast<uint64_t>(token - pathCopy);
                if (end > 0 && path[end - 1] == '/') end--;
                if (end == 0) {
                    parent[0] = '/';
                    parent[1] = '\0';
                } else {
                    for (uint64_t c = 0; c < end && c < 255; ++c) parent[c] = path[c];
                    parent[end < 255 ? end : 255] = '\0';
                }
                if (!copyPath(resolved, parent)) {
                    setLastError(kErrNoEntry);
                    return nullptr;
                }
                if (!pathIsRoot(resolved) && !appendPath(resolved, "/")) {
                    setLastError(kErrNoEntry);
                    return nullptr;
                }
                if (!appendPath(resolved, target)) {
                    setLastError(kErrNoEntry);
                    return nullptr;
                }
            }
            if (!isLast) {
                if (!pathIsRoot(resolved) && !appendPath(resolved, "/")) {
                    setLastError(kErrNoEntry);
                    return nullptr;
                }
                if (!appendPath(resolved, next)) {
                    setLastError(kErrNoEntry);
                    return nullptr;
                }
            }
            if (!copyPath(walk, resolved)) {
                setLastError(kErrNoEntry);
                return nullptr;
            }
            path = walk;
            symlinkDepth++;
            goto restart;
        }

        current = child;
        childRef.node = nullptr;
        token = next;
    }
    
    if (lastComponent) lastComponent[0] = '\0';
    return current;
}

int VFS::open(const char* path, int flags, FileDescriptor** fd, uint32_t mode) {
    if (!initialized || !fd) return -1;
    
    PathPlace place;
    bool created = false;
    VNode* node = resolvePath(path, nullptr, (flags & kOpenNoFollow) == 0, 0, &place);
    if (!node) {
        if ((flags & kOpenCreate) == 0) return -1;

        char parent[256];
        char name[256];
        splitPath(path, parent, name);
        if (name[0] == '\0' || pathIsRoot(path)) return -1;

        VNode* parentNode = resolvePath(parent, nullptr);
        NodeRef parentRef(parentNode);
        if (onReadOnlyFs(parentNode)) { setLastError(kErrReadOnly); return -kErrReadOnly; }
        if (!parentNode || !parentNode->ops || !parentNode->ops->create) return -1;

        if (parentNode->ops->create(parentNode, name, mode, &node) != 0 || !node) {
            releaseNode(node);
            // The lookup above and the create run in separate storage-lock
            // sections, so another CPU may have created the name in between
            // (15 parallel gcc's whose mkstemps picked the same name). Report
            // EEXIST then, so mkstemps tries another name, or open that file
            // when O_EXCL is not set, as POSIX's O_CREAT does.
            node = resolvePath(path, nullptr, (flags & kOpenNoFollow) == 0, 0, &place);
            if (!node) return -1;
            if ((flags & kOpenExclusive) != 0) { releaseNode(node); return -kErrExists; }
        } else {
            created = true;
            place.fs = parentNode->getFS();
            place.inode = parentNode->getInode();
            copyPath(place.name, name);
            reportEntry(parentNode, name, Inotify::Create);
        }
    } else if ((flags & (kOpenCreate | kOpenExclusive)) == (kOpenCreate | kOpenExclusive)) {
        releaseNode(node);
        return -kErrExists;
    }
    if (onReadOnlyFs(node) &&
        ((flags & kOpenAccessModeMask) != 0 || (flags & kOpenTruncate) != 0)) {
        releaseNode(node);
        setLastError(kErrReadOnly);
        return -kErrReadOnly;
    }

    if (node->ops && node->ops->open) {
        int result = node->ops->open(node, flags);
        if (result != 0) { releaseNode(node); return result; }
    }

    if ((flags & kOpenTruncate) && node->getType() == FileType::Regular) {
        if (!node->ops || !node->ops->truncate || node->ops->truncate(node, 0) != 0) {
            releaseNode(node);
            return -1;
        }
    }

    *fd = new FileDescriptor(node, flags, path);   // released at the last close
    if (*fd) {
        (*fd)->setPlace(place);
        if ((flags & kOpenTruncate) && !created && node->getType() == FileType::Regular) report(*fd, Inotify::Modify);
        report(*fd, Inotify::Open);
    }
    return 0;
}

void VFS::releaseNode(VNode* node) {
    if (node && node->getFS()) {
        node->getFS()->releaseNode(node);
    }
}

void VFS::retain(FileDescriptor* fd) {
    if (fd) {
        fd->retain();
    }
}

int VFS::close(FileDescriptor* fd) {
    if (!initialized || !fd) return -1;

    if (!fd->release()) {
        return 0;
    }
    
    FileLocks::descriptorFreed(fd);
    report(fd, (fd->getFlags() & kOpenAccessModeMask) ? Inotify::CloseWrite : Inotify::CloseNoWrite);
    VNode* node = fd->getNode();
    // Read the owner first: a pipe or pty node's close deletes the node.
    FileSystem* owner = node ? node->getFS() : nullptr;
    if (node && node->ops && node->ops->close) {
        node->ops->close(node);
    }

    delete fd;
    if (owner) {
        owner->releaseNode(node);   // the node VFS::open put in the descriptor
    }
    return 0;
}

int64_t VFS::read(FileDescriptor* fd, void* buffer, uint64_t size, int64_t at) {
    if (!initialized || !fd || !buffer) {
        Console::get().drawText("[VFS] read invalid args initialized=");
        Console::get().drawNumber(initialized ? 1 : 0);
        Console::get().drawText(" fd=");
        Console::get().drawHex(reinterpret_cast<uint64_t>(fd));
        Console::get().drawText(" buffer=");
        Console::get().drawHex(reinterpret_cast<uint64_t>(buffer));
        Console::get().drawText(" size=");
        Console::get().drawNumber(static_cast<int64_t>(size));
        Console::get().drawText("\n");
        return -1;
    }

    if ((fd->getFlags() & kOpenAccessModeMask) == kOpenWriteOnly) {
        return -1;
    }
    
    VNode* node = fd->getNode();
    if (!node || !node->ops || !node->ops->read) {
        Console::get().drawText("[VFS] read missing op node=");
        Console::get().drawHex(reinterpret_cast<uint64_t>(node));
        Console::get().drawText(" ops=");
        Console::get().drawHex(node ? reinterpret_cast<uint64_t>(node->ops) : 0);
        Console::get().drawText(" read=");
        Console::get().drawHex((node && node->ops) ? reinterpret_cast<uint64_t>(node->ops->read) : 0);
        Console::get().drawText(" type=");
        Console::get().drawNumber(node ? static_cast<int64_t>(node->getType()) : -1);
        Console::get().drawText(" inode=");
        Console::get().drawNumber(node ? static_cast<int64_t>(node->getInode()) : -1);
        Console::get().drawText("\n");
        return -1;
    }
    
    const uint64_t offset = at >= 0 ? static_cast<uint64_t>(at) : fd->getOffset();
    // Files on a disk are read through the page cache (memory/file_cache.hpp):
    // a page read once, by read() or a mapping, is not read from the disk
    // again, and a miss reads 512 KiB around it. What it cannot serve (no
    // memory) is read directly.
    bool whole = false;
    int64_t result = FileCache::read(node, buffer, size, offset, &whole);
    if (result < 0) {
        result = node->ops->read(node, buffer, size, offset);
    } else if (!whole) {
        const int64_t more = node->ops->read(node, static_cast<uint8_t*>(buffer) + result, size - result,
                                             offset + static_cast<uint64_t>(result));
        if (more > 0) result += more;
    }
    // (A pipe, eventfd or inotify with nothing to read right now is no failure.)
    if (result < 0 && node->getType() != FileType::Pipe && node->getFS()) {
        Console::get().drawText("[VFS] read op failed fs=");
        Console::get().drawText(node->getFS() ? node->getFS()->getName() : "<null>");
        Console::get().drawText(" type=");
        Console::get().drawNumber(static_cast<int64_t>(node->getType()));
        Console::get().drawText(" inode=");
        Console::get().drawNumber(static_cast<int64_t>(node->getInode()));
        Console::get().drawText(" offset=");
        Console::get().drawNumber(static_cast<int64_t>(fd->getOffset()));
        Console::get().drawText(" size=");
        Console::get().drawNumber(static_cast<int64_t>(size));
        Console::get().drawText("\n");
    }
    if (result > 0 && at < 0) {
        fd->setOffset(fd->getOffset() + result);
    }
    if (result > 0) report(fd, Inotify::Access);
    
    return result;
}

int64_t VFS::write(FileDescriptor* fd, const void* buffer, uint64_t size, int64_t at) {
    if (!initialized || !fd || !buffer) return -1;

    const int accessMode = fd->getFlags() & kOpenAccessModeMask;
    if (accessMode != kOpenWriteOnly && accessMode != kOpenReadWrite) return -1;
    
    VNode* node = fd->getNode();
    if (!node || !node->ops || !node->ops->write) return -1;
    if (onReadOnlyFs(node)) return -kErrReadOnly;

    if ((fd->getFlags() & kOpenAppend) && node->getType() == FileType::Regular) {
        FileStats stats {};
        if (!node->ops->stat || node->ops->stat(node, &stats) != 0) {
            return -1;
        }
        // pwrite on an O_APPEND file appends too, as on Linux.
        if (at >= 0) {
            at = static_cast<int64_t>(stats.size);
        } else {
            fd->setOffset(stats.size);
        }
    }
    
    const uint64_t offset = at >= 0 ? static_cast<uint64_t>(at) : fd->getOffset();
    int64_t result = node->ops->write(node, buffer, size, offset);
    if (result > 0 && at < 0) {
        fd->setOffset(fd->getOffset() + result);
    }
    if (result > 0) report(fd, Inotify::Modify);
    
    return result;
}

int64_t VFS::seek(FileDescriptor* fd, int64_t offset, SeekMode mode) {
    if (!initialized || !fd) return -1;
    
    VNode* node = fd->getNode();
    if (!node) return -1;

    // TTYs/char devices and pipes are not seekable. Returning a negative value
    // makes sys_seek() report ESPIPE, which is what mlibc relies on to classify
    // the stream as pipe-like (and thus pick line/no buffering for a tty).
    if (node->getType() == FileType::CharDevice || node->getType() == FileType::Pipe) {
        return -1;
    }
    
    FileStats stats;
    if (node->ops && node->ops->stat) {
        if (node->ops->stat(node, &stats) != 0) {
            return -1;
        }
    } else {
        return -1;
    }
    
    int64_t newOffset = 0;
    
    switch (mode) {
        case SeekMode::Set:
            newOffset = offset;
            break;
        case SeekMode::Current:
            newOffset = fd->getOffset() + offset;
            break;
        case SeekMode::End:
            newOffset = stats.size + offset;
            break;
    }
    
    if (newOffset < 0) return -1;
    
    fd->setOffset(newOffset);
    return newOffset;
}

int VFS::truncate(FileDescriptor* fd, uint64_t size) {
    if (!initialized || !fd) return -1;

    VNode* node = fd->getNode();
    if (!node || node->getType() != FileType::Regular) return -1;
    if (onReadOnlyFs(node)) { setLastError(kErrReadOnly); return -kErrReadOnly; }
    if (!node->ops || !node->ops->truncate) return -1;

    const int rc = node->ops->truncate(node, size);
    if (rc == 0) report(fd, Inotify::Modify);
    return rc;
}

int VFS::truncate(const char* path, uint64_t size) {
    if (!initialized) return -1;

    PathPlace place;
    VNode* node = resolvePath(path, nullptr, true, 0, &place);
    NodeRef nodeRef(node);
    if (!node || node->getType() != FileType::Regular) return -1;
    if (onReadOnlyFs(node)) { setLastError(kErrReadOnly); return -kErrReadOnly; }
    if (!node->ops || !node->ops->truncate) return -1;

    const int rc = node->ops->truncate(node, size);
    if (rc == 0) report(node, place, Inotify::Modify);
    return rc;
}

int VFS::chmod(FileDescriptor* fd, uint32_t mode) {
    if (!initialized || !fd) return -1;

    VNode* node = fd->getNode();
    if (onReadOnlyFs(node)) { setLastError(kErrReadOnly); return -kErrReadOnly; }
    if (!node || !node->ops || !node->ops->chmod) return -1;

    const int rc = node->ops->chmod(node, mode);
    if (rc == 0) report(fd, Inotify::Attrib);
    return rc;
}

int VFS::chmod(const char* path, uint32_t mode) {
    if (!initialized) return -1;

    PathPlace place;
    VNode* node = resolvePath(path, nullptr, true, 0, &place);
    NodeRef nodeRef(node);
    if (onReadOnlyFs(node)) { setLastError(kErrReadOnly); return -kErrReadOnly; }
    if (!node || !node->ops || !node->ops->chmod) return -1;

    const int rc = node->ops->chmod(node, mode);
    if (rc == 0) report(node, place, Inotify::Attrib);
    return rc;
}

int VFS::utime(FileDescriptor* fd, uint64_t atime, uint64_t mtime) {
    if (!initialized || !fd) return -1;

    VNode* node = fd->getNode();
    if (onReadOnlyFs(node)) { setLastError(kErrReadOnly); return -kErrReadOnly; }
    if (!node || !node->ops || !node->ops->utime) return -1;

    const int rc = node->ops->utime(node, atime, mtime);
    if (rc == 0) report(fd, Inotify::Attrib);
    return rc;
}

int VFS::utime(const char* path, uint64_t atime, uint64_t mtime, bool follow) {
    if (!initialized) return -1;

    PathPlace place;
    VNode* node = resolvePath(path, nullptr, follow, 0, &place);
    NodeRef nodeRef(node);
    if (onReadOnlyFs(node)) { setLastError(kErrReadOnly); return -kErrReadOnly; }
    if (!node || !node->ops || !node->ops->utime) return -1;

    const int rc = node->ops->utime(node, atime, mtime);
    if (rc == 0) report(node, place, Inotify::Attrib);
    return rc;
}

int VFS::stat(const char* path, FileStats* stats) {
    if (!initialized || !stats) return -1;
    
    VNode* node = resolvePath(path, nullptr);
    NodeRef nodeRef(node);
    if (!node) return -1;
    
    if (!node->ops || !node->ops->stat) return -1;
    
    return node->ops->stat(node, stats);
}

int VFS::statfs(const char* path, FsStats* stats) {
    if (!initialized || !stats) { setLastError(kErrNoEntry); return -1; }
    VNode* node = resolvePath(path, nullptr);
    NodeRef nodeRef(node);
    if (!node) { setLastError(kErrNoEntry); return -1; }
    if (!node->ops || !node->ops->statfs) { setLastError(kErrNoSys); return -1; }
    return node->ops->statfs(node, stats);
}

int VFS::statfs(FileDescriptor* fd, FsStats* stats) {
    if (!initialized || !fd || !stats) { setLastError(kErrNoEntry); return -1; }
    VNode* node = fd->getNode();
    if (!node || !node->ops || !node->ops->statfs) { setLastError(kErrNoSys); return -1; }
    return node->ops->statfs(node, stats);
}

int VFS::chown(const char* path, uint32_t uid, uint32_t gid, bool followSymlink) {
    if (!initialized || !path) { setLastError(kErrNoEntry); return -1; }
    PathPlace place;
    VNode* node = resolvePath(path, nullptr, followSymlink, 0, &place);
    NodeRef nodeRef(node);
    if (!node) { setLastError(kErrNoEntry); return -1; }
    if (onReadOnlyFs(node)) { setLastError(kErrReadOnly); return -kErrReadOnly; }
    if (!node->ops || !node->ops->chown) { setLastError(kErrNoSys); return -1; }
    const int rc = node->ops->chown(node, uid, gid);
    if (rc == 0) report(node, place, Inotify::Attrib);
    return rc;
}

int VFS::chown(FileDescriptor* fd, uint32_t uid, uint32_t gid) {
    if (!initialized || !fd) { setLastError(kErrNoEntry); return -1; }
    VNode* node = fd->getNode();
    if (onReadOnlyFs(node)) { setLastError(kErrReadOnly); return -kErrReadOnly; }
    if (!node || !node->ops || !node->ops->chown) { setLastError(kErrNoSys); return -1; }
    const int rc = node->ops->chown(node, uid, gid);
    if (rc == 0) report(fd, Inotify::Attrib);
    return rc;
}

int VFS::mknod(const char* path, uint32_t mode, uint64_t dev) {
    if (!initialized || !path) { setLastError(kErrNoEntry); return -1; }

    char parent[256];
    char name[256];
    splitPath(path, parent, name);
    if (name[0] == '\0') { setLastError(kErrNoEntry); return -1; }

    VNode* parentNode = resolvePath(parent, nullptr);
    NodeRef parentRef(parentNode);
    if (!parentNode) { setLastError(kErrNoEntry); return -1; }
    if (onReadOnlyFs(parentNode)) { setLastError(kErrReadOnly); return -kErrReadOnly; }
    if (!parentNode->ops || !parentNode->ops->mknod) { setLastError(kErrNoSys); return -1; }

    VNode* result = nullptr;
    int rc = parentNode->ops->mknod(parentNode, name, mode, dev, &result);
    if (rc == 0 && result) {
        // The node is persisted in the FS tree; we don't keep the VNode here.
        releaseNode(result);
    }
    if (rc != 0) setLastError(kErrNoEntry);
    else reportEntry(parentNode, name, Inotify::Create);
    return rc;
}

int VFS::lstat(const char* path, FileStats* stats) {
    if (!initialized || !stats) return -1;

    VNode* node = resolvePath(path, nullptr, false);
    NodeRef nodeRef(node);
    if (!node) return -1;

    if (!node->ops || !node->ops->stat) return -1;

    return node->ops->stat(node, stats);
}

int64_t VFS::readlink(const char* path, char* buffer, uint64_t size) {
    if (!initialized || !buffer) return -1;

    VNode* node = resolvePath(path, nullptr, false);
    NodeRef nodeRef(node);
    if (!node || node->getType() != FileType::Symlink) return -1;
    if (!node->ops || !node->ops->readlink) return -1;

    return node->ops->readlink(node, buffer, size);
}

int VFS::readdir(const char* path, DirEntry* entries, uint64_t count, uint64_t* read) {
    if (!initialized || !entries || !read || !path) return -1;
    char dealiased[256];
    path = dealias(path, dealiased);
    
    VNode* node = resolvePath(path, nullptr);
    NodeRef nodeRef(node);
    if (!node) return -1;
    
    if (node->getType() != FileType::Directory) return -1;

    if (!node->ops || !node->ops->readdir) return -1;

    const int rc = node->ops->readdir(node, entries, count, read);
    // A mount point needs no directory on the disk below it here, so a
    // listing gets the mount points right below it that it lacks (/XTDrives,
    // /tmp, /dev ... on an ext4 root; /Apps/Terminal in a root disk's /Apps),
    // as their directories show on Linux.
    if (rc == 0 && pathIsRoot(path)) {
        if (rootFS && node == rootFS->getRoot()) {
            addMountNames(this, "/", entries, count, read);
        }
    } else if (rc == 0) {
        char dir[256];
        if (copyPath(dir, path)) {
            uint64_t length = pathLength(dir);
            while (length > 1 && dir[length - 1] == '/') dir[--length] = '\0';
            addMountNames(this, dir, entries, count, read);
        }
    }
    return rc;
}

int VFS::create(const char* path, uint32_t mode) {
    if (!initialized) return -1;
    
    char parent[256];
    char name[256];
    splitPath(path, parent, name);
    
    VNode* parentNode = resolvePath(parent, nullptr);
    NodeRef parentRef(parentNode);
    if (!parentNode) return -1;
    if (onReadOnlyFs(parentNode)) { setLastError(kErrReadOnly); return -kErrReadOnly; }

    if (!parentNode->ops || !parentNode->ops->create) return -1;
    
    VNode* newNode = nullptr;
    const int rc = parentNode->ops->create(parentNode, name, mode, &newNode);
    releaseNode(newNode);
    if (rc == 0) reportEntry(parentNode, name, Inotify::Create);
    return rc;
}

int VFS::mkdir(const char* path, uint32_t mode) {
    if (!initialized) return -1;
    
    char parent[256];
    char name[256];
    splitPath(path, parent, name);
    
    VNode* parentNode = resolvePath(parent, nullptr);
    NodeRef parentRef(parentNode);
    if (!parentNode) return -1;
    if (onReadOnlyFs(parentNode)) { setLastError(kErrReadOnly); return -kErrReadOnly; }

    if (!parentNode->ops || !parentNode->ops->mkdir) return -1;
    
    VNode* newNode = nullptr;
    const int rc = parentNode->ops->mkdir(parentNode, name, mode, &newNode);
    releaseNode(newNode);
    if (rc == 0) reportEntry(parentNode, name, Inotify::Create | Inotify::IsDir);
    return rc;
}

int VFS::unlink(const char* path) {
    if (!initialized) return -1;
    
    char parent[256];
    char name[256];
    splitPath(path, parent, name);
    
    VNode* parentNode = resolvePath(parent, nullptr);
    NodeRef parentRef(parentNode);
    if (!parentNode) return -1;
    if (onReadOnlyFs(parentNode)) { setLastError(kErrReadOnly); return -kErrReadOnly; }

    if (!parentNode->ops || !parentNode->ops->unlink) return -1;
    
    const EntryBefore entry(parentNode, name);
    const int rc = parentNode->ops->unlink(parentNode, name);
    if (rc == 0) {
        reportEntry(parentNode, name, Inotify::Delete | entry.flag());
        entry.unlinked();
    }
    return rc;
}

int VFS::rmdir(const char* path) {
    if (!initialized) return -1;
    
    char parent[256];
    char name[256];
    splitPath(path, parent, name);
    
    VNode* parentNode = resolvePath(parent, nullptr);
    NodeRef parentRef(parentNode);
    if (!parentNode) return -1;
    if (onReadOnlyFs(parentNode)) { setLastError(kErrReadOnly); return -kErrReadOnly; }

    if (!parentNode->ops || !parentNode->ops->rmdir) return -1;
    
    const EntryBefore entry(parentNode, name);
    const int rc = parentNode->ops->rmdir(parentNode, name);
    if (rc == 0) {
        reportEntry(parentNode, name, Inotify::Delete | entry.flag());
        entry.unlinked();
    }
    return rc;
}

int VFS::rename(const char* oldPath, const char* newPath) {
    if (!initialized || !oldPath || !newPath) { setLastError(kErrNoEntry); return -1; }

    char oldParent[256];
    char oldName[256];
    char newParent[256];
    char newName[256];
    splitPath(oldPath, oldParent, oldName);
    splitPath(newPath, newParent, newName);
    if (oldName[0] == '\0' || newName[0] == '\0') { setLastError(kErrNoEntry); return -1; }

    VNode* oldParentNode = resolvePath(oldParent, nullptr);
    NodeRef oldParentNodeRef(oldParentNode);
    VNode* newParentNode = resolvePath(newParent, nullptr);
    NodeRef newParentNodeRef(newParentNode);
    if (!oldParentNode || !newParentNode) { setLastError(kErrNoEntry); return -1; }
    if (onReadOnlyFs(oldParentNode) || onReadOnlyFs(newParentNode)) {
        setLastError(kErrReadOnly);
        return -kErrReadOnly;
    }
    if (oldParentNode->getFS() != newParentNode->getFS()) { setLastError(kErrCrossDevice); return -1; }
    if (!oldParentNode->ops || !oldParentNode->ops->rename) { setLastError(kErrNoSys); return -1; }

    const EntryBefore moved(oldParentNode, oldName);
    const EntryBefore replaced(newParentNode, newName);
    int rc = oldParentNode->ops->rename(oldParentNode, oldName, newParentNode, newName);
    if (rc != 0) setLastError(kErrNoEntry);
    // Two names of one file: nothing moved.
    if (rc == 0 && moved.fs && !(replaced.fs && replaced.inode == moved.inode)) {
        const uint32_t cookie = Inotify::nextCookie();
        reportEntry(oldParentNode, oldName, Inotify::MovedFrom | moved.flag(), cookie);
        reportEntry(newParentNode, newName, Inotify::MovedTo | moved.flag(), cookie);
        replaced.unlinked();
        Inotify::post(moved.fs, moved.inode, Inotify::MoveSelf | moved.flag());
    }
    return rc;
}

int VFS::link(const char* oldPath, const char* newPath) {
    if (!initialized || !oldPath || !newPath) return -1;

    char oldParent[256];
    char oldName[256];
    char newParent[256];
    char newName[256];
    splitPath(oldPath, oldParent, oldName);
    splitPath(newPath, newParent, newName);
    if (oldName[0] == '\0' || newName[0] == '\0' || pathIsRoot(oldPath) || pathIsRoot(newPath)) {
        return -1;
    }

    VNode* oldParentNode = resolvePath(oldParent, nullptr);
    NodeRef oldParentNodeRef(oldParentNode);
    VNode* newParentNode = resolvePath(newParent, nullptr);
    NodeRef newParentNodeRef(newParentNode);
    if (!oldParentNode || !newParentNode) return -1;
    if (oldParentNode->getFS() != newParentNode->getFS()) { setLastError(kErrCrossDevice); return -1; }
    if (onReadOnlyFs(newParentNode)) {
        setLastError(kErrReadOnly);
        return -kErrReadOnly;
    }
    if (!oldParentNode->ops || !oldParentNode->ops->link) return -1;

    const int rc = oldParentNode->ops->link(oldParentNode, oldName, newParentNode, newName);
    if (rc == 0) {
        const EntryBefore linked(newParentNode, newName);
        if (linked.fs) Inotify::post(linked.fs, linked.inode, Inotify::Attrib);
        reportEntry(newParentNode, newName, Inotify::Create);
    }
    return rc;
}

int VFS::symlink(const char* target, const char* linkPath) {
    if (!initialized || !target || !linkPath) return -1;

    char parent[256];
    char name[256];
    splitPath(linkPath, parent, name);
    if (name[0] == '\0' || pathIsRoot(linkPath)) return -1;

    VNode* parentNode = resolvePath(parent, nullptr);
    NodeRef parentRef(parentNode);
    if (onReadOnlyFs(parentNode)) { setLastError(kErrReadOnly); return -kErrReadOnly; }
    if (!parentNode || !parentNode->ops || !parentNode->ops->symlink) return -1;

    VNode* newNode = nullptr;
    const int rc = parentNode->ops->symlink(parentNode, name, target, &newNode);
    releaseNode(newNode);
    if (rc == 0) reportEntry(parentNode, name, Inotify::Create);
    return rc;
}
