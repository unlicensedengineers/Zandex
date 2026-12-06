// The InstantOS Ozone platform (see BUILD.gn).

#ifndef UI_OZONE_PLATFORM_INSTANTOS_OZONE_PLATFORM_INSTANTOS_H_
#define UI_OZONE_PLATFORM_INSTANTOS_OZONE_PLATFORM_INSTANTOS_H_

namespace gfx {
class ClientNativePixmapFactory;
}

namespace ui {

class OzonePlatform;

// Constructors the generated platform list calls.
OzonePlatform* CreateOzonePlatformInstantos();
gfx::ClientNativePixmapFactory* CreateClientNativePixmapFactoryInstantos();

}  // namespace ui

#endif  // UI_OZONE_PLATFORM_INSTANTOS_OZONE_PLATFORM_INSTANTOS_H_
