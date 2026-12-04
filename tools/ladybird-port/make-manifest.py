#!/usr/bin/env python3
"""Writes the vcpkg manifest of the Ladybird port from Ladybird's own vcpkg.json:
the same baseline and pinned versions, without what InstantOS has no use for
(Qt, D-Bus, ANGLE, SDL, ...). Vulkan's loader, headers and memory allocator are
kept, and Skia's Vulkan feature (Ladybird's Vulkan build, plans/ladybird-gpu.md
step 2); FFmpeg's is not (Vulkan video, step 4).

    make-manifest.py LADYBIRD/vcpkg.json OUT_DIR [PACKAGE...]

With packages named, only those (and what they need) are in the manifest."""
import json
import sys

# No use here, or not ported (yet): see TODO.md "Ladybird port".
DROP = {
    "qtbase", "qtpositioning", "qtserialport", "qtsvg", "dbus", "angle",
    "sdl3", "sparkle",
    "cpptrace", "libdwarf", "dirent", "mman", "pthread", "ffmpeg-bin2c",
    "libedit",   # the js line editor: needs curses
}

source, out = sys.argv[1], sys.argv[2]
only = set(sys.argv[3:])
manifest = json.load(open(source))


def name(dependency):
    return dependency if isinstance(dependency, str) else dependency["name"]


def for_linux(dependency):
    platform = "" if isinstance(dependency, str) else dependency.get("platform", "")
    words = {w for part in platform.replace("(", " ").replace(")", " ").split("|") for w in part.split()}
    if not platform:
        return True
    negated = {w[1:] for w in words if w.startswith("!")}
    if negated:
        return "linux" not in negated
    return "linux" in words


dependencies = []
for dependency in manifest["dependencies"]:
    n = name(dependency)
    if n in DROP or not for_linux(dependency) or (only and n not in only):
        continue
    if isinstance(dependency, dict):
        dependency = {k: v for k, v in dependency.items() if k != "platform"}
        # Skia paints through Vulkan; the others' Vulkan parts (FFmpeg's decoders) are left out.
        if "features" in dependency and n != "skia":
            dependency["features"] = [f for f in dependency["features"]
                                      if (f if isinstance(f, str) else f["name"]) not in ("vulkan",)]
    dependencies.append(dependency)

# Ladybird's "vulkan" is an empty overlay port (Linux has a loader of its own);
# InstantOS gets the Khronos loader from vcpkg.
if any(name(d) == "vulkan" for d in dependencies):
    dependencies.append("vulkan-loader")

known = {d if isinstance(d, str) else d["name"] for d in dependencies}
result = {
    "builtin-baseline": manifest["builtin-baseline"],
    "dependencies": dependencies,
    "overrides": [o for o in manifest.get("overrides", []) if o["name"] not in DROP],
}
json.dump(result, open(out + "/vcpkg.json", "w"), indent=2)
print("%d dependencies: %s" % (len(dependencies), ", ".join(sorted(known))))
