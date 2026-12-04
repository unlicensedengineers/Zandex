#!/usr/bin/env python3
"""The InstantOS changes to a Ladybird checkout (tools/ladybird-port).

    patch-ladybird.py LADYBIRD

Starts from the files as they are committed there and applies every change below, each of which must match exactly once,
so a new Ladybird revision that moved something stops here."""
import os
import re
import subprocess
import sys

root = sys.argv[1]
changes = {}


def change(path, old, new):
    changes.setdefault(path, []).append((old, new))


# -- CMake ---------------------------------------------------------------------

# INSTANTOS: set by tools/ladybird-port/toolchain.cmake. No libedit (curses), SDL
# (gamepads), ANGLE or Qt.
deps = "Meta/CMake/check_for_dependencies.cmake"
change(deps, "if (NOT WIN32 AND NOT ANDROID)\n    pkg_check_modules(LIBEDIT",
       "if (NOT WIN32 AND NOT ANDROID AND NOT INSTANTOS)\n    pkg_check_modules(LIBEDIT")
change(deps, "find_package(SDL3 CONFIG REQUIRED)\n", "if (NOT INSTANTOS)\n    find_package(SDL3 CONFIG REQUIRED)\nendif()\n")
change(deps, "    set(ANGLE_TARGETS unofficial::angle::libEGL unofficial::angle::libGLESv2)\nelse()",
       "    set(ANGLE_TARGETS unofficial::angle::libEGL unofficial::angle::libGLESv2)\nelseif (NOT INSTANTOS)")
change(deps, "if (ENABLE_GUI_TARGETS AND NOT ANDROID)\n    set(LADYBIRD_QT_COMPONENTS",
       "if (ENABLE_GUI_TARGETS AND NOT ANDROID AND NOT INSTANTOS)\n    set(LADYBIRD_QT_COMPONENTS")

change("Utilities/CMakeLists.txt", "if (NOT WIN32 AND NOT ANDROID)\n    target_link_libraries(js",
       "if (NOT WIN32 AND NOT ANDROID AND NOT INSTANTOS)\n    target_link_libraries(js")

# The DSOs have an undefined _start (the linker's entry symbol), which nothing needs.
change("Meta/CMake/compile_options.cmake", "        add_link_options(LINKER:--no-allow-shlib-undefined)\n",
       "        if (NOT INSTANTOS)\n            add_link_options(LINKER:--no-allow-shlib-undefined)\n        endif()\n")

# -- js without a line editor --------------------------------------------------

js = "Utilities/js.cpp"
change(js, "#if !defined(AK_OS_WINDOWS) && !defined(AK_OS_ANDROID)\n#    include <editline/readline.h>",
       "#if !defined(AK_OS_WINDOWS) && !defined(AK_OS_ANDROID) && !defined(__INSTANTOS__)\n#    include <editline/readline.h>")
change(js, "#if !defined(AK_OS_WINDOWS) && !defined(AK_OS_ANDROID)\nstatic LineCompletionFunction",
       "#if !defined(AK_OS_WINDOWS) && !defined(AK_OS_ANDROID) && !defined(__INSTANTOS__)\nstatic LineCompletionFunction")
change(js, "#if defined(AK_OS_WINDOWS) || defined(AK_OS_ANDROID)\n    JSLineEditor const* line_editor = nullptr;",
       "#if defined(AK_OS_WINDOWS) || defined(AK_OS_ANDROID) || defined(__INSTANTOS__)\n    JSLineEditor const* line_editor = nullptr;")

# -- LibCore -------------------------------------------------------------------

# Processes are spawned with posix_spawn (no clone(CLONE_VM | CLONE_VFORK) here).
process = "Libraries/LibCore/Process.cpp"
change(process, "#if defined(AK_OS_LINUX)\nstatic Optional<int> run_file_actions_in_child",
       "#if defined(AK_OS_LINUX) && !defined(__INSTANTOS__)\nstatic Optional<int> run_file_actions_in_child")
change(process, "#if defined(AK_OS_LINUX)\n    // NB: posix_spawn() cannot ask",
       "#if defined(AK_OS_LINUX) && !defined(__INSTANTOS__)\n    // NB: posix_spawn() cannot ask")

# -- The platform: Linux, except where Linux means its kernel's own interfaces --

change("AK/Platform.h", "#if defined(__linux__)\n#    define AK_OS_LINUX\n#endif\n",
       "#if defined(__linux__)\n#    define AK_OS_LINUX\n#endif\n\n#if defined(__INSTANTOS__)\n#    define AK_OS_INSTANTOS\n#endif\n")


def not_linux(*paths):
    """Those files' AK_OS_LINUX parts are not for InstantOS (seccomp, Landlock, pidfds, /proc)."""
    def convert(text):
        text = text.replace("defined(AK_OS_LINUX)", "(defined(AK_OS_LINUX) && !defined(AK_OS_INSTANTOS))")
        return re.sub(r"#(\s*)ifdef AK_OS_LINUX\b", r"#\1if defined(AK_OS_LINUX) && !defined(AK_OS_INSTANTOS)", text)
    for path in paths:
        changes.setdefault(path, []).append((convert, None))


# No sandbox yet: the services' SandboxUnimplemented.cpp, and none of the brokers that go with it.
not_linux("Libraries/LibSandbox/Sandbox.h", "Libraries/LibSandbox/Sandbox.cpp",
          "Libraries/LibSandbox/ConnectBroker.h", "Libraries/LibSandbox/ConnectBroker.cpp",
          "Services/AudioServer/main.cpp", "Services/VideoDecoderServer/Sandbox.h", "Services/VideoDecoderServer/main.cpp",
          "Services/MediaServer/main.cpp", "Services/Compositor/Sandbox.h", "Services/Compositor/main.cpp",
          "Libraries/LibWebView/HelperProcess.cpp", "Libraries/LibWebView/Process.h", "Libraries/LibWebView/Process.cpp",
          "Libraries/LibWebView/CrashReport.cpp", "Services/Hub/main.cpp", "Libraries/LibWebCommon/WebView/Utilities.cpp")
# But the system FFmpeg (H.264/HEVC, which the bundled one lacks; tools/build-ffmpeg.sh) loads as on Linux.
change("Services/VideoDecoderServer/main.cpp",
       "#if (defined(AK_OS_LINUX) && !defined(AK_OS_INSTANTOS)) && !defined(AK_OS_ANDROID)\n#    include <LibMediaCodecs/FFmpeg/SystemFFmpeg.h>",
       "#if defined(AK_OS_LINUX) && !defined(AK_OS_ANDROID)\n#    include <LibMediaCodecs/FFmpeg/SystemFFmpeg.h>")
change("Services/VideoDecoderServer/main.cpp",
       "#if (defined(AK_OS_LINUX) && !defined(AK_OS_INSTANTOS)) && !defined(AK_OS_ANDROID)\n    Media::FFmpeg::SystemFFmpeg::load();",
       "#if defined(AK_OS_LINUX) && !defined(AK_OS_ANDROID)\n    Media::FFmpeg::SystemFFmpeg::load();")
change("Services/MediaServer/main.cpp",
       "#if (defined(AK_OS_LINUX) && !defined(AK_OS_INSTANTOS))\n#    include <LibMediaCodecs/FFmpeg/SystemFFmpeg.h>",
       "#if defined(AK_OS_LINUX)\n#    include <LibMediaCodecs/FFmpeg/SystemFFmpeg.h>")
change("Services/MediaServer/main.cpp",
       "#if (defined(AK_OS_LINUX) && !defined(AK_OS_INSTANTOS))\n    Media::FFmpeg::SystemFFmpeg::load();",
       "#if defined(AK_OS_LINUX)\n    Media::FFmpeg::SystemFFmpeg::load();")
# What the video decoder process found, in the kernel log ([gpu] lines; its stderr goes nowhere on the PC).
change("Services/VideoDecoderServer/main.cpp", """        if (auto result = Media::VulkanVideoDevice::create_for_process(*gpu_device_identity); result.is_error())
            warnln("Could not create a Vulkan device for decoding video: {}", result.error());
    }
#endif
""", """        if (auto result = Media::VulkanVideoDevice::create_for_process(*gpu_device_identity); result.is_error())
            warnln("Could not create a Vulkan device for decoding video: {}", result.error());
    }
#endif
#if defined(AK_OS_INSTANTOS)
    dbgln("[gpu] VideoDecoderServer: GPU device {}, vulkan_video {}, Vulkan device {}, system FFmpeg {}",
        gpu_device.is_empty() ? "not given"sv : gpu_device,
        features.is_enabled(PlatformFeatures::Feature::VulkanVideo) ? "on"sv : "off"sv,
#    ifdef USE_VULKAN_DMABUF_IMAGES
        Media::VulkanVideoDevice::the() != nullptr ? "made"sv : "none"sv,
#    else
        "not built"sv,
#    endif
        Media::FFmpeg::SystemFFmpeg::the() != nullptr ? "loaded"sv : "not loaded"sv);
#endif
""")
change("Libraries/LibSandbox/CMakeLists.txt", "if (LINUX)\n    list(APPEND SOURCES","if (LINUX AND NOT INSTANTOS)\n    list(APPEND SOURCES")
for service in ("AudioServer", "Compositor", "ImageDecoder", "MediaServer", "RequestServer", "VideoDecoderServer", "WebRTCClient"):
    change("Services/%s/CMakeLists.txt" % service, "if (LINUX)\n", "if (LINUX AND NOT INSTANTOS)\n")
change("Services/WebContent/CMakeLists.txt", "if (LINUX)\n    target_sources(WebContent", "if (LINUX AND NOT INSTANTOS)\n    target_sources(WebContent")
change("Services/CMakeLists.txt", "if (LINUX)\n", "if (LINUX AND NOT INSTANTOS)\n")

# No /proc/meminfo, /proc/PID/stat and pressure files.
change("Libraries/LibCore/CMakeLists.txt", "if (LINUX)\n    list(APPEND SOURCES Platform/MemoryPressureLinux.cpp)",
       "if (LINUX AND NOT INSTANTOS)\n    list(APPEND SOURCES Platform/MemoryPressureLinux.cpp)")
change("Libraries/LibCore/CMakeLists.txt", "if (LINUX)\n    list(APPEND SOURCES Platform/ProcessStatisticsLinux.cpp)",
       "if (LINUX AND NOT INSTANTOS)\n    list(APPEND SOURCES Platform/ProcessStatisticsLinux.cpp)")

# No crash reports (they need prctl's dumpable and ptrace), D-Bus or PulseAudio.
webview = "Libraries/LibWebView/CMakeLists.txt"
change(webview, "elseif (LINUX)\n    list(APPEND SOURCES AudioDaemonSocket.cpp CrashReportPOSIX.cpp)",
       "elseif (LINUX AND NOT INSTANTOS)\n    list(APPEND SOURCES AudioDaemonSocket.cpp CrashReportPOSIX.cpp)")
change(webview, 'if (LINUX OR CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")\n    # Web notifications',
       'if ((LINUX AND NOT INSTANTOS) OR CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")\n    # Web notifications')
change(webview, 'if (LINUX OR CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")\n    target_link_libraries(LibWebView PRIVATE PkgConfig::DBUS)',
       'if ((LINUX AND NOT INSTANTOS) OR CMAKE_SYSTEM_NAME STREQUAL "FreeBSD")\n    target_link_libraries(LibWebView PRIVATE PkgConfig::DBUS)')

# Sound through InstantOS's audio-manager: the AudioServer's device streams are its streams
# (audioserver/PlaybackStreamInstantOS.cpp, copied in by build-ladybird.sh). Playback only.
change("Meta/CMake/audio.cmake", "include_guard()\n",
       "include_guard()\n\nif (INSTANTOS)\n    set(LADYBIRD_AUDIO_BACKEND \"INSTANTOS\")\n    return()\nendif()\n")
change("Services/AudioServer/CMakeLists.txt", "elseif (DEFINED LADYBIRD_AUDIO_BACKEND)\n",
       "elseif (LADYBIRD_AUDIO_BACKEND STREQUAL \"INSTANTOS\")\n"
       "    target_sources(audioserverservice PRIVATE PlaybackStreamInstantOS.cpp)\n"
       "    target_compile_definitions(audioserverservice PRIVATE AUDIOSERVER_PLAYBACK_BACKEND=1)\n"
       "elseif (DEFINED LADYBIRD_AUDIO_BACKEND)\n")

# No SDL: no gamepads. No Qt: the Hub runs headless for now.
change("Libraries/CMakeLists.txt", "    add_subdirectory(LibGamepad)\n", "    if (NOT INSTANTOS)\n        add_subdirectory(LibGamepad)\n    endif()\n")
change("CMakeLists.txt", "    add_subdirectory(UI)\n\n    include(check_skia_confinement)",
       "    if (INSTANTOS)\n        add_subdirectory(UI/InstantOS)\n        return()\n    endif()\n    add_subdirectory(UI)\n\n    include(check_skia_confinement)")

# A crash prints where it was (the handler's own backtrace stops at the signal's frame).
content = "Services/WebContent/main.cpp"
change(content, "static void crash_signal_handler(int signo)\n{\n", """#    if defined(AK_OS_INSTANTOS)
#        include <dlfcn.h>
#        include <ucontext.h>
static void print_address(char const* what, uintptr_t address)
{
    Dl_info info;
    if (dladdr(reinterpret_cast<void*>(address), &info) && info.dli_fname)
        warnln("  {} {}+{:#x} {}", what, info.dli_fname, address - reinterpret_cast<uintptr_t>(info.dli_fbase), info.dli_sname ? info.dli_sname : "");
    else
        warnln("  {} {:#x}", what, address);
}
static void crash_signal_handler(int signo, siginfo_t* info, void* context)
{
    auto const* registers = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
    warnln("fault address {:p}, rip {:#x}", info->si_addr, registers[REG_RIP]);
    print_address("at", registers[REG_RIP]);
    auto const* frame = reinterpret_cast<uintptr_t const*>(registers[REG_RBP]);
    // A jump to nowhere: what called it is on the stack.
    if (registers[REG_RIP] < 0x1000) {
        auto const* words = reinterpret_cast<uintptr_t const*>(registers[REG_RSP]);
        for (int i = 0; i < 64; ++i) {
            Dl_info at;
            if (words[i] > 0x1000 && dladdr(reinterpret_cast<void*>(words[i]), &at) && at.dli_fname)
                print_address("stack", words[i]);
        }
    }
    for (int i = 0; i < 40 && frame && (reinterpret_cast<uintptr_t>(frame) & 7) == 0; ++i) {
        print_address("from", frame[1]);
        auto const* next = reinterpret_cast<uintptr_t const*>(frame[0]);
        if (next <= frame)
            break;
        frame = next;
    }
#    else
static void crash_signal_handler(int signo)
{
#    endif
""")
change(content, "    sa.sa_handler = crash_signal_handler;\n    sigemptyset(&sa.sa_mask);\n    sa.sa_flags = SA_RESETHAND;\n", """#    if defined(AK_OS_INSTANTOS)
    sa.sa_sigaction = crash_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESETHAND | SA_SIGINFO;
#    else
    sa.sa_handler = crash_signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESETHAND;
#    endif
""")

# -- WebGL: no ANGLE. The context is built without it, so pages get no WebGL. ----

gl = "Services/Compositor/OpenGLContext.h"
change(gl, "(defined(AK_OS_LINUX) && !defined(AK_OS_ANDROID))", "(defined(AK_OS_LINUX) && !defined(AK_OS_ANDROID) && !defined(AK_OS_INSTANTOS))")

glcpp = "Services/Compositor/OpenGLContext.cpp"
change(glcpp, "// Define GL_GLEXT_PROTOTYPES before", """#if defined(__INSTANTOS__)
// No ANGLE: the types of the members that stay empty.
using GLuint = unsigned;
using EGLint = int;
using EGLDisplay = void*;
using EGLConfig = void*;
using EGLContext = void*;
using EGLSurface = void*;
#    define EGL_NO_DISPLAY nullptr
#    define EGL_NO_CONFIG_KHR nullptr
#    define EGL_NO_CONTEXT nullptr
#    define EGL_NO_SURFACE nullptr
#else
// Define GL_GLEXT_PROTOTYPES before""")
change(glcpp, """#include <EGL/eglext_angle.h>
}
""", """#include <EGL/eglext_angle.h>
}
#endif
""")
# Nor WebGL through shared Vulkan images, which the file turns on with them (USE_VULKAN_DMABUF_IMAGES is on for video):
# past the headers, so their declarations stay as everywhere else (the header adds only private methods with it).
change(glcpp, """// Enable WebGL if we're on macOS and can use Metal,""", """#if defined(__INSTANTOS__)
#    undef USE_VULKAN_DMABUF_IMAGES
#endif

// Enable WebGL if we're on macOS and can use Metal,""")

# -- Painting through Vulkan (plans/ladybird-gpu.md step 2) --------------------

# Skia on Vulkan (HAS_VULKAN) with dma-buf images (USE_VULKAN_DMABUF_IMAGES, as on Linux): video decoded on the GPU
# (VideoDecoderServer through the system FFmpeg, tools/build-ffmpeg.sh) reaches the Compositor as dma-bufs, which it
# samples as YCbCr (plans/video-decode.md). The front end still takes frames as shared bitmaps (ui/main.cpp tells the
# Compositor it cannot present GPU images), into which a GPU-painted frame is read back
# (BackingStoreFactory's create_gpu_painting_surface_with_bitmap_flush) until plans/ladybird-gpu.md step 3.
# (build-ladybird.sh gives pkg-config libdrm's headers.)

# One line in the kernel log says how the Compositor paints, and why. A Vulkan context is kept only once a test draw
# on it has been read back right, so a GPU that fails, hangs (our i915 port fails the request after 2 s) or is lost
# at startup leaves the CPU path; a context Skia cannot use is dropped instead of a VERIFY.
skia_context = "Services/Compositor/SkiaBackendContext.cpp"
change(skia_context, "#include <gpu/ganesh/GrContextOptions.h>\n#include <gpu/ganesh/GrDirectContext.h>\n",
       "#include <gpu/ganesh/GrContextOptions.h>\n#include <gpu/ganesh/GrDirectContext.h>\n"
       "#if defined(AK_OS_INSTANTOS)\n#    include <core/SkCanvas.h>\n#    include <core/SkPaint.h>\n#    include <gpu/ganesh/SkSurfaceGanesh.h>\n#endif\n")
change(skia_context, """        dbgln("Vulkan context creation failed: {}", maybe_vulkan_context.error());
""", """#    if defined(AK_OS_INSTANTOS)
        dbgln("[gpu] Compositor: painting on the CPU: no Vulkan context ({})", maybe_vulkan_context.error());
#    else
        dbgln("Vulkan context creation failed: {}", maybe_vulkan_context.error());
#    endif
""")
change(skia_context, """    sk_sp<GrDirectContext> ctx = GrDirectContexts::MakeVulkan(backend_context, options);
    VERIFY(ctx);
""", """    sk_sp<GrDirectContext> ctx = GrDirectContexts::MakeVulkan(backend_context, options);
#    if defined(AK_OS_INSTANTOS)
    if (!ctx) {
        dbgln("[gpu] Compositor: painting on the CPU: Skia cannot paint on this Vulkan device");
        // Its destructor destroys the device and the instance.
        (void)adopt_ref(*new SkiaVulkanBackendContext(ctx, vulkan_context, move(extensions)));
        return {};
    }
#    endif
    VERIFY(ctx);
""")
change(skia_context, """void SkiaBackendContext::initialize_gpu_backend(Optional<GpuDeviceIdentity> const& preferred_device)
{
    VERIFY(!main_thread_context());

    main_thread_context() = create_independent_gpu_backend(preferred_device);
}
""", """#if defined(AK_OS_INSTANTOS) && defined(USE_VULKAN)
static bool instantos_gpu_paints(SkiaBackendContext& context)
{
    VkPhysicalDeviceProperties properties {};
    vkGetPhysicalDeviceProperties(context.vulkan_context().physical_device, &properties);
    StringView device_name { properties.deviceName, strnlen(properties.deviceName, sizeof(properties.deviceName)) };

    auto const start = MonotonicTime::now();
    auto const info = SkImageInfo::Make(64, 64, kBGRA_8888_SkColorType, kPremul_SkAlphaType);
    char const* failure = nullptr;
    {
        auto surface = SkSurfaces::RenderTarget(context.sk_context(), skgpu::Budgeted::kNo, info);
        if (!surface) {
            failure = "no render target";
        } else {
            auto* canvas = surface->getCanvas();
            canvas->clear(SkColorSetARGB(255, 0x20, 0x40, 0x60));
            SkPaint paint;
            paint.setColor(SkColorSetARGB(255, 0xff, 0x80, 0x00));
            canvas->drawRect(SkRect::MakeXYWH(16, 16, 32, 32), paint);
            Vector<u32> pixels;
            pixels.resize(64 * 64);
            if (!surface->readPixels(info, pixels.data(), 64 * sizeof(u32), 0, 0))
                failure = "a test draw could not be read back";
            else if (pixels[0] != 0xff204060 || pixels[32 * 64 + 32] != 0xffff8000)
                failure = "a test draw read back wrong";
        }
    }
    if (!failure && context.sk_context()->abandoned())
        failure = "the device was lost";
    auto const milliseconds = (MonotonicTime::now() - start).to_milliseconds();
    if (failure) {
        dbgln("[gpu] Compositor: painting on the CPU: {} on {} ({} ms)", failure, device_name, milliseconds);
        return false;
    }
    dbgln("[gpu] Compositor: painting through Skia on Vulkan: {} ({:04x}:{:04x}, Vulkan {}.{}.{}), test draw read back in {} ms",
        device_name, properties.vendorID, properties.deviceID, VK_API_VERSION_MAJOR(properties.apiVersion),
        VK_API_VERSION_MINOR(properties.apiVersion), VK_API_VERSION_PATCH(properties.apiVersion), milliseconds);
    return true;
}
#endif

void SkiaBackendContext::initialize_gpu_backend(Optional<GpuDeviceIdentity> const& preferred_device)
{
    VERIFY(!main_thread_context());

    main_thread_context() = create_independent_gpu_backend(preferred_device);
#if defined(AK_OS_INSTANTOS) && defined(USE_VULKAN)
    if (main_thread_context() && !instantos_gpu_paints(*main_thread_context()))
        main_thread_context() = nullptr;
#elif defined(AK_OS_INSTANTOS)
    dbgln("[gpu] Compositor: painting on the CPU: this build has no Vulkan");
#endif
}
""")
change("Services/Compositor/main.cpp", """    if (features.is_enabled(PlatformFeatures::Feature::GpuPainting))
        Gfx::SkiaBackendContext::initialize_gpu_backend(preferred_gpu_device);
""", """    if (features.is_enabled(PlatformFeatures::Feature::GpuPainting))
        Gfx::SkiaBackendContext::initialize_gpu_backend(preferred_gpu_device);
#if defined(AK_OS_INSTANTOS)
    else
        dbgln("[gpu] Compositor: painting on the CPU: gpu_painting is off (the browser's [gpu] line says why)");
#endif
""")
change("Libraries/LibWebView/Application.cpp", """    auto gpu_painting_enabled = features.is_enabled(PlatformFeatures::Feature::GpuPainting);
""", """    auto gpu_painting_enabled = features.is_enabled(PlatformFeatures::Feature::GpuPainting);
#if defined(AK_OS_INSTANTOS)
    instantos_log_gpu_painting("the Compositor starts"sv, !m_system_probe || m_system_probe->has_finished());
#endif
""")
change("Libraries/LibWebView/Application.cpp", """void Application::system_facts_arrived(SystemFacts const& facts)
{
""", """#if defined(AK_OS_INSTANTOS)
void Application::instantos_log_gpu_painting(StringView when, bool probe_reported) const
{
    auto const& status = m_platform_feature_decisions->status_of(PlatformFeatures::Feature::GpuPainting);
    if (!probe_reported) {
        dbgln("[gpu] Browser: {} with gpu_painting {}, before the system probe reported", when,
            status.state == FeatureStatus::State::Enabled ? "on"sv : "off"sv);
        return;
    }
    auto const& gpu = m_system_facts.gpu;
    dbgln("[gpu] Browser: {}: gpu_painting {} ({}{}{}); the system probe found {}", when,
        status.state == FeatureStatus::State::Enabled ? "on"sv : "off"sv, feature_state_name(status.state),
        status.reason.is_empty() ? ""sv : ": "sv, status.reason,
        gpu.has_value() ? MUST(String::formatted("{} ({:04x}:{:04x}, {} {})", gpu->device_name, gpu->vendor_id, gpu->device_id, gpu->driver_name, gpu->driver_info))
                        : "no Vulkan device"_string);
    // And how each video feature was decided (VideoDecoderServer decodes on the GPU only with them).
    for (auto feature : PlatformFeatures::all_features) {
        auto id = PlatformFeatures::feature_id(feature);
        if (!id.starts_with("vulkan_video"sv) && id != "ycbcr_import"sv)
            continue;
        auto const& feature_status = m_platform_feature_decisions->status_of(feature);
        dbgln("[gpu] Browser: {} {}{}{}", id, feature_state_name(feature_status.state),
            feature_status.reason.is_empty() ? ""sv : ": "sv, feature_status.reason);
    }
}
#endif

void Application::system_facts_arrived(SystemFacts const& facts)
{
""")
change("Libraries/LibWebView/Application.cpp", """    m_system_facts = facts;
    reevaluate_platform_features();
""", """    m_system_facts = facts;
    reevaluate_platform_features();
#if defined(AK_OS_INSTANTOS)
    instantos_log_gpu_painting("the system probe reported"sv, true);
#endif
""")
change("Libraries/LibWebView/Application.h", """    void reevaluate_platform_features();
""", """    void reevaluate_platform_features();
#if defined(AK_OS_INSTANTOS)
    void instantos_log_gpu_painting(StringView when, bool probe_reported) const;
#endif
""")

# -- Media errors in the log ---------------------------------------------------

# A media element's error (a decoder failing, a lost connection, a source it cannot play) and an MSE append that
# failed reach only the page, which may show its own message and nothing else (YouTube: "An error occurred"). On the
# PC the kernel log is all there is, so each is logged too, as "[media] ...".
change("Libraries/LibWeb/HTML/MediaError.cpp", """GC::Ref<MediaError> MediaError::create(Code code, Utf16String message)
{
""", """GC::Ref<MediaError> MediaError::create(Code code, Utf16String message)
{
    dbgln("[media] MediaError {}: {}", to_underlying(code), message);
""")
change("Libraries/LibWeb/MediaSourceExtensions/SourceBuffer.cpp", """void SourceBuffer::run_append_error_algorithm()
{
""", """void SourceBuffer::run_append_error_algorithm()
{
    dbgln("[media] SourceBuffer: an append failed (the append error algorithm)");
""")
change("Libraries/LibWeb/MediaSourceExtensions/MediaSource.cpp", """    // 3. Run the end of stream algorithm with the error parameter set to error.
    run_end_of_stream_algorithm(error);
""", """    if (error.has_value())
        dbgln("[media] MediaSource: the page ended the stream with a {} error", error.value() == EndOfStreamError::Network ? "network" : "decode");

    // 3. Run the end of stream algorithm with the error parameter set to error.
    run_end_of_stream_algorithm(error);
""")

change("Libraries/LibWeb/MediaSourceExtensions/MediaSource.cpp", "#include <LibGC/Heap.h>\n", "#include <LibGC/Heap.h>\n#include <stdlib.h>\n")
# Every type a page asks about and the answer (YouTube picks its formats from them), the first 120 per process.
change("Libraries/LibWeb/MediaSourceExtensions/MediaSource.cpp", """bool MediaSource::is_type_supported(Utf16View type)
{
""", """bool MediaSource::is_type_supported(Utf16View type)
{
    auto result = [&]() -> bool {
""")
change("Libraries/LibWeb/MediaSourceExtensions/MediaSource.cpp", """    // 6. Return true.
    return true;
}
""", """    // 6. Return true.
    return true;
    }();
    static int logged_answers = 0;
    if (logged_answers < 120) {
        logged_answers++;
        dbgln("[media] isTypeSupported({}) = {}", type, result);
    }
    return result;
}
""")
change("Services/RequestServer/ConnectionFromClient.cpp", "#include <AK/AllOf.h>\n", "#include <AK/AllOf.h>\n#include <stdio.h>\n#include <stdlib.h>\n#include <sys/stat.h>\n")
# YouTube's player reports why it shows "Something went wrong" only to its servers (/api/stats/qoe with an error
# field, /error_204): those requests go to the log, with the body when it is text.
change("Services/RequestServer/ConnectionFromClient.cpp", """    dbgln_if(REQUESTSERVER_DEBUG, "RequestServer: start_request({}, {})", request_id, url);
""", """    dbgln_if(REQUESTSERVER_DEBUG, "RequestServer: start_request({}, {})", request_id, url);
#if defined(AK_OS_INSTANTOS)
    {
        auto url_string = url.serialize();
        auto view = url_string.bytes_as_string_view();
        // INSTANTOS_LOG_REQUESTS (tests): every request's method, host and path.
        static bool const log_all = getenv("INSTANTOS_LOG_REQUESTS") != nullptr;
        static int logged_requests = 0;
        if (log_all && logged_requests++ < 1500) {
            auto path_end = view.find('?').value_or(view.length());
            dbgln("[req] {} {}", method, view.substring_view(0, min(path_end, 200uz)));
        }
        static int logged_reports = 0;
        if ((view.contains("/error_204"sv) || view.contains("/api/stats/"sv) || view.contains("/log_event"sv) || view.contains("/api/jnn/"sv) || view.contains("jnn-pa."sv) || view.contains("/att/"sv) || view.contains("/player?"sv) || view.contains("botguard"sv) || view.contains("/js/bg/"sv)) && logged_reports++ < 300) {
            dbgln("[media] report {} {}", method, view.substring_view(0, min(view.length(), 1500uz)));
            if (log_all) {
                // Tests: the whole body as /reqdump/N.bin beside its URL in N.url, read off the disk afterwards.
                static int dumped = 0;
                mkdir("/reqdump", 0755);
                auto base = ByteString::formatted("/reqdump/{}", dumped++);
                if (auto* file = fopen(ByteString::formatted("{}.url", base).characters(), "w")) {
                    fwrite(view.characters_without_null_termination(), 1, view.length(), file);
                    fclose(file);
                }
                if (auto* file = fopen(ByteString::formatted("{}.bin", base).characters(), "w")) {
                    fwrite(request_body.data(), 1, request_body.size(), file);
                    fclose(file);
                }
            }
            if (request_body.size() >= 2 && request_body[0] == 0x1f && request_body[1] == 0x8b) {
                // gzip: in hex, 600 bytes a line, up to 32 KiB.
                auto total = min(request_body.size(), 32768uz);
                for (size_t offset = 0; offset < total; offset += 600) {
                    StringBuilder hex;
                    for (auto byte : request_body.bytes().slice(offset, min(600uz, total - offset)))
                        hex.appendff("{:02x}", byte);
                    dbgln("[media] report gz {} {}: {}", request_body.size(), offset, hex.string_view());
                }
            } else if (!request_body.is_empty())
                dbgln("[media] report body: {}", StringView { request_body.bytes().slice(0, min(request_body.size(), 1500uz)) });
        }
    }
#endif
""")

change("Services/RequestServer/Request.cpp", """        cache_state = m_cache_entry_was_revalidated ? Requests::CacheState::Validated : Requests::CacheState::Local;
    m_client->async_headers_became_available(""", """        cache_state = m_cache_entry_was_revalidated ? Requests::CacheState::Validated : Requests::CacheState::Local;
#if defined(AK_OS_INSTANTOS)
    {
        auto url_string = m_url.serialize();
        auto view = url_string.bytes_as_string_view();
        static int logged_responses = 0;
        if ((view.contains("jnn-pa."sv) || view.contains("/api/jnn/"sv) || view.contains("/att/"sv) || view.contains("/player?"sv) || view.contains("/error_204"sv) || view.contains("/js/bg/"sv)) && logged_responses++ < 100)
            dbgln("[media] response {} for {}", m_status_code.value_or(0), view.substring_view(0, min(view.length(), 200uz)));
    }
#endif
    m_client->async_headers_became_available(""")

# And the integrity service's answers (YouTube's BotGuard token), whose bytes the page alone sees.
change("Services/RequestServer/Request.cpp", """    auto total_size = size * nmemb;
    ReadonlyBytes bytes { static_cast<u8 const*>(buffer), total_size };
""", """    auto total_size = size * nmemb;
    ReadonlyBytes bytes { static_cast<u8 const*>(buffer), total_size };
#if defined(AK_OS_INSTANTOS)
    {
        auto url_string = request.m_url.serialize();
        if (url_string.bytes_as_string_view().contains("/api/jnn/"sv)) {
            StringBuilder printable;
            for (auto byte : bytes.slice(0, min(bytes.size(), 1200uz)))
                printable.append(byte >= 0x20 && byte < 0x7f ? static_cast<char>(byte) : '.');
            dbgln("[media] jnn response bytes ({}): {}", bytes.size(), printable.string_view());
        }
    }
#endif
""")

# The HD 530 decodes H.264 and HEVC but not VP9 or AV1 (plans/video-decode.md), and YouTube serves VP9 or AV1 to a
# browser that takes them. So while the GPU decodes H.264 (the Vulkan decoder reports itself power efficient), MSE turns
# down other video codecs that only the CPU would decode, and the page picks H.264 (as the h264ify extension does). Without
# such a GPU (QEMU) nothing changes; plain <video> files still play whatever FFmpeg decodes.
change("Libraries/LibWeb/MediaSourceExtensions/MediaSource.cpp", """    if (!media_client.value()->query_decoder_capabilities(mime_type->parameters().get("codecs"sv)->bytes_as_string_view()).has_value())
        return false;
""", """    auto capabilities = media_client.value()->query_decoder_capabilities(mime_type->parameters().get("codecs"sv)->bytes_as_string_view());
    if (!capabilities.has_value())
        return false;
#if defined(AK_OS_INSTANTOS)
    // H.264 and HEVC themselves are always offered: a profile the GPU does not take (Baseline) decodes on the CPU,
    // and turning those down too left YouTube nothing to play ("Your browser can't play this video").
    bool names_h264_or_h265 = false;
    for (auto codec_string : mime_type->parameters().get("codecs"sv)->bytes_as_string_view().split_view(',')) {
        auto codec = Media::parse_codec_parameters_string(codec_string.trim_whitespace());
        if (codec.has_value() && first_is_one_of(codec->codec_id(), Media::CodecID::H264, Media::CodecID::H265))
            names_h264_or_h265 = true;
    }
    if (mime_type->type() == "video"sv && !capabilities->power_efficient && !names_h264_or_h265) {
        auto h264 = media_client.value()->query_decoder_capabilities("avc1.640028"sv);
        // INSTANTOS_MSE_PREFER_H264 (tests without a GPU): as if it did, whenever anything decodes H.264.
        bool const gpu_decodes_h264 = h264.has_value() && (h264->power_efficient || getenv("INSTANTOS_MSE_PREFER_H264") != nullptr);
        static bool logged = false;
        if (!logged) {
            logged = true;
            dbgln("[media] MediaSource: {} decodes on the CPU only; the GPU {}", type, gpu_decodes_h264 ? "decodes H.264, so it is turned down"sv : "does not decode H.264, so it is offered"sv);
        }
        if (gpu_decodes_h264)
            return false;
    }
#endif
""")

# ------------------------------------------------------------------------------

for path, edits in changes.items():
    # From the committed file, and written only if it changes: a file's time is
    # what makes the build compile half the tree again.
    text = subprocess.run(["git", "-C", root, "show", "HEAD:" + path], check=True, capture_output=True).stdout.decode()
    for old, new in edits:
        if callable(old):
            text = old(text)
            continue
        if text.count(old) != 1:
            sys.exit("%s: %d matches for:\n%s" % (path, text.count(old), old))
        text = text.replace(old, new)
    full = os.path.join(root, path)
    with open(full, newline="") as f:
        if f.read() == text:
            continue
    with open(full, "w", newline="") as f:
        f.write(text)
print("patched %d files" % len(changes))
