#!/usr/bin/env python3
"""Teaches the Khronos Vulkan loader VK_INSTANTOS_surface (tools/build-vulkan-loader.sh).

The loader wraps every VkSurfaceKHR itself: an app's surface is the loader's
VkIcdSurface holding a copy of the create info, and each driver's own surface
is made from it when that driver first sees it (wsi_unwrap_icd_surface). Every
platform it knows is written out by hand in wsi.c, so ours is added the same
way, after VK_EXT_headless_surface:

  - vkCreateInstantOSSurfaceINSTANTOS (exported, and from vkGetInstanceProcAddr
    once the extension is enabled) makes the loader's surface;
  - wsi_unwrap_icd_surface makes a driver's surface with the driver's own
    vkCreateInstantOSSurfaceINSTANTOS (looked up through its
    vkGetInstanceProcAddr, since the generated dispatch tables do not know it);
  - the generated enable list gets an `instantos_surface` bit, for the
    instance and for each driver.

Layers do not see the call (it goes straight to the terminator); none exist
on Zandex. The types are the ones of tools/mesa-port/vulkan_instantos.h.

    patch-loader.py LOADER_SOURCE_DIR
"""
import sys
from pathlib import Path

ROOT = Path(sys.argv[1])
applied = []


def fix(name, rel, old, new):
    path = ROOT / rel
    text = path.read_text(encoding="utf-8")
    if new in text:
        return
    if text.count(old) != 1:
        sys.exit(f"patch-loader: {name}: expected text found {text.count(old)} times in {rel}")
    path.write_text(text.replace(old, new), encoding="utf-8")
    applied.append(name)


fix("enable-bit", "loader/generated/vk_loader_extensions.h",
    "    uint8_t ext_headless_surface;\n",
    "    uint8_t ext_headless_surface;\n    uint8_t instantos_surface;  // Zandex: VK_INSTANTOS_surface\n")

fix("enable-fill", "loader/generated/vk_loader_extensions.c",
    "        else if (0 == strcmp(extension_list[i], VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME)) { enables->ext_headless_surface = 1; }\n",
    "        else if (0 == strcmp(extension_list[i], VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME)) { enables->ext_headless_surface = 1; }\n"
    "        else if (0 == strcmp(extension_list[i], \"VK_INSTANTOS_surface\")) { enables->instantos_surface = 1; }\n")

# The loader hands programs only the instance extensions on this generated
# list (loader_add_instance_extensions keeps a driver's others to itself), so
# without it anv's VK_INSTANTOS_surface never reached SDL3.
fix("known-list", "loader/generated/vk_loader_extensions.c",
    "                                                  VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME,\n",
    "                                                  VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME,\n"
    "                                                  \"VK_INSTANTOS_surface\",  // Zandex\n")

TYPES = """
// Zandex: VK_INSTANTOS_surface (tools/mesa-port/vulkan_instantos.h), a
// compositor window as a surface. Not in the Khronos headers this loader is
// built with, so its types are here.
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
typedef VkResult(VKAPI_PTR *PFN_vkCreateInstantOSSurfaceINSTANTOS)(VkInstance instance,
                                                                    const VkInstantOSSurfaceCreateInfoINSTANTOS *pCreateInfo,
                                                                    const VkAllocationCallbacks *pAllocator,
                                                                    VkSurfaceKHR *pSurface);
#endif
// The loader's own platform tag for these surfaces (outside VkIcdWsiPlatform's
// values; drivers never see the loader's surface, only their own).
#define LOADER_WSI_PLATFORM_INSTANTOS ((VkIcdWsiPlatform)0x5a444e58)
typedef struct {
    VkIcdSurfaceBase base;
    uint64_t window;
} LoaderIcdSurfaceInstantOS;
"""

fix("types", "loader/wsi.c",
    '#include "wsi.h"\n',
    '#include "wsi.h"\n' + TYPES)

fix("unwrap", "loader/wsi.c",
    """                default:
                    // Not supported
                    result = VK_ERROR_EXTENSION_NOT_PRESENT;""",
    """                case LOADER_WSI_PLATFORM_INSTANTOS: {
                    PFN_vkCreateInstantOSSurfaceINSTANTOS create =
                        (PFN_vkCreateInstantOSSurfaceINSTANTOS)icd_term->scanned_icd->GetInstanceProcAddr(
                            icd_term->instance, "vkCreateInstantOSSurfaceINSTANTOS");
                    if (NULL != create && icd_term->enabled_instance_extensions.instantos_surface) {
                        result = create(icd_term->instance, (const VkInstantOSSurfaceCreateInfoINSTANTOS *)icd_surface->create_info,
                                        pAllocator, &icd_term->surface_list.list[icd_surface->surface_index]);
                    } else {
                        result = VK_ERROR_EXTENSION_NOT_PRESENT;
                    }
                    break;
                }

                default:
                    // Not supported
                    result = VK_ERROR_EXTENSION_NOT_PRESENT;""")

FUNCS = """// Zandex: functions for the VK_INSTANTOS_surface extension (straight to the
// terminator: the generated layer dispatch does not know it).

VKAPI_ATTR VkResult VKAPI_CALL terminator_CreateInstantOSSurfaceINSTANTOS(VkInstance instance,
                                                                          const VkInstantOSSurfaceCreateInfoINSTANTOS *pCreateInfo,
                                                                          const VkAllocationCallbacks *pAllocator,
                                                                          VkSurfaceKHR *pSurface) {
    VkResult result = VK_ERROR_EXTENSION_NOT_PRESENT;
    VkIcdSurface *icd_surface = NULL;
    loader_platform_thread_lock_mutex(&loader_lock);

    struct loader_instance *loader_inst = loader_get_instance(instance);
    if (!loader_inst->enabled_extensions.instantos_surface) {
        loader_log(loader_inst, VULKAN_LOADER_ERROR_BIT, 0,
                   "VK_INSTANTOS_surface extension not enabled.  vkCreateInstantOSSurfaceINSTANTOS not executed!");
        goto out;
    }

    result = allocate_icd_surface_struct(loader_inst, sizeof(VkIcdSurfaceBase), sizeof(LoaderIcdSurfaceInstantOS), pAllocator,
                                         &icd_surface);
    if (VK_SUCCESS != result) {
        goto out;
    }
    ((LoaderIcdSurfaceInstantOS *)&icd_surface->base)->base.platform = LOADER_WSI_PLATFORM_INSTANTOS;
    ((LoaderIcdSurfaceInstantOS *)&icd_surface->base)->window = pCreateInfo->window;

    const struct loader_struct_type_info ci_types[] = {
        {VK_STRUCTURE_TYPE_INSTANTOS_SURFACE_CREATE_INFO_INSTANTOS, sizeof(VkInstantOSSurfaceCreateInfoINSTANTOS)},
    };
    result = copy_surface_create_info(loader_inst, icd_surface, pCreateInfo, sizeof(ci_types) / sizeof(ci_types[0]), ci_types,
                                      "VkInstantOSSurfaceCreateInfoINSTANTOS", pAllocator);
    if (VK_SUCCESS != result) {
        goto out;
    }

    *pSurface = wrap_surface_handle(icd_surface);

out:
    cleanup_surface_creation(loader_inst, result, icd_surface, pAllocator);
    loader_platform_thread_unlock_mutex(&loader_lock);
    return result;
}

LOADER_EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstantOSSurfaceINSTANTOS(VkInstance instance,
                                                                               const VkInstantOSSurfaceCreateInfoINSTANTOS *pCreateInfo,
                                                                               const VkAllocationCallbacks *pAllocator,
                                                                               VkSurfaceKHR *pSurface) {
    struct loader_instance *loader_inst = loader_get_instance(instance);
    if (NULL == loader_inst) {
        loader_log(NULL, VULKAN_LOADER_FATAL_ERROR_BIT | VULKAN_LOADER_ERROR_BIT | VULKAN_LOADER_VALIDATION_BIT, 0,
                   "vkCreateInstantOSSurfaceINSTANTOS: Invalid instance");
        abort(); /* Intentionally fail so user can correct issue. */
    }
    return terminator_CreateInstantOSSurfaceINSTANTOS(instance, pCreateInfo, pAllocator, pSurface);
}

// Ensure we are properly setting VK_USE_PLATFORM_METAL_EXT"""

fix("functions", "loader/wsi.c",
    "// Ensure we are properly setting VK_USE_PLATFORM_METAL_EXT",
    FUNCS)

fix("gpa", "loader/wsi.c",
    """    // Functions for the VK_EXT_headless_surface extension:
    if (!strcmp("vkCreateHeadlessSurfaceEXT", name)) {""",
    """    // Zandex: functions for the VK_INSTANTOS_surface extension:
    if (!strcmp("vkCreateInstantOSSurfaceINSTANTOS", name)) {
        *addr = loader_inst->enabled_extensions.instantos_surface ? (void *)vkCreateInstantOSSurfaceINSTANTOS : NULL;
        return true;
    }

    // Functions for the VK_EXT_headless_surface extension:
    if (!strcmp("vkCreateHeadlessSurfaceEXT", name)) {""")

print("patch-loader: " + (", ".join(applied) if applied else "already applied"))
