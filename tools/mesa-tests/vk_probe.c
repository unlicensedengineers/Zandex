// vk-probe: Vulkan as a program on mlibc sees it, through the Khronos loader
// (libvulkan.so.1, tools/build-vulkan-loader.sh), which finds Mesa's anv by its
// manifest in /etc/vulkan/icd.d. It creates an instance as Ladybird's
// VulkanContext does (Vulkan 1.1), lists the devices, says which of the
// extensions and features Ladybird's GPU path asks for each one has, then makes
// a device with them, clears an image and reads it back, and exports memory as
// a dma-buf. It also checks what Ladybird's Vulkan Video decoder needs
// (VulkanVideoDevice::check_can_decode_video): a decode queue on the video
// engine, H.264 and H.265 profiles and their limits.
//
//   vk-probe            exit 0: everything worked; 1: something failed;
//                       2: no Vulkan device (no GPU, e.g. in QEMU, or no driver)
//
// VK_LOADER_DEBUG=driver vk-probe shows where the loader looked.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <vulkan/vulkan.h>

static int failures;

static void check(int ok, const char *what) {
    printf("vk-probe: %s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

static int finish(void) {
    printf(failures == 0 ? "vk-probe: all checks passed\n" : "vk-probe: some checks FAILED\n");
    return failures == 0 ? 0 : 1;
}

static int no_device(const char *why) {
    printf("vk-probe: no Vulkan device (%s)\n", why);
    return 2;
}

// Ladybird's VulkanContext.cpp (USE_VULKAN_DMABUF_IMAGES); the last one is
// optional there. Skia's backend asks for no more than these and Vulkan 1.1.
static const char *const kLadybirdExtensions[] = {
    VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,     VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME,
    VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME,      VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME,
    VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME,
};
#define LADYBIRD_EXTENSION_COUNT (sizeof(kLadybirdExtensions) / sizeof(kLadybirdExtensions[0]))
#define LADYBIRD_OPTIONAL_FROM 4

static int has_extension(const VkExtensionProperties *list, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; i++) {
        if (strcmp(list[i].extensionName, name) == 0) {
            return 1;
        }
    }
    return 0;
}

static uint32_t memory_type(const VkPhysicalDeviceMemoryProperties *memory, uint32_t bits, VkMemoryPropertyFlags wanted) {
    for (uint32_t t = 0; t < memory->memoryTypeCount; t++) {
        if ((bits & (1u << t)) && (memory->memoryTypes[t].propertyFlags & wanted) == wanted) {
            return t;
        }
    }
    return UINT32_MAX;
}

// How many DRM format modifiers a format has, and whether LINEAR (0) is one.
static void report_modifiers(VkPhysicalDevice physical, VkFormat format, const char *name, int *linear) {
    VkDrmFormatModifierPropertiesListEXT list = {.sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT};
    VkFormatProperties2 props = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext = &list};
    vkGetPhysicalDeviceFormatProperties2(physical, format, &props);
    VkDrmFormatModifierPropertiesEXT mods[32];
    if (list.drmFormatModifierCount > 32) {
        list.drmFormatModifierCount = 32;
    }
    list.pDrmFormatModifierProperties = mods;
    vkGetPhysicalDeviceFormatProperties2(physical, format, &props);
    *linear = 0;
    printf("vk-probe: %s: %u DRM format modifiers:", name, list.drmFormatModifierCount);
    for (uint32_t i = 0; i < list.drmFormatModifierCount; i++) {
        printf(" 0x%llx", (unsigned long long)mods[i].drmFormatModifier);
        if (mods[i].drmFormatModifier == 0) {
            *linear = 1;
        }
    }
    printf("\n");
}

// What FFmpeg's Vulkan decoders and Ladybird's VulkanVideoDevice need: Vulkan
// 1.3, the video queue extensions, timeline semaphores and synchronization2,
// a decode queue family beside compute and transfer ones, and the codecs'
// capabilities (asked with the H.264 High and H.265 Main profiles, 4:2:0 8-bit).
static void report_video(VkInstance instance, VkPhysicalDevice physical, const VkExtensionProperties *extensions,
                         uint32_t extensionCount) {
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(physical, &props);
    check(props.apiVersion >= VK_API_VERSION_1_3, "video: the device has Vulkan 1.3");
    const char *const needed[] = {VK_KHR_VIDEO_QUEUE_EXTENSION_NAME, VK_KHR_VIDEO_DECODE_QUEUE_EXTENSION_NAME,
                                  VK_KHR_VIDEO_DECODE_H264_EXTENSION_NAME, VK_KHR_VIDEO_DECODE_H265_EXTENSION_NAME};
    for (uint32_t i = 0; i < sizeof(needed) / sizeof(needed[0]); i++) {
        char what[128];
        snprintf(what, sizeof(what), "video: %s", needed[i]);
        check(has_extension(extensions, extensionCount, needed[i]), what);
    }
    VkPhysicalDeviceVulkan13Features v13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features v12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &v13};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &v12};
    vkGetPhysicalDeviceFeatures2(physical, &features);
    check(v12.timelineSemaphore && v13.synchronization2, "video: timeline semaphores and synchronization2");

    VkQueueFamilyVideoPropertiesKHR video[8];
    VkQueueFamilyProperties2 families[8];
    for (uint32_t i = 0; i < 8; i++) {
        video[i] = (VkQueueFamilyVideoPropertiesKHR){.sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_VIDEO_PROPERTIES_KHR};
        families[i] = (VkQueueFamilyProperties2){.sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2, .pNext = &video[i]};
    }
    uint32_t familyCount = 8;
    vkGetPhysicalDeviceQueueFamilyProperties2(physical, &familyCount, families);
    int decode = -1, compute = 0, transfer = 0;
    for (uint32_t i = 0; i < familyCount; i++) {
        const VkQueueFlags flags = families[i].queueFamilyProperties.queueFlags;
        printf("vk-probe: queue family %u: flags 0x%x, %u queues, video codecs 0x%x\n", i, flags,
               families[i].queueFamilyProperties.queueCount, video[i].videoCodecOperations);
        if ((flags & VK_QUEUE_VIDEO_DECODE_BIT_KHR) && decode < 0) {
            decode = (int)i;
        }
        compute |= (flags & VK_QUEUE_COMPUTE_BIT) != 0;
        transfer |= (flags & VK_QUEUE_TRANSFER_BIT) != 0;
    }
    check(decode >= 0, "video: a decode queue family (the video engine)");
    check(compute && transfer, "video: compute and transfer queue families");
    if (decode < 0) {
        return;
    }

    PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR getCaps =
        (PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceVideoCapabilitiesKHR");
    check(getCaps != NULL, "video: vkGetPhysicalDeviceVideoCapabilitiesKHR");
    if (!getCaps) {
        return;
    }
    VkVideoDecodeH264ProfileInfoKHR h264 = {.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_PROFILE_INFO_KHR,
                                           .stdProfileIdc = STD_VIDEO_H264_PROFILE_IDC_HIGH,
                                           .pictureLayout = VK_VIDEO_DECODE_H264_PICTURE_LAYOUT_PROGRESSIVE_KHR};
    VkVideoDecodeH265ProfileInfoKHR h265 = {.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_PROFILE_INFO_KHR,
                                           .stdProfileIdc = STD_VIDEO_H265_PROFILE_IDC_MAIN};
    const struct {
        const char *name;
        VkVideoCodecOperationFlagBitsKHR op;
        const void *profile;
        VkStructureType capsType;
    } codecs[] = {
        {"H.264 High", VK_VIDEO_CODEC_OPERATION_DECODE_H264_BIT_KHR, &h264,
         VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_CAPABILITIES_KHR},
        {"H.265 Main", VK_VIDEO_CODEC_OPERATION_DECODE_H265_BIT_KHR, &h265,
         VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_CAPABILITIES_KHR},
    };
    for (uint32_t c = 0; c < 2; c++) {
        VkVideoProfileInfoKHR profile = {.sType = VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR, .pNext = codecs[c].profile,
                                         .videoCodecOperation = codecs[c].op,
                                         .chromaSubsampling = VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR,
                                         .lumaBitDepth = VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR,
                                         .chromaBitDepth = VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR};
        union {
            VkVideoDecodeH264CapabilitiesKHR h264;
            VkVideoDecodeH265CapabilitiesKHR h265;
        } codecCaps;
        memset(&codecCaps, 0, sizeof(codecCaps));
        codecCaps.h264.sType = codecs[c].capsType;
        VkVideoDecodeCapabilitiesKHR decodeCaps = {.sType = VK_STRUCTURE_TYPE_VIDEO_DECODE_CAPABILITIES_KHR,
                                                   .pNext = &codecCaps};
        VkVideoCapabilitiesKHR caps = {.sType = VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR, .pNext = &decodeCaps};
        const VkResult result = getCaps(physical, &profile, &caps);
        const int supported = result == VK_SUCCESS && (video[decode].videoCodecOperations & codecs[c].op);
        char what[160];
        if (supported) {
            snprintf(what, sizeof(what), "video: %s decodes up to %ux%u, %u reference pictures, decode flags 0x%x",
                     codecs[c].name, caps.maxCodedExtent.width, caps.maxCodedExtent.height, caps.maxDpbSlots,
                     decodeCaps.flags);
        } else {
            snprintf(what, sizeof(what), "video: %s (vkGetPhysicalDeviceVideoCapabilitiesKHR returned %d)",
                     codecs[c].name, result);
        }
        check(supported, what);
    }
}

int main(void) {
    uint32_t loaderVersion = 0;
    vkEnumerateInstanceVersion(&loaderVersion);
    printf("vk-probe: loader for Vulkan %u.%u.%u\n", VK_API_VERSION_MAJOR(loaderVersion),
           VK_API_VERSION_MINOR(loaderVersion), VK_API_VERSION_PATCH(loaderVersion));

    // What a program sees before it makes an instance (SDL3 needs
    // VK_KHR_surface and VK_INSTANTOS_surface here to offer Vulkan).
    VkExtensionProperties instanceExtensions[64];
    uint32_t instanceExtensionCount = 64;
    vkEnumerateInstanceExtensionProperties(NULL, &instanceExtensionCount, instanceExtensions);
    printf("vk-probe: instance extensions:");
    for (uint32_t i = 0; i < instanceExtensionCount; ++i) printf(" %s", instanceExtensions[i].extensionName);
    printf("\n");
    check(has_extension(instanceExtensions, instanceExtensionCount, "VK_INSTANTOS_surface"),
          "the loader offers VK_INSTANTOS_surface");

    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "vk-probe",
                             .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo instanceInfo = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance instance = VK_NULL_HANDLE;
    const VkResult created = vkCreateInstance(&instanceInfo, NULL, &instance);
    printf("vk-probe: vkCreateInstance returned %d\n", created);
    if (created == VK_ERROR_INCOMPATIBLE_DRIVER) {
        return no_device("the loader found no driver that loads");
    }
    check(created == VK_SUCCESS, "vkCreateInstance");
    if (created != VK_SUCCESS) {
        return finish();
    }

    uint32_t count = 0;
    const VkResult enumerated = vkEnumeratePhysicalDevices(instance, &count, NULL);
    printf("vk-probe: vkEnumeratePhysicalDevices returned %d, %u devices\n", enumerated, count);
    if (enumerated != VK_SUCCESS || count == 0) {
        vkDestroyInstance(instance, NULL);
        // anv without its GPU (QEMU) fails its enumeration; the loader then
        // returns VK_ERROR_INITIALIZATION_FAILED.
        return no_device("the driver found no GPU");
    }
    VkPhysicalDevice devices[8];
    if (count > 8) {
        count = 8;
    }
    vkEnumeratePhysicalDevices(instance, &count, devices);

    // Every device described; the first is the one tested (Ladybird takes a
    // discrete GPU, else the first).
    VkPhysicalDevice physical = devices[0];
    for (uint32_t d = 0; d < count; d++) {
        VkPhysicalDeviceDriverProperties driver = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &driver};
        vkGetPhysicalDeviceProperties2(devices[d], &props);
        const VkPhysicalDeviceProperties *p = &props.properties;
        printf("vk-probe: device %u: %s, Vulkan %u.%u.%u, vendor 0x%04x device 0x%04x, type %d, driver %s (%s)\n", d,
               p->deviceName, VK_API_VERSION_MAJOR(p->apiVersion), VK_API_VERSION_MINOR(p->apiVersion),
               VK_API_VERSION_PATCH(p->apiVersion), p->vendorID, p->deviceID, p->deviceType, driver.driverName,
               driver.driverInfo);
        if (p->deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            physical = devices[d];
        }
    }

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(physical, &props);
    check(props.apiVersion >= VK_API_VERSION_1_1, "the device has Vulkan 1.1 (Skia, VMA)");

    uint32_t extensionCount = 0;
    vkEnumerateDeviceExtensionProperties(physical, NULL, &extensionCount, NULL);
    VkExtensionProperties *extensions = calloc(extensionCount ? extensionCount : 1, sizeof(*extensions));
    vkEnumerateDeviceExtensionProperties(physical, NULL, &extensionCount, extensions);
    printf("vk-probe: %u device extensions\n", extensionCount);
    const char *enable[LADYBIRD_EXTENSION_COUNT];
    uint32_t enableCount = 0;
    for (uint32_t i = 0; i < LADYBIRD_EXTENSION_COUNT; i++) {
        const int present = has_extension(extensions, extensionCount, kLadybirdExtensions[i]);
        if (i >= LADYBIRD_OPTIONAL_FROM) {
            printf("vk-probe: %s %s (optional for Ladybird)\n", present ? "has " : "lacks", kLadybirdExtensions[i]);
        } else {
            char what[128];
            snprintf(what, sizeof(what), "%s (Ladybird needs it)", kLadybirdExtensions[i]);
            check(present, what);
        }
        if (present) {
            enable[enableCount++] = kLadybirdExtensions[i];
        }
    }
    report_video(instance, physical, extensions, extensionCount);
    free(extensions);

    VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcr = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &ycbcr};
    vkGetPhysicalDeviceFeatures2(physical, &features);
    printf("vk-probe: samplerYcbcrConversion %s (video frames converted by the GPU)\n",
           ycbcr.samplerYcbcrConversion ? "yes" : "no");
    int linear = 0;
    report_modifiers(physical, VK_FORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM", &linear);
    check(linear, "B8G8R8A8_UNORM can be LINEAR (a dma-buf the compositor reads)");
    report_modifiers(physical, VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM", &linear);

    VkQueueFamilyProperties families[8];
    uint32_t familyCount = 8;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families);
    uint32_t family = 0;
    while (family < familyCount && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
        family++;
    }
    check(family < familyCount, "a graphics queue family");
    if (family == familyCount) {
        return finish();
    }

    // The device as Ladybird makes it.
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = family,
                                         .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcrOn = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES,
        .samplerYcbcrConversion = ycbcr.samplerYcbcrConversion};
    VkPhysicalDeviceFeatures2 featuresOn = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &ycbcrOn};
    VkDeviceCreateInfo deviceInfo = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &featuresOn,
                                     .queueCreateInfoCount = 1, .pQueueCreateInfos = &queueInfo,
                                     .enabledExtensionCount = enableCount, .ppEnabledExtensionNames = enable};
    VkDevice device = VK_NULL_HANDLE;
    const VkResult deviceResult = vkCreateDevice(physical, &deviceInfo, NULL, &device);
    printf("vk-probe: vkCreateDevice with %u extensions returned %d\n", enableCount, deviceResult);
    check(deviceResult == VK_SUCCESS, "vkCreateDevice");
    if (deviceResult != VK_SUCCESS) {
        return finish();
    }
    PFN_vkGetMemoryFdKHR getMemoryFd = (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(device, "vkGetMemoryFdKHR");
    PFN_vkGetMemoryFdPropertiesKHR getMemoryFdProperties =
        (PFN_vkGetMemoryFdPropertiesKHR)vkGetDeviceProcAddr(device, "vkGetMemoryFdPropertiesKHR");
    PFN_vkGetImageDrmFormatModifierPropertiesEXT getModifierProperties =
        (PFN_vkGetImageDrmFormatModifierPropertiesEXT)vkGetDeviceProcAddr(device, "vkGetImageDrmFormatModifierPropertiesEXT");
    check(getMemoryFd && getMemoryFdProperties && getModifierProperties,
          "vkGetMemoryFdKHR, vkGetMemoryFdPropertiesKHR, vkGetImageDrmFormatModifierPropertiesEXT");
    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(device, family, 0, &queue);
    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(physical, &memory);

    // A 64x64 image cleared on the GPU and copied into a host-visible buffer.
    VkImageCreateInfo imageInfo = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                                   .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {64, 64, 1}, .mipLevels = 1,
                                   .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                   .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                   .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory imageMemory = VK_NULL_HANDLE;
    int ok = vkCreateImage(device, &imageInfo, NULL, &image) == VK_SUCCESS;
    if (ok) {
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(device, image, &req);
        VkMemoryAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                                      .memoryTypeIndex = memory_type(&memory, req.memoryTypeBits,
                                                                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
        ok = vkAllocateMemory(device, &alloc, NULL, &imageMemory) == VK_SUCCESS &&
             vkBindImageMemory(device, image, imageMemory, 0) == VK_SUCCESS;
    }
    check(ok, "a 64x64 R8G8B8A8 image with its memory");
    VkBufferCreateInfo bufferInfo = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 64 * 64 * 4,
                                     .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory bufferMemory = VK_NULL_HANDLE;
    unsigned char *mapped = NULL;
    ok = ok && vkCreateBuffer(device, &bufferInfo, NULL, &buffer) == VK_SUCCESS;
    if (ok) {
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(device, buffer, &req);
        VkMemoryAllocateInfo alloc = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
            .memoryTypeIndex = memory_type(&memory, req.memoryTypeBits,
                                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
        ok = vkAllocateMemory(device, &alloc, NULL, &bufferMemory) == VK_SUCCESS &&
             vkBindBufferMemory(device, buffer, bufferMemory, 0) == VK_SUCCESS &&
             vkMapMemory(device, bufferMemory, 0, VK_WHOLE_SIZE, 0, (void **)&mapped) == VK_SUCCESS;
    }
    check(ok && mapped, "a host-visible buffer, mapped");
    if (ok && mapped) {
        memset(mapped, 0, 64 * 64 * 4);
        VkCommandPoolCreateInfo poolInfo = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                            .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                            .queueFamilyIndex = family};
        VkCommandPool pool = VK_NULL_HANDLE;
        vkCreateCommandPool(device, &poolInfo, NULL, &pool);
        VkCommandBufferAllocateInfo cmdInfo = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                               .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                               .commandBufferCount = 1};
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        vkAllocateCommandBuffers(device, &cmdInfo, &cmd);
        VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                          .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        vkBeginCommandBuffer(cmd, &begin);
        VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageMemoryBarrier toDst = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                      .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                      .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                      .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                      .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image,
                                      .subresourceRange = range};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
                             1, &toDst);
        VkClearColorValue color = {.float32 = {0.25f, 0.5f, 0.75f, 1.0f}};
        vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
        VkImageMemoryBarrier toSrc = toDst;
        toSrc.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toSrc.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        toSrc.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toSrc.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
                             &toSrc);
        VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {64, 64, 1}};
        vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
        VkBufferMemoryBarrier toHost = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                                        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                        .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
                                        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .buffer = buffer,
                                        .size = VK_WHOLE_SIZE};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &toHost, 0,
                             NULL);
        vkEndCommandBuffer(cmd);
        VkFenceCreateInfo fenceInfo = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence fence = VK_NULL_HANDLE;
        vkCreateFence(device, &fenceInfo, NULL, &fence);
        VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
        const VkResult submitted = vkQueueSubmit(queue, 1, &submit, fence);
        const VkResult waited =
            submitted == VK_SUCCESS ? vkWaitForFences(device, 1, &fence, VK_TRUE, 2000000000ull) : submitted;
        check(submitted == VK_SUCCESS && waited == VK_SUCCESS, "vkQueueSubmit, then the fence signals");
        const unsigned char *first = mapped;
        const unsigned char *last = mapped + (64 * 64 - 1) * 4;
        printf("vk-probe: first pixel %u,%u,%u,%u last %u,%u,%u,%u\n", first[0], first[1], first[2], first[3], last[0],
               last[1], last[2], last[3]);
        check(abs(first[0] - 64) <= 1 && abs(first[1] - 128) <= 1 && abs(first[2] - 191) <= 1 && first[3] == 255 &&
                  memcmp(first, last, 4) == 0,
              "the image was cleared to (64,128,191,255) and read back");
        vkDestroyFence(device, fence, NULL);
        vkDestroyCommandPool(device, pool, NULL);
    }

    // Memory exported as a dma-buf, which is how Ladybird hands frames around.
    if (getMemoryFd) {
        VkExternalMemoryBufferCreateInfo external = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
                                                     .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
        VkBufferCreateInfo exportInfo = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .pNext = &external,
                                         .size = 256 * 1024, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        VkBuffer exported = VK_NULL_HANDLE;
        VkDeviceMemory exportedMemory = VK_NULL_HANDLE;
        VkDeviceSize size = 0;
        int fd = -1;
        if (vkCreateBuffer(device, &exportInfo, NULL, &exported) == VK_SUCCESS) {
            VkMemoryRequirements req;
            vkGetBufferMemoryRequirements(device, exported, &req);
            size = req.size;
            VkExportMemoryAllocateInfo exportAlloc = {.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
                                                      .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
            VkMemoryAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &exportAlloc,
                                          .allocationSize = req.size,
                                          .memoryTypeIndex = memory_type(&memory, req.memoryTypeBits, 0)};
            if (vkAllocateMemory(device, &alloc, NULL, &exportedMemory) == VK_SUCCESS &&
                vkBindBufferMemory(device, exported, exportedMemory, 0) == VK_SUCCESS) {
                VkMemoryGetFdInfoKHR getFd = {.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, .memory = exportedMemory,
                                              .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT};
                if (getMemoryFd(device, &getFd, &fd) != VK_SUCCESS) {
                    fd = -1;
                }
            }
        }
        const off_t end = fd >= 0 ? lseek(fd, 0, SEEK_END) : -1;
        printf("vk-probe: dma-buf fd %d, %lld bytes (allocation %llu)\n", fd, (long long)end, (unsigned long long)size);
        check(fd >= 0 && end >= (off_t)size, "a buffer's memory exported as a dma-buf");
        if (fd >= 0) {
            close(fd);
        }
        if (exported) {
            vkDestroyBuffer(device, exported, NULL);
        }
        if (exportedMemory) {
            vkFreeMemory(device, exportedMemory, NULL);
        }
    }

    vkDeviceWaitIdle(device);
    if (buffer) {
        vkDestroyBuffer(device, buffer, NULL);
    }
    if (bufferMemory) {
        vkFreeMemory(device, bufferMemory, NULL);
    }
    if (image) {
        vkDestroyImage(device, image, NULL);
    }
    if (imageMemory) {
        vkFreeMemory(device, imageMemory, NULL);
    }
    vkDestroyDevice(device, NULL);
    vkDestroyInstance(instance, NULL);
    return finish();
}
