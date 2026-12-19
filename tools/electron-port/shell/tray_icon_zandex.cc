// Zandex: the taskbar has no tray for apps yet; a Tray is kept but not shown.
#include <string>

#include "shell/browser/ui/tray_icon.h"

namespace electron {

namespace {

class TrayIconZandex : public TrayIcon {
 public:
  TrayIconZandex() = default;
  void SetImage(ImageType image) override {}
  void SetToolTip(const std::string& tool_tip) override {}
  void SetContextMenu(raw_ptr<ElectronMenuModel> menu_model) override {}
};

}  // namespace

// static
TrayIcon* TrayIcon::Create(std::optional<base::Uuid> guid) {
  return new TrayIconZandex;
}

}  // namespace electron
