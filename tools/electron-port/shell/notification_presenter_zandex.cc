// Zandex: no notification service yet; the Notification API reports itself
// unsupported (the browser client handles a null presenter).
#include <memory>

#include "shell/browser/notifications/notification_presenter.h"

namespace electron {

// static
std::unique_ptr<NotificationPresenter> NotificationPresenter::Create() {
  return nullptr;
}

}  // namespace electron
