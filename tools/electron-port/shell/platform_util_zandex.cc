// Zandex: shell integration without xdg-open or D-Bus. Folders and files open
// in Files (/Apps/Files/files.app PATH shows a folder, or a file's folder with
// it selected), web links in the installed browser.
#include <string>
#include <vector>

#include "base/environment.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/process/kill.h"
#include "base/process/launch.h"
#include "shell/common/platform_util.h"
#include "shell/common/platform_util_internal.h"
#include "url/gurl.h"

namespace {

bool Launch(const std::vector<std::string>& argv) {
  if (argv.empty() || !base::PathExists(base::FilePath(argv[0])))
    return false;
  base::LaunchOptions options;
  base::Process process = base::LaunchProcess(argv, options);
  if (!process.IsValid())
    return false;
  base::EnsureProcessGetsReaped(std::move(process));
  return true;
}

bool OpenInFiles(const base::FilePath& path) {
  return Launch({"/Apps/Files/files.app", path.value()});
}

bool OpenWebLink(const std::string& url) {
  for (const char* browser :
       {"/Apps/Chromium/stuff/bin/chromium", "/Apps/Ladybird/ladybird.app",
        "/Apps/NetSurf/netsurf.app"}) {
    if (Launch({browser, url}))
      return true;
  }
  return false;
}

}  // namespace

namespace platform_util {

void OpenFolder(const base::FilePath& full_path) {
  OpenInFiles(full_path);
}

void ShowItemInFolder(const base::FilePath& full_path) {
  OpenInFiles(full_path);
}

void OpenPath(const base::FilePath& full_path, OpenCallback callback) {
  std::move(callback).Run(OpenInFiles(full_path) ? "" : "Failed to open path");
}

void OpenExternal(const GURL& url,
                  const OpenExternalOptions& options,
                  OpenCallback callback) {
  bool ok = false;
  if (url.SchemeIsFile())
    ok = OpenInFiles(base::FilePath(url.path()));
  else if (url.SchemeIsHTTPOrHTTPS())
    ok = OpenWebLink(url.spec());
  std::move(callback).Run(ok ? "" : "Failed to open: " + url.spec());
}

namespace internal {

bool PlatformTrashItem(const base::FilePath& full_path, std::string* error) {
  *error = "Zandex has no trash yet";
  return false;
}

}  // namespace internal

void Beep() {}

std::optional<std::string> GetDesktopName() {
  return base::Environment::Create()->GetVar("CHROME_DESKTOP");
}

std::optional<std::string> GetXdgAppId() {
  auto name = GetDesktopName();
  if (!name)
    return {};
  if (std::string_view suffix = ".desktop"; name->ends_with(suffix))
    name->resize(std::size(*name) - std::size(suffix));
  return *name;
}

}  // namespace platform_util
