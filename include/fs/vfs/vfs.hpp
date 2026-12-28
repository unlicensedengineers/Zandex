#pragma once

#include <stdint.h>
#include <stddef.h>

enum class FileType {
    Regular,
    Directory,
    CharDevice,
    BlockDevice,
    Symlink,
    Pipe,
    Socket
};

enum class SeekMode {
    Set,
    Current,
    End
};

struct FileStats {
    uint64_t size;
    FileType type;
    uint32_t mode;
    uint64_t inode;
    uint32_t links;
    uint64_t atime;
    uint64_t mtime;
    uint64_t ctime;
    uint32_t uid;
    uint32_t gid;
    uint64_t rdev;
    uint64_t dev;   // device id of the containing filesystem (unique per mount)
};

struct DirEntry {
    char name[256];
    uint64_t inode;
    FileType type;
};

// Filesystem-wide statistics (statfs/statvfs). Block counts are in units of
// `blockSize` bytes.
struct FsStats {
    uint64_t blockSize;    // fundamental block size (f_bsize / f_frsize)
    uint64_t totalBlocks;  // total data blocks (f_blocks)
    uint64_t freeBlocks;   // free blocks (f_bfree / f_bavail)
    uint64_t totalInodes;  // total file nodes (f_files), 0 if N/A
    uint64_t freeInodes;   // free file nodes (f_ffree), 0 if N/A
    uint64_t nameMax;      // maximum filename length (f_namemax)
    uint32_t fsType;       // filesystem magic/type id (f_type)
};

class VNode;
class FileSystem;

struct VNodeOps {
    int (*open)(VNode* node, int flags);
    int (*close)(VNode* node);
    int64_t (*read)(VNode* node, void* buffer, uint64_t size, uint64_t offset);
    int64_t (*write)(VNode* node, const void* buffer, uint64_t size, uint64_t offset);
    int (*stat)(VNode* node, FileStats* stats);
    int (*readdir)(VNode* node, DirEntry* entries, uint64_t count, uint64_t* read);
    VNode* (*lookup)(VNode* node, const char* name);
    int (*create)(VNode* parent, const char* name, uint32_t mode, VNode** result);
    int (*mkdir)(VNode* parent, const char* name, uint32_t mode, VNode** result);
    int (*unlink)(VNode* parent, const char* name);
    int (*rmdir)(VNode* parent, const char* name);
    int (*truncate)(VNode* node, uint64_t size);
    int (*rename)(VNode* oldParent, const char* oldName, VNode* newParent, const char* newName);
    int (*chmod)(VNode* node, uint32_t mode);
    int (*utime)(VNode* node, uint64_t atime, uint64_t mtime);
    int (*link)(VNode* oldParent, const char* oldName, VNode* newParent, const char* newName);
    int (*symlink)(VNode* parent, const char* name, const char* target, VNode** result);
    int64_t (*readlink)(VNode* node, char* buffer, uint64_t size);
    int (*statfs)(VNode* node, FsStats* stats);
    int (*chown)(VNode* node, uint32_t uid, uint32_t gid);
    int (*mknod)(VNode* parent, const char* name, uint32_t mode, uint64_t dev, VNode** result);
    int (*fsync)(VNode* node);   // flush this node's data+metadata to stable storage
};

class VNode {
public:
    VNode(FileSystem* fs, uint64_t inode, FileType type);
    ~VNode();
    
    FileSystem* getFS() { return fs; }
    uint64_t getInode() { return inode; }
    FileType getType() { return type; }
    void* getData() { return data; }
    void setData(void* d) { data = d; }
    
    VNodeOps* ops;
    uint32_t refCount;
    
private:
    FileSystem* fs;
    uint64_t inode;
    FileType type;
    void* data;
};

class FileSystem {
public:
    FileSystem(const char* name);
    virtual ~FileSystem();
    
    virtual int mount(const char* path) = 0;
    virtual int unmount() = 0;
    virtual VNode* getRoot() = 0;
    // Backed by a block device (ext4, FAT32): its operations run under the
    // storage lock instead of the big kernel lock (fs/storage/storage_lock.hpp).
    virtual bool isBlockBacked() const { return false; }
    // Its files' pages may be kept and shared between the programs that map
    // them (memory/file_cache.hpp): their data changes only through write,
    // truncate and create, which tell the cache.
    virtual bool cachesPages() const { return false; }
    // Called by the VFS when it is done with a node this filesystem returned
    // (from lookup/create/mkdir/...). Filesystems that make a fresh node per
    // lookup (ext4) free it here; the in-memory ones keep theirs (no-op).
    virtual void releaseNode(VNode* node) { (void)node; }
    
    const char* getName() { return name; }

    // Mounted read-only (VFS::mount with readOnly): the VFS refuses every
    // write path with EROFS, and the drivers that can write (ext4, FAT32)
    // check it as well, so nothing reaches the disk. Set before mount(), so a
    // driver can skip what it would write while mounting (journal replay).
    bool isReadOnly() const { return readOnly; }
    void setReadOnly(bool value) { readOnly = value; }

protected:
    char name[64];
    bool readOnly = false;
};

// Where a path's last component is: an entry of the directory `inode` of `fs`
// (fs null: the root of a mount, which is nobody's entry).
struct PathPlace {
    FileSystem* fs = nullptr;
    uint64_t inode = 0;
    char name[256];
};

class FileDescriptor {
public:
    FileDescriptor(VNode* node, int flags, const char* path = nullptr);
    ~FileDescriptor();
    
    VNode* getNode() { return node; }
    int getFlags() { return flags; }
    uint64_t getOffset() { return offset; }
    void setOffset(uint64_t off) { offset = off; }
    void retain() { refCount++; }
    bool release() { return --refCount == 0; }
    // Absolute canonical path this fd was opened with (empty for pathless fds
    // such as pipes/sockets). Used by the fd->path syscall so libc can resolve
    // the *at family (openat/unlinkat/...) and fchdir against a real dirfd.
    const char* getPath() const { return path; }
    // The directory entry it was opened by, for inotify (fs/inotify.hpp).
    void setPlace(const PathPlace& place);
    FileSystem* dirFS = nullptr;
    uint64_t dirInode = 0;
    const char* entryName = nullptr;   // into path, or allocated when a symlink led elsewhere
    
private:
    VNode* node;
    int flags;
    uint64_t offset;
    uint32_t refCount;
    char path[256];
};

struct MountPoint {
    char path[256];
    char source[32];   // the device, e.g. "/dev/disk0p2" (empty: none)
    FileSystem* fs;
    MountPoint* next;
};

class VFS {
public:
    VFS() : rootFS(nullptr), mountPoints(nullptr), initialized(false), lastError(0) {}
    
    static VFS& get();
    
    void initialize();
    
    // readOnly: see FileSystem::isReadOnly. source names the device for
    // /etc/mtab ("/dev/disk0p2"), or nullptr.
    int mount(FileSystem* fs, const char* path, bool readOnly = false, const char* source = nullptr);
    int unmount(const char* path);
    // Records a file system its caller mounted (fs->mount, under the storage
    // lock, read-only) at `path`: the other partitions are mounted before
    // their mount point is known, since it is named after their label.
    int attach(FileSystem* fs, const char* path, const char* source);
    // Takes the mount at `path` off the tree (not "/"). The file system is
    // not freed: nodes of it may still be held. 0, or -1 when nothing is
    // mounted there.
    int detach(const char* path);
    bool isMountPoint(const char* path);
    
    int open(const char* path, int flags, FileDescriptor** fd, uint32_t mode = 0666);
    void retain(FileDescriptor* fd);
    static void releaseNode(VNode* node);   // FileSystem::releaseNode of its owner
    int close(FileDescriptor* fd);
    // at >= 0: at that offset, the descriptor's own offset unchanged (pread/pwrite).
    int64_t read(FileDescriptor* fd, void* buffer, uint64_t size, int64_t at = -1);
    int64_t write(FileDescriptor* fd, const void* buffer, uint64_t size, int64_t at = -1);
    int64_t seek(FileDescriptor* fd, int64_t offset, SeekMode mode);
    int truncate(FileDescriptor* fd, uint64_t size);
    int truncate(const char* path, uint64_t size);
    int chmod(FileDescriptor* fd, uint32_t mode);
    int chmod(const char* path, uint32_t mode);
    int utime(FileDescriptor* fd, uint64_t atime, uint64_t mtime);
    int utime(const char* path, uint64_t atime, uint64_t mtime, bool follow = true);   // follow=false: a symlink's own
    int stat(const char* path, FileStats* stats);
    int lstat(const char* path, FileStats* stats);
    int statfs(const char* path, FsStats* stats);
    int statfs(FileDescriptor* fd, FsStats* stats);
    int chown(const char* path, uint32_t uid, uint32_t gid, bool followSymlink);
    int chown(FileDescriptor* fd, uint32_t uid, uint32_t gid);
    int mknod(const char* path, uint32_t mode, uint64_t dev);
    int64_t readlink(const char* path, char* buffer, uint64_t size);
    int readdir(const char* path, DirEntry* entries, uint64_t count, uint64_t* read);
    
    int create(const char* path, uint32_t mode);
    int mkdir(const char* path, uint32_t mode);
    int unlink(const char* path);
    int rmdir(const char* path);
    int rename(const char* oldPath, const char* newPath);
    int link(const char* oldPath, const char* newPath);
    int symlink(const char* target, const char* linkPath);
    int getLastError() const { return lastError; }

    // Whether a write through `path` would hit a read-only mount. entryInParent:
    // the operation changes the directory holding the last component (create,
    // mkdir, unlink, rmdir, rename, link, symlink, mknod), so the parent's file
    // system counts; otherwise the node's own (open for writing, truncate,
    // chmod, chown, utime), or its parent's when it does not exist yet.
    bool isReadOnly(const char* path, bool entryInParent);
    static bool isReadOnly(FileDescriptor* fd);
    // The read-only directory mounted at /XTDrives that lists the mounts below it.
    static FileSystem* mountDirectory();
    // Another such directory (/Apps and /Users when the root has none).
    static FileSystem* newMountDirectory();

    // The old name of a moved system path (plans/layout.md): `from` and every
    // path below it are looked up as the same path below `to` ("/mnt" ->
    // "/XTDrives", "/bin/icons" -> "/System/Assets/icons"). Added at boot
    // only, before anything runs, so lookups read the table without a lock.
    bool addAlias(const char* from, const char* to);
    // `path` with its alias applied (written into `buffer`, 256 bytes), or
    // `path` itself.
    const char* dealias(const char* path, char* buffer) const;
    template <typename Fn>
    void forEachAlias(Fn fn) const {
        for (int i = 0; i < aliasCount; ++i) fn(aliases[i].from, aliases[i].to);
    }

    // Resolve a path to its VNode (following the final symlink unless
    // followFinal is false). Used by the syscall layer for special files (FIFOs)
    // that need the underlying node without a FileDescriptor.
    VNode* lookup(const char* path, bool followFinal = true) {
        return resolvePath(path, nullptr, followFinal);
    }

    // Enumerate active mount points. Calls fn(path, fsTypeName) for each mount.
    // Used by the boot code to seed /etc/mtab.
    template <typename Fn>
    void forEachMount(Fn fn) {
        for (MountPoint* mp = mountPoints; mp; mp = mp->next) {
            fn(mp->path, mp->fs ? mp->fs->getName() : "unknown");
        }
    }
    // The same with the device and read-only flag: fn(path, type, source, ro),
    // oldest mount first ("/" is not in the list).
    template <typename Fn>
    void forEachMountDetailed(Fn fn) {
        MountPoint* list[64];
        int n = 0;
        for (MountPoint* mp = mountPoints; mp && n < 64; mp = mp->next) list[n++] = mp;
        while (n > 0) {
            MountPoint* mp = list[--n];
            fn(mp->path, mp->fs ? mp->fs->getName() : "unknown", mp->source,
               mp->fs && mp->fs->isReadOnly());
        }
    }
    FileSystem* rootFileSystem() const { return rootFS; }
    
private:
    VNode* resolvePath(const char* path, char* lastComponent, bool followFinal = true, int symlinkDepth = 0,
                       PathPlace* place = nullptr);
    void setLastError(int error) { lastError = error; }
    void splitPath(const char* path, char* parent, char* name);
    FileSystem* findMount(const char* path, char* relativePath);
    
    FileSystem* rootFS;
    MountPoint* mountPoints;
    bool initialized;
    int lastError;

    struct Alias {
        char from[64];
        char to[128];
        int fromLength;
    };
    static constexpr int kMaxAliases = 48;
    Alias aliases[kMaxAliases];
    int aliasCount = 0;
};
