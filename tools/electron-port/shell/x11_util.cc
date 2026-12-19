// Zandex: neither X11 nor Wayland.
#include "shell/browser/linux/x11_util.h"

namespace x11_util {

bool IsX11() {
  return false;
}

bool IsWayland() {
  return false;
}

}  // namespace x11_util
