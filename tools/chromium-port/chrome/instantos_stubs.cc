// What desktop Linux's chrome gets from D-Bus (use_dbus = false on InstantOS):
// opening files and folders (the Files app instead of xdg-open), the
// system notification bridge (none: Chrome's own notification popups), and
// the Bluetooth stacks (none). build.sh copies this into chrome/browser,
// patch-chromium.py adds it to the browser target when use_dbus is off.

#include <memory>

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/process/launch.h"
#include "chrome/browser/notifications/notification_platform_bridge.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/platform_util_internal.h"
#include "url/gurl.h"

namespace {

// /Apps/Files/files.app PATH opens a folder, or a file's folder with the file
// selected.
void OpenInFiles(const base::FilePath& path) {
  base::CommandLine command(base::FilePath("/Apps/Files/files.app"));
  command.AppendArgPath(path);
  base::LaunchOptions options;
  base::LaunchProcess(command, options);
}

}  // namespace

namespace platform_util {

namespace internal {

void PlatformOpenVerifiedItem(const base::FilePath& path, OpenItemType type) {
  OpenInFiles(path);
}

}  // namespace internal

void ShowItemInFolder(Profile* profile, const base::FilePath& full_path) {
  OpenInFiles(full_path);
}

void OpenExternal(const GURL& url) {
  // No handlers for mailto: and other schemes yet.
}

}  // namespace platform_util

// static
std::unique_ptr<NotificationPlatformBridge> NotificationPlatformBridge::Create() {
  return nullptr;
}

// static
bool NotificationPlatformBridge::CanHandleType(
    NotificationHandler::Type notification_type) {
  return false;
}

// Bluetooth: chrome_browser_main_linux.cc shuts BlueZ's D-Bus manager down and
// the metrics ask which stack is in use; there is neither. Declared here as
// the real headers are (their own include D-Bus's).
namespace bluez {
class BluezDBusManager {
 public:
  static void Shutdown();
};
void BluezDBusManager::Shutdown() {}
}  // namespace bluez

namespace floss::features {
bool IsFlossEnabled() {
  return false;
}
}  // namespace floss::features
