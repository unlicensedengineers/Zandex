// The platform's constructors for the host's toolchain, which builds ui/ozone
// for its own programs but never runs on InstantOS.

#include "ui/ozone/platform/instantos/ozone_platform_instantos.h"

#include "ui/ozone/common/stub_client_native_pixmap_factory.h"

namespace ui {

OzonePlatform* CreateOzonePlatformInstantos() {
  return nullptr;
}

gfx::ClientNativePixmapFactory* CreateClientNativePixmapFactoryInstantos() {
  return CreateStubClientNativePixmapFactory();
}

}  // namespace ui
