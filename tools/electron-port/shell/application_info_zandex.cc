// Zandex: the app's name and version without GIO's .desktop lookup.
#include "shell/common/application_info.h"

#include <string>

#include "base/logging.h"
#include "electron/electron_version.h"

namespace electron {

std::string GetApplicationName() {
  std::string ret = OverriddenApplicationName();
  if (ret.empty())
    ret = ELECTRON_PRODUCT_NAME;
  return ret;
}

std::string GetApplicationVersion() {
  std::string ret;
  if (GetApplicationName() == ELECTRON_PRODUCT_NAME)
    ret = ELECTRON_VERSION_STRING;
  if (ret.empty())
    ret = OverriddenApplicationVersion();
  if (ret.empty()) {
    LOG(WARNING) << "No version found. Was app.setVersion() called?";
    ret = "0.0";
  }
  return ret;
}

}  // namespace electron
