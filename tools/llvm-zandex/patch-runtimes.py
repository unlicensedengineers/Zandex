#!/usr/bin/env python3
"""libc++ and friends for x86_64-unknown-zandex (plans/native-toolchain.md step 2).

Usage: patch-runtimes.py LLVM_PROJECT_SRC. Idempotent. The native C library is
mlibc: no *_l functions, so libc++ takes Fuchsia's locale support (the same
musl-like set), and waits on atomics with the kernel's futexes."""
import sys

src = sys.argv[1]


def edit(rel, old, new):
    path = f"{src}/{rel}"
    text = open(path).read()
    if new in text:
        return
    if text.count(old) != 1:
        sys.exit(f"patch-runtimes: {rel}: {old[:60]!r} found {text.count(old)} times")
    open(path, "w").write(text.replace(old, new))


edit("libcxx/include/__locale_dir/locale_base_api.h",
     "#  elif defined(__Fuchsia__)\n#    include <__locale_dir/support/fuchsia.h>",
     "#  elif defined(__Fuchsia__) || defined(__zandex__)\n#    include <__locale_dir/support/fuchsia.h>")
edit("libcxx/include/__atomic/contention_t.h",
     "#if defined(__linux__) || (defined(_AIX) && !defined(__64BIT__))",
     "#if defined(__linux__) || defined(__zandex__) || (defined(_AIX) && !defined(__64BIT__))")
p = "libcxx/src/atomic.cpp"
edit(p, "// Baseline needs no new headers\n",
     "// Baseline needs no new headers\n#if defined(__zandex__)\n#  include <instantos/futex.h>\n#endif\n")
edit(p, """static void
__libcpp_platform_wait_on_address(__cxx_atomic_contention_t const volatile* __ptr, __cxx_contention_t __val) {
  __libcpp_thread_poll_with_backoff(""", """#if defined(__zandex__)
static void
__libcpp_platform_wait_on_address(__cxx_atomic_contention_t const volatile* __ptr, __cxx_contention_t __val) {
  instantos_futex_wait(reinterpret_cast<const volatile uint32_t*>(__ptr), static_cast<uint32_t>(__val), nullptr);
}

static void __libcpp_platform_wake_by_address(__cxx_atomic_contention_t const volatile* __ptr, bool __notify_one) {
  instantos_futex_wake(reinterpret_cast<const volatile uint32_t*>(__ptr), __notify_one ? 1 : INT_MAX);
}
#else
static void
__libcpp_platform_wait_on_address(__cxx_atomic_contention_t const volatile* __ptr, __cxx_contention_t __val) {
  __libcpp_thread_poll_with_backoff(""")
edit(p, """static void __libcpp_platform_wake_by_address(__cxx_atomic_contention_t const volatile*, bool) {}
""", """static void __libcpp_platform_wake_by_address(__cxx_atomic_contention_t const volatile*, bool) {}
#endif
""")
print("patch-runtimes: done")
