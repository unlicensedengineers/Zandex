// System updates applied at boot (plans/update-service.md, step 3).
//
// update-manager downloads an update into /config/update/staged/V (files/
// holds each changed file under its path, plus the release's manifest) and,
// when someone presses "Update and restart", writes /config/update/apply
// ("version=V") and the new boot files to the ESP, then restarts. This kernel
// then finds /config/update/apply on the installed root before anything runs
// from /bin, and under the "Installing update" screen:
//   - moves each staged file into place, the file it replaces first into
//     /config/update/previous/files/PATH;
//   - moves files the new manifest no longer lists there too;
//   - keeps the old /System/manifest as previous/manifest;
//   - removes the staged folder and the apply file, and notes it in history.
// Every step is a rename on the root and can be done again, so a power cut
// at any point is finished at the next boot (the apply file is still there).
// rollback() undoes the last one from previous/ (Troubleshoot > Go back).

#include <update/apply.hpp>

#include <boot/boot_config.hpp>
#include <boot/splash.hpp>
#include <common/string.hpp>
#include <cpu/cereal/cereal.hpp>
#include <fs/vfs/vfs.hpp>
#include <memory/heap.hpp>

namespace SystemUpdate {

namespace {

constexpr const char* kApply = "/config/update/apply";
constexpr const char* kRollback = "/config/update/rollback";
constexpr const char* kPrevious = "/config/update/previous";
constexpr const char* kPreviousFiles = "/config/update/previous/files";
constexpr const char* kPreviousManifest = "/config/update/previous/manifest";
constexpr const char* kSystemManifest = "/System/manifest";
constexpr const char* kHistory = "/config/update/history";
constexpr uint64_t kMaxManifest = 4u << 20;

void log(const char* a, const char* b = "", const char* c = "", const char* d = "") {
    Cereal& c0 = Cereal::get();
    c0.write("[update] ");
    c0.write(a);
    c0.write(b);
    c0.write(c);
    c0.write(d);
    c0.write("\n");
}

void number(char* out, uint64_t v) {
    char t[24];
    int n = 0;
    do { t[n++] = static_cast<char>('0' + v % 10); v /= 10; } while (v);
    int i = 0;
    while (n) out[i++] = t[--n];
    out[i] = 0;
}

void join(char* out, size_t size, const char* a, const char* b, const char* c = "") {
    size_t i = 0;
    for (const char* parts[3] = {a, b, c}; const char* p : parts) {
        while (*p && i + 1 < size) out[i++] = *p++;
    }
    out[i] = 0;
}

bool exists(const char* path, FileStats* st = nullptr) {
    FileStats s {};
    const bool ok = VFS::get().lstat(path, &s) == 0;
    if (st) *st = s;
    return ok;
}

// The whole file, 0-terminated, or nullptr. kfree it.
char* readAll(const char* path, uint64_t* size = nullptr) {
    FileStats st {};
    if (VFS::get().stat(path, &st) != 0 || st.type != FileType::Regular || st.size > kMaxManifest) return nullptr;
    FileDescriptor* fd = nullptr;
    if (VFS::get().open(path, 0, &fd) != 0 || !fd) return nullptr;
    char* data = static_cast<char*>(kmalloc(st.size + 1));
    int64_t n = data ? VFS::get().read(fd, data, st.size) : -1;
    VFS::get().close(fd);
    if (n < 0) {
        if (data) kfree(data);
        return nullptr;
    }
    data[n] = 0;
    if (size) *size = static_cast<uint64_t>(n);
    return data;
}

bool writeAll(const char* path, const char* text, uint64_t length, bool append = false) {
    FileDescriptor* fd = nullptr;
    // O_WRONLY | O_CREAT | (O_APPEND or O_TRUNC)
    if (VFS::get().open(path, 0x1 | 0100 | (append ? 02000 : 01000), &fd, 0644) != 0 || !fd) return false;
    const bool ok = VFS::get().write(fd, text, length) == static_cast<int64_t>(length);
    VFS::get().close(fd);
    return ok;
}

// The folders above `path` (an absolute path), made as needed.
void makeParents(const char* path) {
    static char dir[512];
    join(dir, sizeof(dir), path, "");
    for (char* p = dir + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = 0;
        if (!exists(dir)) VFS::get().mkdir(dir, 0755);
        *p = '/';
    }
}

// Removes a tree (files and folders), deepest first.
void removeTree(const char* path, int depth = 0) {
    FileStats st {};
    if (!exists(path, &st)) return;
    if (st.type != FileType::Directory) {
        VFS::get().unlink(path);
        return;
    }
    if (depth < 24) {
        DirEntry* entries = static_cast<DirEntry*>(kmalloc(sizeof(DirEntry) * 32));
        char* child = static_cast<char*>(kmalloc(512));
        // Each round lists what is left and removes it, so the listing never
        // has to stay valid across removals.
        for (int round = 0; entries && child && round < 100000; ++round) {
            uint64_t count = 0;
            if (VFS::get().readdir(path, entries, 32, &count) != 0) break;
            int removed = 0;
            for (uint64_t i = 0; i < count; ++i) {
                const char* name = entries[i].name;
                if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
                join(child, 512, path, "/", name);
                removeTree(child, depth + 1);
                ++removed;
            }
            if (!removed) break;
        }
        if (entries) kfree(entries);
        if (child) kfree(child);
    }
    VFS::get().rmdir(path);
}

// A manifest's file lines: path and mode, the paths pointing into its text.
struct Manifest {
    char* text = nullptr;
    const char* version = "";
    const char** paths = nullptr;
    uint32_t* modes = nullptr;
    uint32_t count = 0;
    // An open-addressed set of the paths (indexes + 1).
    uint32_t* table = nullptr;
    uint32_t mask = 0;

    ~Manifest() {
        if (text) kfree(text);
        if (paths) kfree(paths);
        if (modes) kfree(modes);
        if (table) kfree(table);
    }

    static uint32_t hash(const char* s) {
        uint32_t h = 2166136261u;
        while (*s) h = (h ^ static_cast<uint8_t>(*s++)) * 16777619u;
        return h;
    }

    bool load(const char* path) {
        text = readAll(path);
        if (!text || strncmp(text, "zandex-manifest 1\n", 18) != 0) return false;
        uint32_t lines = 0;
        for (const char* p = text; *p; ++p) lines += *p == '\n';
        paths = static_cast<const char**>(kmalloc(sizeof(char*) * (lines + 1)));
        modes = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * (lines + 1)));
        uint32_t size = 64;
        while (size < lines * 2) size <<= 1;
        table = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * size));
        if (!paths || !modes || !table) return false;
        memset(table, 0, sizeof(uint32_t) * size);
        mask = size - 1;
        char* line = text;
        while (*line) {
            char* end = line;
            while (*end && *end != '\n') ++end;
            const bool more = *end != 0;
            *end = 0;
            if (strncmp(line, "version ", 8) == 0) {
                version = line + 8;
            } else if (line[0] == 'f' && line[1] == ' ') {
                // f SHA SIZE MODE PATH
                char* field = line + 2;
                for (int skip = 0; skip < 2 && field; ++skip) {
                    while (*field && *field != ' ') ++field;
                    field = *field ? field + 1 : nullptr;
                }
                if (field) {
                    uint32_t mode = 0;
                    while (*field >= '0' && *field <= '7') mode = mode * 8 + static_cast<uint32_t>(*field++ - '0');
                    if (*field == ' ' && field[1] && field[1] != '/') {
                        paths[count] = field + 1;
                        modes[count] = mode & 0777;
                        uint32_t h = hash(field + 1) & mask;
                        while (table[h]) h = (h + 1) & mask;
                        table[h] = ++count;
                    }
                }
            }
            line = more ? end + 1 : end;
        }
        return true;
    }

    bool has(const char* path) const {
        if (!table) return false;
        for (uint32_t h = hash(path) & mask; table[h]; h = (h + 1) & mask) {
            if (strcmp(paths[table[h] - 1], path) == 0) return true;
        }
        return false;
    }
};

// What is in `apply`/`rollback` files: "version=V".
void readVersion(const char* path, char* out, size_t size) {
    out[0] = 0;
    char* text = readAll(path);
    if (!text) return;
    const char* v = text;
    for (const char* p = text; *p; ++p) {
        if ((p == text || p[-1] == '\n') && strncmp(p, "version=", 8) == 0) v = p + 8;
    }
    size_t i = 0;
    while (v[i] && v[i] != '\n' && i + 1 < size) {
        out[i] = v[i];
        ++i;
    }
    out[i] = 0;
    kfree(text);
}

void noteHistory(const char* what, const char* version, const char* from) {
    static char line[256];
    join(line, sizeof(line), what, " ", version);
    join(line, sizeof(line), line, " from ", from);
    join(line, sizeof(line), line, "\n");
    writeAll(kHistory, line, strlen(line), true);
}

void progress(uint32_t done, uint32_t total) {
    static uint32_t last = ~0u;
    const uint32_t permille = total ? done * 1000 / total : 1000;
    if (permille / 10 == last && done != total) return;
    last = permille / 10;
    BootSplash::updating(static_cast<int>(permille));
}

bool apply(const char* version) {
    static char staged[256], stagedManifest[300], from[600], to[600], keep[600];
    join(staged, sizeof(staged), "/config/update/staged/", version);
    join(stagedManifest, sizeof(stagedManifest), staged, "/manifest");
    Manifest next;
    if (!next.load(stagedManifest) || strcmp(next.version, version) != 0) {
        Manifest placedAlready;
        if (placedAlready.load(kSystemManifest) && strcmp(placedAlready.version, version) == 0) {
            removeTree(staged);   // a restart after the last step
            return true;
        }
        log("apply: ", stagedManifest, " is missing or not version ", version);
        return false;
    }
    // The version being replaced: /System/manifest, or, when a restart came
    // in the middle, the copy already kept in previous/.
    Manifest current;
    bool haveCurrent = false;
    if (exists(kSystemManifest)) {
        removeTree(kPrevious);   // an older update's, replaced by this one's
        VFS::get().mkdir(kPrevious, 0755);
        if (VFS::get().rename(kSystemManifest, kPreviousManifest) != 0) {
            log("apply: could not keep ", kSystemManifest);
            return false;
        }
    }
    VFS::get().mkdir(kPrevious, 0755);
    VFS::get().mkdir(kPreviousFiles, 0755);
    haveCurrent = current.load(kPreviousManifest);
    const char* oldVersion = haveCurrent ? current.version : "";
    log("installing Zandex ", version, haveCurrent ? " over " : "", oldVersion);

    const uint32_t total = next.count + (haveCurrent ? current.count : 0);
    uint32_t done = 0, placed = 0, removed = 0, failed = 0;
    for (uint32_t i = 0; i < next.count; ++i, ++done) {
        progress(done, total);
        const char* path = next.paths[i];
        join(from, sizeof(from), staged, "/files/", path);
        if (!exists(from)) continue;   // unchanged, or already placed
        join(to, sizeof(to), "/", path);
        join(keep, sizeof(keep), kPreviousFiles, "/", path);
        FileStats st {};
        if (exists(to, &st)) {
            if (!exists(keep)) {
                makeParents(keep);
                if (VFS::get().rename(to, keep) != 0) {
                    log("apply: could not keep ", to);
                    ++failed;
                    continue;
                }
            } else {
                VFS::get().unlink(to);
            }
        } else {
            makeParents(to);
        }
        if (VFS::get().rename(from, to) != 0) {
            log("apply: could not place ", to);
            ++failed;
            continue;
        }
        VFS::get().chmod(to, next.modes[i]);
        ++placed;
    }
    // What the new version no longer has.
    for (uint32_t i = 0; haveCurrent && i < current.count; ++i, ++done) {
        progress(done, total);
        const char* path = current.paths[i];
        if (next.has(path)) continue;
        join(to, sizeof(to), "/", path);
        if (!exists(to)) continue;
        join(keep, sizeof(keep), kPreviousFiles, "/", path);
        makeParents(keep);
        if (exists(keep)) VFS::get().unlink(to);
        else if (VFS::get().rename(to, keep) != 0) VFS::get().unlink(to);
        ++removed;
    }
    if (failed) {
        char n[24];
        number(n, failed);
        log("apply: ", n, " files could not be placed; trying again at the next start");
        return false;
    }
    // The new manifest last: from now on the system is the new version.
    if (VFS::get().rename(stagedManifest, kSystemManifest) != 0) {
        log("apply: could not place ", kSystemManifest);
        return false;
    }
    progress(total, total);
    char a[24], b[24];
    number(a, placed);
    number(b, removed);
    log("installed Zandex ", version, ": files replaced or added ", a);
    log("files removed ", b, ", the old ones kept in ", kPrevious);
    noteHistory("installed", version, oldVersion);
    removeTree(staged);
    return true;
}

}  // namespace

void applyPending() {
    FileSystem* root = VFS::get().rootFileSystem();
    if (!root || root->isReadOnly()) return;
    static char version[128];
    // Troubleshoot's Go back (iboot passes zandex.update=rollback).
    char asked[16] = {};
    if (BootConfig::get("zandex.update", asked, sizeof(asked)) && strcmp(asked, "rollback") == 0) {
        log("Troubleshoot asked to go back");
        writeAll(kRollback, "version=previous\n", 17);
    }
    if (exists(kRollback)) {
        readVersion(kRollback, version, sizeof(version));
        rollback();
        return;
    }
    if (!exists(kApply)) return;
    readVersion(kApply, version, sizeof(version));
    if (!version[0]) {
        VFS::get().unlink(kApply);
        return;
    }
    BootSplash::updating(0);
    const bool ok = apply(version);
    if (ok) VFS::get().unlink(kApply);
    // A failed one stays: the next start tries again, and Troubleshoot's
    // Go back can still undo what was placed.
    BootSplash::updatingDone();
}

bool rollback() {
    VFS::get().unlink(kRollback);
    Manifest old;
    if (!old.load(kPreviousManifest)) {
        log("go back: no previous version is kept");
        return false;
    }
    Manifest now;
    now.load(kSystemManifest);
    log("going back to Zandex ", old.version, " from ", now.version);
    BootSplash::updating(0);
    static char from[600], to[600];
    const uint32_t total = now.count + old.count;
    uint32_t done = 0;
    // Files the newer version added go; the kept ones come back.
    for (uint32_t i = 0; i < now.count; ++i, ++done) {
        progress(done, total);
        if (old.has(now.paths[i])) continue;
        join(to, sizeof(to), "/", now.paths[i]);
        VFS::get().unlink(to);
    }
    uint32_t restored = 0;
    for (uint32_t i = 0; i < old.count; ++i, ++done) {
        progress(done, total);
        join(from, sizeof(from), kPreviousFiles, "/", old.paths[i]);
        if (!exists(from)) continue;
        join(to, sizeof(to), "/", old.paths[i]);
        makeParents(to);
        VFS::get().unlink(to);
        if (VFS::get().rename(from, to) == 0) ++restored;
    }
    VFS::get().unlink(kSystemManifest);
    VFS::get().rename(kPreviousManifest, kSystemManifest);
    progress(total, total);
    char n[24];
    number(n, restored);
    log("back on Zandex ", old.version, ": files restored ", n);
    noteHistory("went back to", old.version, now.version);
    // update-manager puts the ESP's .old boot files back (it sees this).
    static char note[160];
    join(note, sizeof(note), "version=", old.version, "\n");
    writeAll("/config/update/rolled-back", note, strlen(note));
    removeTree(kPrevious);
    BootSplash::updatingDone();
    return true;
}

}  // namespace SystemUpdate
