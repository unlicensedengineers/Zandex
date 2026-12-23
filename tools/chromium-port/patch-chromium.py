#!/usr/bin/env python3
"""Source changes Chromium needs for InstantOS, applied to the tree given as
the argument. Each edit is (file, old, new); one already made is skipped, one
whose old text is gone is an error."""
import sys, os

def replace_file(path, text):
    """Writes a new file over path (never into it: src-chrome is a hard-linked
    copy of src, and a write in place would change both)."""
    tmp = path + ".zandex-new"
    with open(tmp, "w", encoding="utf-8") as f:
        f.write(text)
    st = os.stat(path) if os.path.exists(path) else None
    if st: os.chmod(tmp, st.st_mode & 0o7777)
    os.replace(tmp, path)

PA = 'base/allocator/partition_allocator/src/partition_alloc/'

EDITS = [
    # WebHID: Linux's HID service needs udev, so Create() gave null and
    # HidManagerImpl observed it (a page binding WebHID, Discord's, crashed
    # the browser process at address 0x40). An empty service instead: no
    # devices, Connect fails.
    ('services/device/hid/hid_service.cc',
     """std::unique_ptr<HidService> HidService::Create() {
#if (BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_CHROMEOS)) && defined(USE_UDEV)
  return std::make_unique<HidServiceLinux>();""",
     """#if defined(__INSTANTOS__)
namespace {
class HidServiceNone final : public HidService {
 public:
  HidServiceNone() { FirstEnumerationComplete(); }
  void Connect(const std::string& device_guid,
               bool allow_protected_reports,
               bool allow_fido_reports,
               ConnectCallback callback) override {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(std::move(callback),
                                  scoped_refptr<HidConnection>()));
  }

 private:
  base::WeakPtr<HidService> GetWeakPtr() override {
    return weak_factory_.GetWeakPtr();
  }
  base::WeakPtrFactory<HidServiceNone> weak_factory_{this};
};
}  // namespace
#endif

std::unique_ptr<HidService> HidService::Create() {
#if defined(__INSTANTOS__)
  return std::make_unique<HidServiceNone>();
#elif (BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_CHROMEOS)) && defined(USE_UDEV)
  return std::make_unique<HidServiceLinux>();"""),
    # File dialogs through /bin/file-chooser (tools/chromium-port/shell_dialogs,
    # copied in by build.sh): without D-Bus or GTK there was none at all.
    ('ui/shell_dialogs/shell_dialog_linux.cc',
     """    std::unique_ptr<SelectFilePolicy> policy) {
#if BUILDFLAG(USE_DBUS)""",
     """    std::unique_ptr<SelectFilePolicy> policy) {
#if defined(__INSTANTOS__)
  return new SelectFileDialogZandex(listener, std::move(policy));
#elif BUILDFLAG(USE_DBUS)"""),
    ('ui/shell_dialogs/shell_dialog_linux.cc',
     '#include "ui/shell_dialogs/select_file_policy.h"\n',
     '#include "ui/shell_dialogs/select_file_policy.h"\n#include "ui/shell_dialogs/select_file_dialog_zandex.h"\n'),
    ('ui/shell_dialogs/BUILD.gn',
     """      "shell_dialog_linux.cc",
    ]
    deps += [ "//ui/linux:linux_ui" ]""",
     """      "shell_dialog_linux.cc",
      "select_file_dialog_zandex.cc",
      "select_file_dialog_zandex.h",
    ]
    deps += [ "//ui/linux:linux_ui" ]"""),
    # The media pipeline's errors reach the log (only DVLOG, off in release
    # builds, had them): a video that fails says why. INSTANTOS_MEDIA_LOG=1
    # logs every media event.
    ('content/renderer/media/batching_media_log.cc',
     """void Log(const media::MediaLogRecord& event) {
  if (event.type == media::MediaLogRecord::Type::kMediaStatus) {""",
     """void Log(const media::MediaLogRecord& event) {
  static const bool instantos_all = getenv("INSTANTOS_MEDIA_LOG") != nullptr;
  if (event.type == media::MediaLogRecord::Type::kMediaStatus ||
      (event.type == media::MediaLogRecord::Type::kMessage && event.params.Find("error")) ||
      (instantos_all && event.type != media::MediaLogRecord::Type::kMediaPropertyChange)) {
    LOG(ERROR) << "MediaEvent: " << ToJSON(event);
  }
  if (event.type == media::MediaLogRecord::Type::kMediaStatus) {"""),
    ('content/renderer/media/batching_media_log.cc',
     '#include "content/renderer/media/batching_media_log.h"\n',
     '#include "content/renderer/media/batching_media_log.h"\n\n#include <stdlib.h>\n'),
    # pthread_t is a pointer in mlibc (as on Apple's systems), not an integer.
    (PA + 'partition_alloc_base/threading/platform_thread_ref.h',
     '#if PA_BUILDFLAG(IS_APPLE)\n  template <typename Hasher>',
     '#if PA_BUILDFLAG(IS_APPLE) || defined(__INSTANTOS__)\n  template <typename Hasher>'),
    # strerror_r returns char* with _GNU_SOURCE, as glibc's.
    ('base/posix/safe_strerror.cc',
     '#elif defined(__BIONIC__) && defined(_GNU_SOURCE) && __ANDROID_API__ >= 23',
     '#elif (defined(__BIONIC__) && defined(_GNU_SOURCE) && __ANDROID_API__ >= 23) || defined(__INSTANTOS__)'),
    (PA + 'partition_alloc_base/posix/safe_strerror.cc',
     '#elif defined(__BIONIC__) && defined(_GNU_SOURCE) && __ANDROID_API__ >= 23',
     '#elif (defined(__BIONIC__) && defined(_GNU_SOURCE) && __ANDROID_API__ >= 23) || defined(__INSTANTOS__)'),
    # Fontconfig without gettext; expat from the tree, not the host's library.
    ('third_party/fontconfig/include/meson-config.h',
     '#define ENABLE_NLS 1', '/* ENABLE_NLS: no libintl on InstantOS */'),
    ('third_party/expat/BUILD.gn',
     'if (((is_linux && !is_castos) || is_chromeos) && !use_fuzzing_engine) {',
     'if (false) {  # InstantOS: always the bundled expat'),
    # mlibc's SIG_DFL is a cast, not a constant expression.
    ('sandbox/linux/system_headers/linux_signal.h',
     'static_assert(LINUX_SIG_DFL == SIG_DFL, "LINUX_SIG_DFL == SIG_DFL");',
     '/* InstantOS: SIG_DFL is no constant expression in mlibc */'),
    # No random_r or sys/mount.h in mlibc.
    ('third_party/fontconfig/include/meson-config.h',
     '#define HAVE_RANDOM_R 1', '/* HAVE_RANDOM_R: not in mlibc */'),
    ('third_party/fontconfig/include/meson-config.h',
     '#define HAVE_SYS_MOUNT_H 1', '/* HAVE_SYS_MOUNT_H: not in mlibc */'),
    # cr-compat.h defines STT_COMMON (crashpad); SwiftShader's LLVM has it as an enumerator.
    ('third_party/swiftshader/third_party/llvm-subzero/include/llvm/Support/ELF.h',
     '#include <cstring>\n', '#include <cstring>\n#undef STT_COMMON  // InstantOS: cr-compat.h\n'),
    # mlibc's ucontext_t is struct __ucontext: one more name for the C++ symbol.
    ('third_party/crashpad/crashpad/util/misc/capture_context_linux.S',
     '#define CAPTURECONTEXT_SYMBOL2 _ZN8crashpad14CaptureContextEP8ucontext\n',
     '#define CAPTURECONTEXT_SYMBOL2 _ZN8crashpad14CaptureContextEP8ucontext\n'
     '  .globl _ZN8crashpad14CaptureContextEP10__ucontext  // InstantOS\n'
     '_ZN8crashpad14CaptureContextEP10__ucontext = CAPTURECONTEXT_SYMBOL\n'),
    # No /proc to count threads in, and no sandbox to set up (seccomp is off):
    # the check before it passes.
    ('sandbox/policy/linux/sandbox_linux.cc',
     'bool SandboxLinux::IsSingleThreaded() const {\n  base::ScopedFD proc_fd(OpenProc(proc_fd_));\n',
     'bool SandboxLinux::IsSingleThreaded() const {\n#if defined(__INSTANTOS__)\n  return true;  // InstantOS: no /proc\n#endif\n'
     '  base::ScopedFD proc_fd(OpenProc(proc_fd_));\n'),
    # ... and the rest of the sandbox's set-up reads /proc too: nothing to do.
    ('sandbox/policy/linux/sandbox_linux.cc',
     '  DCHECK(!initialize_sandbox_ran_);\n  initialize_sandbox_ran_ = true;\n',
     '  DCHECK(!initialize_sandbox_ran_);\n  initialize_sandbox_ran_ = true;\n'
     '#if defined(__INSTANTOS__)\n  return false;  // InstantOS: no sandbox\n#endif\n'),
    # Fontconfig names libuuid but calls nothing from it; there is none.
    ('third_party/fontconfig/BUILD.gn',
     'if (!is_win) {\n      libs = [ "uuid" ]',
     'if (false) {  # InstantOS: no libuuid\n      libs = [ "uuid" ]'),
    # Without glibc's backtrace() the function is declared but never defined.
    ('base/debug/stack_trace_posix.cc',
     '#if defined(HAVE_BACKTRACE)\nvoid StackTrace::OutputToStreamWithPrefixImpl(\n    std::ostream* os,\n'
     '    cstring_view prefix_string) const {\n  StreamBacktraceOutputHandler handler(os);\n'
     '  ProcessBacktrace(addresses(), prefix_string, &handler);\n}\n#endif',
     'void StackTrace::OutputToStreamWithPrefixImpl(\n    std::ostream* os,\n'
     '    cstring_view prefix_string) const {\n#if defined(HAVE_BACKTRACE)  // InstantOS: always defined\n'
     '  StreamBacktraceOutputHandler handler(os);\n'
     '  ProcessBacktrace(addresses(), prefix_string, &handler);\n#endif\n}'),
    # Without NSS the trust store is the Chrome Root Store alone (as ChromeOS):
    # the "system" store is that too, for the callers in services/cert_verifier.
    ('net/cert/internal/system_trust_store.h',
     '#if BUILDFLAG(USE_NSS_SERVER_CERTS) || BUILDFLAG(IS_MAC) || \\\n    BUILDFLAG(IS_WIN) || BUILDFLAG(IS_ANDROID)\n// Creates an instance of SystemTrustStore that wraps',
     '#if BUILDFLAG(USE_NSS_SERVER_CERTS) || BUILDFLAG(IS_MAC) || \\\n    BUILDFLAG(IS_WIN) || BUILDFLAG(IS_ANDROID) || defined(__INSTANTOS__)\n// Creates an instance of SystemTrustStore that wraps'),
    ('net/cert/internal/system_trust_store.cc',
     '#endif  // CHROME_ROOT_STORE_SUPPORTED\n\n#endif\n\n}  // namespace net',
     '#endif  // CHROME_ROOT_STORE_SUPPORTED\n\n#elif defined(__INSTANTOS__)\n\n'
     'std::unique_ptr<SystemTrustStore> CreateSslSystemTrustStoreChromeRoot(\n'
     '    std::unique_ptr<TrustStoreChrome> chrome_root) {\n'
     '  return CreateChromeOnlySystemTrustStore(std::move(chrome_root));\n}\n\n'
     '#endif\n\n}  // namespace net'),
    ('net/cert/cert_verify_proc.cc',
     '#if BUILDFLAG(IS_CHROMEOS)\n      CreateChromeOnlySystemTrustStore(',
     '#if BUILDFLAG(IS_CHROMEOS) || !BUILDFLAG(USE_NSS_SERVER_CERTS)\n      CreateChromeOnlySystemTrustStore('),
    # chrome: the XDG launcher portal talks D-Bus (use_dbus = false); nothing
    # else uses it.
    ('chrome/browser/web_applications/BUILD.gn',
     '    sources += [\n      "os_integration/dynamic_launcher_portal.cc",\n'
     '      "os_integration/dynamic_launcher_portal.h",\n',
     '    if (use_dbus) {\n      sources += [\n        "os_integration/dynamic_launcher_portal.cc",\n'
     '        "os_integration/dynamic_launcher_portal.h",\n      ]\n    }\n    sources += [\n'),
    # chrome: Firefox's saved passwords need system NSS, which we lack; the
    # Firefox importer goes with them.
    ('chrome/utility/BUILD.gn',
     '    if (!is_chromeos) {\n      sources += [\n        "importer/firefox_importer.cc",',
     '    if (!is_chromeos && (!is_linux || use_nss_certs)) {\n      sources += [\n        "importer/firefox_importer.cc",'),
    ('chrome/utility/BUILD.gn',
     '    if (!is_mac && !is_chromeos) {\n      # NSS decryptor',
     '    if (!is_mac && !is_chromeos && (!is_linux || use_nss_certs)) {\n      # NSS decryptor'),
    ('chrome/utility/importer/importer_creator.cc',
     '#if !BUILDFLAG(IS_CHROMEOS)\n    case user_data_importer::TYPE_FIREFOX:',
     '#if !BUILDFLAG(IS_CHROMEOS) && !defined(__INSTANTOS__)\n    case user_data_importer::TYPE_FIREFOX:'),
    ('chrome/utility/importer/importer_creator.cc',
     '#include "chrome/utility/importer/firefox_importer.h"',
     '#if !defined(__INSTANTOS__)\n#include "chrome/utility/importer/firefox_importer.h"\n#endif'),
    # chrome: no system client-certificate store (no NSS): Android's empty
    # one, wrapped with the profile's own stores.
    ('chrome/browser/net/profile_network_context_service.cc',
     '#if BUILDFLAG(IS_ANDROID)\n#include "net/ssl/client_cert_store_empty.h"',
     '#if BUILDFLAG(IS_ANDROID) || defined(__INSTANTOS__)\n#include "net/ssl/client_cert_store_empty.h"'),
    ('chrome/browser/net/profile_network_context_service.cc',
     '#elif BUILDFLAG(IS_ANDROID)\n  // On Android client we don\'t use a platform client cert store',
     '#elif BUILDFLAG(IS_ANDROID) || defined(__INSTANTOS__)\n  // On Android client we don\'t use a platform client cert store'),
    # chrome://certificate-manager: Linux's client certificates are NSS's; we
    # have none to list (Windows' and Mac's read-only source, with no loader).
    ('chrome/browser/ui/webui/certificate_manager/client_cert_sources.cc',
     '#if BUILDFLAG(IS_LINUX)\nclass ClientCertStoreFactoryNSS',
     '#if BUILDFLAG(IS_LINUX) && !defined(__INSTANTOS__)\nclass ClientCertStoreFactoryNSS'),
    ('chrome/browser/ui/webui/certificate_manager/client_cert_sources.cc',
     '#if !BUILDFLAG(IS_CHROMEOS) && !BUILDFLAG(IS_LINUX)\nstd::unique_ptr<ClientCertStoreLoader> CreatePlatformClientCertLoader(',
     '#if (!BUILDFLAG(IS_CHROMEOS) && !BUILDFLAG(IS_LINUX)) || defined(__INSTANTOS__)\n'
     'std::unique_ptr<ClientCertStoreLoader> CreatePlatformClientCertLoader('),
    ('chrome/browser/ui/webui/certificate_manager/client_cert_sources.cc',
     '#if BUILDFLAG(IS_CHROMEOS) || BUILDFLAG(IS_LINUX)\n// ChromeOS currently can use either Kcer or NSS',
     '#if BUILDFLAG(IS_CHROMEOS) || (BUILDFLAG(IS_LINUX) && !defined(__INSTANTOS__))\n'
     '// ChromeOS currently can use either Kcer or NSS'),
    ('chrome/browser/ui/webui/certificate_manager/client_cert_sources.cc',
     '#if BUILDFLAG(IS_CHROMEOS) || BUILDFLAG(IS_LINUX)\n  return std::make_unique<WritableClientCertSource>',
     '#if BUILDFLAG(IS_CHROMEOS) || (BUILDFLAG(IS_LINUX) && !defined(__INSTANTOS__))\n'
     '  return std::make_unique<WritableClientCertSource>'),
    # chrome without D-Bus: chrome/instantos_stubs.cc (copied in by build.sh)
    # stands for platform_util_linux.cc, the notification bridge and BlueZ.
    ('chrome/browser/BUILD.gn',
     '    if (use_dbus) {\n      sources += [\n        "dbus_memory_pressure_evaluator_linux.cc",',
     '    if (!use_dbus) {\n      sources += [ "instantos_stubs.cc" ]\n    }\n'
     '    if (use_dbus) {\n      sources += [\n        "dbus_memory_pressure_evaluator_linux.cc",'),
    # No crashpad on InstantOS (it needs ptrace, /proc and a handler process):
    # children wrapped a crash socket the browser never passed them (an FD
    # ownership crash), and the browser's crash came out as exit 191.
    ('chrome/app/chrome_main_delegate.cc',
     '  if (process_type != switches::kZygoteProcess &&\n'
     '      !command_line.HasSwitch(switches::kDisableCrashpadForTesting)) {',
     '#if defined(__INSTANTOS__)\n'
     '  if ((false) &&\n'
     '#else\n'
     '  if (process_type != switches::kZygoteProcess &&\n'
     '#endif\n'
     '      !command_line.HasSwitch(switches::kDisableCrashpadForTesting)) {'),
    # Without D-Bus, Linux fell off the end of GetInstance() (a trap).
    ('ui/base/accelerators/global_accelerator_listener/global_accelerator_listener_ozone.cc',
     '    return linux_instance;\n  }\n  return nullptr;\n#endif\n}',
     '    return linux_instance;\n  }\n  return nullptr;\n#else\n  return nullptr;\n#endif\n}'),
    # InstantOS has no sandbox to turn off: the warning bar about --no-sandbox
    # would show on every start.
    ('chrome/browser/ui/startup/bad_flags_prompt.cc',
     '    sandbox::policy::switches::kNoSandbox,\n#if BUILDFLAG(IS_WIN)',
     '#if !defined(__INSTANTOS__)\n    sandbox::policy::switches::kNoSandbox,\n#endif\n#if BUILDFLAG(IS_WIN)'),
    # Sound through audio-manager (tools/chromium-port/audio, copied to
    # media/audio/instantos by build.sh): without ALSA and PulseAudio Linux
    # took the fake audio manager, which plays nothing.
    ('media/audio/linux/audio_manager_linux.cc',
     '#if defined(USE_ALSA)'+'\n'+'#include "media/audio/alsa/audio_manager_alsa.h"',
     '#if defined(__INSTANTOS__)'+'\n'+'#include "media/audio/instantos/audio_manager_instantos.h"'+'\n'+'#endif'+'\n'+'#if defined(USE_ALSA)'+'\n'+'#include "media/audio/alsa/audio_manager_alsa.h"'),
    ('media/audio/linux/audio_manager_linux.cc',
     '#if BUILDFLAG(USE_CRAS)'+'\n'+'  if (base::CommandLine::ForCurrentProcess()->HasSwitch(switches::kUseCras)) {',
     '#if defined(__INSTANTOS__)'+'\n'+'  return std::make_unique<AudioManagerInstantOS>(std::move(audio_thread),'+'\n'+'                                                 audio_log_factory);'+'\n'+'#endif'+'\n'+'#if BUILDFLAG(USE_CRAS)'+'\n'+'  if (base::CommandLine::ForCurrentProcess()->HasSwitch(switches::kUseCras)) {'),
    ('media/audio/BUILD.gn',
     '    sources += [ "linux/audio_manager_linux.cc" ]',
     '    sources += [ "linux/audio_manager_linux.cc" ]'+'\n'+'    if (current_toolchain == default_toolchain) {'+'\n'+'      # InstantOS (the target; the host toolchain builds media too).'+'\n'+'      sources += [ "instantos/audio_manager_instantos.cc", "instantos/audio_manager_instantos.h" ]'+'\n'+'    }'),
    # Screen sharing (getDisplayMedia, Chrome's picker): the compositor's
    # capture sessions (tools/chromium-port/webrtc, copied to
    # modules/desktop_capture/instantos by build.sh) instead of the null
    # capturers Linux gets without X11 and PipeWire.
    ('third_party/webrtc/modules/desktop_capture/BUILD.gn',
     '      "mouse_cursor_monitor_null.cc",'+'\n'+'      "screen_capturer_null.cc",'+'\n'+'      "window_capturer_null.cc",',
     '      "mouse_cursor_monitor_null.cc",'+'\n'+'    ]'+'\n'+'    if (current_toolchain == default_toolchain) {'+'\n'+'      # InstantOS (the target; the host toolchain builds WebRTC too).'+'\n'+'      sources += [ "instantos/capturer_instantos.cc" ]'+'\n'+'    } else {'+'\n'+'      sources += [ "screen_capturer_null.cc", "window_capturer_null.cc" ]'+'\n'+'    }'+'\n'+'    sources += ['),
    # Widevine (plans/widevine.md): the CDM is a glibc library, which mlibc's
    # loader cannot take; libzandex-cdm.so beside chrome (tools/chromium-port/
    # cdm-shim) loads it, binds its imports and names its code to the kernel
    # as Linux code ranges, and gives back its entry points.
    ('media/cdm/cdm_module.cc',
     '#include "base/logging.h"\n',
     '#include "base/logging.h"\n#if defined(__INSTANTOS__)\n#include "base/base_paths.h"\n#include "base/path_service.h"\n#endif\n'),
    ('media/cdm/cdm_module.cc',
     '  library_ = base::ScopedNativeLibrary(cdm_path);\n',
     '#if defined(__INSTANTOS__)\n'
     '  base::FilePath shim_path;\n'
     '  base::PathService::Get(base::DIR_MODULE, &shim_path);\n'
     '  library_ = base::ScopedNativeLibrary(shim_path.Append("libzandex-cdm.so"));\n'
     '#else\n'
     '  library_ = base::ScopedNativeLibrary(cdm_path);\n'
     '#endif\n'),
    ('media/cdm/cdm_module.cc',
     '  initialize_cdm_module_func_ = reinterpret_cast<InitializeCdmModuleFunc>(\n'
     '      library_.GetFunctionPointer(MAKE_STRING(INITIALIZE_CDM_MODULE)));\n'
     '  deinitialize_cdm_module_func_ = reinterpret_cast<DeinitializeCdmModuleFunc>(\n'
     '      library_.GetFunctionPointer("DeinitializeCdmModule"));\n'
     '  create_cdm_func_ = reinterpret_cast<CreateCdmFunc>(\n'
     '      library_.GetFunctionPointer("CreateCdmInstance"));\n'
     '  get_cdm_version_func_ = reinterpret_cast<GetCdmVersionFunc>(\n'
     '      library_.GetFunctionPointer("GetCdmVersion"));\n',
     '#if defined(__INSTANTOS__)\n'
     '  {\n'
     '    // zandex_cdm.h\n'
     '    struct ZandexCdm {\n'
     '      void* initialize_cdm_module;\n'
     '      void* deinitialize_cdm_module;\n'
     '      void* create_cdm_instance;\n'
     '      void* get_cdm_version;\n'
     '      void* verify_cdm_host;\n'
     '      uintptr_t base;\n'
     '    } z = {};\n'
     '    using ZandexCdmLoad = int (*)(const char*, ZandexCdm*, char*, size_t);\n'
     '    auto load = reinterpret_cast<ZandexCdmLoad>(\n'
     '        library_.GetFunctionPointer("zandex_cdm_load"));\n'
     '    char err[256] = {};\n'
     '    if (load && load(cdm_path.value().c_str(), &z, err, sizeof(err)) == 0) {\n'
     '      initialize_cdm_module_func_ =\n'
     '          reinterpret_cast<InitializeCdmModuleFunc>(z.initialize_cdm_module);\n'
     '      deinitialize_cdm_module_func_ =\n'
     '          reinterpret_cast<DeinitializeCdmModuleFunc>(z.deinitialize_cdm_module);\n'
     '      create_cdm_func_ = reinterpret_cast<CreateCdmFunc>(z.create_cdm_instance);\n'
     '      get_cdm_version_func_ = reinterpret_cast<GetCdmVersionFunc>(z.get_cdm_version);\n'
     '    } else {\n'
     '      LOG(ERROR) << "libzandex-cdm.so could not load " << cdm_path.value()\n'
     '                 << ": " << (load ? err : "no zandex_cdm_load");\n'
     '    }\n'
     '  }\n'
     '#else\n'
     '  initialize_cdm_module_func_ = reinterpret_cast<InitializeCdmModuleFunc>(\n'
     '      library_.GetFunctionPointer(MAKE_STRING(INITIALIZE_CDM_MODULE)));\n'
     '  deinitialize_cdm_module_func_ = reinterpret_cast<DeinitializeCdmModuleFunc>(\n'
     '      library_.GetFunctionPointer("DeinitializeCdmModule"));\n'
     '  create_cdm_func_ = reinterpret_cast<CreateCdmFunc>(\n'
     '      library_.GetFunctionPointer("CreateCdmInstance"));\n'
     '  get_cdm_version_func_ = reinterpret_cast<GetCdmVersionFunc>(\n'
     '      library_.GetFunctionPointer("GetCdmVersion"));\n'
     '#endif\n'),
]

def main():
    root = sys.argv[1]
    bad = 0
    for path, old, new in EDITS:
        p = os.path.join(root, path)
        s = open(p, encoding='utf-8').read()
        if new in s:
            continue
        if s.count(old) != 1:
            print('patch-chromium: %s: text not found (or not unique)' % path, file=sys.stderr)
            bad = 1
            continue
        replace_file(p, s.replace(old, new))
        print('patch-chromium:', path)
    # The tree is shared with Electron (tools/electron-port), whose BoringSSL
    # patches make bcm call RIPEMD-160, which only Electron's build compiles:
    # Chromium's links then failed (RIPEMD160_Init undefined). Only once
    # Electron's patches are in.
    p = os.path.join(root, 'third_party/boringssl/BUILD.gn')
    s = open(p, encoding='utf-8').read()
    anchor = 'if (is_electron_build) {\n  # Needed to build a nodejs-compatible boringssl.'
    extra = ('if (!is_electron_build) {\n'
             '  # InstantOS: Electron\'s patches in the shared tree need it.\n'
             '  all_sources += [ "decrepit/ripemd/internal.h", "decrepit/ripemd/ripemd.cc" ]\n'
             '}\n\n')
    if anchor in s and extra not in s:
        replace_file(p, s.replace(anchor, extra + anchor))
        print('patch-chromium:', 'third_party/boringssl/BUILD.gn')
    sys.exit(bad)

main()
