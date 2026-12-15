#!/usr/bin/env python3
"""Rust's library (std and its vendored crates, Rust 1.98.0) for
x86_64-unknown-zandex (plans/native-toolchain.md step 4).

Usage: patch-library.py LIBRARY_DIR [VENDOR_DIR]: a copy of rust-src's
library/ (its vendor/ inside), or rustc's source library/ with the source's
vendor/, every crate of which is then rewritten too (rustc's and cargo's
dependencies run on Zandex as well).

The native C library is mlibc, whose types follow the Linux x86-64 ABI as
musl's do (tools/rust-port/README.md), so Zandex takes the Linux-with-musl
code paths: every `target_os = "linux"` and `target_env = "musl"` in std, its
crates and libc also matches `target_os = "zandex"` (comments left alone). What
differs is fixed by hand below: env::consts::OS, libc's pthread_attr_t (mlibc's
is 200 bytes) and struct sigaction (handler, flags, restorer, mask)."""
import json, os, re, sys

lib = sys.argv[1]
vendor = sys.argv[2] if len(sys.argv) > 2 else os.path.join(lib, "vendor")
whole_vendor = len(sys.argv) > 2
LINUX = 'target_os = "linux"'
MUSL = 'target_env = "musl"'
ZLINUX = 'any(target_os = "linux", target_os = "zandex")'
ZMUSL = 'any(target_env = "musl", target_os = "zandex")'
MARK = "// zandex: patched\n"


def rewrite_tree(root):
    n = 0
    for d, _, files in os.walk(root):
        for f in files:
            # Sources, and manifests' target tables (cfg(target_os = "linux") dependencies).
            if not (f.endswith(".rs") or f == "Cargo.toml"):
                continue
            p = os.path.join(d, f)
            text = open(p, encoding="utf-8").read()
            if text.startswith(MARK) or text.startswith("# zandex: patched") or (LINUX not in text and MUSL not in text):
                continue
            out = []
            for line in text.split("\n"):
                if not line.lstrip().startswith("//"):
                    line = line.replace(LINUX, ZLINUX).replace(MUSL, ZMUSL)
                out.append(line)
            text = "\n".join(out)
            # A file starting with inner attributes keeps them first.
            if f == "Cargo.toml":
                open(p, "w", encoding="utf-8").write("# zandex: patched\n" + text)
            else:
                open(p, "w", encoding="utf-8").write(MARK + text if text.startswith("#![") or not text.startswith("#!") else text)
            n += 1
    return n


def edit(rel, old, new, base=None, required=True):
    p = os.path.join(base or lib, rel)
    text = open(p, encoding="utf-8").read()
    if new in text:
        return
    if text.count(old) != 1:
        if not required:
            print(f"patch-library: note: {p}: not patched (text differs)")
            return
        sys.exit(f"patch-library: {rel}: {old[:70]!r} found {text.count(old)} times")
    open(p, "w", encoding="utf-8").write(text.replace(old, new))


libcs = sorted(os.path.join(vendor, d) for d in os.listdir(vendor) if d.startswith("libc-0.2"))
count = 0
for sub in ("std", "unwind", "std_detect", "backtrace"):
    count += rewrite_tree(os.path.join(lib, sub))
touched = []
for d in sorted(os.listdir(vendor)):
    if whole_vendor or d.startswith("libc-0.2"):
        n = rewrite_tree(os.path.join(vendor, d))
        count += n
        if n:
            touched.append(d)

# env::consts::OS: an arm of its own inside cfg_unordered! (the rewrite made Linux's match).
edit("std/src/sys/env_consts.rs",
     '#[cfg(any(target_os = "linux", target_os = "zandex"))]\npub mod os {\n    pub const FAMILY: &str = "unix";\n    pub const OS: &str = "linux";',
     '#[cfg(target_os = "zandex")]\npub mod os {\n    pub const FAMILY: &str = "unix";\n    pub const OS: &str = "zandex";\n'
     '    pub const DLL_PREFIX: &str = "lib";\n    pub const DLL_SUFFIX: &str = ".so";\n    pub const DLL_EXTENSION: &str = "so";\n'
     '    pub const EXE_SUFFIX: &str = "";\n    pub const EXE_EXTENSION: &str = "";\n}\n\n'
     '#[cfg(target_os = "linux")]\npub mod os {\n    pub const FAMILY: &str = "unix";\n    pub const OS: &str = "linux";')

edit("std/build.rs", 'if target_os == "linux"\n', 'if target_os == "linux"\n        || target_os == "zandex"\n')

# mlibc's pthread_attr_t and struct sigaction.
for libc in libcs:
  edit("src/unix/linux_like/linux/musl/b64/mod.rs",
     "    pub struct pthread_attr_t {\n        __size: [u64; 7],\n    }",
     "    #[cfg(not(target_os = \"zandex\"))]\n    pub struct pthread_attr_t {\n        __size: [u64; 7],\n    }\n\n"
     "    // mlibc's struct __mlibc_threadattr\n    #[cfg(target_os = \"zandex\")]\n    pub struct pthread_attr_t {\n        __size: [u64; 25],\n    }", base=libc, required=libc.endswith("0.2.185"))
  edit("src/unix/linux_like/linux/musl/mod.rs",
     "    pub struct sigaction {\n        pub sa_sigaction: crate::sighandler_t,\n        pub sa_mask: crate::sigset_t,\n        pub sa_flags: c_int,\n        pub sa_restorer: Option<extern \"C\" fn()>,\n    }",
     "    #[cfg(not(target_os = \"zandex\"))]\n    pub struct sigaction {\n        pub sa_sigaction: crate::sighandler_t,\n        pub sa_mask: crate::sigset_t,\n        pub sa_flags: c_int,\n        pub sa_restorer: Option<extern \"C\" fn()>,\n    }\n\n"
     "    // mlibc's order (the kernel's); sa_flags is an unsigned long there, the\n    // low half of which this is (little-endian, the rest zero).\n"
     "    #[cfg(target_os = \"zandex\")]\n    pub struct sigaction {\n        pub sa_sigaction: crate::sighandler_t,\n        pub sa_flags: c_int,\n        __sa_flags_high: c_int,\n        pub sa_restorer: Option<extern \"C\" fn()>,\n        pub sa_mask: crate::sigset_t,\n    }", base=libc, required=libc.endswith("0.2.185"))

# Zandex's unwinder is LLVM's libunwind (/System/Libraries/libunwind.so.1).
GCC_S = '        #[link(name = "gcc_s", cfg(all(not(target_feature = "crt-static"), not(target_arch = "hexagon"))))]\n'
edit("unwind/src/lib.rs", GCC_S,
     GCC_S.replace('not(target_arch = "hexagon"))', 'not(target_arch = "hexagon"), not(target_os = "zandex"))')
     + '        #[link(name = "unwind", cfg(all(not(target_feature = "crt-static"), target_os = "zandex")))]\n')

# A native Zandex process cannot fork, so Command never falls back to fork and
# exec for a child given a PATH of its own: the program is looked up in that
# PATH here and spawned by its path (rustc runs the linker so, cargo rustc).
SPAWN = "std/src/sys/process/unix/unix.rs"
edit(SPAWN, "            || (self.env_saw_path() && !self.program_is_path())\n",
     "            || (self.env_saw_path() && !self.program_is_path() && !cfg!(target_os = \"zandex\"))\n")
edit(SPAWN, """            let spawn_res = spawn_fn(
                &mut p.pid,
                self.get_program_cstr().as_ptr(),
                file_actions.0.as_ptr(),""",
     """            #[cfg(target_os = "zandex")]
            let zandex_program = if self.env_saw_path() && !self.program_is_path() {
                zandex_find_in_child_path(self)
            } else {
                None
            };
            #[cfg(target_os = "zandex")]
            let program_ptr = match &zandex_program {
                Some(path) => path.as_ptr(),
                None => self.get_program_cstr().as_ptr(),
            };
            #[cfg(not(target_os = "zandex"))]
            let program_ptr = self.get_program_cstr().as_ptr();

            let spawn_res = spawn_fn(
                &mut p.pid,
                program_ptr,
                file_actions.0.as_ptr(),""")
edit(SPAWN, "use crate::{fmt, mem, sys};\n", """use crate::{fmt, mem, sys};

/// Zandex: the program of `cmd` in the PATH `cmd` gives its child (None when that
/// PATH has no executable of the name, and posix_spawnp searches as usual).
#[cfg(target_os = "zandex")]
fn zandex_find_in_child_path(cmd: &Command) -> Option<crate::ffi::CString> {
    use crate::os::unix::ffi::OsStrExt;
    let path = cmd.get_envs().find(|(key, _)| *key == "PATH")?.1?;
    let program = cmd.get_program_cstr().to_bytes();
    for dir in path.as_bytes().split(|b| *b == b':') {
        let mut full = if dir.is_empty() { b".".to_vec() } else { dir.to_vec() };
        full.push(b'/');
        full.extend_from_slice(program);
        let Ok(full) = crate::ffi::CString::new(full) else { continue };
        if unsafe { libc::access(full.as_ptr(), libc::X_OK) } == 0 {
            return Some(full);
        }
    }
    None
}
""")

# The library workspace takes libc from crates.io; use the patched copy.
if not whole_vendor:
    edit("Cargo.toml", "rustc-std-workspace-std = { path = 'rustc-std-workspace-std' }\n",
         "rustc-std-workspace-std = { path = 'rustc-std-workspace-std' }\n"
         "libc = { path = 'vendor/libc-0.2.185' }  # zandex\n")

# Vendored crates are checked against their checksums; the patched ones no longer match.
for d in touched:
    c = os.path.join(vendor, d, ".cargo-checksum.json")
    if os.path.exists(c):
        j = json.load(open(c))
        j["files"] = {}
        json.dump(j, open(c, "w"))
print(f"patch-library: {count} files rewritten")
