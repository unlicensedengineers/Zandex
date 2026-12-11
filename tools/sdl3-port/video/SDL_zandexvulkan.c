/*
 * Vulkan for the Zandex SDL3 video driver: a window's surface is a
 * VK_INSTANTOS_surface on its compositor window, made through the system's
 * Vulkan loader (libvulkan.so.1, which knows the extension:
 * tools/vulkan-loader-port/patch-loader.py) and presented by the driver's WSI
 * (Mesa's anv: tools/mesa-port/wsi_common_instantos.c).
 *
 * zlib license, as SDL.
 */
#include "SDL_internal.h"

#if defined(SDL_VIDEO_VULKAN) && defined(__INSTANTOS__)

#include "../SDL_vulkan_internal.h"
#include "../SDL_sysvideo.h"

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

bool ZX_Vulkan_LoadLibrary(SDL_VideoDevice *_this, const char *path)
{
    VkExtensionProperties *extensions;
    Uint32 count = 0, i;
    bool surface = false, ours = false;
    PFN_vkGetInstanceProcAddr gipa;

    if (_this->vulkan_config.loader_handle) {
        return SDL_SetError("Vulkan already loaded");
    }
    if (!path) {
        path = SDL_GetHint(SDL_HINT_VULKAN_LIBRARY);
    }
    if (!path) {
        path = "libvulkan.so.1";
    }
    _this->vulkan_config.loader_handle = SDL_LoadObject(path);
    if (!_this->vulkan_config.loader_handle) {
        return false;
    }
    SDL_strlcpy(_this->vulkan_config.loader_path, path, SDL_arraysize(_this->vulkan_config.loader_path));
    gipa = (PFN_vkGetInstanceProcAddr)SDL_LoadFunction(_this->vulkan_config.loader_handle, "vkGetInstanceProcAddr");
    if (!gipa) {
        goto fail;
    }
    _this->vulkan_config.vkGetInstanceProcAddr = (SDL_FunctionPointer)gipa;
    _this->vulkan_config.vkEnumerateInstanceExtensionProperties =
        (SDL_FunctionPointer)gipa(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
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
            surface = true;
        } else if (SDL_strcmp(VK_INSTANTOS_SURFACE_EXTENSION_NAME, extensions[i].extensionName) == 0) {
            ours = true;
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
    return true;

fail:
    SDL_UnloadObject(_this->vulkan_config.loader_handle);
    _this->vulkan_config.loader_handle = NULL;
    return false;
}

void ZX_Vulkan_UnloadLibrary(SDL_VideoDevice *_this)
{
    if (_this->vulkan_config.loader_handle) {
        SDL_UnloadObject(_this->vulkan_config.loader_handle);
        _this->vulkan_config.loader_handle = NULL;
    }
}

char const * const *ZX_Vulkan_GetInstanceExtensions(SDL_VideoDevice *_this, Uint32 *count)
{
    static const char *const extensions[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_INSTANTOS_SURFACE_EXTENSION_NAME,
    };
    if (count) {
        *count = SDL_arraysize(extensions);
    }
    return extensions;
}

bool ZX_Vulkan_CreateSurface(SDL_VideoDevice *_this, SDL_Window *window, VkInstance instance,
                             const struct VkAllocationCallbacks *allocator, VkSurfaceKHR *surface)
{
    PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)_this->vulkan_config.vkGetInstanceProcAddr;
    PFN_vkCreateInstantOSSurfaceINSTANTOS create;
    VkInstantOSSurfaceCreateInfoINSTANTOS info;
    VkResult result;

    *surface = VK_NULL_HANDLE;
    if (!_this->vulkan_config.loader_handle) {
        return SDL_SetError("Vulkan is not loaded");
    }
    if (!window->internal) {
        return SDL_SetError("zandex: the window has no compositor window");
    }
    create = (PFN_vkCreateInstantOSSurfaceINSTANTOS)gipa(instance, "vkCreateInstantOSSurfaceINSTANTOS");
    if (!create) {
        return SDL_SetError(VK_INSTANTOS_SURFACE_EXTENSION_NAME " extension is not enabled in the Vulkan instance.");
    }
    SDL_zero(info);
    info.sType = VK_STRUCTURE_TYPE_INSTANTOS_SURFACE_CREATE_INFO_INSTANTOS;
    info.window = (uint64_t)ZX_WindowHandle(window);
    result = create(instance, &info, allocator, surface);
    if (result != VK_SUCCESS) {
        return SDL_SetError("vkCreateInstantOSSurfaceINSTANTOS failed: %s", SDL_Vulkan_GetResultString(result));
    }
    return true;
}

void ZX_Vulkan_DestroySurface(SDL_VideoDevice *_this, VkInstance instance, VkSurfaceKHR surface,
                              const struct VkAllocationCallbacks *allocator)
{
    if (_this->vulkan_config.loader_handle) {
        SDL_Vulkan_DestroySurface_Internal(_this->vulkan_config.vkGetInstanceProcAddr, instance, surface, allocator);
    }
}

#endif /* SDL_VIDEO_VULKAN && __INSTANTOS__ */
