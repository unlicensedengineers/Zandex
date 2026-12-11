#!/usr/bin/env python3
"""Wires the Zandex platform (tools/glfw-port/zandex_*) into a GLFW 3.4 tree
(LWJGL-CI's fork): its platform ID, the platform table, the per-window and
library state, the CMake option GLFW_BUILD_ZANDEX, and EGL without a separate
GL client library (Mesa's eglGetProcAddress answers for every function).

    patch-glfw.py GLFW_DIR    (idempotent)
"""
import shutil
import sys
from pathlib import Path

root = Path(sys.argv[1])
here = Path(__file__).resolve().parent


def fix(rel, old, new, marker):
    p = root / rel
    t = p.read_text()
    if marker in t:
        return
    if t.count(old) != 1:
        sys.exit(f"patch-glfw: {rel}: {old[:60]!r} found {t.count(old)} times")
    p.write_text(t.replace(old, new))


for name in ("zandex_platform.h", "zandex_init.c", "zandex_window.c"):
    shutil.copy(here / name, root / "src" / name)

fix("include/GLFW/glfw3.h",
    "#define GLFW_PLATFORM_NULL          0x00060005\n",
    "#define GLFW_PLATFORM_NULL          0x00060005\n"
    "#define GLFW_PLATFORM_ZANDEX        0x00060006\n",
    "GLFW_PLATFORM_ZANDEX")

fix("src/platform.c",
    "#if defined(_GLFW_WIN32)\n    { GLFW_PLATFORM_WIN32, _glfwConnectWin32 },",
    "#if defined(_GLFW_ZANDEX)\n    { GLFW_PLATFORM_ZANDEX, _glfwConnectZandex },\n#endif\n"
    "#if defined(_GLFW_WIN32)\n    { GLFW_PLATFORM_WIN32, _glfwConnectWin32 },",
    "_glfwConnectZandex")
fix("src/platform.c",
    "        desiredID != GLFW_PLATFORM_NULL)\n",
    "        desiredID != GLFW_PLATFORM_NULL &&\n        desiredID != GLFW_PLATFORM_ZANDEX)\n",
    "desiredID != GLFW_PLATFORM_ZANDEX")
fix("src/platform.c",
    "#if defined(_GLFW_X11)\n        \" X11 GLX\"",
    "#if defined(_GLFW_ZANDEX)\n        \" Zandex\"\n#endif\n#if defined(_GLFW_X11)\n        \" X11 GLX\"",
    "\" Zandex\"")

fix("src/platform.h",
    "#include \"null_joystick.h\"\n",
    "#if defined(_GLFW_ZANDEX)\n #include \"zandex_platform.h\"\n#else\n"
    " #define GLFW_ZANDEX_WINDOW_STATE\n #define GLFW_ZANDEX_LIBRARY_WINDOW_STATE\n#endif\n\n"
    "#include \"null_joystick.h\"\n",
    "zandex_platform.h")
fix("src/platform.h",
    "        GLFW_NULL_WINDOW_STATE \\\n",
    "        GLFW_NULL_WINDOW_STATE \\\n        GLFW_ZANDEX_WINDOW_STATE \\\n",
    "GLFW_ZANDEX_WINDOW_STATE \\")
fix("src/platform.h",
    "        GLFW_NULL_LIBRARY_WINDOW_STATE \\\n",
    "        GLFW_NULL_LIBRARY_WINDOW_STATE \\\n        GLFW_ZANDEX_LIBRARY_WINDOW_STATE \\\n",
    "GLFW_ZANDEX_LIBRARY_WINDOW_STATE \\")

fix("src/CMakeLists.txt",
    "if (GLFW_BUILD_X11)\n    target_compile_definitions(glfw PRIVATE _GLFW_X11)",
    "if (GLFW_BUILD_ZANDEX)\n    target_compile_definitions(glfw PRIVATE _GLFW_ZANDEX)\n"
    "    target_sources(glfw PRIVATE zandex_platform.h zandex_init.c zandex_window.c)\nendif()\n\n"
    "if (GLFW_BUILD_X11)\n    target_compile_definitions(glfw PRIVATE _GLFW_X11)",
    "_GLFW_ZANDEX")

fix("src/egl_context.c",
    "        if (!window->context.egl.client)\n        {\n            _glfwInputError(GLFW_API_UNAVAILABLE,\n"
    "                            \"EGL: Failed to load client library\");",
    "        // Zandex: no libGL, but eglGetProcAddress gives every function\n"
    "        if (!window->context.egl.client && !_glfw.egl.KHR_get_all_proc_addresses)\n        {\n"
    "            _glfwInputError(GLFW_API_UNAVAILABLE,\n"
    "                            \"EGL: Failed to load client library\");",
    "Zandex: no libGL")
print("patch-glfw: ok")
