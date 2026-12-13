/*
 * sdl-vk-check: an SDL2 window with SDL_WINDOW_VULKAN, its surface from
 * SDL_Vulkan_CreateSurface (VK_INSTANTOS_surface), a swapchain and 180 frames
 * cleared to a colour that cycles. Prints "SDLVK ..." lines:
 *   SDLVK novulkan <why>   no Vulkan device (QEMU): exit 2; "SDLVK surface made"
 *                          before it when SDL got as far as the surface
 *   SDLVK ok frames=N ...  exit 0
 *   SDLVK fail <what>      exit 1
 */
#include <SDL.h>
#include <SDL_vulkan.h>
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <string.h>

#define FAIL(...) do { printf("SDLVK fail " __VA_ARGS__); printf("\n"); return 1; } while (0)

static PFN_vkGetInstanceProcAddr gipa;
#define VKF(inst, name) PFN_##name name = (PFN_##name)gipa(inst, #name)

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (SDL_Init(SDL_INIT_VIDEO) != 0) FAIL("SDL_Init: %s", SDL_GetError());
    SDL_Window *window = SDL_CreateWindow("SDL2 Vulkan", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 640, 400,
                                          SDL_WINDOW_VULKAN);
    if (!window) {
        const char *why = SDL_GetError();
        if (strstr(why, "VK_INSTANTOS_surface") || strstr(why, "libvulkan")) {
            printf("SDLVK novulkan %s\n", why);
            return 2;
        }
        FAIL("SDL_CreateWindow: %s", why);
    }
    gipa = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
    if (!gipa) FAIL("no vkGetInstanceProcAddr: %s", SDL_GetError());
    unsigned extCount = 0;
    if (!SDL_Vulkan_GetInstanceExtensions(window, &extCount, NULL)) FAIL("extensions: %s", SDL_GetError());
    const char *exts[8];
    if (extCount > 8 || !SDL_Vulkan_GetInstanceExtensions(window, &extCount, exts)) FAIL("extensions");
    printf("SDLVK extensions:");
    for (unsigned i = 0; i < extCount; i++) printf(" %s", exts[i]);
    printf("\n");

    VKF(VK_NULL_HANDLE, vkCreateInstance);
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "sdl-vk-check", 1, NULL, 0, VK_API_VERSION_1_1 };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, extCount, exts };
    VkInstance inst;
    VkResult r = vkCreateInstance(&ici, NULL, &inst);
    if (r != VK_SUCCESS) FAIL("vkCreateInstance %d", r);
    VkSurfaceKHR surface;
    if (!SDL_Vulkan_CreateSurface(window, inst, &surface)) FAIL("SDL_Vulkan_CreateSurface: %s", SDL_GetError());
    printf("SDLVK surface made\n");

    VKF(inst, vkEnumeratePhysicalDevices);
    VKF(inst, vkGetPhysicalDeviceProperties);
    VKF(inst, vkGetPhysicalDeviceQueueFamilyProperties);
    VKF(inst, vkGetPhysicalDeviceSurfaceSupportKHR);
    VKF(inst, vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    VKF(inst, vkGetPhysicalDeviceSurfaceFormatsKHR);
    VKF(inst, vkCreateDevice);
    VKF(inst, vkGetDeviceProcAddr);
    VkPhysicalDevice gpus[4];
    uint32_t gpuCount = 4;
    r = vkEnumeratePhysicalDevices(inst, &gpuCount, gpus);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || gpuCount == 0) {
        /* The driver is there (it offered the surface) but no GPU it drives (QEMU). */
        printf("SDLVK novulkan no Vulkan device (vkEnumeratePhysicalDevices %d, %u devices)\n", r, gpuCount);
        return 2;
    }
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    uint32_t family = 0;
    for (uint32_t g = 0; g < gpuCount && !gpu; g++) {
        VkQueueFamilyProperties fams[8];
        uint32_t famCount = 8;
        vkGetPhysicalDeviceQueueFamilyProperties(gpus[g], &famCount, fams);
        for (uint32_t f = 0; f < famCount; f++) {
            VkBool32 ok = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(gpus[g], f, surface, &ok);
            if (ok && (fams[f].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
                gpu = gpus[g];
                family = f;
                break;
            }
        }
    }
    if (!gpu) FAIL("no device presents to the surface (%u devices)", gpuCount);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    printf("SDLVK device %s\n", props.deviceName);

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, family, 1, &prio };
    const char *devExt[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &qci, 0, NULL, 1, devExt, NULL };
    VkDevice dev;
    if ((r = vkCreateDevice(gpu, &dci, NULL, &dev)) != VK_SUCCESS) FAIL("vkCreateDevice %d", r);
#define DVF(name) PFN_##name name = (PFN_##name)vkGetDeviceProcAddr(dev, #name)
    DVF(vkGetDeviceQueue); DVF(vkCreateSwapchainKHR); DVF(vkGetSwapchainImagesKHR); DVF(vkAcquireNextImageKHR);
    DVF(vkQueuePresentKHR); DVF(vkCreateCommandPool); DVF(vkAllocateCommandBuffers); DVF(vkBeginCommandBuffer);
    DVF(vkEndCommandBuffer); DVF(vkCmdPipelineBarrier); DVF(vkCmdClearColorImage); DVF(vkQueueSubmit);
    DVF(vkCreateSemaphore); DVF(vkCreateFence); DVF(vkWaitForFences); DVF(vkResetFences); DVF(vkDeviceWaitIdle);
    DVF(vkResetCommandBuffer);
    VkQueue queue;
    vkGetDeviceQueue(dev, family, 0, &queue);

    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps);
    VkSurfaceFormatKHR formats[16];
    uint32_t formatCount = 16;
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &formatCount, formats);
    if (!formatCount) FAIL("no surface formats");
    int w = 640, h = 400;
    SDL_Vulkan_GetDrawableSize(window, &w, &h);
    VkExtent2D extent = caps.currentExtent.width != 0xFFFFFFFFu ? caps.currentExtent : (VkExtent2D){ (uint32_t)w, (uint32_t)h };
    uint32_t want = caps.minImageCount + 1;
    if (caps.maxImageCount && want > caps.maxImageCount) want = caps.maxImageCount;
    VkSwapchainCreateInfoKHR sci = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    sci.surface = surface;
    sci.minImageCount = want;
    sci.imageFormat = formats[0].format;
    sci.imageColorSpace = formats[0].colorSpace;
    sci.imageExtent = extent;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sci.clipped = VK_TRUE;
    VkSwapchainKHR swapchain;
    if ((r = vkCreateSwapchainKHR(dev, &sci, NULL, &swapchain)) != VK_SUCCESS) FAIL("vkCreateSwapchainKHR %d", r);
    VkImage images[8];
    uint32_t imageCount = 8;
    vkGetSwapchainImagesKHR(dev, swapchain, &imageCount, images);
    printf("SDLVK swapchain %ux%u, %u images, format %d\n", extent.width, extent.height, imageCount, formats[0].format);

    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL,
                                    VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, family };
    VkCommandPool pool;
    vkCreateCommandPool(dev, &pci, NULL, &pool);
    VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool,
                                        VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    VkCommandBuffer cmd;
    vkAllocateCommandBuffers(dev, &cai, &cmd);
    VkSemaphoreCreateInfo semi = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    VkSemaphore acquired, rendered;
    vkCreateSemaphore(dev, &semi, NULL, &acquired);
    vkCreateSemaphore(dev, &semi, NULL, &rendered);
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, VK_FENCE_CREATE_SIGNALED_BIT };
    VkFence fence;
    vkCreateFence(dev, &fi, NULL, &fence);

    Uint32 start = SDL_GetTicks();
    int frames = 0;
    for (; frames < 180; frames++) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) frames = 1000;
        }
        vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX);
        vkResetFences(dev, 1, &fence);
        uint32_t index;
        r = vkAcquireNextImageKHR(dev, swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index);
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) FAIL("vkAcquireNextImageKHR %d at frame %d", r, frames);
        vkResetCommandBuffer(cmd, 0);
        VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL,
                                        VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
        vkBeginCommandBuffer(cmd, &bi);
        VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        VkImageMemoryBarrier toDst = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                                       VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                       VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, images[index], range };
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0,
                             NULL, 1, &toDst);
        float t = (float)frames / 180.0f;
        VkClearColorValue colour = { { t, 0.3f, 1.0f - t, 1.0f } };
        vkCmdClearColorImage(cmd, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &colour, 1, &range);
        VkImageMemoryBarrier toPresent = toDst;
        toPresent.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toPresent.dstAccessMask = 0;
        toPresent.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL,
                             0, NULL, 1, &toPresent);
        vkEndCommandBuffer(cmd);
        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 1, &acquired, &stage, 1, &cmd, 1, &rendered };
        if ((r = vkQueueSubmit(queue, 1, &si, fence)) != VK_SUCCESS) FAIL("vkQueueSubmit %d", r);
        VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, NULL, 1, &rendered, 1, &swapchain, &index, NULL };
        r = vkQueuePresentKHR(queue, &pi);
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) FAIL("vkQueuePresentKHR %d at frame %d", r, frames);
    }
    vkDeviceWaitIdle(dev);
    Uint32 ms = SDL_GetTicks() - start;
    printf("SDLVK ok frames=%d in %u ms (%.1f fps)\n", frames, ms, ms ? frames * 1000.0 / ms : 0.0);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
