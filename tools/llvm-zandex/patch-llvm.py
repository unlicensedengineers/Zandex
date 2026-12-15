#!/usr/bin/env python3
"""LLVM 20.1.8 learns x86_64-unknown-zandex (plans/native-toolchain.md step 2).

Usage: patch-llvm.py LLVM_PROJECT_SRC. Idempotent: each edit is skipped when
its result is already there. Adds Triple::Zandex, clang's ZandexTargetInfo
(__zandex__, __unix__, __ELF__) and the Zandex driver tool chain (Zandex.cpp
beside this script)."""
import os, shutil, sys

src = sys.argv[1]
here = os.path.dirname(os.path.abspath(__file__))


def edit(rel, old, new, marker=None):
    path = os.path.join(src, rel)
    text = open(path).read()
    if (marker or new) in text:
        return
    if old not in text:
        sys.exit(f"patch-llvm: not found in {rel}: {old[:60]!r}")
    open(path, "w").write(text.replace(old, new, 1))


edit("llvm/include/llvm/TargetParser/Triple.h",
     "    Serenity,\n    Vulkan, // Vulkan SPIR-V",
     "    Serenity,\n    Zandex,\n    Vulkan, // Vulkan SPIR-V")
edit("llvm/include/llvm/TargetParser/Triple.h",
     "  bool isOSSerenity() const {",
     "  bool isOSZandex() const { return getOS() == Triple::Zandex; }\n\n  bool isOSSerenity() const {")
edit("llvm/lib/TargetParser/Triple.cpp",
     '  case Serenity: return "serenity";',
     '  case Serenity: return "serenity";\n  case Zandex: return "zandex";')
edit("llvm/lib/TargetParser/Triple.cpp",
     '    .StartsWith("serenity", Triple::Serenity)',
     '    .StartsWith("serenity", Triple::Serenity)\n    .StartsWith("zandex", Triple::Zandex)')

edit("clang/lib/Basic/Targets/OSTargets.h",
     "// Hurd target\n",
     """// Zandex target (native Zandex programs: the native C library, POSIX on
// handles; plans/native-toolchain.md)
template <typename Target>
class LLVM_LIBRARY_VISIBILITY ZandexTargetInfo : public OSTargetInfo<Target> {
protected:
  void getOSDefines(const LangOptions &Opts, const llvm::Triple &Triple,
                    MacroBuilder &Builder) const override {
    Builder.defineMacro("__zandex__");
    DefineStd(Builder, "unix", Opts);
    Builder.defineMacro("__ELF__");
    if (Opts.POSIXThreads)
      Builder.defineMacro("_REENTRANT");
    // As on Linux: C++ needs the GNU extensions of the C library (libc++, libunwind).
    if (Opts.CPlusPlus)
      Builder.defineMacro("_GNU_SOURCE");
    if (this->HasFloat128)
      Builder.defineMacro("__FLOAT128__");
  }

public:
  ZandexTargetInfo(const llvm::Triple &Triple, const TargetOptions &Opts)
      : OSTargetInfo<Target>(Triple, Opts) {
    this->WIntType = TargetInfo::UnsignedInt;
    switch (Triple.getArch()) {
    default:
      break;
    case llvm::Triple::x86:
    case llvm::Triple::x86_64:
      this->HasFloat128 = true;
      break;
    }
  }
};

// Hurd target
""", marker="class LLVM_LIBRARY_VISIBILITY ZandexTargetInfo")
edit("clang/lib/Basic/Targets.cpp",
     "    case llvm::Triple::Haiku:\n      return std::make_unique<HaikuTargetInfo<X86_64TargetInfo>>(Triple, Opts);",
     "    case llvm::Triple::Haiku:\n      return std::make_unique<HaikuTargetInfo<X86_64TargetInfo>>(Triple, Opts);\n"
     "    case llvm::Triple::Zandex:\n      return std::make_unique<ZandexTargetInfo<X86_64TargetInfo>>(Triple, Opts);")
edit("clang/lib/Driver/Driver.cpp",
     '#include "ToolChains/Haiku.h"',
     '#include "ToolChains/Haiku.h"\n#include "ToolChains/Zandex.h"')
edit("clang/lib/Driver/Driver.cpp",
     "    case llvm::Triple::Haiku:\n      TC = std::make_unique<toolchains::Haiku>(*this, Target, Args);\n      break;",
     "    case llvm::Triple::Haiku:\n      TC = std::make_unique<toolchains::Haiku>(*this, Target, Args);\n      break;\n"
     "    case llvm::Triple::Zandex:\n      TC = std::make_unique<toolchains::Zandex>(*this, Target, Args);\n      break;")
edit("clang/lib/Driver/CMakeLists.txt",
     "  ToolChains/Haiku.cpp\n",
     "  ToolChains/Haiku.cpp\n  ToolChains/Zandex.cpp\n")
# LLVM itself built for Zandex (step 3): where it asks which system it is on.
edit("llvm/include/llvm/ADT/bit.h",
     "    defined(__OpenBSD__) || defined(__DragonFly__)\n#include <endian.h>",
     "    defined(__OpenBSD__) || defined(__DragonFly__) || defined(__zandex__)\n#include <endian.h>")
edit("llvm/lib/Support/Unix/Path.inc",
     "#elif defined(__Fuchsia__)\n  // Fuchsia doesn't yet support remote filesystem mounts.",
     "#elif defined(__Fuchsia__) || defined(__zandex__)\n  // Fuchsia doesn't yet support remote filesystem mounts.")

# crtbegin.o/crtend.o: they call __cxa_finalize for the module, without which
# mlibc never runs a program's or library's C++ static destructors.
edit("compiler-rt/cmake/builtin-config-ix.cmake",
     'if(OS_NAME MATCHES "Linux|SerenityOS" AND NOT LLVM_USE_SANITIZER AND NOT',
     'if(OS_NAME MATCHES "Linux|SerenityOS|Zandex" AND NOT LLVM_USE_SANITIZER AND NOT')

for name in ("Zandex.h", "Zandex.cpp"):
    shutil.copyfile(os.path.join(here, name), os.path.join(src, "clang/lib/Driver/ToolChains", name))
print("patch-llvm: done")
