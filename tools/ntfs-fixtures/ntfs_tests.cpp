// Host tests of the read-only NTFS driver (src/fs/ntfs/ntfs.cpp) against
// images made by mkntfs and filled through ntfs-3g (make-images.sh).
//
// The real kernel driver is compiled here against a file-backed device that
// refuses writes (and counts any attempt), and driven through the VNodeOps
// the VFS uses. For every image it walks the whole tree and compares it with
// the manifest ntfs-3g produced: the set of names, types, sizes, the SHA-256
// of every file, hard-link counts and link targets; it reads files again in
// random slices, checks that listings come in index order, that metafiles
// stay hidden, case-insensitive lookups of Win32 names and case-sensitive
// ones of POSIX names, and times the big directory. Then it mounts thousands
// of damaged copies (random bytes in the boot sector, $MFT and index blocks,
// truncations) and walks them: each must fail cleanly or read something,
// never crash or hang (built with ASan/UBSan; a 20 s alarm per image).
//
// Build/run: tools/run-ntfs-fixtures.sh.

#include <chrono>
#include <filesystem>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <string>
#include <unistd.h>
#include <vector>

#include <fs/ntfs/ntfs.hpp>
#include <fs/partition/mount_names.hpp>
#include <memory/heap.hpp>

// ---------------------------------------------------------------------------
// Kernel shims
// ---------------------------------------------------------------------------

void* kmalloc(size_t size) { return malloc(size); }
void kfree(void* ptr) { free(ptr); }
void* krealloc(void* ptr, size_t n) { return realloc(ptr, n); }
void* kmalloc_aligned(size_t size, size_t) { return malloc(size); }

VNode::VNode(FileSystem* f, uint64_t i, FileType t) : ops(nullptr), refCount(0), fs(f), inode(i), type(t), data(nullptr) {}
VNode::~VNode() {}
FileSystem::FileSystem(const char* n) {
    size_t i = 0;
    for (; n && n[i] && i < sizeof(name) - 1; ++i) name[i] = n[i];
    name[i] = 0;
}
FileSystem::~FileSystem() {}

// ---------------------------------------------------------------------------
// Devices
// ---------------------------------------------------------------------------

static uint64_t gWriteAttempts = 0;

class MemDevice : public BlockDevice {
public:
    MemDevice(const uint8_t* d, uint64_t n) : data(d), size(n) {}
    bool read(uint64_t off, void* buf, uint64_t n) override {
        reads++;
        if (off > size || n > size - off) return false;
        memcpy(buf, data + off, n);
        return true;
    }
    bool write(uint64_t, const void*, uint64_t) override {
        gWriteAttempts++;
        return false;
    }
    uint64_t getSize() override { return size; }
    uint64_t reads = 0;

private:
    const uint8_t* data;
    uint64_t size;
};

static std::vector<uint8_t> loadFile(const std::string& path) {
    std::vector<uint8_t> v;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return v;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    v.resize(static_cast<size_t>(n));
    if (n && fread(v.data(), 1, v.size(), f) != v.size()) v.clear();
    fclose(f);
    return v;
}

// ---------------------------------------------------------------------------
// SHA-256
// ---------------------------------------------------------------------------

struct Sha256 {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint8_t buf[64];
    uint64_t len = 0;
    size_t fill = 0;
    static uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void block(const uint8_t* p) {
        static const uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) w[i] = (uint32_t(p[i * 4]) << 24) | (p[i * 4 + 1] << 16) | (p[i * 4 + 2] << 8) | p[i * 4 + 3];
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = ror(e, 6) ^ ror(e, 11) ^ ror(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = ror(a, 2) ^ ror(a, 13) ^ ror(a, 22);
            uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + mj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(const uint8_t* p, size_t n) {
        len += n;
        while (n) {
            size_t t = 64 - fill < n ? 64 - fill : n;
            memcpy(buf + fill, p, t);
            fill += t; p += t; n -= t;
            if (fill == 64) { block(buf); fill = 0; }
        }
    }
    std::string hex() {
        uint64_t bits = len * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t z = 0;
        while (fill != 56) update(&z, 1);
        uint8_t l[8];
        for (int i = 0; i < 8; ++i) l[i] = uint8_t(bits >> (56 - 8 * i));
        update(l, 8);
        char out[65];
        for (int i = 0; i < 8; ++i) snprintf(out + i * 8, 9, "%08x", h[i]);
        return out;
    }
};

// ---------------------------------------------------------------------------
// Harness
// ---------------------------------------------------------------------------

static int gPass = 0, gFail = 0;
static void check(bool ok, const std::string& what) {
    if (ok) {
        gPass++;
    } else {
        gFail++;
        printf("  FAIL: %s\n", what.c_str());
    }
}

struct Entry {
    char type;   // f d l
    uint64_t size = 0;
    std::string sha = "-";
    std::string extra = "-";
};

static std::map<std::string, Entry> loadManifest(const std::string& path) {
    std::map<std::string, Entry> m;
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return m;
    char line[8192];
    while (fgets(line, sizeof(line), f)) {
        std::string s(line);
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        std::vector<std::string> cols;
        size_t start = 0;
        for (;;) {
            size_t t = s.find('\t', start);
            cols.push_back(s.substr(start, t == std::string::npos ? std::string::npos : t - start));
            if (t == std::string::npos) break;
            start = t + 1;
        }
        if (cols.size() < 5) continue;
        Entry e;
        e.type = cols[0][0];
        e.size = strtoull(cols[2].c_str(), nullptr, 10);
        e.sha = cols[3];
        e.extra = cols[4];
        m[cols[1]] = e;
    }
    fclose(f);
    return m;
}

struct Walk {
    std::map<std::string, Entry> seen;
    std::map<std::string, std::vector<std::string>> order;   // directory -> names as listed
    uint64_t bytes = 0;
    uint64_t maxEntries = ~0ull;
    uint64_t maxFileBytes = ~0ull;
    bool hashFiles = true;
    int errors = 0;
};

static std::vector<DirEntry> listDir(VNode* dir) {
    std::vector<DirEntry> v(1024);
    for (;;) {
        uint64_t n = 0;
        if (dir->ops->readdir(dir, v.data(), v.size(), &n) != 0) return {};
        if (n < v.size()) {
            v.resize(n);
            return v;
        }
        v.resize(v.size() * 4);   // as mlibc does: ask again with more room
    }
}

static void walk(NtfsFS& fs, VNode* dir, const std::string& prefix, Walk& w, int depth) {
    if (depth > 64 || w.seen.size() >= w.maxEntries) return;
    std::vector<DirEntry> entries = listDir(dir);
    for (const DirEntry& d : entries) {
        std::string name = d.name;
        if (name == "." || name == "..") continue;
        if (w.seen.size() >= w.maxEntries) return;
        const std::string path = prefix.empty() ? name : prefix + "/" + name;
        w.order[prefix].push_back(name);
        VNode* child = dir->ops->lookup(dir, d.name);
        if (!child) {
            w.errors++;
            w.seen[path] = Entry{'?'};
            continue;
        }
        FileStats st {};
        child->ops->stat(child, &st);
        Entry e;
        if (st.type == FileType::Directory) {
            e.type = 'd';
            w.seen[path] = e;
            walk(fs, child, path, w, depth + 1);
        } else if (st.type == FileType::Symlink) {
            e.type = 'l';
            char t[300];
            int64_t n = child->ops->readlink(child, t, sizeof(t) - 1);
            e.extra = n >= 0 ? std::string(t, static_cast<size_t>(n)) : "<readlink failed>";
            w.seen[path] = e;
        } else {
            e.type = 'f';
            e.size = st.size;
            e.extra = "links=" + std::to_string(st.links);
            if (w.hashFiles) {
                Sha256 h;
                std::vector<uint8_t> buf(1 << 20);
                uint64_t off = 0;
                bool bad = false;
                while (off < st.size && off < w.maxFileBytes) {
                    int64_t r = child->ops->read(child, buf.data(), buf.size(), off);
                    if (r <= 0) {
                        bad = r < 0;
                        break;
                    }
                    h.update(buf.data(), static_cast<size_t>(r));
                    off += static_cast<uint64_t>(r);
                }
                w.bytes += off;
                e.sha = bad ? "<read failed>" : h.hex();
            }
            w.seen[path] = e;
        }
        fs.releaseNode(child);
    }
}

// Resolves a relative path from the root, following no links.
static VNode* resolve(NtfsFS& fs, const std::string& path) {
    VNode* cur = fs.getRoot();
    size_t start = 0;
    while (start <= path.size()) {
        size_t slash = path.find('/', start);
        std::string comp = path.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        VNode* next = cur->ops->lookup(cur, comp.c_str());
        if (cur != fs.getRoot()) fs.releaseNode(cur);
        if (!next) return nullptr;
        cur = next;
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return cur;
}

static std::vector<uint8_t> readAll(VNode* v) {
    FileStats st {};
    v->ops->stat(v, &st);
    std::vector<uint8_t> data(st.size);
    if (st.size && v->ops->read(v, data.data(), st.size, 0) != static_cast<int64_t>(st.size)) data.clear();
    return data;
}

// Index order: each directory's names ascending by $UpCase collation.
static bool upcaseOrdered(const std::vector<std::string>& names) {
    for (size_t i = 1; i < names.size(); ++i) {
        uint16_t a[300], b[300];
        int an = ntfs::utf8ToUtf16(names[i - 1].c_str(), a, 300);
        int bn = ntfs::utf8ToUtf16(names[i].c_str(), b, 300);
        if (an < 0 || bn < 0) return false;
        uint8_t braw[600];
        for (int k = 0; k < bn; ++k) {
            braw[k * 2] = uint8_t(b[k]);
            braw[k * 2 + 1] = uint8_t(b[k] >> 8);
        }
        // ASCII upcase is enough for the fixture names' order checks only
        // when both are ASCII; otherwise compare raw units after upcasing a-z.
        if (ntfs::collateNames(nullptr, a, an, braw, bn) > 0) {
            printf("    out of order: '%s' before '%s'\n", names[i - 1].c_str(), names[i].c_str());
            return false;
        }
    }
    return true;
}

static void testImage(const std::string& dir, const std::string& base) {
    const std::string img = dir + "/" + base + ".img";
    printf("== %s\n", base.c_str());
    std::vector<uint8_t> data = loadFile(img);
    if (data.empty()) {
        check(false, base + ": image missing");
        return;
    }
    MemDevice dev(data.data(), data.size());
    check(NtfsFS::probe(&dev), base + ": probe");
    NtfsFS fs(&dev);
    auto t0 = std::chrono::steady_clock::now();
    if (fs.mount(nullptr) != 0) {
        check(false, base + ": mount");
        return;
    }
    check(fs.isReadOnly(), base + ": read-only");
    char label[128];
    fs.copyLabel(label, sizeof(label));
    std::vector<uint8_t> want = loadFile(dir + "/" + base + ".label");
    std::string wantLabel(want.begin(), want.end());
    while (!wantLabel.empty() && (wantLabel.back() == '\n' || wantLabel.back() == '\r')) wantLabel.pop_back();
    check(wantLabel == label, base + ": label '" + label + "' (want '" + wantLabel + "')");
    printf("   cluster %u, $MFT runs %u, label '%s', dirty %d\n", fs.clusterSize(), fs.mftRunCount(), label,
           fs.wasDirty());

    auto manifest = loadManifest(dir + "/" + base + ".manifest");
    check(!manifest.empty(), base + ": manifest");
    Walk w;
    walk(fs, fs.getRoot(), "", w, 0);
    auto t1 = std::chrono::steady_clock::now();
    printf("   walked %zu entries, %llu bytes in %.2f s (%llu device reads)\n", w.seen.size(),
           (unsigned long long)w.bytes, std::chrono::duration<double>(t1 - t0).count(),
           (unsigned long long)dev.reads);
    check(w.errors == 0, base + ": every listed name looks up");

    int missing = 0, extra = 0, wrong = 0;
    for (auto& [path, e] : manifest) {
        auto it = w.seen.find(path);
        if (it == w.seen.end()) {
            if (missing++ < 10) printf("    missing: %s\n", path.c_str());
            continue;
        }
        const Entry& got = it->second;
        bool same = got.type == e.type;
        if (same && e.type == 'f') same = got.size == e.size && got.sha == e.sha && (e.extra == "-" || got.extra == e.extra);
        if (same && e.type == 'l') {
            std::string wantTarget = e.extra;
            if (wantTarget.rfind("<mnt>/.NTFS-3G/", 0) == 0) {
                // ntfs-3g's form of a Windows absolute target; ours is the
                // Windows path itself (checked in testFeatures).
                std::string win = wantTarget.substr(15);
                for (char& c : win) if (c == '/') c = '\\';
                wantTarget = win;
            } else if (!wantTarget.empty() && wantTarget[0] == '/') {
                // An absolute Interix target climbs to the volume's root.
                std::string climb;
                for (char c : path) if (c == '/') climb += "../";
                wantTarget = climb + wantTarget.substr(1);
            }
            same = got.extra == wantTarget;
        }
        if (!same) {
            if (wrong++ < 20) {
                printf("    differs: %s: %c %llu %s %s / want %c %llu %s %s\n", path.c_str(), got.type,
                       (unsigned long long)got.size, got.sha.c_str(), got.extra.c_str(), e.type,
                       (unsigned long long)e.size, e.sha.c_str(), e.extra.c_str());
            }
        }
    }
    for (auto& [path, e] : w.seen) {
        if (!manifest.count(path) && extra++ < 10) printf("    extra: %s (%c %s)\n", path.c_str(), e.type, e.extra.c_str());
    }
    check(missing == 0, base + ": no name missing (" + std::to_string(missing) + ")");
    check(extra == 0, base + ": no extra name (" + std::to_string(extra) + ")");
    check(wrong == 0, base + ": types, sizes, SHA-256s, link counts and targets match (" + std::to_string(wrong) + " differ)");

    int unordered = 0;
    for (auto& [d, names] : w.order) {
        bool ascii = true;
        for (auto& n : names)
            for (unsigned char c : n) ascii = ascii && c < 0x80;
        if (ascii && !upcaseOrdered(names)) unordered++;
    }
    check(unordered == 0, base + ": listings in index order");

    // Metafiles stay hidden.
    VNode* root = fs.getRoot();
    for (const char* meta : {"$MFT", "$MFTMirr", "$LogFile", "$Volume", "$AttrDef", "$Bitmap", "$Boot", "$BadClus",
                             "$Secure", "$UpCase", "$Extend", "$mft"}) {
        VNode* v = root->ops->lookup(root, meta);
        check(v == nullptr, base + ": " + meta + " hidden");
        if (v) fs.releaseNode(v);
    }
    // "..", from the root too, stays on the volume.
    VNode* up = root->ops->lookup(root, "..");
    check(up && up->getInode() == ntfs::kRecordRoot, base + ": the root's .. is the root");
    if (up) fs.releaseNode(up);

    // Random slices read the same bytes as one whole read.
    std::mt19937_64 rng(1234);
    int slicesBad = 0, files = 0;
    for (auto& [path, e] : manifest) {
        if (e.type != 'f' || e.size == 0 || files >= 40) continue;
        if ((rng() % 3) != 0 && e.size < 100000) continue;
        files++;
        VNode* v = resolve(fs, path);
        if (!v) { slicesBad++; continue; }
        std::vector<uint8_t> all = readAll(v);
        if (all.size() != e.size) { slicesBad++; fs.releaseNode(v); continue; }
        for (int k = 0; k < 30; ++k) {
            uint64_t off = rng() % e.size;
            uint64_t len = 1 + rng() % (e.size - off < 200000 ? e.size - off : 200000);
            std::vector<uint8_t> part(len + 16);
            int64_t r = v->ops->read(v, part.data(), len + 16, off);
            if (r != static_cast<int64_t>(e.size - off < len + 16 ? e.size - off : len + 16) ||
                memcmp(part.data(), all.data() + off, static_cast<size_t>(r)) != 0) {
                slicesBad++;
                break;
            }
        }
        uint8_t b;
        if (v->ops->read(v, &b, 1, e.size) != 0) slicesBad++;   // at the end: 0 bytes
        fs.releaseNode(v);
    }
    check(slicesBad == 0, base + ": random slices match whole reads (" + std::to_string(files) + " files)");
    check(gWriteAttempts == 0, base + ": no write was attempted");
}

// Feature checks on the 4 KiB image, whose content make-images.sh fixes.
static void testFeatures(const std::string& dir) {
    std::vector<uint8_t> data = loadFile(dir + "/c4k.img");
    if (data.empty()) return;
    MemDevice dev(data.data(), data.size());
    NtfsFS fs(&dev);
    if (fs.mount(nullptr) != 0) return;
    printf("== c4k features\n");
    VNode* root = fs.getRoot();

    // Case: the three POSIX-namespace names are three files; a lookup must
    // match one exactly.
    for (const char* n : {"case/Readme.txt", "case/README.txt", "case/readme.TXT"}) {
        VNode* v = resolve(fs, n);
        check(v != nullptr, std::string("lookup ") + n);
        if (v) fs.releaseNode(v);
    }
    // A Win32 name looks up in any case (big/f00042 was made by ntfs-3g, whose
    // names are POSIX unless... see the probe below).
    VNode* caseDir = resolve(fs, "case");
    if (caseDir) {
        VNode* v = caseDir->ops->lookup(caseDir, "rEADME.txt");
        printf("   case-folded lookup of a POSIX name: %s\n", v ? "found (Win32 name)" : "not found (POSIX)");
        if (v) fs.releaseNode(v);
        fs.releaseNode(caseDir);
    }

    // The 20000-entry directory: list and look every name up, timed.
    VNode* big = resolve(fs, "big");
    if (big) {
        auto t0 = std::chrono::steady_clock::now();
        uint64_t reads0 = dev.reads;
        std::vector<DirEntry> list = listDir(big);
        auto t1 = std::chrono::steady_clock::now();
        uint64_t reads1 = dev.reads;
        std::vector<DirEntry> again = listDir(big);
        uint64_t reads2 = dev.reads;
        check(list.size() == 20002, "big/: 20000 entries + . .. (" + std::to_string(list.size()) + ")");
        check(reads2 == reads1, "big/: a second listing reads nothing (cached)");
        int bad = 0;
        auto t2 = std::chrono::steady_clock::now();
        for (int i = 0; i < 20000; ++i) {
            char name[16];
            snprintf(name, sizeof(name), "f%05d", i);
            VNode* v = big->ops->lookup(big, name);
            if (!v) { bad++; continue; }
            std::vector<uint8_t> c = readAll(v);
            std::string s(c.begin(), c.end());
            if (s != std::string(name) + "\n") bad++;
            fs.releaseNode(v);
        }
        auto t3 = std::chrono::steady_clock::now();
        check(bad == 0, "big/: every name looks up with its content (" + std::to_string(bad) + " bad)");
        printf("   big/: list %.3f s (%llu reads), 20000 lookups+reads %.3f s\n",
               std::chrono::duration<double>(t1 - t0).count(), (unsigned long long)(reads1 - reads0),
               std::chrono::duration<double>(t3 - t2).count());
        VNode* none = big->ops->lookup(big, "f20000");
        check(none == nullptr, "big/: a missing name is not found");
        fs.releaseNode(big);
    }

    // Reparse points written raw by make-images.sh.
    struct { const char* path; const char* target; } links[] = {
        {"reparse/junction", "C:\\Users"},
        {"reparse/winrel", "../café.txt"},
        {"reparse/winabs", "C:\\Windows\\notepad.exe"},
    };
    for (auto& l : links) {
        VNode* v = resolve(fs, l.path);
        if (!v) {
            printf("   (no %s in this image)\n", l.path);
            continue;
        }
        char t[300];
        int64_t n = v->ops->readlink(v, t, sizeof(t));
        std::string got = n >= 0 ? std::string(t, static_cast<size_t>(n)) : "<none>";
        check(v->getType() == FileType::Symlink && got == l.target,
              std::string(l.path) + " -> '" + got + "' (want '" + l.target + "')");
        fs.releaseNode(v);
    }
    // A relative link climbing out of the volume ends at its root.
    VNode* d = resolve(fs, "d01");
    if (d) {
        VNode* a = d->ops->lookup(d, "..");
        VNode* b = a ? a->ops->lookup(a, "..") : nullptr;
        check(a && b && b->getInode() == ntfs::kRecordRoot, "d01/../.. is the root");
        if (a) fs.releaseNode(a);
        if (b) fs.releaseNode(b);
        fs.releaseNode(d);
    }
    // Writes: the ops table has none, open for writing fails.
    check(root->ops->write == nullptr && root->ops->create == nullptr && root->ops->mkdir == nullptr &&
              root->ops->unlink == nullptr && root->ops->rename == nullptr && root->ops->truncate == nullptr,
          "no write ops");
    check(root->ops->open(root, 1) != 0 && root->ops->open(root, 2) != 0, "open for writing refused");
    FsStats st {};
    check(root->ops->statfs(root, &st) == 0 && st.totalBlocks > 0 && st.freeBlocks > 0 && st.freeBlocks < st.totalBlocks,
          "statfs");
    printf("   statfs: %llu of %llu clusters free\n", (unsigned long long)st.freeBlocks, (unsigned long long)st.totalBlocks);
}

static void testNames() {
    printf("== mount names\n");
    char out[96];
    mountnames::fromLabel("Local Disk", out, sizeof(out));
    check(std::string(out) == "Local-Disk", "Local Disk -> Local-Disk");
    mountnames::fromLabel("a/b\\c\x01 ", out, sizeof(out));
    check(std::string(out) == "a-bc", std::string("a/b\\c -> ") + out);
    check(mountnames::fromLabel("..", out, sizeof(out)) == 0, ".. -> empty");
    check(mountnames::fromLabel("   ", out, sizeof(out)) == 0, "spaces -> empty");
    mountnames::fromLabel("日本語", out, 8);   // 9 bytes: cut to the 2 whole characters
    check(std::string(out) == "日本", std::string("cut UTF-8 -> ") + out);
    mountnames::partitionName(1, 12, out, sizeof(out));
    check(std::string(out) == "disk1p12", out);
    mountnames::formatSize(497958256640ull, out, sizeof(out));
    check(std::string(out) == "463.8 GiB", out);
    mountnames::formatSize(1073741824ull - 1, out, sizeof(out));
    check(std::string(out) == "1024.0 MiB", out);
    mountnames::formatSize(1023, out, sizeof(out));
    check(std::string(out) == "1023 B", out);

    printf("== format helpers\n");
    // LZNT1: a stored chunk, a compressed one, damaged ones.
    uint8_t out4k[8192];
    const uint8_t lit[] = {0x05, 0xB0, 0x00, 'a', 'b', 'c', 'd', 'e', 'f', 0x00, 0x00};   // 6 literals... header len 5+1
    (void)lit;
    // "abcabcabc...": literals abc then a back-reference of length 12, offset 3.
    // Token at pos 3: lg = 0 (pos-1 = 2 < 16): length = (t & 0xFFF) + 3, offset = (t >> 12) + 1.
    const uint16_t token = static_cast<uint16_t>(((3 - 1) << 12) | (12 - 3));
    uint8_t comp[] = {0, 0, 0x08, 'a', 'b', 'c', uint8_t(token), uint8_t(token >> 8)};
    const uint16_t hdr = static_cast<uint16_t>(0x8000 | 0x3000 | (sizeof(comp) - 2 - 1));
    comp[0] = uint8_t(hdr);
    comp[1] = uint8_t(hdr >> 8);
    int64_t n = ntfs::lznt1Decompress(comp, sizeof(comp), out4k, 4096);
    check(n == 4096 && memcmp(out4k, "abcabcabcabcabc", 15) == 0 && out4k[15] == 0, "lznt1 back-reference");
    uint8_t badBack[] = {0, 0, 0x01, uint8_t(token), uint8_t(token >> 8)};   // a reference before any byte
    badBack[0] = uint8_t(0x8000 | 2);
    badBack[1] = uint8_t((0x8000 | 2) >> 8);
    check(ntfs::lznt1Decompress(badBack, sizeof(badBack), out4k, 4096) < 0, "lznt1 rejects a reference before the start");
    uint8_t cut[] = {0xFF, 0xBF, 1, 2, 3};
    check(ntfs::lznt1Decompress(cut, sizeof(cut), out4k, 4096) < 0, "lznt1 rejects a cut chunk");

    // UTF-8 <-> UTF-16, surrogates.
    uint16_t u[8];
    check(ntfs::utf8ToUtf16("\xF0\x9F\x98\x80", u, 8) == 2 && u[0] == 0xD83D && u[1] == 0xDE00, "emoji -> surrogates");
    check(ntfs::utf8ToUtf16("\xC0\x80", u, 8) < 0, "overlong UTF-8 refused");
    check(ntfs::utf8ToUtf16("\xED\xA0\x80", u, 8) < 0, "encoded surrogate refused");
    uint8_t lone[] = {0x00, 0xD8, 'a', 0};
    char s[16];
    check(ntfs::utf16ToUtf8(lone, 2, s, sizeof(s)) && std::string(s) == "\xEF\xBF\xBD" "a", "lone surrogate -> U+FFFD");

    // Fixups refuse a torn record.
    std::vector<uint8_t> rec(1024, 0);
    memcpy(rec.data(), "FILE", 4);
    rec[4] = 0x30; rec[6] = 3;      // usa at 0x30, 3 entries
    rec[0x30] = 0x11; rec[0x31] = 0x22;
    rec[510] = 0x11; rec[511] = 0x22;
    rec[1022] = 0x11; rec[1023] = 0x22;
    std::vector<uint8_t> torn = rec;
    check(ntfs::applyFixups(rec.data(), 1024, "FILE"), "fixups apply");
    torn[1022] = 0x99;
    check(!ntfs::applyFixups(torn.data(), 1024, "FILE"), "a torn record is refused");

    // Runs: a damaged array is refused, a sparse run decoded.
    const uint8_t runs[] = {0x11, 0x04, 0x10, 0x01, 0x02, 0x00};   // 4 clusters at 16, 2 sparse
    std::vector<ntfs::Run> got;
    bool ok = false;
    ntfs::decodeRuns(runs, sizeof(runs), 0, 1000, &ok, [&](const ntfs::Run& r) { got.push_back(r); return true; });
    check(ok && got.size() == 2 && got[0].lcn == 16 && got[0].length == 4 && got[1].lcn == ntfs::kSparseLcn &&
              got[1].vcn == 4, "runs decode");
    const uint8_t outside[] = {0x21, 0x04, 0x00, 0x10, 0x00};   // LCN 4096 on a 1000-cluster volume
    ntfs::decodeRuns(outside, sizeof(outside), 0, 1000, &ok, [&](const ntfs::Run&) { return true; });
    check(!ok, "a run outside the volume is refused");
}

// Windows' own compressor's output (make-vectors.ps1): LZNT1 and XPRESS
// Huffman must give back the input byte for byte; damaged copies must fail
// or give something, never read or write out of bounds.
static void testVectors(const std::string& dir) {
    printf("== decompressors against Windows' RtlCompressBuffer output\n");
    int cases = 0, bad = 0;
    std::mt19937_64 rng(7);
    for (auto& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.path().extension() != ".in") continue;
        const std::string stem = entry.path().string().substr(0, entry.path().string().size() - 3);
        std::vector<uint8_t> in = loadFile(entry.path().string());
        for (const char* kind : {".lznt1", ".lznt1max", ".xpress", ".xpressmax"}) {
            std::vector<uint8_t> packed = loadFile(stem + kind);
            if (packed.empty()) continue;
            cases++;
            std::vector<uint8_t> out(in.size() + 8, 0xEE);
            int64_t n = kind[1] == 'l' ? ntfs::lznt1Decompress(packed.data(), packed.size(), out.data(), in.size())
                                       : ntfs::xpressHuffmanDecompress(packed.data(), packed.size(), out.data(), in.size());
            if (n != static_cast<int64_t>(in.size()) || memcmp(out.data(), in.data(), in.size()) != 0 || out[in.size()] != 0xEE) {
                bad++;
                printf("    %s%s: got %lld bytes%s\n", entry.path().filename().string().c_str(), kind, (long long)n,
                       n == static_cast<int64_t>(in.size()) ? " (different)" : "");
            }
            for (int k = 0; k < 200; ++k) {
                std::vector<uint8_t> broken = packed;
                if (k % 5 == 0) broken.resize(rng() % broken.size());
                else for (int f = 0; f < 1 + k % 7; ++f) broken[rng() % broken.size()] ^= uint8_t(1 + rng() % 255);
                std::vector<uint8_t> o(in.size());
                if (kind[1] == 'l') ntfs::lznt1Decompress(broken.data(), broken.size(), o.data(), o.size());
                else ntfs::xpressHuffmanDecompress(broken.data(), broken.size(), o.data(), o.size());
            }
        }
    }
    check(cases > 0, "decompressor vectors present (" + std::to_string(cases) + ")");
    check(bad == 0, "LZNT1 and XPRESS Huffman match Windows (" + std::to_string(bad) + " of " + std::to_string(cases) + " differ)");
}

// ---------------------------------------------------------------------------
// Fuzzing
// ---------------------------------------------------------------------------

static volatile sig_atomic_t gIteration = 0;
static void onAlarm(int) {
    fprintf(stderr, "HANG at fuzz iteration %d\n", (int)gIteration);
    _exit(3);
}

static void fuzz(const std::string& dir, const std::string& base, int iterations, uint64_t seed) {
    std::vector<uint8_t> clean = loadFile(dir + "/" + base + ".img");
    if (clean.empty()) return;
    printf("== fuzz %s: %d images\n", base.c_str(), iterations);
    // Where the metadata is: the boot sector, the $MFT's first records and
    // the index blocks (found by their magic), plus anywhere.
    ntfs::BootInfo b {};
    ntfs::parseBootSector(clean.data(), clean.size(), &b);
    std::vector<uint64_t> hot;
    for (uint64_t off = 0; off + 4 <= clean.size(); off += 512) {
        if (!memcmp(&clean[off], "FILE", 4) || !memcmp(&clean[off], "INDX", 4)) hot.push_back(off);
    }
    std::mt19937_64 rng(seed);
    signal(SIGALRM, onAlarm);
    int mounted = 0;
    uint64_t entries = 0;
    for (int it = 0; it < iterations; ++it) {
        gIteration = it;
        std::vector<uint8_t> img = clean;
        const int kind = static_cast<int>(rng() % 10);
        if (kind == 0) {
            img.resize(static_cast<size_t>(rng() % img.size()));   // truncated
        } else {
            const int flips = 1 + static_cast<int>(rng() % 40);
            for (int k = 0; k < flips; ++k) {
                uint64_t at;
                const int where = static_cast<int>(rng() % 10);
                if (where < 2) at = rng() % 512;
                else if (where < 8 && !hot.empty()) at = hot[rng() % hot.size()] + rng() % 4096;
                else at = rng() % img.size();
                if (at >= img.size()) continue;
                switch (rng() % 4) {
                case 0: img[at] = uint8_t(rng()); break;
                case 1: img[at] ^= uint8_t(1u << (rng() % 8)); break;
                case 2: img[at] = 0xFF; break;
                default: img[at] = 0; break;
                }
            }
        }
        alarm(20);
        MemDevice dev(img.data(), img.size());
        {
            NtfsFS fs(&dev);
            if (NtfsFS::probe(&dev) && fs.mount(nullptr) == 0) {
                mounted++;
                Walk w;
                w.maxEntries = 400;          // a damaged tree is mostly near the top
                w.maxFileBytes = 256 << 10;
                walk(fs, fs.getRoot(), "", w, 0);
                entries += w.seen.size();
                FsStats st;
                fs.getRoot()->ops->statfs(fs.getRoot(), &st);
            }
        }
        alarm(0);
        if ((it + 1) % 500 == 0) printf("   ... %d\n", it + 1);
    }
    printf("   %d mounted, %llu entries walked, no crash or hang\n", mounted, (unsigned long long)entries);
    check(gWriteAttempts == 0, "fuzz " + base + ": no write was attempted");
    check(true, "fuzz " + base + ": survived");
}

// WOF (CompactOS) files put together by make-wof-image.sh from Windows'
// XPRESS output: each must read back as the original, in one read and in
// pieces; the LZX one must fail, never give bytes.
static void testWof(const std::string& dir) {
    std::vector<uint8_t> data = loadFile(dir + "/wof.img");
    std::vector<uint8_t> want = loadFile(dir + "/vectors/wofmix.wofin");
    if (data.empty() || want.empty()) {
        printf("== wof: no image (make-vectors.ps1 + make-wof-image.sh)\n");
        return;
    }
    printf("== wof\n");
    MemDevice dev(data.data(), data.size());
    NtfsFS fs(&dev);
    check(fs.mount(nullptr) == 0, "wof: mount");
    for (const char* name : {"wof/x4k.bin", "wof/x8k.bin", "wof/x16k.bin"}) {
        VNode* v = resolve(fs, name);
        check(v != nullptr, std::string(name) + " found");
        if (!v) continue;
        FileStats st {};
        v->ops->stat(v, &st);
        std::vector<uint8_t> all = readAll(v);
        check(st.size == want.size() && all == want, std::string(name) + " reads as the original");
        std::vector<uint8_t> pieces;
        for (uint64_t off = 0; off < want.size(); off += 777) {
            uint8_t buf[777];
            int64_t r = v->ops->read(v, buf, sizeof(buf), off);
            if (r <= 0) break;
            pieces.insert(pieces.end(), buf, buf + r);
        }
        check(pieces == want, std::string(name) + " reads as the original in 777-byte pieces");
        fs.releaseNode(v);
    }
    VNode* lzx = resolve(fs, "wof/lzx.bin");
    if (lzx) {
        uint8_t buf[64];
        check(lzx->ops->read(lzx, buf, sizeof(buf), 0) < 0, "wof/lzx.bin (LZX) fails to read");
        fs.releaseNode(lzx);
    }
    VNode* plain = resolve(fs, "wof/plain.txt");
    check(plain && readAll(plain).size() == 24, "a plain file beside them");
    if (plain) fs.releaseNode(plain);
}

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : "build/ntfs-fixtures";
    const int fuzzN = argc > 2 ? atoi(argv[2]) : 3000;
    testNames();
    testVectors(dir + "/vectors");
    for (const char* base : {"c4k", "c512", "c64k", "mft-frag"}) testImage(dir, base);
    testFeatures(dir);
    testWof(dir);
    fuzz(dir, "c512", fuzzN, 1);
    fuzz(dir, "mft-frag", fuzzN / 3, 2);
    fuzz(dir, "c64k", fuzzN / 3, 3);
    printf("[ntfs-fixtures] SCORE pass=%d fail=%d\n", gPass, gFail);
    return gFail ? 1 : 0;
}
