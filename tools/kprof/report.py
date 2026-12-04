#!/usr/bin/env python3
"""Names and adds up the samples of /bin/kprof.

    report.py SAMPLES [--lib DIR]... [--kernel-map build/kernel.map] [--top N] [--pid PID]

Program samples name the file mapped there and the offset in it; the file is
looked for by name in the --lib directories (unstripped builds: Ladybird's
build-gui/lib, the vcpkg libraries, build/mlibc-root/lib, ...), the offset is
turned into an address through its program headers, and llvm-symbolizer names
the function. Kernel samples are kernel.map addresses.
"""
import argparse, bisect, collections, os, re, struct, subprocess, sys

SYSCALLS = {}


def load_syscalls(header):
    try:
        text = open(header, encoding='utf-8', errors='replace').read()
    except OSError:
        return
    body = text[text.index('enum class SyscallNumber'):]
    body = body[body.index('{') + 1:body.index('};')]
    n = 0
    for line in body.splitlines():
        m = re.match(r'\s*(\w+)\s*(?:=\s*(\d+))?\s*,', line)
        if m:
            if m.group(2):
                n = int(m.group(2))
            SYSCALLS[n] = m.group(1)
            n += 1


def site_name(site):
    if site < 256:
        return 'syscall ' + SYSCALLS.get(site, str(site))
    if site < 512:
        return 'irq %#x' % (site - 256)
    if site < 768:
        return 'exception %d' % (site - 512)
    return {768: 'idle poll', 769: 'other', 770: 'resume'}.get(site, str(site))


def load_segments(path):
    """(offset, vaddr, filesz) of each PT_LOAD."""
    with open(path, 'rb') as f:
        h = f.read(64)
        if h[:4] != b'\x7fELF':
            return []
        phoff, = struct.unpack_from('<Q', h, 32)
        phentsize, phnum = struct.unpack_from('<HH', h, 54)
        f.seek(phoff)
        table = f.read(phentsize * phnum)
    out = []
    for i in range(phnum):
        ptype, flags, offset, vaddr, paddr, filesz = struct.unpack_from('<IIQQQQ', table, i * phentsize)
        if ptype == 1:
            out.append((offset, vaddr, filesz))
    return out


class Symbolizer:
    def __init__(self, dirs):
        self.index = {}
        for d in dirs:
            for root, _, files in os.walk(d):
                for name in files:
                    self.index.setdefault(name, os.path.join(root, name))
        self.cache = {}

    def find(self, path):
        base = os.path.basename(path)
        hit = self.index.get(base)
        if not hit:
            # liblagom-web.so.0 -> liblagom-web.so.0.1.0 and the like
            for name, full in self.index.items():
                if name.startswith(base + '.'):
                    return full
        return hit

    def names(self, path, offsets):
        """{offset: function} for one file."""
        result = {o: '%s+%#x' % (os.path.basename(path), o) for o in offsets}
        local = self.find(path)
        if not local:
            return result
        segments = load_segments(local)
        addresses = {}
        for o in offsets:
            for off, vaddr, size in segments:
                if off <= o < off + max(size, 1):
                    addresses[o] = vaddr + (o - off)
                    break
            else:
                addresses[o] = o
        todo = sorted(set(addresses.values()))
        if not todo:
            return result
        p = subprocess.run(['llvm-symbolizer', '--obj=' + local, '--functions=linkage', '--demangle',
                            '--no-inlines', '--output-style=GNU'],
                           input='\n'.join('%#x' % a for a in todo), capture_output=True, text=True)
        lines = p.stdout.splitlines()
        named = {}
        for i, a in enumerate(todo):
            fn = lines[2 * i] if 2 * i < len(lines) else '??'
            named[a] = fn if fn != '??' else '%s+%#x' % (os.path.basename(path), a)
        short = os.path.basename(path).split('.so')[0]
        for o, a in addresses.items():
            result[o] = '%s  [%s]' % (named[a][:110], short)
        return result


def load_kernel_map(path):
    symbols = []
    try:
        for line in open(path, encoding='utf-8', errors='replace'):
            parts = line.split()
            if len(parts) >= 3 and re.match(r'^0001:', parts[0]) and re.match(r'^[0-9a-f]{16}$', parts[2]):
                symbols.append((int(parts[2], 16), parts[1]))
    except OSError:
        pass
    symbols.sort()
    return symbols


def kernel_name(symbols, address):
    keys = [s[0] for s in symbols]
    i = bisect.bisect_right(keys, address) - 1
    if i < 0:
        return 'kernel+%#x' % address
    name = symbols[i][1]
    m = re.match(r'\?(\w+)@(\w+)@', name)
    if m:
        name = '%s::%s' % (m.group(2), m.group(1))
    else:
        m = re.match(r'\?(\w+)@', name)
        if m:
            name = m.group(1)
    return name + '  [kernel]'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('samples')
    ap.add_argument('--lib', action='append', default=[])
    ap.add_argument('--kernel-map')
    ap.add_argument('--syscalls', help='include/cpu/syscall/syscall.hpp')
    ap.add_argument('--top', type=int, default=40)
    ap.add_argument('--pid', type=int)
    args = ap.parse_args()
    if args.syscalls:
        load_syscalls(args.syscalls)

    user, kernel, idle = [], [], 0
    per_cpu = collections.Counter()
    maps = collections.defaultdict(list)   # pid -> [(sample index, start, end, offset, path)]
    # Samples printed to a serial log may be cut by other output: keep only the
    # lines whose fields parse.
    def well_formed(f):
        try:
            if f[0] == 'm':
                int(f[1]); int(f[2]); int(f[3], 16); int(f[4], 16); int(f[5], 16)
                return len(f) >= 7
            if f[0] in ('u', 'k'):
                int(f[1]); int(f[2]); int(f[4], 16)
                if f[0] == 'k':
                    int(f[3])
                    if len(f) >= 7:
                        int(f[5])
                return len(f) >= 5
            if f[0] == 'i':
                return len(f) >= 2
            return True
        except (ValueError, IndexError):
            return False
    lines = [l.split() for l in open(args.samples, encoding='utf-8', errors='replace')]
    lines = [f for f in lines if f and well_formed(f)]
    for f in lines:
        if f and f[0] == 'm' and len(f) >= 7:
            maps[int(f[1])].append((int(f[2]), int(f[3], 16), int(f[4], 16), int(f[5], 16), f[6]))
    # Samples of programs that were gone when they were read: the maps noted when
    # their address space went (the first one noted after the sample).
    def resolve(pid, index, address):
        for when, start, end, offset, path in sorted(maps.get(pid, [])):
            if when >= index and start <= address < end:
                return path, offset + address - start
        return '?', address
    index = -1
    lock_held = collections.Counter()
    lock_waited = collections.Counter()
    for f in lines:
        if not f or f[0] == 'm':
            continue
        index += 1
        if f[0] == 'u' and len(f) >= 5 and f[3] == '?':
            path, off = resolve(int(f[1]), index, int(f[4], 16))
            f[3], f[4] = path, '%x' % off
        if f[0] == 'k' and len(f) >= 7:
            (lock_held if f[6] == 'own' else lock_waited)[site_name(int(f[5]))] += 1
        if f[0] == 'i':
            idle += 1
            per_cpu[(f[1], 'idle')] += 1
        elif f[0] == 'k' and len(f) >= 5:
            if args.pid and int(f[1]) != args.pid:
                continue
            kernel.append((int(f[1]), int(f[3]), int(f[4], 16)))
            per_cpu[(f[2], 'kernel')] += 1
        elif f[0] == 'u' and len(f) >= 5:
            if args.pid and int(f[1]) != args.pid:
                continue
            user.append((int(f[1]), f[3], int(f[4], 16)))
            per_cpu[(f[2], 'user')] += 1
    total = len(user) + len(kernel) + idle
    if not total:
        print('no samples')
        return
    print('%d samples: user %.1f%%, kernel %.1f%%, idle %.1f%%' % (
        total, 100 * len(user) / total, 100 * len(kernel) / total, 100 * idle / total))
    busy = len(user) + len(kernel)

    # Functions.
    sym = Symbolizer(args.lib)
    by_file = collections.defaultdict(set)
    for _, path, off in user:
        by_file[path].add(off)
    names = {}
    for path, offs in by_file.items():
        for off, name in sym.names(path, offs).items():
            names[(path, off)] = name
    ksyms = load_kernel_map(args.kernel_map) if args.kernel_map else []
    funcs = collections.Counter()
    files = collections.Counter()
    procs = collections.Counter()
    for pid, path, off in user:
        funcs[names[(path, off)]] += 1
        files[os.path.basename(path)] += 1
        procs[pid] += 1
    syscalls = collections.Counter()
    for pid, sc, rip in kernel:
        funcs[kernel_name(ksyms, rip) if ksyms else 'kernel %#x' % rip] += 1
        syscalls[SYSCALLS.get(sc, 'none' if sc == 9999 else str(sc))] += 1
        procs[pid] += 1

    def table(title, counter, n):
        print('\n%s' % title)
        for name, count in counter.most_common(n):
            print('  %5.1f%%  %6d  %s' % (100 * count / busy, count, name))

    table('Busy time by function (%% of %d busy samples)' % busy, funcs, args.top)
    table('By file', files, 20)
    table('Kernel time by syscall being served', syscalls, 20)
    table('By pid', procs, 15)
    table('Kernel time holding the big kernel lock, by how it was entered', lock_held, 15)
    table('Kernel time while another CPU held it, by how that one entered', lock_waited, 15)


if __name__ == '__main__':
    main()
