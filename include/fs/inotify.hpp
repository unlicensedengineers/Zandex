#pragma once

#include <stdint.h>

class FileSystem;
class VNode;
class Process;

// inotify, as Linux has it (src/fs/inotify.cpp): programs watch files and
// directories and read what happened to them from a descriptor. The VFS
// reports every change it makes (vfs.cpp). All of it runs under the big
// kernel lock.
namespace Inotify {

enum Event : uint32_t {   // Linux's IN_*
    Access = 0x1, Modify = 0x2, Attrib = 0x4, CloseWrite = 0x8, CloseNoWrite = 0x10, Open = 0x20,
    MovedFrom = 0x40, MovedTo = 0x80, Create = 0x100, Delete = 0x200, DeleteSelf = 0x400, MoveSelf = 0x800,
    AllEvents = 0xfff,
    Unmount = 0x2000, QueueOverflow = 0x4000, Ignored = 0x8000,
    OnlyDir = 0x01000000, DontFollow = 0x02000000, ExclUnlink = 0x04000000, MaskCreate = 0x10000000,
    MaskAdd = 0x20000000, IsDir = 0x40000000, OneShot = 0x80000000u,
};

// The events some watch asks for: nothing is looked up when nobody would hear it.
extern uint32_t gWanted;
inline bool wants(uint32_t events) { return (__atomic_load_n(&gWanted, __ATOMIC_RELAXED) & events) != 0; }

// `events` (with IsDir when it is about a directory) happened to the inode, or
// with a name to that entry of the directory `inode`.
void post(FileSystem* fs, uint64_t inode, uint32_t events, const char* name = nullptr, uint32_t cookie = 0);
uint32_t nextCookie();                        // ties a MovedFrom to its MovedTo
void gone(FileSystem* fs, uint64_t inode);    // its last link went: DeleteSelf, Ignored, no more watches
void unmounted(FileSystem* fs);

// The Inotify syscall (199): (op, a, b, c). Syscall::sys_inotify looks the path up.
enum Op : uint64_t {
    OpCreate = 0,   // (flags: O_NONBLOCK, O_CLOEXEC) -> handle
    OpAdd = 1,      // (handle, path, mask) -> watch descriptor
    OpRemove = 2,   // (handle, watch descriptor)
};
uint64_t create(uint64_t flags);
uint64_t add(uint64_t handle, VNode* node, uint32_t mask);
uint64_t check(uint64_t handle);              // 0 when it is an inotify descriptor, else the error
uint64_t remove(uint64_t handle, int32_t wd);

// For poll, fcntl and ioctl (through evt:: in epoll.cpp).
bool isNode(VNode* node);
uint64_t readableBytes(VNode* node);
bool* nonBlockFlag(VNode* node);

}  // namespace Inotify
