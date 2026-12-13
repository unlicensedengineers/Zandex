#pragma once

// Files and directories as capabilities (plans/native-abi.md step 5; programs
// use <zandex/dir.h>).
//
// A Directory handle is a place in the file tree its holder may reach beneath
// and nothing else: dir_open resolves a path under it, "..", absolute symlink
// targets (taken as from the directory itself, like openat2's
// RESOLVE_IN_ROOT) and relative ones that climb out are refused. Its rights
// say what it allows: Read (list, stat, open for reading), Write (create,
// remove, rename, open for writing). The file systems' own modes still apply.
//
// A process's namespace is a list of names bound to directories (/Apps,
// /System, /Users, /XTDrives by default for native programs). ns_open finds
// the longest bound name of a path and opens the rest under it. A native
// process listing "/" with the posix calls sees only its namespace's names,
// so the Unix directories show up only for posix programs.

#include <stdint.h>

class Process;

namespace Abi {

enum OpenFlag : uint32_t {
  OpenRead = 1,
  OpenWrite = 2,
  OpenCreate = 4,
  OpenExclusive = 8,
  OpenTruncate = 16,
  OpenAppend = 32,
  OpenDirectory = 64,     // a Directory handle (the path must be one)
  OpenNoFollow = 128,     // the last component may not be a symlink
};

struct DirEntryOut {      // as zdex_dirent
  char name[256];
  uint64_t inode;
  uint32_t type;          // 0 file, 1 directory, 2 char device, 3 block device, 4 pipe, 5 symlink, 6 socket
  uint32_t reserved;
};

struct NodeStat {         // as zdex_stat
  uint64_t size;
  uint64_t inode;
  uint64_t modified;      // seconds since 1970
  uint32_t type;          // as DirEntryOut::type
  uint32_t mode;          // the permission bits
  uint32_t uid;
  uint32_t gid;
};

uint64_t dirOpen(uint64_t dir, uint64_t path, uint64_t flags, uint64_t rights);
uint64_t dirRead(uint64_t dir, uint64_t entries, uint64_t count, uint64_t cookiePtr);
uint64_t dirStat(uint64_t dir, uint64_t path, uint64_t statPtr);
uint64_t dirMake(uint64_t dir, uint64_t path);
uint64_t dirRemove(uint64_t dir, uint64_t path);
uint64_t dirRename(uint64_t fromDir, uint64_t fromPath, uint64_t toDir, uint64_t toPath);
uint64_t nsBind(uint64_t path, uint64_t dir);
uint64_t nsUnbind(uint64_t path);
uint64_t nsOpen(uint64_t path, uint64_t flags, uint64_t rights);
uint64_t dirFromPath(uint64_t path, uint64_t rights);

// Directory handles for spawn and channels: the object's retain/release.
void retainDirectory(void* object);
void releaseDirectory(void* object);
uint64_t directoryObjectId(const void* object);

// Namespaces. A process without one gets the default at first use.
void namespaceCopy(Process* from, Process* to);     // fork
void namespaceRelease(void* ns);                    // the process's shared state goes
// process_spawn's: bind `object` (a Directory, retained) at `path` in `to`'s
// namespace, which starts empty for the first one.
bool namespaceBindForSpawn(Process* to, const char* path, void* object, uint32_t rights, bool first);
// sys_readdir's: whether a native process's listing of "/" shows `name`.
bool rootEntryVisible(Process* process, const char* name);

}  // namespace Abi
