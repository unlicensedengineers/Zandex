// Zandex: no logind to tell of suspend and shutdown.
#include "shell/browser/lib/power_observer_linux.h"

#include "base/functional/callback.h"

namespace electron {

PowerObserverLinux::PowerObserverLinux(
    base::PowerSuspendObserver* suspend_observer)
    : suspend_observer_(suspend_observer) {}

PowerObserverLinux::~PowerObserverLinux() = default;

void PowerObserverLinux::SetShutdownHandler(
    base::RepeatingCallback<bool()> handler) {
  should_shutdown_ = std::move(handler);
}

}  // namespace electron
