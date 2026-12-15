#!/usr/bin/env python3
"""rustc 1.98.0 learns x86_64-unknown-zandex (plans/native-toolchain.md step 5).

Usage: patch-rustc.py RUSTC_SRC. Idempotent. Adds Os::Zandex, a built-in target
(the target spec of tools/rust-zandex/x86_64-unknown-zandex.json: native Zandex,
unix family, linked by the Zandex clang, libunwind as unwinder), tells
bootstrap the CMake system name of the target (Zandex, with
tools/llvm-zandex/cmake on the module path) and that stage0 lacks the target,
patches LLVM 22 where it asks which system it runs on, then the library and
every vendored crate (patch-library.py)."""
import json, os, subprocess, sys

src = sys.argv[1]
here = os.path.dirname(os.path.abspath(__file__))
root = os.path.dirname(os.path.dirname(here))


def edit(rel, old, new, marker=None):
    p = os.path.join(src, rel)
    text = open(p, encoding="utf-8").read()
    if (marker or new) in text:
        return
    if text.count(old) != 1:
        sys.exit(f"patch-rustc: {rel}: {old[:70]!r} found {text.count(old)} times")
    open(p, "w", encoding="utf-8").write(text.replace(old, new))


def write(rel, text):
    open(os.path.join(src, rel), "w", encoding="utf-8").write(text)


spec = "compiler/rustc_target/src/spec"
edit(f"{spec}/mod.rs", '        Xous = "xous",\n', '        Xous = "xous",\n        Zandex = "zandex",\n')
edit(f"{spec}/mod.rs", '    ("x86_64-unknown-fuchsia", x86_64_unknown_fuchsia),\n',
     '    ("x86_64-unknown-fuchsia", x86_64_unknown_fuchsia),\n    ("x86_64-unknown-zandex", x86_64_unknown_zandex),\n')
edit(f"{spec}/base/mod.rs", "pub(crate) mod windows_gnullvm;\n",
     "pub(crate) mod windows_gnullvm;\npub(crate) mod zandex;\n")
write(f"{spec}/base/zandex.rs", '''use crate::spec::{Cc, LinkerFlavor, Lld, Os, RelroLevel, TargetOptions, cvs};

/// Native Zandex: programs on the native C library (mlibc, whose types follow
/// the Linux x86-64 ABI) and the native ABI of typed handles. Linked by the
/// Zandex clang (`clang --target=x86_64-unknown-zandex`), which adds the start
/// files, the loader /System/Libraries/ld-zandex.so and the C library.
pub(crate) fn opts() -> TargetOptions {
    TargetOptions {
        os: Os::Zandex,
        linker_flavor: LinkerFlavor::Gnu(Cc::Yes, Lld::No),
        linker: Some("clang".into()),
        dynamic_linking: true,
        executables: true,
        families: cvs!["unix"],
        has_rpath: true,
        position_independent_executables: true,
        static_position_independent_executables: true,
        relro_level: RelroLevel::Full,
        has_thread_local: true,
        default_uwtable: true,
        ..Default::default()
    }
}
''')
write(f"{spec}/targets/x86_64_unknown_zandex.rs", '''use crate::spec::{Arch, Cc, LinkerFlavor, Lld, StackProbeType, Target, TargetMetadata, base};

pub(crate) fn target() -> Target {
    let mut base = base::zandex::opts();
    base.cpu = "x86-64".into();
    base.plt_by_default = false;
    base.max_atomic_width = Some(64);
    base.stack_probes = StackProbeType::Inline;
    base.add_pre_link_args(LinkerFlavor::Gnu(Cc::Yes, Lld::No), &["--target=x86_64-unknown-zandex"]);

    Target {
        llvm_target: "x86_64-unknown-zandex".into(),
        metadata: TargetMetadata {
            description: Some("64-bit native Zandex".into()),
            tier: Some(3),
            host_tools: Some(true),
            std: Some(true),
        },
        pointer_width: 64,
        data_layout:
            "e-m:e-p270:32:32-p271:32:32-p272:64:64-i64:64-i128:128-f80:128-n8:16:32:64-S128".into(),
        arch: Arch::X86_64,
        options: base,
    }
}
''')

# rustdoc names each OS in its cfg badges ("Available on Zandex only").
edit("src/librustdoc/clean/cfg.rs", '        Xous => "Xous",\n', '        Xous => "Xous",\n        Zandex => "Zandex",\n')
edit("src/bootstrap/src/core/sanity.rs", '    "x86_64-pc-qnx",\n', '    "x86_64-pc-qnx",\n    "x86_64-unknown-zandex",\n')
cmake_dir = os.path.join(root, "tools/llvm-zandex/cmake")
edit("src/bootstrap/src/core/build_steps/llvm.rs",
     '        } else if target.contains("haiku") {\n            cfg.define("CMAKE_SYSTEM_NAME", "Haiku");',
     '        } else if target.contains("zandex") {\n            cfg.define("CMAKE_SYSTEM_NAME", "Zandex");\n'
     f'            cfg.define("CMAKE_MODULE_PATH", "{cmake_dir}");\n'
     '        } else if target.contains("haiku") {\n            cfg.define("CMAKE_SYSTEM_NAME", "Haiku");')

# Zandex's C++ library is libc++.
edit("compiler/rustc_llvm/build.rs", '        || target.contains("ohos")\n',
     '        || target.contains("ohos")\n        || target.contains("zandex")\n')

# LLVM 22 built for Zandex (as tools/llvm-zandex/patch-llvm.py does for 20).
llvm = "src/llvm-project"
edit(f"{llvm}/llvm/include/llvm/ADT/bit.h",
     "defined(__DragonFly__) || defined(__managarm__)\n#include <endian.h>",
     "defined(__DragonFly__) || defined(__managarm__) ||       \\\n    defined(__zandex__)\n#include <endian.h>")
edit(f"{llvm}/llvm/lib/Support/Unix/Path.inc",
     "#elif defined(__Fuchsia__)\n  // Fuchsia doesn't yet support remote filesystem mounts.",
     "#elif defined(__Fuchsia__) || defined(__zandex__)\n  // Fuchsia doesn't yet support remote filesystem mounts.")

# rustix: Linux's types through its libc backend (mlibc), never raw syscalls.
for d in sorted(os.listdir(os.path.join(src, "vendor"))):
    if not d.startswith("rustix-"):
        continue
    b = f"vendor/{d}/build.rs"
    edit(b, '    let os = var("CARGO_CFG_TARGET_OS").unwrap();\n',
         '    let os = var("CARGO_CFG_TARGET_OS").unwrap();\n'
         '    // zandex: Linux through the libc backend (mlibc), no raw syscalls.\n'
         '    let zandex = os == "zandex";\n'
         '    let os = if zandex { "linux".to_string() } else { os };\n')
    edit(b, '    let feature_use_libc = var("CARGO_FEATURE_USE_LIBC").is_ok();\n',
         '    let feature_use_libc = var("CARGO_FEATURE_USE_LIBC").is_ok() || zandex;\n')
    # As linux-musl with use-libc: libc, plus linux-raw-sys's types (linux_raw_dep).
    m = os.path.join(src, f"vendor/{d}/Cargo.toml")
    text = open(m, encoding="utf-8").read()
    if "zandex: libc backend" not in text:
        text = text.replace("not(rustix_use_libc)", 'not(any(rustix_use_libc, target_os = "zandex"))')
        text = text.replace("any(rustix_use_libc,", 'any(rustix_use_libc, target_os = "zandex",')
        open(m, "w", encoding="utf-8").write("# zandex: libc backend\n" + text)
    c = os.path.join(src, f"vendor/{d}/.cargo-checksum.json")
    j = json.load(open(c)); j["files"] = {}; json.dump(j, open(c, "w"))

# cargo's vendored OpenSSL configures Zandex as Linux.
for d in sorted(os.listdir(os.path.join(src, "vendor"))):
    if d.startswith("openssl-src-"):
        edit(f"vendor/{d}/src/lib.rs", '"x86_64-unknown-linux-musl" => "linux-x86_64",\n',
             '"x86_64-unknown-linux-musl" => "linux-x86_64",\n'
             '            "x86_64-unknown-zandex" => "linux-x86_64",\n')
        # and takes musl's choices (no engines: AF_ALG needs <linux/version.h>; no async).
        lib = os.path.join(src, f"vendor/{d}/src/lib.rs")
        text = open(lib, encoding="utf-8").read()
        text = text.replace('if target.contains("musl") {', 'if target.contains("musl") || target.contains("zandex") {')
        open(lib, "w", encoding="utf-8").write(text)
        c = os.path.join(src, f"vendor/{d}/.cargo-checksum.json")
        j = json.load(open(c)); j["files"] = {}; json.dump(j, open(c, "w"))

# The jobserver's descriptors are made inheritable in the parent rather than by a
# pre_exec hook, which would make Command fork (a native process cannot).
for d in sorted(os.listdir(os.path.join(src, "vendor"))):
    if not d.startswith("jobserver-"):
        continue
    u = f"vendor/{d}/src/unix.rs"
    text = open(os.path.join(src, u), encoding="utf-8").read()
    old = "        let read = self.read.as_raw_fd();\n        let write = self.write.as_raw_fd();\n        unsafe {\n            cmd.pre_exec("
    if "zandex: no pre_exec" in text:
        pass
    elif old in text:
        edit(u, old, "        let read = self.read.as_raw_fd();\n        let write = self.write.as_raw_fd();\n"
             "        // zandex: no pre_exec (it needs fork); inheritable from here on.\n"
             "        #[cfg(target_os = \"zandex\")]\n        {\n            let _ = (cmd, set_cloexec(read, false), set_cloexec(write, false));\n        }\n"
             "        #[cfg(not(target_os = \"zandex\"))]\n        unsafe {\n            cmd.pre_exec(")
    else:
        print(f"patch-rustc: note: {u}: configure not patched")
    c = os.path.join(src, f"vendor/{d}/.cargo-checksum.json")
    j = json.load(open(c)); j["files"] = {}; json.dump(j, open(c, "w"))

# getrandom: the C library's getrandom() (a native process may not make Linux's
# raw syscalls, and its namespace has no /dev/urandom). 0.3/0.4 would take their
# raw-syscall backend for Linux without a C library (target_env ""), 0.2 calls
# syscall(SYS_getrandom).
GETRANDOM_02 = ("        libc::syscall(\n            libc::SYS_getrandom,\n            buf.as_mut_ptr() as *mut libc::c_void,\n"
                "            buf.len(),\n            0,\n        ) as libc::ssize_t\n")
for d in sorted(os.listdir(os.path.join(src, "vendor"))):
    if not d.startswith("getrandom-"):
        continue
    base = os.path.join(src, "vendor", d, "src")
    if os.path.exists(os.path.join(base, "backends.rs")):
        sanitizer = "        mod sanitizer;\n" if os.path.exists(os.path.join(base, "backends", "sanitizer.rs")) else ""
        edit(f"vendor/{d}/src/backends.rs", '    if #[cfg(getrandom_backend = "custom")] {\n',
             '    if #[cfg(target_os = "zandex")] {\n        mod getrandom;\n' + sanitizer +
             '        pub use getrandom::*;\n    } else if #[cfg(getrandom_backend = "custom")] {\n',
             marker='    if #[cfg(target_os = "zandex")] {\n')
        # libc is a dependency except on Linux without a C library, which Zandex is not.
        m = os.path.join(src, f"vendor/{d}/Cargo.toml")
        text = open(m, encoding="utf-8").read()
        text = text.replace('all(any(target_os = "linux", target_os = "zandex"), target_env = "")',
                            'all(target_os = "linux", target_env = "")')
        open(m, "w", encoding="utf-8").write(text)
    elif GETRANDOM_02 in open(os.path.join(base, "util_libc.rs"), encoding="utf-8").read():
        edit(f"vendor/{d}/src/util_libc.rs", GETRANDOM_02,
             "        #[cfg(target_os = \"zandex\")]\n"
             "        return libc::getrandom(buf.as_mut_ptr() as *mut libc::c_void, buf.len(), 0) as libc::ssize_t;\n"
             + GETRANDOM_02)
    elif os.path.exists(os.path.join(base, "linux_android.rs")):
        edit(f"vendor/{d}/src/linux_android.rs",
             "    libc::syscall(libc::SYS_getrandom, buf, buflen, flags) as libc::ssize_t\n",
             "    #[cfg(target_os = \"zandex\")]\n    return libc::getrandom(buf, buflen, flags);\n"
             "    libc::syscall(libc::SYS_getrandom, buf, buflen, flags) as libc::ssize_t\n")
    else:
        print(f"patch-rustc: note: {d}: not patched")
    c = os.path.join(src, f"vendor/{d}/.cargo-checksum.json")
    j = json.load(open(c)); j["files"] = {}; json.dump(j, open(c, "w"))

if not os.path.exists(os.path.join(src, "library/.zandex-patched")):
    subprocess.check_call([sys.executable, os.path.join(here, "patch-library.py"),
                           os.path.join(src, "library"), os.path.join(src, "vendor")])
    open(os.path.join(src, "library/.zandex-patched"), "w").close()
print("patch-rustc: done")
