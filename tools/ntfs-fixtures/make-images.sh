#!/usr/bin/env bash
# Build golden NTFS images for the host-side tests of the read-only NTFS driver.
#
# Each image is made with mkntfs on a sparse file, mounted read-write with
# ntfs-3g (FUSE, so the mounts need sudo), populated, unmounted, and then
# described by three text files next to it:
#
#   NAME.img       the volume (no partition table; boot sector at byte 0)
#   NAME.manifest  one line per entry as ntfs-3g shows it, sorted by the raw
#                  bytes of the path (LC_ALL=C order), tab-separated:
#                    TYPE  PATH  SIZE  SHA256  EXTRA
#                  TYPE  f (regular file), d (directory), l (symlink: an
#                        Interix symlink ntfs-3g made, or a reparse point)
#                  PATH  relative, no leading "./", UTF-8 bytes as stored
#                  SIZE  byte size of the unnamed $DATA for f, 0 for d and l
#                  SHA256 hex digest of the unnamed $DATA for f, "-" otherwise
#                  EXTRA for f "links=N" (ntfs-3g's st_nlink), for l the
#                        readlink() text with the mount point replaced by
#                        "<mnt>" (ntfs-3g shows absolute Windows targets as
#                        <mnt>/.NTFS-3G/C:/...), "-" for d
#                  Named streams (ADS) are not in the manifest: the driver
#                  reads the unnamed stream only.
#   NAME.label     the volume label, UTF-8, no newline (empty if none)
#   NAME.info      notes: geometry, what each feature turned out to be on
#                  disk (run counts, attribute lists, compression and sparse
#                  flags, filename namespaces, reparse data), inode numbers,
#                  the image's own sha256
# plus SHA256SUMS over the images.
#
# Every image is remounted read-only afterwards and the manifest regenerated
# and compared byte for byte (sizes and sha256s included).
#
# Content is deterministic (seeded patterns, fixed mtimes); the images are
# not byte-identical between runs (mkntfs picks a random serial and GUIDs).
#
# Usage (Linux/WSL, needs ntfs-3g, ntfsprogs, python3, sudo):
#   tools/ntfs-fixtures/make-images.sh
#   SKIP_BIG=1 tools/ntfs-fixtures/make-images.sh     # no 20000-entry big/
#   IMAGES="c512 c64k" tools/ntfs-fixtures/make-images.sh
# Environment: OUT (default build/ntfs-fixtures, repo-relative), WORK
# (scratch, default build/disks-work/ntfs-images), MNT (FUSE mount point,
# default ~/ntfs-mnt: drvfs cannot hold a FUSE mount point reliably).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="${OUT:-build/ntfs-fixtures}"
case "$OUT" in /*) ;; *) OUT="$ROOT/$OUT" ;; esac
WORK="${WORK:-$ROOT/build/disks-work/ntfs-images}"
case "$WORK" in /*) ;; *) WORK="$ROOT/$WORK" ;; esac
MNT="${MNT:-$HOME/ntfs-mnt}"
SKIP_BIG="${SKIP_BIG:-0}"
IMAGES="${IMAGES:-c4k c512 c64k mft-frag}"
FIXED_TIME=1700000000   # 2023-11-14 22:13:20 UTC, every entry's atime/mtime

for tool in mkntfs ntfs-3g ntfsinfo ntfscat ntfslabel ntfsfix python3 sha256sum mountpoint; do
  command -v "$tool" >/dev/null 2>&1 || { echo "missing tool: $tool" >&2; exit 1; }
done
sudo -n true 2>/dev/null || { echo "needs passwordless sudo for the ntfs-3g mounts" >&2; exit 1; }

mkdir -p "$OUT" "$WORK" "$MNT"
if mountpoint -q "$MNT"; then
  echo "$MNT is already a mount point; unmount it first" >&2
  exit 1
fi

cleanup() {
  cd /
  if mountpoint -q "$MNT" 2>/dev/null; then
    sync
    sudo umount "$MNT" 2>/dev/null || sudo umount -l "$MNT" || true
  fi
  sync
}
trap cleanup EXIT
trap 'exit 130' INT TERM

PY="$WORK/ntfsfix.py"
cat > "$PY" <<'PYEOF'
import errno, hashlib, os, random, re, stat, struct, subprocess, sys

T = int(os.environ.get('FIXED_TIME', '1700000000'))
SKIP_BIG = os.environ.get('SKIP_BIG', '0') == '1'
NOTES = []

def note(s):
    NOTES.append(s)

# ---- deterministic content -------------------------------------------------
def rnd(seed, n):
    return random.Random(seed).randbytes(n)

def text(seed, n):
    out = bytearray()
    i = 0
    while len(out) < n:
        out += b'%s line %06d: the quick brown fox jumps over the lazy dog\n' % (seed.encode(), i)
        i += 1
    return bytes(out[:n])

def write(path, data):
    d = os.path.dirname(path)
    if d:
        os.makedirs(d, exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)

def set_attrib(path, value):
    os.setxattr(path, 'system.ntfs_attrib_be', struct.pack('>I', value), follow_symlinks=False)

def get_attrib(path):
    try:
        return struct.unpack('>I', os.getxattr(path, 'system.ntfs_attrib_be', follow_symlinks=False))[0]
    except OSError:
        return None

def blocks(path):
    return os.lstat(path).st_blocks * 512

# ---- reparse buffers (MS-FSCC 2.1.2.1, 2.1.2.4, 2.1.2.5) ---------------------
def reparse_mount_point(substitute, printname):
    s = substitute.encode('utf-16-le')
    p = printname.encode('utf-16-le')
    path = s + b'\0\0' + p + b'\0\0'          # as Windows writes junctions
    data = struct.pack('<HHHH', 0, len(s), len(s) + 2, len(p)) + path
    return struct.pack('<IHH', 0xA0000003, len(data), 0) + data

def reparse_symlink(substitute, printname, flags):
    s = substitute.encode('utf-16-le')
    p = printname.encode('utf-16-le')
    path = p + s                                # print name first, no NULs (mklink)
    data = struct.pack('<HHHHI', len(p), len(s), 0, len(p), flags) + path
    return struct.pack('<IHH', 0xA000000C, len(data), 0) + data

def set_reparse(path, buf):
    os.setxattr(path, 'system.ntfs_reparse_data', buf, follow_symlinks=False)

# ---- shared pieces ---------------------------------------------------------
UNICODE = ['日本語のファイル.txt', 'Ελληνικά.txt', 'café.txt', '😀 emoji 🎉.txt', 'mixed 名前 ü.bin']

def unicode_names(prefix=''):
    for n in UNICODE:
        write(prefix + n, n.encode() + b'\n')

def deep_tree(depth):
    p = '/'.join('d%02d' % i for i in range(1, depth + 1))
    os.makedirs(p)
    write(p + '/leaf.txt', b'leaf at depth %d\n' % depth)
    assert len(p + '/leaf.txt') < 240

def many(dirname, count, fmt):
    os.mkdir(dirname)
    for i in range(count):
        n = fmt % i
        with open(os.path.join(dirname, n), 'wb') as f:
            f.write(n.encode() + b'\n')

def fill_volume(dirname, chunk):
    """Fill the volume with chunk-sized files until ENOSPC; return their names."""
    os.mkdir(dirname)
    names = []
    data = bytes([0xA5]) * chunk
    i = 0
    while True:
        n = os.path.join(dirname, 'fill%05d' % i)
        try:
            fd = os.open(n, os.O_CREAT | os.O_WRONLY | os.O_TRUNC, 0o644)
        except OSError as e:
            if e.errno == errno.ENOSPC:
                break
            raise
        ok = True
        try:
            ok = os.write(fd, data) == len(data)
        except OSError as e:
            if e.errno != errno.ENOSPC:
                raise
            ok = False
        try:
            os.close(fd)
        except OSError:
            ok = False
        if not ok:
            os.unlink(n)
            break
        names.append(n)
        i += 1
    os.sync()
    return names

def remount(fn):
    """Unmount the volume, call fn(image) on the unmounted image, mount it again."""
    img, mnt, opts = os.environ['NTFS_IMG'], os.environ['NTFS_MNT'], os.environ['NTFS_OPTS']
    os.sync()
    os.chdir('/')
    subprocess.run(['sudo', 'umount', mnt], check=True)
    os.sync()
    try:
        return fn(img)
    finally:
        subprocess.run(['sudo', 'ntfs-3g', '-o', opts, img, mnt], check=True)
        os.chdir(mnt)

def first_lcns(img, pattern):
    """Parse $MFT and return {name: first LCN of the unnamed $DATA} for the
    in-use records with a $FILE_NAME matching pattern."""
    with open(img, 'rb') as f:
        bs = f.read(512)
    csize = cluster_size(img)
    c = struct.unpack_from('<b', bs, 0x40)[0]
    rsize = c * csize if c > 0 else 1 << -c
    mft = subprocess.run(['ntfscat', '-q', '-i', '0', img], capture_output=True, check=True).stdout
    rx = re.compile(pattern)
    res = {}
    for off in range(0, len(mft) - rsize + 1, rsize):
        r = bytearray(mft[off:off + rsize])
        if r[:4] != b'FILE' or not (struct.unpack_from('<H', r, 0x16)[0] & 1):
            continue
        uo, uc = struct.unpack_from('<HH', r, 4)
        for i in range(1, uc):
            r[i * 512 - 2:i * 512] = r[uo + 2 * i:uo + 2 * i + 2]
        p = struct.unpack_from('<H', r, 0x14)[0]
        name = lcn = None
        while p + 8 <= rsize:
            t, ln = struct.unpack_from('<II', r, p)
            if t == 0xFFFFFFFF or ln == 0:
                break
            nonres, nlen = r[p + 8], r[p + 9]
            if t == 0x30 and not nonres:
                vo = struct.unpack_from('<H', r, p + 0x14)[0]
                fl = r[p + vo + 0x40]
                name = bytes(r[p + vo + 0x42:p + vo + 0x42 + 2 * fl]).decode('utf-16-le')
            elif t == 0x80 and nonres and nlen == 0:
                q = p + struct.unpack_from('<H', r, p + 0x20)[0]
                h = r[q]
                ls, os_ = h & 15, h >> 4
                lcn = int.from_bytes(r[q + 1 + ls:q + 1 + ls + os_], 'little', signed=True)
            p += ln
        if name is not None and lcn is not None and rx.fullmatch(name):
            res[name] = lcn
    return res

def compressed_dir(d, sizes):
    os.mkdir(d)
    set_attrib(d, 0x800)       # FILE_ATTRIBUTE_COMPRESSED: new files inherit it
    write(d + '/text.txt', text('compressible', sizes['text']))
    mixed = bytearray()
    i = 0
    while len(mixed) < sizes['mixed']:
        mixed += rnd('mixed-%d' % i, 4096) + text('mixed-%d' % i, 4096)
        i += 1
    write(d + '/mixed.bin', bytes(mixed[:sizes['mixed']]))
    write(d + '/random.bin', rnd('incompressible', sizes['random']))
    write(d + '/small.txt', text('small-compressed', 3000))
    # holes.bin: data at 0, then a gap (whole compression units of zeros that
    # ntfs-3g leaves unallocated), then data starting in the middle of a unit.
    cu = sizes['cu']
    with open(d + '/holes.bin', 'wb') as f:
        f.write(text('holes-a', cu // 3))
        f.seek(3 * cu + cu // 2)
        f.write(text('holes-b', cu // 4))
    os.mkdir(d + '/sub')
    write(d + '/sub/inner.txt', text('inner', 100 * 1024))
    for n in ['', '/text.txt', '/mixed.bin', '/random.bin', '/small.txt', '/holes.bin', '/sub', '/sub/inner.txt']:
        a = get_attrib(d + n)
        note('attrib %-28s %s%s' % (d + n, 'none' if a is None else '0x%08x' % a,
                                   '' if a is None or not (a & 0x800) else ' (COMPRESSED)'))

def sparse_file(path, size, offsets):
    fd = os.open(path, os.O_CREAT | os.O_WRONLY, 0o644)
    for k, off in enumerate(offsets):
        os.pwrite(fd, text('sparse-%d' % k, 4000), off)
    os.ftruncate(fd, size)
    os.close(fd)
    note('sparse %s: apparent %d bytes, allocated %d bytes (st_blocks)' % (path, os.lstat(path).st_size, blocks(path)))

def fix_times():
    paths = []
    for dp, dns, fns in os.walk('.', topdown=False):
        for n in fns + dns:
            paths.append(os.path.join(dp, n))
    bad = []
    for p in paths:
        try:
            os.utime(p, (T, T), follow_symlinks=False)
        except OSError:
            bad.append(p[2:])
    try:
        os.utime('.', (T, T))
    except OSError:
        pass
    if bad:
        note('times: ntfs-3g refused utime (EIO) on reparse points: ' + ', '.join(sorted(bad)))

# ---- images ----------------------------------------------------------------
def pop_c4k():
    # 1. A fragmented 6 MiB file: fill the volume with 64 KiB files, delete
    #    every other one in on-disk order (ntfs-3g scatters new files over the
    #    volume, so creation order says nothing), write the big file into the
    #    holes, delete the rest.
    filler = fill_volume('.filler', 65536)
    lcns = remount(lambda img: first_lcns(img, r'fill\d{5}'))
    filler.sort(key=lambda n: lcns.get(os.path.basename(n), -1))
    for n in filler[0::2]:
        os.unlink(n)
    os.sync()
    big = rnd('large', 6 * 1024 * 1024 + 1234)
    with open('large.bin', 'wb') as f:
        for off in range(0, len(big), 65536):
            f.write(big[off:off + 65536])
            f.flush()
            os.fsync(f.fileno())
    for n in filler[1::2]:
        os.unlink(n)
    os.rmdir('.filler')
    os.sync()
    note('fragmentation: %d filler files of 64 KiB filled the volume, every other one (in LCN order, %d LCNs found in $MFT) deleted before large.bin' % (len(filler), len(lcns)))

    os.mkdir('files')
    write('files/r0.bin', b'')
    write('files/r1.txt', b'x')
    write('files/r100.txt', text('r100', 100))
    write('files/r600.txt', text('r600', 600))
    write('files/m5000.bin', rnd('m5000', 5000))
    write('files/m70000.bin', rnd('m70000', 70000))

    deep_tree(30)
    if not SKIP_BIG:
        many('big', 20000, 'f%05d')
    unicode_names()
    os.mkdir('case')
    write('case/Readme.txt', b'Readme.txt: mixed case\n')
    write('case/README.txt', b'README.txt: upper case, a longer content\n')
    write('case/readme.TXT', b'readme.TXT: lower name, upper extension, longest content of the three\n')
    longname = ('long_name_' + 'abcdefghijklmnopqrstuvwxyz0123456789' * 6)[:196] + '.txt'
    assert len(longname) == 200
    write(longname, b'a file with a 200-character name\n')

    sparse_file('sparse.bin', 64 * 1024 * 1024, [0, 10 * 1024 * 1024 + 123, 63 * 1024 * 1024])
    # init.bin: 5000 bytes written, then grown to 1 MiB with ftruncate: ntfs-3g
    # leaves initialized_size at the written end (and the tail sparse).
    fd = os.open('init.bin', os.O_CREAT | os.O_WRONLY, 0o644)
    os.write(fd, text('init', 5000))
    os.ftruncate(fd, 1024 * 1024)
    os.close(fd)

    compressed_dir('compressed', {'text': 1024 * 1024, 'mixed': 300 * 1024, 'random': 200 * 1024, 'cu': 65536})

    os.makedirs('links/sub')
    write('links/orig.txt', b'one file, three names\n')
    os.link('links/orig.txt', 'links/hard1.txt')
    os.link('links/orig.txt', 'links/sub/hard2.txt')

    os.mkdir('manylinks')
    write('manylinks/l000', b'one file with 300 names (forces an $ATTRIBUTE_LIST)\n')
    for i in range(1, 300):
        os.link('manylinks/l000', 'manylinks/l%03d' % i)

    os.mkdir('ads')
    write('ads/streams.txt', b'main stream of ads/streams.txt; the 50 named streams are not part of the file\n')
    for i in range(1, 51):
        os.setxattr('ads/streams.txt', 'user.stream%02d' % i, text('stream-%02d' % i, 2048))

    os.mkdir('sym')
    os.symlink('../café.txt', 'sym/rel')
    os.symlink('../d01', 'sym/reldir')
    os.symlink('/etc/passwd', 'sym/abs')

    os.mkdir('reparse')
    os.mkdir('reparse/junction')
    set_reparse('reparse/junction', reparse_mount_point('\\??\\C:\\Users', 'C:\\Users'))
    write('reparse/winrel', b'')
    set_reparse('reparse/winrel', reparse_symlink('..\\café.txt', '..\\café.txt', 1))
    write('reparse/winabs', b'')
    set_reparse('reparse/winabs', reparse_symlink('\\??\\C:\\Windows\\notepad.exe', 'C:\\Windows\\notepad.exe', 0))

    os.mkdir('emptydir')
    write('empty.txt', b'')
    write('.hidden', b'a dot file\n')
    write('hidsys.txt', b'hidden and system attributes; still listed\n')
    set_attrib('hidsys.txt', 0x6)
    note('attrib hidsys.txt %s' % ('0x%08x' % get_attrib('hidsys.txt')))

def pop_c512():
    os.mkdir('files')
    for n in [0, 1, 100, 600, 1000, 5000, 70000, 300000]:
        write('files/s%d.bin' % n, rnd('c512-%d' % n, n))
    many('many', 2000, 'entry%04d.txt')
    compressed_dir('compressed', {'text': 200 * 1024, 'mixed': 64 * 1024, 'random': 50 * 1024, 'cu': 8192})
    unicode_names()
    deep_tree(10)
    write('empty.txt', b'')

def pop_c64k():
    os.mkdir('files')
    for n in [0, 10, 65536, 65537, 1024 * 1024 + 7]:
        write('files/s%d.bin' % n, rnd('c64k-%d' % n, n))
    many('many', 3000, 'n%04d')
    sparse_file('sparse.bin', 16 * 1024 * 1024, [0, 5 * 1024 * 1024 + 1, 16 * 1024 * 1024 - 4000])
    unicode_names()
    deep_tree(5)

def pop_mft_frag():
    many('pre', 3000, 'p%04d')
    os.sync()
    filler = fill_volume('.filler', 65536)
    for n in filler[0::2]:
        os.unlink(n)
    os.sync()
    many('post', 3000, 'q%04d')
    os.sync()
    for n in filler[1::2]:
        os.unlink(n)
    os.rmdir('.filler')
    os.sync()
    write('after.txt', text('after', 10000))
    note('mft-frag: 3000 files, %d filler files of 64 KiB filled the volume, every other one deleted, 3000 more files, rest of the filler deleted' % len(filler))

KEYS = {
    'c4k': ['large.bin', 'files/r0.bin', 'files/r600.txt', 'files/m5000.bin', 'files/m70000.bin',
            'big', 'case/Readme.txt', 'case/README.txt', 'case/readme.TXT', 'sparse.bin', 'init.bin',
            'compressed', 'compressed/text.txt', 'compressed/mixed.bin', 'compressed/random.bin',
            'compressed/small.txt', 'compressed/holes.bin', 'links/orig.txt', 'manylinks/l000',
            'ads/streams.txt', 'sym/rel', 'sym/reldir', 'sym/abs', 'reparse/junction', 'reparse/winrel',
            'reparse/winabs', 'hidsys.txt', 'café.txt', '😀 emoji 🎉.txt'],
    'c512': ['files/s300000.bin', 'files/s600.bin', 'many', 'compressed/text.txt', 'compressed/holes.bin',
             'compressed/random.bin'],
    'c64k': ['files/s65537.bin', 'files/s1048583.bin', 'many', 'sparse.bin'],
    'mft-frag': ['pre', 'post', 'after.txt'],
}

def populate(kind, mnt, notes_path):
    os.chdir(mnt)
    {'c4k': pop_c4k, 'c512': pop_c512, 'c64k': pop_c64k, 'mft-frag': pop_mft_frag}[kind]()
    os.sync()
    fix_times()
    os.sync()
    with open(notes_path, 'w') as f:
        for n in NOTES:
            f.write(n + '\n')

def keys(kind, mnt, keys_path):
    os.chdir(mnt)
    with open(keys_path, 'wb') as f:
        for p in KEYS[kind]:
            if not os.path.lexists(p):
                continue
            st = os.lstat(p)
            a = get_attrib(p)
            f.write(b'%s\t%d\t%s\n' % (p.encode(), st.st_ino, b'-' if a is None else b'0x%08x' % a))

# ---- manifest --------------------------------------------------------------
def manifest(mnt):
    os.chdir(mnt)
    mb = os.fsencode(mnt)
    items = []
    for dp, dns, fns in os.walk(b'.', followlinks=False):
        for n in dns + fns:
            items.append(os.path.join(dp, n)[2:])
    items.sort()
    out = []
    for p in items:
        st = os.lstat(p)
        if stat.S_ISLNK(st.st_mode):
            t = os.readlink(p)
            if t.startswith(mb + b'/'):
                t = b'<mnt>' + t[len(mb):]
            out.append(b'l\t%s\t0\t-\t%s\n' % (p, t))
        elif stat.S_ISDIR(st.st_mode):
            out.append(b'd\t%s\t0\t-\t-\n' % p)
        elif stat.S_ISREG(st.st_mode):
            h = hashlib.sha256()
            with open(p, 'rb') as f:
                while True:
                    b = f.read(1 << 20)
                    if not b:
                        break
                    h.update(b)
            out.append(b'f\t%s\t%d\t%s\tlinks=%d\n' % (p, st.st_size, h.hexdigest().encode(), st.st_nlink))
        else:
            raise SystemExit('unexpected file type: %r' % p)
    return b''.join(out)

# ---- on-disk report (ntfsinfo on the unmounted image) ----------------------
ROW = re.compile(r'^\s+0x([0-9a-f]+)\s+(0x[0-9a-f]+|<HOLE>)\s+0x([0-9a-f]+)\s*$')

def ntfsinfo(img, ino):
    r = subprocess.run(['ntfsinfo', '-i', str(ino), '-v', img], capture_output=True, text=True, errors='replace')
    return r.stdout

def attrs(info):
    cur = None
    res = []
    for line in info.splitlines():
        m = re.match(r'^Dumping attribute (\S+) \((0x[0-9a-f]+)\) from mft record (\d+)', line)
        if m:
            cur = {'type': m.group(1), 'record': int(m.group(3)), 'lines': []}
            res.append(cur)
            continue
        if cur is not None:
            cur['lines'].append(line)
    return res

def field(a, name):
    for l in a['lines']:
        m = re.match(r'^\s*' + re.escape(name) + r':\s*(.*)$', l)
        if m:
            return m.group(1).strip()
    return None

def runs(a):
    n = holes = 0
    for l in a['lines']:
        m = ROW.match(l)
        if m:
            n += 1
            if m.group(2) == '<HOLE>':
                holes += 1
    return n, holes

def describe(img, path, ino):
    info = ntfsinfo(img, ino)
    al = attrs(info)
    recs = sorted({a['record'] for a in al})
    out = ['%s: inode %d, MFT records %s' % (path, ino, ','.join(map(str, recs)) if len(recs) <= 12
                                             else '%d..%d (%d records)' % (recs[0], recs[-1], len(recs)))]
    out.append('  $ATTRIBUTE_LIST: %s' % ('yes' if any(a['type'] == '$ATTRIBUTE_LIST' for a in al) else 'no'))
    si = [a for a in al if a['type'] == '$STANDARD_INFORMATION']
    if si:
        out.append('  file attributes: %s' % field(si[0], 'File attributes'))
    fns = [a for a in al if a['type'] == '$FILE_NAME']
    nss = sorted({field(a, 'Namespace') for a in fns})
    out.append('  $FILE_NAME attributes: %d, namespaces %s' % (len(fns), ','.join(nss)))
    data = [a for a in al if a['type'] == '$DATA']
    unnamed = [a for a in data if field(a, 'Attribute name') is None]
    named = {field(a, 'Attribute name') for a in data} - {None}
    if named:
        out.append('  named $DATA streams: %d (records %s)' % (len(named), ','.join(map(str, sorted({a['record'] for a in data if field(a, 'Attribute name') is not None})))))
    for a in unnamed:
        if field(a, 'Resident') == 'Yes':
            out.append('  unnamed $DATA: resident in record %d, %s bytes' % (a['record'], (field(a, 'Data size') or '?').split()[0]))
        else:
            n, h = runs(a)
            s = '  unnamed $DATA: non-resident in record %d, highest VCN %s, flags %s, %d runs (%d data, %d holes), cu %s' % (
                a['record'], (field(a, 'Highest VCN') or '?').split()[0],
                field(a, 'Attribute flags'), n, n - h, h, (field(a, 'Compression unit') or '?').split()[0])
            if field(a, 'Data size'):
                s += ', data %s init %s alloc %s' % (field(a, 'Data size').split()[0], field(a, 'Initialized size').split()[0],
                                                    field(a, 'Allocated size').split()[0])
            if field(a, 'Compressed size'):
                s += ' compressed/sparse size %s' % field(a, 'Compressed size').split()[0]
            out.append(s)
    if any(a['type'] == '$REPARSE_POINT' for a in al):
        out.append('  $REPARSE_POINT: ' + decode_reparse(cat(img, ino, '0xc0')))
    if any(a['type'] == '$INDEX_ROOT' for a in al):
        ia = [a for a in al if a['type'] == '$INDEX_ALLOCATION']
        nruns = sum(runs(a)[0] for a in ia)
        out.append('  index $I30: ' + index_tree(img, ino) + ', $INDEX_ALLOCATION in %d runs' % nruns)
    return out

def cat(img, ino, atype, name=None):
    cmd = ['ntfscat', '-q', '-a', atype, '-i', str(ino)]
    if name:
        cmd[2:2] = ['-n', name]
    return subprocess.run(cmd + [img], capture_output=True).stdout

def decode_reparse(b):
    if len(b) < 8:
        return 'unreadable (%d bytes)' % len(b)
    tag, dlen = struct.unpack_from('<IH', b, 0)
    s = 'tag 0x%08x, %d data bytes' % (tag, dlen)
    if tag in (0xA0000003, 0xA000000C):
        so, sl, po, pl = struct.unpack_from('<HHHH', b, 8)
        base = 16 if tag == 0xA0000003 else 20
        sub = b[base + so:base + so + sl].decode('utf-16-le', 'replace')
        prn = b[base + po:base + po + pl].decode('utf-16-le', 'replace')
        s += ', substitute %r, print %r' % (sub, prn)
        if tag == 0xA000000C:
            s += ', flags %d (%s)' % (struct.unpack_from('<I', b, 16)[0], 'relative' if b[16] & 1 else 'absolute')
    return s

def cluster_size(img):
    with open(img, 'rb') as f:
        bs = f.read(512)
    bps = struct.unpack_from('<H', bs, 11)[0]
    spc = bs[13]
    return bps * (spc if spc <= 0x80 else 1 << (256 - spc))

def index_tree(img, ino):
    """Walk the directory's $I30 B+tree from $INDEX_ROOT through the INDX
    blocks (fixups applied) and report its shape."""
    root = cat(img, ino, '0x90', '$I30')
    alloc = cat(img, ino, '0xa0', '$I30')
    bsize = struct.unpack_from('<I', root, 8)[0]
    csize = cluster_size(img)
    vunit = csize if bsize >= csize else 512

    def entries(buf, hdr):
        eo, il = struct.unpack_from('<II', buf, hdr)
        p, end, res = hdr + eo, hdr + il, []
        while p < end:
            ln, kl, fl = struct.unpack_from('<HHH', buf, p + 8)
            sub = struct.unpack_from('<Q', buf, p + ln - 8)[0] if fl & 1 else None
            res.append((fl & 2 != 0, sub))
            if fl & 2:
                break
            p += ln
        return res

    def block(vcn):
        off = vcn * vunit
        b = bytearray(alloc[off:off + bsize])
        assert b[:4] == b'INDX', 'no INDX at vcn %d' % vcn
        uo, uc = struct.unpack_from('<HH', b, 4)
        for i in range(1, uc):
            b[i * 512 - 2:i * 512] = b[uo + 2 * i:uo + 2 * i + 2]
        return b

    levels = {}
    names = [0]
    def walk(ents, depth):
        levels[depth] = levels.get(depth, 0) + 1
        for last, sub in ents:
            if not last:
                names[0] += 1
            if sub is not None:
                walk(entries(block(sub), 0x18), depth + 1)
    walk(entries(root, 16), 0)
    shape = ', '.join('level %d: %d node%s' % (d, n, 's' if n != 1 else '') for d, n in sorted(levels.items()))
    return ('index block %d bytes, cluster %d, VCN unit %d bytes; %d levels incl. the root (%s); %d entries reached'
            % (bsize, csize, vunit, len(levels), shape, names[0]))

def interix(img, ino):
    r = subprocess.run(['ntfscat', '-i', str(ino), img], capture_output=True)
    d = r.stdout
    if d[:8] == b'IntxLNK\x01':
        return 'Interix symlink: $DATA = "IntxLNK\\1" + UTF-16LE %r' % d[8:].decode('utf-16-le', 'replace')
    return 'first bytes of $DATA: %r' % d[:16]

def report(img, keys_path):
    out = []
    info = ntfsinfo(img, 0)
    for a in attrs(info):
        if a['type'] == '$DATA' and field(a, 'Attribute name') is None:
            n, h = runs(a)
            out.append('$MFT unnamed $DATA: %s bytes, %d runs (record %d)' % ((field(a, 'Data size') or '?').split()[0], n, a['record']))
            for l in a['lines']:
                if ROW.match(l):
                    out.append('    ' + ' '.join(l.split()))
    with open(keys_path, 'rb') as f:
        for line in f:
            p, ino, attrib = line.rstrip(b'\n').split(b'\t')
            p = p.decode()
            out += describe(img, p, int(ino))
            out.append('  system.ntfs_attrib_be via ntfs-3g: %s' % attrib.decode())
            if p.startswith('sym/'):
                out.append('  ' + interix(img, int(ino)))
    print('\n'.join(out))

if __name__ == '__main__':
    cmd = sys.argv[1]
    if cmd == 'populate':
        populate(sys.argv[2], sys.argv[3], sys.argv[4])
    elif cmd == 'keys':
        keys(sys.argv[2], sys.argv[3], sys.argv[4])
    elif cmd == 'manifest':
        sys.stdout.buffer.write(manifest(sys.argv[2]))
    elif cmd == 'report':
        report(sys.argv[2], sys.argv[3])
    else:
        raise SystemExit('unknown command ' + cmd)
PYEOF

export FIXED_TIME SKIP_BIG

mount_img() {   # mount_img IMG [ro]
  local opts="uid=$(id -u),gid=$(id -g),streams_interface=xattr"
  if [ "${2:-}" = ro ]; then opts="ro,$opts"; else opts="compression,$opts"; fi
  export NTFS_IMG="$1" NTFS_MNT="$MNT" NTFS_OPTS="$opts"   # for remount() in ntfsfix.py
  sudo ntfs-3g -o "$opts" "$1" "$MNT"
  mountpoint -q "$MNT" || { echo "ntfs-3g did not mount $1" >&2; exit 1; }
}

umount_img() {
  cd /
  sync
  sudo umount "$MNT"
  sync
  if mountpoint -q "$MNT"; then echo "$MNT still mounted" >&2; exit 1; fi
}

build_image() {   # build_image NAME SIZE CLUSTER LABEL
  local name=$1 size=$2 cluster=$3 label=$4
  local img="$OUT/$name.img" info="$OUT/$name.info" t0=$SECONDS
  echo "== $name: $size, cluster $cluster, label '${label}'"
  rm -f "$img" "$OUT/$name.manifest" "$OUT/$name.label" "$info" "$WORK/$name".{notes,keys,manifest2}
  truncate -s "$size" "$img"
  local labelopt=()
  [ -n "$label" ] && labelopt=(-L "$label")
  if ! mkntfs -F -q -Q -T -s 512 -p 0 -H 0 -S 0 -c "$cluster" "${labelopt[@]}" "$img" > "$WORK/$name.mkntfs" 2>&1; then
    cat "$WORK/$name.mkntfs" >&2
    echo "mkntfs failed" >&2
    exit 1
  fi

  mount_img "$img"
  python3 "$PY" populate "$name" "$MNT" "$WORK/$name.notes"
  python3 "$PY" manifest "$MNT" > "$OUT/$name.manifest"
  python3 "$PY" keys "$name" "$MNT" "$WORK/$name.keys"
  local df_line; df_line=$(df -B1 --output=size,used,avail "$MNT" | tail -1)
  umount_img

  printf '%s' "$label" > "$OUT/$name.label"
  local got_label; got_label=$(ntfslabel "$img" 2>/dev/null)
  [ "$got_label" = "$label" ] || { echo "label mismatch: '$got_label' vs '$label'" >&2; exit 1; }

  # Check: remount read-only and regenerate the manifest (re-reads and
  # re-hashes every file), which must match byte for byte.
  mount_img "$img" ro
  python3 "$PY" manifest "$MNT" > "$WORK/$name.manifest2"
  umount_img
  cmp "$OUT/$name.manifest" "$WORK/$name.manifest2" \
    || { echo "$name: manifest differs after read-only remount" >&2; exit 1; }

  local sha; sha=$(sha256sum "$img" | cut -d' ' -f1)
  {
    echo "image: $name.img"
    echo "sha256: $sha"
    echo "size: $(stat -c %s "$img") bytes, cluster size $cluster, label '$label'"
    echo "made: mkntfs -F -q -Q -T -s 512 -p 0 -H 0 -S 0 -c $cluster ${labelopt[*]}; populated through ntfs-3g $(ntfs-3g --version 2>&1 | head -1 | cut -d' ' -f2)"
    echo "mount options: compression,streams_interface=xattr (rw), ro (check); all mtimes/atimes set to $FIXED_TIME"
    echo "SKIP_BIG=$SKIP_BIG"
    echo "df (bytes, size used avail) before unmount: $df_line"
    echo "manifest: $(wc -l < "$OUT/$name.manifest") entries ($(grep -c '^f' "$OUT/$name.manifest" || true) f, $(grep -c '^d' "$OUT/$name.manifest" || true) d, $(grep -c '^l' "$OUT/$name.manifest" || true) l); verified by a read-only remount"
    echo
    echo "-- volume (ntfsinfo -m)"
    ntfsinfo -m "$img" 2>/dev/null | grep -v -e '^ *$' -e 'Name of device' | sed -e 's/^/  /' | head -40
    echo
    echo "-- ntfsfix -n (no action, consistency of \$MFT/\$MFTMirr and the boot sectors)"
    ntfsfix -n "$img" 2>&1 | sed -e 's/^/  /'
    echo
    echo "-- notes from populating"
    sed -e 's/^/  /' "$WORK/$name.notes"
    echo
    echo "-- on disk (ntfsinfo -i N -v on the unmounted image)"
    python3 "$PY" report "$img" "$WORK/$name.keys" | sed -e 's/^/  /'
  } > "$info"
  [ "$(sha256sum "$img" | cut -d' ' -f1)" = "$sha" ] || { echo "$name: the image changed during the read-only checks" >&2; exit 1; }
  echo "   $name done in $((SECONDS - t0)) s: $(wc -l < "$OUT/$name.manifest") manifest entries, sha256 $sha"
}

T_START=$SECONDS
for image in $IMAGES; do
  case "$image" in
    c4k)      build_image c4k 96M 4096 "Fixture 4K" ;;
    c512)     build_image c512 24M 512 "" ;;
    c64k)     build_image c64k 128M 65536 "Big Clusters" ;;
    mft-frag) build_image mft-frag 64M 4096 "MFT Frag" ;;
    *) echo "unknown image $image" >&2; exit 1 ;;
  esac
done

( cd "$OUT" && sha256sum ./*.img | sed 's# \./# #' > SHA256SUMS )
echo "all images in $OUT ($((SECONDS - T_START)) s)"
