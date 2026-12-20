#!/usr/bin/env python3
"""Electron's source changes for Zandex, applied after Electron's own patches
(tools/electron-port/build.sh runs it). Electron's Linux build assumes GTK,
D-Bus, libnotify and X11; Zandex has none of them, so with use_gtk = false
(the Chromium port's argument) those parts are left out, ELECTRON_ZANDEX is
defined, and the files in tools/electron-port/shell (copied to
electron/shell/zandex) stand in for them. Each edit is checked: it either
applies or is already there."""
import os, re, shutil, sys

def replace_file(path, text):
    """Writes a new file over path (never into it: src-chrome is a hard-linked
    copy of src, and a write in place would change both)."""
    tmp = path + ".zandex-new"
    with open(tmp, "w", encoding="utf-8") as f:
        f.write(text)
    st = os.stat(path) if os.path.exists(path) else None
    if st: os.chmod(tmp, st.st_mode & 0o7777)
    os.replace(tmp, path)

SRC = sys.argv[1]
E = os.path.join(SRC, "electron")
here = os.path.dirname(os.path.abspath(__file__))
failed = []

def edit(rel, old, new, count=1):
    p = os.path.join(E, rel)
    s = open(p).read()
    if new in s:
        return
    if s.count(old) != count:
        failed.append(f"{rel}: {old[:60]!r} found {s.count(old)} times")
        return
    replace_file(p, s.replace(old, new))

# --- BUILD.gn -------------------------------------------------------------
edit("BUILD.gn", """if (is_linux) {
  import("//build/config/linux/pkg_config.gni")""", """if (is_linux) {
  import("//build/config/linux/gtk/gtk.gni")
}

if (is_linux && use_gtk) {
  import("//build/config/linux/pkg_config.gni")""")
edit("BUILD.gn", """    logging_include = "ui/gtk/log_noop.h"
  }
}""", """    logging_include = "ui/gtk/log_noop.h"
  }
}
if (is_linux && !use_gtk) {
  import("//electron/build/linux/strip_binary.gni")
}""")

ZANDEX_LIB = """  if (is_linux && !use_gtk) {
    # Zandex: no GTK, D-Bus, libnotify or X11 (tools/electron-port).
    defines += [ "ELECTRON_ZANDEX" ]
    deps += [
      "//components/crash/content/browser",
      "//components/os_crypt/async/browser:posix_key_provider",
      "//third_party/crashpad/crashpad/client",
      "//ui/base/ime/linux",
      "//ui/linux:display_server_utils",
      "//ui/wm",
    ]
    sources -= [
      "shell/browser/lib/power_observer_linux.cc",
      "shell/browser/lib/power_observer_linux.h",
      "shell/browser/linux/launcher_entry.cc",
      "shell/browser/notifications/linux/libnotify_notification.cc",
      "shell/browser/notifications/linux/libnotify_notification.h",
      "shell/browser/notifications/linux/notification_presenter_linux.cc",
      "shell/browser/notifications/linux/notification_presenter_linux.h",
      "shell/browser/ui/file_dialog_linux.cc",
      "shell/browser/ui/gtk/gtk_symbolic_icon_provider.cc",
      "shell/browser/ui/gtk/gtk_symbolic_icon_provider.h",
      "shell/browser/ui/gtk/menu_gtk.cc",
      "shell/browser/ui/gtk/menu_gtk.h",
      "shell/browser/ui/gtk/menu_util.cc",
      "shell/browser/ui/gtk/menu_util.h",
      "shell/browser/ui/message_box_gtk.cc",
      "shell/browser/ui/status_icon_gtk.cc",
      "shell/browser/ui/status_icon_gtk.h",
      "shell/browser/ui/tray_icon_linux.cc",
      "shell/browser/ui/tray_icon_linux.h",
      "shell/browser/browser_linux.cc",
      "shell/common/application_info_linux.cc",
      "shell/common/language_util_linux.cc",
      "shell/common/platform_util_linux.cc",
    ]
    sources += [
      "shell/zandex/application_info_zandex.cc",
      "shell/zandex/browser_zandex.cc",
      "shell/zandex/file_dialog_zandex.cc",
      "shell/zandex/language_util_zandex.cc",
      "shell/zandex/launcher_entry_zandex.cc",
      "shell/zandex/message_box_zandex.cc",
      "shell/zandex/notification_presenter_zandex.cc",
      "shell/zandex/platform_util_zandex.cc",
      "shell/zandex/power_observer_zandex.cc",
      "shell/zandex/tray_icon_zandex.cc",
      "shell/zandex/x11_util.cc",
    ]
  }
  if (is_linux && use_gtk) {
    libs = [ "xshmfence" ]"""
edit("BUILD.gn", """  if (is_linux) {
    libs = [ "xshmfence" ]""", ZANDEX_LIB)

# --- chromium_src/BUILD.gn: the D-Bus tray icon only with D-Bus ------------
edit("chromium_src/BUILD.gn", """      "//chrome/browser/ui/views/status_icons/concat_menu_model.cc",
      "//chrome/browser/ui/views/status_icons/concat_menu_model.h",
      "//chrome/browser/ui/views/status_icons/status_icon_linux_dbus.cc",
      "//chrome/browser/ui/views/status_icons/status_icon_linux_dbus.h",
    ]
    public_deps += [
      "//components/dbus",
      "//components/dbus/menu",
      "//ui/linux:portal_settings",
    ]""", """      "//chrome/browser/ui/views/status_icons/concat_menu_model.cc",
      "//chrome/browser/ui/views/status_icons/concat_menu_model.h",
    ]
    if (use_dbus) {
      sources += [
        "//chrome/browser/ui/views/status_icons/status_icon_linux_dbus.cc",
        "//chrome/browser/ui/views/status_icons/status_icon_linux_dbus.h",
      ]
      public_deps += [
        "//components/dbus",
        "//components/dbus/menu",
        "//ui/linux:portal_settings",
      ]
    }""")

# --- headers whose D-Bus parts Zandex leaves out --------------------------
edit("shell/browser/lib/power_observer_linux.h", """#include "base/power_monitor/power_observer.h"
#include "dbus/bus.h"
#include "dbus/message.h"
#include "dbus/object_proxy.h"
""", """#include "base/files/scoped_file.h"
#include "base/functional/callback.h"
#include "base/power_monitor/power_observer.h"
#if !defined(ELECTRON_ZANDEX)
#include "dbus/bus.h"
#include "dbus/message.h"
#include "dbus/object_proxy.h"
#endif
""")
edit("shell/browser/lib/power_observer_linux.h", """ private:
  void BlockSleep();""", """ private:
#if !defined(ELECTRON_ZANDEX)
  void BlockSleep();""")
edit("shell/browser/lib/power_observer_linux.h", """                         bool success);

  base::RepeatingCallback<bool()> should_shutdown_;""", """                         bool success);
#endif

  base::RepeatingCallback<bool()> should_shutdown_;""")
edit("shell/browser/lib/power_observer_linux.h", """  scoped_refptr<dbus::ObjectProxy> logind_;
  std::string lock_owner_name_;
  base::ScopedFD sleep_lock_;
  base::ScopedFD shutdown_lock_;""", """#if !defined(ELECTRON_ZANDEX)
  scoped_refptr<dbus::ObjectProxy> logind_;
  std::string lock_owner_name_;
  base::ScopedFD sleep_lock_;
  base::ScopedFD shutdown_lock_;
#endif""")

# --- sources: glibc-only headers, X11 code under the wrong condition --------
edit("shell/browser/ui/file_dialog.h", """#if BUILDFLAG(IS_LINUX)
#include <bits/stdint-uintn.h>
#endif""", """#include <cstdint>""")
edit("shell/browser/api/electron_api_desktop_capturer.cc", """namespace {
#if BUILDFLAG(IS_LINUX)""", """namespace {
#if BUILDFLAG(SUPPORTS_OZONE_X11)""")

# --- electron_browser_main_parts.cc: no D-Bus, BlueZ or GTK theme -----------
MP = "shell/browser/electron_browser_main_parts.cc"
edit(MP, """#include "components/dbus/thread_linux/dbus_thread_linux.h"
#include "device/bluetooth/bluetooth_adapter_factory.h"
#include "device/bluetooth/dbus/bluez_dbus_manager.h"
#include "device/bluetooth/dbus/dbus_bluez_manager_wrapper_linux.h"
#include "electron/electron_gtk_stubs.h"
#include "ui/base/cursor/cursor_factory.h"
#include "ui/base/ime/linux/linux_input_method_context_factory.h"
#include "ui/gtk/gtk_compat.h"  // nogncheck
#include "ui/gtk/gtk_util.h"    // nogncheck
#include "ui/linux/linux_ui.h"
#include "ui/linux/linux_ui_factory.h"
#include "ui/linux/linux_ui_getter.h"
#include "ui/linux/portal_settings_linux.h"
""", """#if !defined(ELECTRON_ZANDEX)
#include "components/dbus/thread_linux/dbus_thread_linux.h"
#include "device/bluetooth/bluetooth_adapter_factory.h"
#include "device/bluetooth/dbus/bluez_dbus_manager.h"
#include "device/bluetooth/dbus/dbus_bluez_manager_wrapper_linux.h"
#include "electron/electron_gtk_stubs.h"
#include "ui/gtk/gtk_compat.h"  // nogncheck
#include "ui/gtk/gtk_util.h"    // nogncheck
#include "ui/linux/linux_ui_factory.h"
#include "ui/linux/portal_settings_linux.h"
#else
// The header keeps a unique_ptr to it (always null without D-Bus).
namespace ui {
class PortalSettingsLinux {};
}  // namespace ui
#endif
#include "ui/base/cursor/cursor_factory.h"
#include "ui/base/ime/linux/linux_input_method_context_factory.h"
#include "ui/linux/linux_ui.h"
#include "ui/linux/linux_ui_getter.h"
""")
edit(MP, """  ui::LinuxUiTheme* GetForProfile(Profile* profile) override {
    return ui::GetLinuxUiTheme(ui::SystemTheme::kGtk);
  }""", """  ui::LinuxUiTheme* GetForProfile(Profile* profile) override {
#if defined(ELECTRON_ZANDEX)
    return nullptr;
#else
    return ui::GetLinuxUiTheme(ui::SystemTheme::kGtk);
#endif
  }""")
edit(MP, """#if BUILDFLAG(IS_LINUX)
  device::BluetoothAdapterFactory::Shutdown();
  bluez::DBusBluezManagerWrapperLinux::Shutdown();
#endif""", """#if BUILDFLAG(IS_LINUX) && !defined(ELECTRON_ZANDEX)
  device::BluetoothAdapterFactory::Shutdown();
  bluez::DBusBluezManagerWrapperLinux::Shutdown();
#endif""")
edit(MP, """#if BUILDFLAG(IS_LINUX)
  auto* linux_ui = ui::GetDefaultLinuxUi();""", """#if BUILDFLAG(IS_LINUX) && !defined(ELECTRON_ZANDEX)
  auto* linux_ui = ui::GetDefaultLinuxUi();""")
edit(MP, """  dbus_thread_linux::Initialize(base::BindRepeating(&ExitOnSessionLoss));

  if (!bluez::BluezDBusManager::IsInitialized())
    bluez::DBusBluezManagerWrapperLinux::Initialize();
#endif""", """#if !defined(ELECTRON_ZANDEX)
  dbus_thread_linux::Initialize(base::BindRepeating(&ExitOnSessionLoss));

  if (!bluez::BluezDBusManager::IsInitialized())
    bluez::DBusBluezManagerWrapperLinux::Initialize();
#endif
#endif""")

# --- browser_process_impl.cc: keys from the POSIX provider alone -------------
BP = "shell/browser/browser_process_impl.cc"
edit(BP, """#include "components/os_crypt/async/browser/freedesktop_secret_key_provider.h"
#include "components/os_crypt/async/browser/secret_portal_key_provider.h"
""", """#if !defined(ELECTRON_ZANDEX)
#include "components/os_crypt/async/browser/freedesktop_secret_key_provider.h"
#include "components/os_crypt/async/browser/secret_portal_key_provider.h"
#endif
""")
edit(BP, """#if BUILDFLAG(IS_LINUX)
  os_crypt_async::SecretPortalKeyProvider::RegisterLocalPrefs(""", """#if BUILDFLAG(IS_LINUX) && !defined(ELECTRON_ZANDEX)
  os_crypt_async::SecretPortalKeyProvider::RegisterLocalPrefs(""")
edit(BP, """  selected_linux_storage_backend_ = SelectLinuxStorageBackend(password_store);

  if (password_store != "basic" &&""", """  selected_linux_storage_backend_ = SelectLinuxStorageBackend(password_store);
#if defined(ELECTRON_ZANDEX)
  selected_linux_storage_backend_ = "basic_text";
#else

  if (password_store != "basic" &&""")
edit(BP, """          password_store, electron::GetApplicationName(), freedesktop_config,
          nullptr));
#endif  // BUILDFLAG(IS_LINUX)""", """          password_store, electron::GetApplicationName(), freedesktop_config,
          nullptr));
#endif  // ELECTRON_ZANDEX
#endif  // BUILDFLAG(IS_LINUX)""")

# --- offscreen rendering: viz declares this only with X11 --------------------
edit("shell/browser/osr/osr_host_display_client.h", """#if BUILDFLAG(IS_LINUX) && !BUILDFLAG(IS_CHROMEOS)
  void DidCompleteSwapWithNewSize""", """#if BUILDFLAG(IS_LINUX) && BUILDFLAG(SUPPORTS_OZONE_X11)
  void DidCompleteSwapWithNewSize""")
edit("shell/browser/osr/osr_host_display_client.cc", """#if BUILDFLAG(IS_LINUX) && !BUILDFLAG(IS_CHROMEOS)
void OffScreenHostDisplayClient::DidCompleteSwapWithNewSize""", """#if BUILDFLAG(IS_LINUX) && BUILDFLAG(SUPPORTS_OZONE_X11)
void OffScreenHostDisplayClient::DidCompleteSwapWithNewSize""")

# --- more Linux code that needs GTK or X11 -----------------------------------
edit("shell/browser/relauncher_linux.cc", "#include <sys/signalfd.h>\n",
     "// <sys/signalfd.h> unused (Zandex's libc has none)\n")
edit("shell/browser/printing/printing_utils.cc", """#if BUILDFLAG(IS_LINUX)
#include <gtk/gtk.h>
#endif""", """#if BUILDFLAG(IS_LINUX) && !defined(ELECTRON_ZANDEX)
#include <gtk/gtk.h>
#endif""")
edit("shell/browser/printing/printing_utils.cc", """#else
  GtkPrintSettings* print_settings = gtk_print_settings_new();""", """#elif defined(ELECTRON_ZANDEX)
  return gfx::Size(printing::kDefaultPdfDpi, printing::kDefaultPdfDpi);
#else
  GtkPrintSettings* print_settings = gtk_print_settings_new();""")
MB = "shell/browser/ui/views/menu_bar.cc"
edit(MB, """#if BUILDFLAG(IS_LINUX)
#include "shell/browser/ui/gtk_util.h"
#include "ui/gtk/gtk_util.h"  // nogncheck
#endif""", """#if BUILDFLAG(IS_LINUX) && !defined(ELECTRON_ZANDEX)
#include "shell/browser/ui/gtk_util.h"
#include "ui/gtk/gtk_util.h"  // nogncheck
#endif""")
edit(MB, """#if BUILDFLAG(IS_LINUX)
    if (gtk_util::IsGtkAvailable()) {""", """#if BUILDFLAG(IS_LINUX)
#if defined(ELECTRON_ZANDEX)
    if (false) {
#else
    if (gtk_util::IsGtkAvailable()) {""")
edit(MB, """          "GtkMenuBar#menubar GtkMenuItem#menuitem:disabled GtkLabel");
    } else {""", """          "GtkMenuBar#menubar GtkMenuItem#menuitem:disabled GtkLabel");
#endif
    } else {""")
FN = "shell/browser/ui/views/freedesktop_nav_button_provider.cc"
edit(FN, """#include "shell/browser/ui/gtk/gtk_symbolic_icon_provider.h"
""", """#if !defined(ELECTRON_ZANDEX)
#include "shell/browser/ui/gtk/gtk_symbolic_icon_provider.h"
#endif
""")
edit(FN, """  SymbolicIconProvider* icon_provider = GtkSymbolicIconProvider::GetInstance();
  if (!icon_provider) {""", """#if defined(ELECTRON_ZANDEX)
  SymbolicIconProvider* icon_provider = nullptr;
#else
  SymbolicIconProvider* icon_provider = GtkSymbolicIconProvider::GetInstance();
#endif
  if (!icon_provider) {""")

# native_window_views.cc: X11 code only with X11.
NW = "shell/browser/native_window_views.cc"
edit(NW, """  if (parent)
    SetParentWindow(parent);

  if (x11_util::IsX11()) {
    // Before the window is mapped""", """  if (parent)
    SetParentWindow(parent);

#if BUILDFLAG(SUPPORTS_OZONE_X11)
  if (x11_util::IsX11()) {
    // Before the window is mapped""")
edit(NW, """      SetWindowType(static_cast<x11::Window>(GetAcceleratedWidget()),
                    window_type);
  }
#endif""", """      SetWindowType(static_cast<x11::Window>(GetAcceleratedWidget()),
                    window_type);
  }
#endif
#endif""")
edit(NW, """void NativeWindowViews::SetGTKDarkThemeEnabled(bool use_dark_theme) {
#if BUILDFLAG(IS_LINUX)""", """void NativeWindowViews::SetGTKDarkThemeEnabled(bool use_dark_theme) {
#if BUILDFLAG(SUPPORTS_OZONE_X11)""")
edit(NW, """#if BUILDFLAG(IS_LINUX)
  if (global_menu_bar_)
    global_menu_bar_->OnWindowMapped();""", """#if BUILDFLAG(SUPPORTS_OZONE_X11)
  if (global_menu_bar_)
    global_menu_bar_->OnWindowMapped();""", count=2)
edit(NW, """#if BUILDFLAG(IS_LINUX)
  if (global_menu_bar_)
    global_menu_bar_->OnWindowUnmapped();""", """#if BUILDFLAG(SUPPORTS_OZONE_X11)
  if (global_menu_bar_)
    global_menu_bar_->OnWindowUnmapped();""")
edit(NW, """#else
  if (x11_util::IsX11()) {
    if (!IsWindowValid(static_cast<x11::Window>(id.id)))""", """#elif BUILDFLAG(SUPPORTS_OZONE_X11)
  if (x11_util::IsX11()) {
    if (!IsWindowValid(static_cast<x11::Window>(id.id)))""")
edit(NW, """#else
  if (x11_util::IsX11())
    electron::MoveWindowToForeground(""", """#elif BUILDFLAG(SUPPORTS_OZONE_X11)
  if (x11_util::IsX11())
    electron::MoveWindowToForeground(""")

edit(NW, """void NativeWindowViews::SetMenu(ElectronMenuModel* menu_model) {
#if BUILDFLAG(IS_LINUX)""", """void NativeWindowViews::SetMenu(ElectronMenuModel* menu_model) {
#if BUILDFLAG(SUPPORTS_OZONE_X11)""")
# The header keeps a unique_ptr<GlobalMenuBarX11> on Linux; without X11 the
# class is empty so the pointer (always null) can be destroyed.
edit(NW, """#if BUILDFLAG(SUPPORTS_OZONE_X11)
#include "shell/browser/ui/views/global_menu_bar_x11.h\"""", """#if !BUILDFLAG(SUPPORTS_OZONE_X11)
namespace electron {
class GlobalMenuBarX11 {};
}  // namespace electron
#endif
#if BUILDFLAG(SUPPORTS_OZONE_X11)
#include "shell/browser/ui/views/global_menu_bar_x11.h\"""")

edit(NW, """    if (x11_util::IsX11()) {
      // Round-trip so the server has applied the input shape on return.
      x11::Connection::Get()->Sync();
    } else if""", """#if BUILDFLAG(SUPPORTS_OZONE_X11)
    if (x11_util::IsX11()) {
      // Round-trip so the server has applied the input shape on return.
      x11::Connection::Get()->Sync();
    } else
#endif
    if""")
edit(NW, """  NativeWindow::SetParentWindow(parent);

#if BUILDFLAG(IS_LINUX)
  if (x11_util::IsX11()) {""", """  NativeWindow::SetParentWindow(parent);

#if BUILDFLAG(SUPPORTS_OZONE_X11)
  if (x11_util::IsX11()) {""")

edit("BUILD.gn", """        "shell/app/uv_stdio_fix.h",
      ]
    }""", """        "shell/app/uv_stdio_fix.h",
      ]
      if (!use_gtk) {
        # Zandex: glibc's environment overrides do not apply to mlibc.
        sources -= [ "shell/app/environ_linux.cc" ]
      }
    }""")

# Zandex has no Linux sandbox (Chromium runs --no-sandbox), and a window's
# sandbox: true (--enable-sandbox, no Node in the page) is no OS sandbox, so
# root may run it.
edit("shell/app/electron_main_delegate.cc", """#if BUILDFLAG(IS_LINUX)
  // Check for --no-sandbox parameter when running as root.""", """#if BUILDFLAG(IS_LINUX) && !defined(ELECTRON_ZANDEX)
  // Check for --no-sandbox parameter when running as root.""")

# --- the Zandex stand-ins ------------------------------------------------
dst = os.path.join(E, "shell", "zandex")
os.makedirs(dst, exist_ok=True)
for name in os.listdir(os.path.join(here, "shell")):
    data = open(os.path.join(here, "shell", name)).read().replace("\r\n", "\n")
    target = os.path.join(dst, name)
    if not os.path.exists(target) or open(target).read() != data:
        replace_file(target, data)

# --- menu_bar.cc: a menu that closes inside RunMenu (it can on Zandex: the
# popup's window goes at once) deletes its MenuDelegate there, and the
# AddObserver after it used the freed object (Vesktop's browser process
# crashed at addr 0x40). Observe before running it; OnMenuClosed tells the
# observers before it deletes itself.
edit("shell/browser/ui/views/menu_bar.cc", """  auto* menu_delegate = new MenuDelegate(this);
  menu_delegate->RunMenu(menu_model_->GetSubmenuModelAt(id), source,
                         event.IsKeyEvent()
                             ? ui::mojom::MenuSourceType::kKeyboard
                             : ui::mojom::MenuSourceType::kMouse);
  menu_delegate->AddObserver(this);""", """  auto* menu_delegate = new MenuDelegate(this);
  menu_delegate->AddObserver(this);
  menu_delegate->RunMenu(menu_model_->GetSubmenuModelAt(id), source,
                         event.IsKeyEvent()
                             ? ui::mojom::MenuSourceType::kKeyboard
                             : ui::mojom::MenuSourceType::kMouse);""")

if failed:
    print("patch-electron.py: these edits did not apply:", *failed, sep="\n  ")
    sys.exit(1)
