#!/usr/bin/env python3
"""Source fixes for OpenJDK 21 and 25 on Zandex (tools/build-jdk.sh).

Each is idempotent (skipped when already applied), named, and small.
  python3 patch-jdk.py JDK_SOURCE_DIR
"""
import sys
from pathlib import Path

ROOT = Path(sys.argv[1])
applied = []


def fix(name, rel, old, new):
    """old/new: one replacement, or lists of them where JDK 21 and 25 differ
    (the first whose old text is there is applied)."""
    path = ROOT / rel
    text = path.read_text(encoding="utf-8")
    olds, news = (old, new) if isinstance(old, list) else ([old], [new])
    if any(n in text for n in news):
        return
    for o, n in zip(olds, news):
        if text.count(o) == 1:
            path.write_text(text.replace(o, n), encoding="utf-8")
            applied.append(name)
            return
    raise SystemExit(f"{name}: expected one match in {rel}")


# No ALSA on Zandex: javax.sound's native library (libjsound) is left out, so
# the sampled-audio and MIDI providers find no devices. Minecraft's sound is
# OpenAL's. ZANDEX_NO_ALSA=1 in configure's environment.
fix("no-alsa-configure", "make/autoconf/libraries.m4",
    """  if test "x$OPENJDK_TARGET_OS" = xlinux; then
    NEEDS_LIB_ALSA=true""",
    """  if test "x$OPENJDK_TARGET_OS" = xlinux && test "x$ZANDEX_NO_ALSA" = x; then
    NEEDS_LIB_ALSA=true""")
fix("no-alsa-jsound", "make/modules/java.desktop/Lib.gmk",
    ["""# Create the libjsound library

ifeq ($(call isTargetOs, aix), false)""",
     """ifeq ($(call isTargetOs, aix), false)
  ##############################################################################
  # Build libjsound"""],
    ["""# Create the libjsound library (not on Zandex, which has no ALSA)

ifeq ($(call isTargetOs, aix)$(if $(ALSA_LIBS),,$(filter true,$(call isTargetOs, linux))), false)""",
     """ifeq ($(call isTargetOs, aix)$(if $(ALSA_LIBS),,$(filter true,$(call isTargetOs, linux))), false)
  ##############################################################################
  # Build libjsound (not on Zandex, which has no ALSA)"""])

# mlibc has dlvsym (HotSpot defines its own for musl, which lacks it).
fix("dlvsym", "src/hotspot/os/linux/os_linux.cpp",
    """#ifdef MUSL_LIBC
// dlvsym is not a part of POSIX""",
    """#if defined(MUSL_LIBC) && !defined(__INSTANTOS__)
// dlvsym is not a part of POSIX""")

# glibc's netdb.h brings netinet/in.h (sockaddr_in); mlibc's does not.
fix("net-util-in-h", "src/java.base/unix/native/libnet/net_util_md.h",
    """#include <netdb.h>
#include <poll.h>""",
    """#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>""")

# No serviceability agent (jhsdb: attaches to processes with ptrace, which
# Zandex lacks). Also with ZANDEX_NO_ALSA's environment.
fix("no-sa", "make/autoconf/jdk-options.m4",
    """  if test "x$OPENJDK_TARGET_CPU" = xs390x ; then
    INCLUDE_SA=false
  fi""",
    """  if test "x$OPENJDK_TARGET_CPU" = xs390x ; then
    INCLUDE_SA=false
  fi
  if test "x$ZANDEX_NO_ALSA" != x ; then
    INCLUDE_SA=false
  fi""")

# errno is a macro (a thread-local) and <errno.h> declares it already.
fix("jspawnhelper-errno", "src/java.base/unix/native/jspawnhelper/jspawnhelper.c",
    """#include "childproc.h"

extern int errno;
""",
    """#include "childproc.h"

#include <errno.h>
""")

# os.name is "Linux", not uname's "Zandex": Java code picks its platform by it
# (LWJGL, JNA, Netty and launchers know Linux, not Zandex), and Zandex runs
# Linux programs. os.version stays uname's release.
fix("os-name-linux", "src/java.base/unix/native/libjava/java_props_md.c",
    """        sprops.os_name = strdup(name.sysname);""",
    """#ifdef __INSTANTOS__
        sprops.os_name = strdup("Linux");
#else
        sprops.os_name = strdup(name.sysname);
#endif""")

print("patch-jdk: " + (", ".join(applied) if applied else "nothing new"))
