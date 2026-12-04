# Rust on InstantOS

Rust programs and crates use the prebuilt standard library of
`x86_64-unknown-linux-musl` (Rust 1.98.0), linked dynamically against mlibc
instead of musl: both follow the Linux x86-64 ABI, and mlibc's headers give the
same layouts as musl's for nearly everything std passes by pointer. There is no
InstantOS Rust target.

    tools/build-rust-smoke.sh    # std's threads, files, processes, sockets, panics
    THREAD_PROGRAMS="bin/rust-smoke:$PWD/build/rust-smoke" QEMU_WIN=1 tools/run-thread-suite.sh

Flags: `-C target-feature=-crt-static -C link-self-contained=no`, the linker
`tools/rust-port/mlibc-cc`.

## What differs between musl and mlibc

Sizes, offsets and constants of the types std's unix code uses were compared
(a static musl program against mlibc's headers). Two differ in a way that
matters:

| Type | musl | mlibc | Effect |
| --- | --- | --- | --- |
| `pthread_attr_t` | 56 bytes | 200 bytes | `pthread_attr_init` overran std's stack buffer (crash in `thread::spawn`) |
| `struct sigaction` | handler, mask, flags, restorer | handler, flags, restorer, mask (the kernel's order) | flags read from the mask |

`pthread_mutex_t`, `pthread_cond_t`, `pthread_rwlock_t`, `sem_t` and `rusage`
are smaller in mlibc, which is harmless: std does not use the first three on
Linux (its locks are futexes) and allocates the larger size.

`compat.c` translates both. Only Rust's references go through it:

- programs: `mlibc-cc` links with `-Wl,--wrap=NAME` for the names in
  `wrapped-symbols`;
- static libraries (Ladybird's crates, linked into C++ code that must keep
  mlibc's layouts): `redirect-archive.sh` renames the undefined symbols to
  `__wrap_NAME`, and the final link adds `compat.c` built with
  `-DRUST_COMPAT_DIRECT`.

Changing mlibc's layouts instead would need every program built against it
(bash, coreutils, gcc, NetSurf, OpenSSL, the toolchain tarball) rebuilt.

## What mlibc got for std

In the InstantOS sysdeps (`sysdeps.cpp`), since mlibc's Linux option is off:
`syscall()` with Linux's numbers for what std calls directly (`futex` over
`FutexWait`/`FutexWake`, `getrandom`, `gettid`; ENOSYS otherwise, from which std
falls back), `posix_spawn_file_actions_addchdir_np`, `sched_getaffinity`,
`pthread_getattr_np`, `__xpg_strerror_r`, `gettid`, the `FIONBIO`/`FIOCLEX`/
`FIONCLEX` ioctls, and `accept4`'s flags. The kernel answers
`/proc/self/exe` (`readlink`, and the paths of the other calls).
