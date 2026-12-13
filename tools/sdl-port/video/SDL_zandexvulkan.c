/*
 * Vulkan for the Zandex SDL2 video driver (as tools/sdl3-port's): a window's
 * surface is a VK_INSTANTOS_surface on its compositor window, made through the
 * system's Vulkan loader (libvulkan.so.1, which knows the extension:
 * tools/vulkan-loader-port/patch-loader.py) and presented by the driver's WSI
 * (Mesa's anv: tools/mesa-port/wsi_common_instantos.c).
 *
 * zlib license, as SDL.
 */
#include "../../SDL_internal.h"

#if defined(SDL_VIDEO_VULKAN) && defined(__INSTANTOS__)

#include "../SDL_vulkan_internal.h"
#include "../SDL_sysvideo.h"
#include "SDL_loadso.h"

/* SDL_zandexvideo.c: the window's compositor handle */
extern uint64_t ZX_WindowHandle(SDL_Window *window);

/* tools/mesa-port/vulkan_instantos.h (not in SDL's Khronos headers) */
#ifndef VK_INSTANTOS_surface
#define VK_INSTANTOS_surface 1
#define VK_INSTANTOS_SURFACE_EXTENSION_NAME "VK_INSTANTOS_surface"
#define VK_STRUCTURE_TYPE_INSTANTOS_SURFACE_CREATE_INFO_INSTANTOS ((VkStructureType)1000998000)
typedef VkFlags VkInstantOSSurfaceCreateFlagsINSTANTOS;
typedef struct VkInstantOSSurfaceCreateInfoINSTANTOS {
    VkStructureType sType;
    const void *pNext;
    VkInstantOSSurfaceCreateFlagsINSTANTOS flags;
    uint64_t window;
} VkInstantOSSurfaceCreateInfoINSTANTOS;
typedef VkResult (VKAPI_PTR *PFN_vkCreateInstantOSSurfaceINSTANTOS)(VkInstance instance,
    const VkInstantOSSurfaceCreateInfoINSTANTOS *pCreateInfo, const VkAllocationCallbacks *pAllocator,
    VkSurfaceKHR *pSurface);
#endif

int ZX_Vulkan_LoadLibrary(_THIS, const char *path)
{
    VkExtensionProperties *extensions;
    Uint32 count = 0, i;
    SDL_bool surface = SDL_FALSE, ours = SDL_FALSE;
    PFN_vkGetInstanceProcAddr gipa;

    if (_this->vulkan_config.loader_handle) {
        return SDL_SetError("Vulkan already loaded");
    }
    if (!path) {
        path = SDL_getenv("SDL_VULKAN_LIBRARY");
    }
    if (!path) {
        path = "libvulkan.so.1";
    }
    _this->vulkan_config.loader_handle = SDL_LoadObject(path);
    if (!_this->vulkan_config.loader_handle) {
        return -1;
    }
    SDL_strlcpy(_this->vulkan_config.loader_path, path, SDL_arraysize(_this->vulkan_config.loader_path));
    gipa = (PFN_vkGetInstanceProcAddr)SDL_LoadFunction(_this->vulkan_config.loader_handle, "vkGetInstanceProcAddr");
    if (!gipa) {
        goto fail;
    }
    _this->vulkan_config.vkGetInstanceProcAddr = (void *)gipa;
    _this->vulkan_config.vkEnumerateInstanceExtensionProperties =
        (void *)gipa(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
    if (!_this->vulkan_config.vkEnumerateInstanceExtensionProperties) {
        goto fail;
    }
    extensions = SDL_Vulkan_CreateInstanceExtensionsList(
        (PFN_vkEnumerateInstanceExtensionProperties)_this->vulkan_config.vkEnumerateInstanceExtensionProperties, &count);
    if (!extensions) {
        goto fail;
    }
    for (i = 0; i < count; i++) {
        if (SDL_strcmp(VK_KHR_SURFACE_EXTENSION_NAME, extensions[i].extensionName) == 0) {
            surface = SDL_TRUE;
        } else if (SDL_strcmp(VK_INSTANTOS_SURFACE_EXTENSION_NAME, extensions[i].extensionName) == 0) {
            ours = SDL_TRUE;
        }
    }
    SDL_free(extensions);
    if (!surface) {
        SDL_SetError("Installed Vulkan doesn't implement the " VK_KHR_SURFACE_EXTENSION_NAME " extension");
        goto fail;
    }
    if (!ours) {
        /* No driver offers it (no Vulkan GPU, as in QEMU). */
        SDL_SetError("Installed Vulkan doesn't implement the " VK_INSTANTOS_SURFACE_EXTENSION_NAME " extension");
        goto fail;
    }
    return 0;

fail:
    SDL_UnloadObject(_this->vulkan_config.loader_handle);
    _this->vulkan_config.loader_handle = NULL;
    return -1;
}

void ZX_Vulkan_UnloadLibrary(_THIS)
{
    if (_this->vulkan_config.loader_handle) {
        SDL_UnloadObject(_this->vulkan_config.loader_handle);
        _this->vulkan_config.loader_handle = NULL;
    }
}

SDL_bool ZX_Vulkan_GetInstanceExtensions(_THIS, SDL_Window *window, unsigned *count, const char **names)
{
    static const char *const extensions[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_INSTANTOS_SURFACE_EXTENSION_NAME,
    };
    if (!_this->vulkan_config.loader_handle) {
        SDL_SetError("Vulkan is not loaded");
        return SDL_FALSE;
    }
    return SDL_Vulkan_GetInstanceExtensions_Helper(count, names, SDL_arraysize(extensions), extensions);
}

SDL_bool ZX_Vulkan_CreateSurface(_THIS, SDL_Window *window, VkInstance instance, VkSurfaceKHR *surface)
{
    PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)_this->vulkan_config.vkGetInstanceProcAddr;
    PFN_vkCreateInstantOSSurfaceINSTANTOS create;
    VkInstantOSSurfaceCreateInfoINSTANTOS info;
    VkResult result;

    *surface = VK_NULL_HANDLE;
    if (!_this->vulkan_config.loader_handle) {
        SDL_SetError("Vulkan is not loaded");
        return SDL_FALSE;
    }
    if (!ZX_WindowHandle(window)) {
        SDL_SetError("zandex: the window has no compositor window");
        return SDL_FALSE;
    }
    create = (PFN_vkCreateInstantOSSurfaceINSTANTOS)gipa(instance, "vkCreateInstantOSSurfaceINSTANTOS");
    if (!create) {
        SDL_SetError(VK_INSTANTOS_SURFACE_EXTENSION_NAME " extension is not enabled in the Vulkan instance.");
        return SDL_FALSE;
    }
    SDL_zero(info);
    info.sType = VK_STRUCTURE_TYPE_INSTANTOS_SURFACE_CREATE_INFO_INSTANTOS;
    info.window = ZX_WindowHandle(window);
    result = create(instance, &info, NULL, surface);
    if (result != VK_SUCCESS) {
        SDL_SetError("vkCreateInstantOSSurfaceINSTANTOS failed: %s", SDL_Vulkan_GetResultString(result));
        return SDL_FALSE;
    }
    return SDL_TRUE;
}

#endif /* SDL_VIDEO_VULKAN && __INSTANTOS__ */
