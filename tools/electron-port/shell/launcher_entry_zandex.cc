// Zandex: no Unity launcher API; badge counts and progress are not shown yet.
#include "shell/browser/linux/launcher_entry.h"

namespace electron::launcher_entry {

bool SetBadgeCount(int64_t count) {
  return false;
}

bool SetProgress(double progress) {
  return false;
}

}  // namespace electron::launcher_entry
