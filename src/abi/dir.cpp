// Directories as capabilities and per-process namespaces (include/abi/dir.hpp,
// plans/native-abi.md step 5).
//
// The file systems are still reached by absolute path, so a Directory is the
// canonical absolute path it grants, and every call resolves its path beneath
// it here, one component at a time, following symlinks by hand so none leads
// out. The resolved path then goes through the posix calls' own checks
// (Syscall::abiFileCall): modes, read-only mounts, the VFS.
#include <abi/dir.hpp>
#include <abi/abi.hpp>
#include <abi/wait_loop.hpp>
#include <common/string.hpp>
#include <fs/vfs/vfs.hpp>

namespace Abi {

namespace {

constexpr uint32_t kDirRights = HandleRightRead | HandleRightWrite | HandleRightDuplicate | HandleRightTransfer;
constexpr int kMaxLinks = 40;
constexpr uint32_t kMaxBindings = 32;
uint64_t gNextDirId = 1ULL << 43;

struct Directory {
  uint32_t refs = 1;
  uint64_t id = 0;
  char path[256] = {};   // canonical, absolute, no trailing '/' (but "/")
};

struct Binding {
  char name[128];        // "/Apps", "/Users/maya" ...
  Directory* dir;
  uint32_t rights;
};

struct Namespace {
  Binding bindings[kMaxBindings];
  uint32_t count = 0;
};

// The default namespace of a native program: the Zandex directories.
struct DefaultBinding {
  const char* path;
  uint32_t rights;
};
constexpr DefaultBinding kDefaults[] = {
    {"/Apps", HandleRightRead | HandleRightDuplicate | HandleRightTransfer},
    {"/System", HandleRightRead | HandleRightDuplicate | HandleRightTransfer},
    {"/Users", kDirRights},
    {"/XTDrives", HandleRightRead | HandleRightDuplicate | HandleRightTransfer},
};

Directory* makeDirectory(const char* path) {
  auto* dir = new Directory{};
  if (!dir) return nullptr;
  dir->id = gNextDirId++;
  strncpy(dir->path, path, sizeof(dir->path) - 1);
  return dir;
}

uint32_t fileTypeCode(FileType type) {
  switch (type) {
    case FileType::Regular: return 0;
    case FileType::Directory: return 1;
    case FileType::CharDevice: return 2;
    case FileType::BlockDevice: return 3;
    case FileType::Pipe: return 4;
    case FileType::Symlink: return 5;
    case FileType::Socket: return 6;
    default: return 0;
  }
}

// `path` without its last component (kept at `floor`, the root's length).
void popComponent(char* path, size_t floor) {
  size_t len = strlen(path);
  while (len > floor && path[len - 1] != '/') --len;
  if (len > floor) --len;          // the '/'
  if (len == 0) len = 1;           // "/" itself
  path[len] = '\0';
  if (len < floor) path[floor] = '\0';
}

// Resolves `rel` beneath `root` into `out` (256 bytes). Symlinks are followed
// (the last one only with followFinal); absolute targets start again at root.
// 0, or a negative errno: EACCES for a path that leaves the root.
int64_t resolveBeneath(const char* root, const char* rel, bool followFinal, char* out) {
  const size_t rootLen = strlen(root);
  if (rootLen == 0 || rootLen > 255) return -static_cast<int64_t>(SysErrInvalid);
  strncpy(out, root, 255);
  out[255] = '\0';
  const size_t floor = (rootLen == 1) ? 0 : rootLen;   // "/" has no component to keep

  char pending[512];
  strncpy(pending, rel ? rel : "", sizeof(pending) - 1);
  pending[sizeof(pending) - 1] = '\0';
  size_t at = 0;
  int links = 0;
  while (true) {
    while (pending[at] == '/') ++at;
    if (!pending[at]) return 0;
    size_t end = at;
    while (pending[end] && pending[end] != '/') ++end;
    const size_t compLen = end - at;
    bool last = true;
    for (size_t i = end; pending[i]; ++i) {
      if (pending[i] != '/') {
        last = false;
        break;
      }
    }
    if (compLen == 1 && pending[at] == '.') {
      at = end;
      continue;
    }
    if (compLen == 2 && pending[at] == '.' && pending[at + 1] == '.') {
      if (strlen(out) <= rootLen) return -static_cast<int64_t>(SysErrAccess);   // above the root
      popComponent(out, floor);
      at = end;
      continue;
    }
    if (compLen > 255) return -static_cast<int64_t>(SysErrNameTooLong);
    size_t len = strlen(out);
    const bool slash = !(len == 1 && out[0] == '/');
    if (len + (slash ? 1 : 0) + compLen > 255) return -static_cast<int64_t>(SysErrNameTooLong);
    if (slash) out[len++] = '/';
    memcpy(out + len, pending + at, compLen);
    out[len + compLen] = '\0';
    at = end;

    if (last && !followFinal) return 0;
    FileStats stats{};
    const bool found = VFS::get().lstat(out, &stats) == 0;
    if (!found || stats.type != FileType::Symlink) {
      if (!last && found && stats.type != FileType::Directory) return -static_cast<int64_t>(SysErrNotDirectory);
      continue;   // a missing last component is the caller's to create
    }
    if (++links > kMaxLinks) return -static_cast<int64_t>(SysErrLoop);
    char target[256];
    const int64_t n = VFS::get().readlink(out, target, sizeof(target) - 1);
    if (n <= 0) return -static_cast<int64_t>(SysErrNoEntry);
    target[n] = '\0';
    if (target[0] == '/') {
      out[rootLen] = '\0';       // absolute: from the root itself
      if (rootLen == 1) out[1] = '\0';
    } else {
      popComponent(out, floor);  // relative: from the link's directory
    }
    char rest[512];
    const size_t restLen = strlen(pending + at);
    if (static_cast<size_t>(n) + 1 + restLen >= sizeof(rest)) return -static_cast<int64_t>(SysErrNameTooLong);
    memcpy(rest, target, n);
    rest[n] = '/';
    memcpy(rest + n + 1, pending + at, restLen + 1);
    memcpy(pending, rest, n + 1 + restLen + 1);
    at = 0;
  }
}

Process* caller() { return Scheduler::get().getCurrentProcess(); }

// The Directory a handle holds and its rights, checked for `need`.
Directory* dirOf(uint64_t handle, uint32_t need, uint32_t* rights, uint64_t* error) {
  Process* current = caller();
  HandleEntry* entry = current ? current->getHandle(handle) : nullptr;
  if (!entry || entry->type != HandleType::Directory || !entry->object) {
    *error = syscall_error(entry ? SysErrInvalid : SysErrBadFile);
    return nullptr;
  }
  if ((entry->rights & need) != need) {
    *error = syscall_error(SysErrAccess);
    return nullptr;
  }
  if (rights) *rights = entry->rights;
  return static_cast<Directory*>(entry->object);
}

bool userPath(uint64_t ptr, char* out) {
  if (!ptr) {
    out[0] = '\0';
    return true;
  }
  return Syscall::copyUserString(ptr, out, 256);
}

uint64_t installDirectory(Process* into, Directory* dir, uint32_t rights) {
  dir->refs++;
  const uint64_t h = into->allocateHandle(HandleType::Directory, rights, dir, retainDirectory, releaseDirectory);
  if (h == static_cast<uint64_t>(-1)) {
    releaseDirectory(dir);
    return syscall_error(SysErrNoSpace);
  }
  return h;
}

// Opens `rel` beneath `dir` (with the handle's `held` rights) as dir_open does.
uint64_t openBeneath(Directory* dir, uint32_t held, const char* rel, uint64_t flags, uint64_t rights) {
  if (flags & ~0xFFull) return syscall_error(SysErrInvalid);
  const bool wantsWrite = (flags & (OpenWrite | OpenCreate | OpenTruncate | OpenAppend)) != 0;
  if (wantsWrite && !(held & HandleRightWrite)) return syscall_error(SysErrAccess);
  if (!(held & HandleRightRead) && (flags & OpenRead)) return syscall_error(SysErrAccess);
  char path[256];
  const int64_t r = resolveBeneath(dir->path, rel, (flags & OpenNoFollow) == 0, path);
  if (r < 0) return static_cast<uint64_t>(r);

  if (flags & OpenDirectory) {
    if (wantsWrite) return syscall_error(SysErrIsDirectory);
    FileStats stats{};
    const uint64_t s = Syscall::get().abiFileCall(Syscall::AbiFileOp::Stat, path, nullptr,
                                                  reinterpret_cast<uint64_t>(&stats), 0);
    if (s != 0) return s;
    if (stats.type != FileType::Directory) return syscall_error(SysErrNotDirectory);
    Directory* sub = makeDirectory(path);
    if (!sub) return syscall_error(SysErrNoMemory);
    const uint32_t keep = rights ? (held & static_cast<uint32_t>(rights)) : held;
    const uint64_t h = installDirectory(caller(), sub, keep);
    releaseDirectory(sub);
    return h;
  }

  constexpr uint64_t kRead = 0, kWriteOnly = 1, kReadWrite = 2;
  uint64_t posix = (flags & OpenWrite) ? ((flags & OpenRead) ? kReadWrite : kWriteOnly) : kRead;
  if (flags & OpenCreate) posix |= 0100;
  if (flags & OpenExclusive) posix |= 0200;
  if (flags & OpenTruncate) posix |= 01000;
  if (flags & OpenAppend) posix |= 02000;
  if (flags & OpenNoFollow) posix |= 0400000;
  posix |= 02000000;   // close-on-exec: a native program's files go to children only by spawn
  const uint64_t h = Syscall::get().abiFileCall(Syscall::AbiFileOp::Open, path, nullptr, posix, 0666);
  if (static_cast<int64_t>(h) < 0 || !rights) return h;
  // Narrower rights if asked.
  Process* current = caller();
  if (HandleEntry* entry = current->getHandle(h)) entry->rights &= static_cast<uint32_t>(rights) | HandleRightDuplicate;
  return h;
}

Namespace* namespaceOf(Process* process, bool make) {
  if (!process) return nullptr;
  auto* ns = static_cast<Namespace*>(process->abiNamespace());
  if (ns || !make) return ns;
  ns = new Namespace{};
  if (!ns) return nullptr;
  for (const DefaultBinding& d : kDefaults) {
    Directory* dir = makeDirectory(d.path);
    if (!dir) continue;
    Binding& b = ns->bindings[ns->count++];
    strncpy(b.name, d.path, sizeof(b.name) - 1);
    b.dir = dir;
    b.rights = d.rights;
  }
  process->setAbiNamespace(ns);
  return ns;
}

// The binding a namespace path falls under (the longest name) and the rest.
const Binding* bindingFor(Namespace* ns, const char* path, const char** rest) {
  const Binding* best = nullptr;
  size_t bestLen = 0;
  for (uint32_t i = 0; i < ns->count; ++i) {
    const char* name = ns->bindings[i].name;
    const size_t len = strlen(name);
    if (len <= bestLen || strncmp(path, name, len) != 0) continue;
    if (path[len] != '\0' && path[len] != '/' && !(len == 1 && name[0] == '/')) continue;
    best = &ns->bindings[i];
    bestLen = len;
  }
  if (best) *rest = path + bestLen;
  return best;
}

// A namespace name: absolute, no "." or "..", no trailing '/'.
bool normalName(const char* in, char* out, size_t cap) {
  if (in[0] != '/') return false;
  size_t o = 0;
  const char* p = in;
  while (*p) {
    while (*p == '/') ++p;
    if (!*p) break;
    const char* end = p;
    while (*end && *end != '/') ++end;
    const size_t len = end - p;
    if ((len == 1 && p[0] == '.') || (len == 2 && p[0] == '.' && p[1] == '.')) return false;
    if (o + 1 + len >= cap) return false;
    out[o++] = '/';
    memcpy(out + o, p, len);
    o += len;
    p = end;
  }
  if (o == 0) out[o++] = '/';
  out[o] = '\0';
  return true;
}

}  // namespace

void retainDirectory(void* object) { static_cast<Directory*>(object)->refs++; }

void releaseDirectory(void* object) {
  auto* dir = static_cast<Directory*>(object);
  if (dir && --dir->refs == 0) delete dir;
}

uint64_t directoryObjectId(const void* object) {
  return object ? static_cast<const Directory*>(object)->id : 0;
}

uint64_t dirOpen(uint64_t dirHandle, uint64_t pathPtr, uint64_t flags, uint64_t rights) {
  uint64_t error = 0;
  uint32_t held = 0;
  Directory* dir = dirOf(dirHandle, 0, &held, &error);
  if (!dir) return error;
  char rel[256];
  if (!userPath(pathPtr, rel)) return syscall_error(SysErrFault);
  return openBeneath(dir, held, rel, flags, rights);
}

uint64_t dirRead(uint64_t dirHandle, uint64_t entriesPtr, uint64_t count, uint64_t cookiePtr) {
  uint64_t error = 0;
  Directory* dir = dirOf(dirHandle, HandleRightRead, nullptr, &error);
  if (!dir) return error;
  uint64_t cookie = 0;
  if (cookiePtr && !Syscall::copyFromUser(&cookie, cookiePtr, sizeof(cookie))) return syscall_error(SysErrFault);
  if (count == 0) return 0;
  if (count > 256) count = 256;
  // Listings come whole from the start (the file systems have no offsets);
  // the cookie is how many were read. So far a listing stops at 4096 entries.
  constexpr uint64_t kMaxListing = 4096;
  if (cookie >= kMaxListing) return 0;
  const uint64_t want = (cookie + count > kMaxListing) ? kMaxListing : cookie + count;
  auto* all = new ::DirEntry[want];
  if (!all) return syscall_error(SysErrNoMemory);
  const uint64_t got = Syscall::get().abiFileCall(Syscall::AbiFileOp::Readdir, dir->path, nullptr,
                                                  reinterpret_cast<uint64_t>(all), want);
  if (static_cast<int64_t>(got) < 0) {
    delete[] all;
    return got;
  }
  uint64_t n = 0;
  for (uint64_t i = cookie; i < got && n < count; ++i, ++n) {
    DirEntryOut out{};
    strncpy(out.name, all[i].name, sizeof(out.name) - 1);
    out.inode = all[i].inode;
    out.type = fileTypeCode(all[i].type);
    if (!Syscall::copyToUser(entriesPtr + n * sizeof(DirEntryOut), &out, sizeof(out))) {
      delete[] all;
      return syscall_error(SysErrFault);
    }
  }
  delete[] all;
  cookie += n;
  if (cookiePtr && !Syscall::copyToUser(cookiePtr, &cookie, sizeof(cookie))) return syscall_error(SysErrFault);
  return n;
}

uint64_t dirStat(uint64_t dirHandle, uint64_t pathPtr, uint64_t statPtr) {
  uint64_t error = 0;
  Directory* dir = dirOf(dirHandle, HandleRightRead, nullptr, &error);
  if (!dir) return error;
  char rel[256], path[256];
  if (!userPath(pathPtr, rel)) return syscall_error(SysErrFault);
  const int64_t r = resolveBeneath(dir->path, rel, true, path);
  if (r < 0) return static_cast<uint64_t>(r);
  FileStats stats{};
  const uint64_t s = Syscall::get().abiFileCall(Syscall::AbiFileOp::Stat, path, nullptr,
                                                reinterpret_cast<uint64_t>(&stats), 0);
  if (s != 0) return s;
  NodeStat out{stats.size, stats.inode, stats.mtime, fileTypeCode(stats.type), stats.mode & 07777, stats.uid,
               stats.gid};
  return Syscall::copyToUser(statPtr, &out, sizeof(out)) ? 0 : syscall_error(SysErrFault);
}

uint64_t dirMake(uint64_t dirHandle, uint64_t pathPtr) {
  uint64_t error = 0;
  Directory* dir = dirOf(dirHandle, HandleRightWrite, nullptr, &error);
  if (!dir) return error;
  char rel[256], path[256];
  if (!userPath(pathPtr, rel)) return syscall_error(SysErrFault);
  const int64_t r = resolveBeneath(dir->path, rel, false, path);
  if (r < 0) return static_cast<uint64_t>(r);
  if (strcmp(path, dir->path) == 0) return syscall_error(SysErrExists);
  return Syscall::get().abiFileCall(Syscall::AbiFileOp::Mkdir, path, nullptr, 0777, 0);
}

uint64_t dirRemove(uint64_t dirHandle, uint64_t pathPtr) {
  uint64_t error = 0;
  Directory* dir = dirOf(dirHandle, HandleRightWrite, nullptr, &error);
  if (!dir) return error;
  char rel[256], path[256];
  if (!userPath(pathPtr, rel)) return syscall_error(SysErrFault);
  const int64_t r = resolveBeneath(dir->path, rel, false, path);
  if (r < 0) return static_cast<uint64_t>(r);
  if (strcmp(path, dir->path) == 0) return syscall_error(SysErrBusy);   // the directory itself
  FileStats stats{};
  const uint64_t s = Syscall::get().abiFileCall(Syscall::AbiFileOp::Lstat, path, nullptr,
                                                reinterpret_cast<uint64_t>(&stats), 0);
  if (s != 0) return s;
  return Syscall::get().abiFileCall(stats.type == FileType::Directory ? Syscall::AbiFileOp::Rmdir
                                                                      : Syscall::AbiFileOp::Unlink,
                                    path, nullptr, 0, 0);
}

uint64_t dirRename(uint64_t fromHandle, uint64_t fromPtr, uint64_t toHandle, uint64_t toPtr) {
  uint64_t error = 0;
  Directory* from = dirOf(fromHandle, HandleRightWrite, nullptr, &error);
  if (!from) return error;
  Directory* to = dirOf(toHandle, HandleRightWrite, nullptr, &error);
  if (!to) return error;
  char relFrom[256], relTo[256], pathFrom[256], pathTo[256];
  if (!userPath(fromPtr, relFrom) || !userPath(toPtr, relTo)) return syscall_error(SysErrFault);
  int64_t r = resolveBeneath(from->path, relFrom, false, pathFrom);
  if (r < 0) return static_cast<uint64_t>(r);
  r = resolveBeneath(to->path, relTo, false, pathTo);
  if (r < 0) return static_cast<uint64_t>(r);
  if (strcmp(pathFrom, from->path) == 0 || strcmp(pathTo, to->path) == 0) return syscall_error(SysErrBusy);
  return Syscall::get().abiFileCall(Syscall::AbiFileOp::Rename, pathFrom, pathTo, 0, 0);
}

uint64_t nsBind(uint64_t pathPtr, uint64_t dirHandle) {
  Process* current = caller();
  uint64_t error = 0;
  uint32_t held = 0;
  Directory* dir = dirOf(dirHandle, 0, &held, &error);
  if (!dir) return error;
  char raw[256], name[128];
  if (!userPath(pathPtr, raw)) return syscall_error(SysErrFault);
  if (!normalName(raw, name, sizeof(name))) return syscall_error(SysErrInvalid);
  Namespace* ns = namespaceOf(current, true);
  if (!ns) return syscall_error(SysErrNoMemory);
  for (uint32_t i = 0; i < ns->count; ++i) {
    if (strcmp(ns->bindings[i].name, name) == 0) {   // replaces it
      dir->refs++;
      releaseDirectory(ns->bindings[i].dir);
      ns->bindings[i].dir = dir;
      ns->bindings[i].rights = held;
      return 0;
    }
  }
  if (ns->count == kMaxBindings) return syscall_error(SysErrNoSpace);
  Binding& b = ns->bindings[ns->count++];
  strncpy(b.name, name, sizeof(b.name) - 1);
  b.name[sizeof(b.name) - 1] = '\0';
  dir->refs++;
  b.dir = dir;
  b.rights = held;
  return 0;
}

uint64_t nsUnbind(uint64_t pathPtr) {
  char raw[256], name[128];
  if (!userPath(pathPtr, raw)) return syscall_error(SysErrFault);
  if (!normalName(raw, name, sizeof(name))) return syscall_error(SysErrInvalid);
  Namespace* ns = namespaceOf(caller(), true);
  if (!ns) return syscall_error(SysErrNoMemory);
  for (uint32_t i = 0; i < ns->count; ++i) {
    if (strcmp(ns->bindings[i].name, name) == 0) {
      releaseDirectory(ns->bindings[i].dir);
      ns->bindings[i] = ns->bindings[--ns->count];
      return 0;
    }
  }
  return syscall_error(SysErrNoEntry);
}

uint64_t nsOpen(uint64_t pathPtr, uint64_t flags, uint64_t rights) {
  char raw[256], path[256];
  if (!userPath(pathPtr, raw)) return syscall_error(SysErrFault);
  if (!normalName(raw, path, sizeof(path))) return syscall_error(SysErrInvalid);
  Namespace* ns = namespaceOf(caller(), true);
  if (!ns) return syscall_error(SysErrNoMemory);
  const char* rest = nullptr;
  const Binding* b = bindingFor(ns, path, &rest);
  if (!b) return syscall_error(SysErrNoEntry);
  return openBeneath(b->dir, b->rights, rest, flags, rights);
}

uint64_t dirFromPath(uint64_t pathPtr, uint64_t rights) {
  Process* current = caller();
  if (!current) return syscall_error(SysErrInvalid);
  // The whole tree is a posix program's (or root's) to hand out; a native one
  // opens what its namespace has (ns_open).
  if (current->abiKind() == KindNative && !current->isPrivileged()) return syscall_error(SysErrPermission);
  char raw[256], path[256];
  if (!userPath(pathPtr, raw)) return syscall_error(SysErrFault);
  if (!Syscall::makeAbsolutePath(raw, path)) return syscall_error(SysErrNameTooLong);
  FileStats stats{};
  const uint64_t s = Syscall::get().abiFileCall(Syscall::AbiFileOp::Stat, path, nullptr,
                                                reinterpret_cast<uint64_t>(&stats), 0);
  if (s != 0) return s;
  if (stats.type != FileType::Directory) return syscall_error(SysErrNotDirectory);
  // Canonical: the walk follows every link from "/".
  char canonical[256];
  const int64_t r = resolveBeneath("/", path + 1, true, canonical);
  if (r < 0) return static_cast<uint64_t>(r);
  Directory* dir = makeDirectory(canonical);
  if (!dir) return syscall_error(SysErrNoMemory);
  const uint32_t keep = rights ? (kDirRights & static_cast<uint32_t>(rights)) : kDirRights;
  const uint64_t h = installDirectory(current, dir, keep);
  releaseDirectory(dir);
  return h;
}

void namespaceCopy(Process* from, Process* to) {
  auto* src = from ? static_cast<Namespace*>(from->abiNamespace()) : nullptr;
  if (!src || !to) return;
  auto* ns = new Namespace{};
  if (!ns) return;
  for (uint32_t i = 0; i < src->count; ++i) {
    ns->bindings[i] = src->bindings[i];
    ns->bindings[i].dir->refs++;
  }
  ns->count = src->count;
  namespaceRelease(to->abiNamespace());
  to->setAbiNamespace(ns);
}

void namespaceRelease(void* object) {
  auto* ns = static_cast<Namespace*>(object);
  if (!ns) return;
  for (uint32_t i = 0; i < ns->count; ++i) releaseDirectory(ns->bindings[i].dir);
  delete ns;
}

bool namespaceBindForSpawn(Process* to, const char* path, void* object, uint32_t rights, bool first) {
  char name[128];
  if (!to || !object || !normalName(path, name, sizeof(name))) return false;
  auto* ns = static_cast<Namespace*>(to->abiNamespace());
  if (first || !ns) {
    namespaceRelease(ns);
    ns = new Namespace{};
    if (!ns) {
      to->setAbiNamespace(nullptr);
      return false;
    }
    to->setAbiNamespace(ns);
  }
  if (ns->count == kMaxBindings) return false;
  Binding& b = ns->bindings[ns->count++];
  strncpy(b.name, name, sizeof(b.name) - 1);
  b.name[sizeof(b.name) - 1] = '\0';
  b.dir = static_cast<Directory*>(object);
  b.dir->refs++;
  b.rights = rights;
  return true;
}

bool rootEntryVisible(Process* process, const char* name) {
  if (!process || process->abiKind() != KindNative) return true;
  Namespace* ns = namespaceOf(process, true);
  if (!ns) return true;
  for (uint32_t i = 0; i < ns->count; ++i) {
    const char* bound = ns->bindings[i].name;   // "/Apps", "/Users/maya": its first component counts
    size_t len = 0;
    while (bound[1 + len] && bound[1 + len] != '/') ++len;
    if (len && strncmp(bound + 1, name, len) == 0 && name[len] == '\0') return true;
  }
  return false;
}

}  // namespace Abi
