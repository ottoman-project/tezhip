// Host copies to and from images (VK_EXT_host_image_copy) on a Vulkan driver, every texel checked:
//  - the properties list VK_IMAGE_LAYOUT_GENERAL among the copy layouts, and RGBA8's optimal
//    features name HOST_IMAGE_TRANSFER;
//  - an RGBA8 2D array image of two levels and three layers, made with host-transfer usage and
//    bound to the memory type its requirements name, moves to GENERAL on the host
//    (vkTransitionImageLayoutEXT); the host writes level 0 layer 0 whole and level 1's three
//    layers whole, then a 5x4 region at (1, 1) of level 1 layers 1-2 from memory with padded rows
//    (8 texels) and padded layers (6 rows); a device copy of the image into a buffer reads every
//    texel back;
//  - the device clears level 0 layer 2, and the host reads a 6x3 region of it at (2, 5) into
//    memory with padded rows;
//  - the host copies a region of level 1 layer 1 into a second image (vkCopyImageToImageEXT), and
//    reads it back; a single-layer 16x16 image goes to another through the memcpy layout
//    (VK_HOST_IMAGE_COPY_MEMCPY), whose size vkGetImageSubresourceLayout2EXT gives;
//  - a BC1 image's 2x2 blocks and a 3D image's four slices go in on the host and come back by
//    device copies, and on Tezhip's drivers (which must report D32's HOST_IMAGE_TRANSFER) a D32
//    image's depths in and out on the host: MoltenVK 1.4.1 reports the feature for D32 but gives
//    such an image no memory type.
//
// usage: vulkan_host_copy
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)
#define EXPECT(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties memory_properties;
static atomic_uint validation_errors;
static int failures;

static VKAPI_ATTR VkBool32 VKAPI_CALL validation_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT type, const VkDebugUtilsMessengerCallbackDataEXT *data, void *user) {
    (void)type; (void)user;
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        atomic_fetch_add(&validation_errors, 1);
        fprintf(stderr, "Vulkan validation: %s\n", data->pMessage);
    }
    return VK_FALSE;
}

static int has_extension(const VkExtensionProperties *list, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; ++i) if (!strcmp(list[i].extensionName, name)) return 1;
    return 0;
}

static VkDeviceMemory allocate(VkDeviceSize size, uint32_t types, VkMemoryPropertyFlags flags) {
    for (uint32_t k = 0; k < memory_properties.memoryTypeCount; ++k) {
        if (!(types & (1u << k)) || (memory_properties.memoryTypes[k].propertyFlags & flags) != flags) continue;
        VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = size, .memoryTypeIndex = k};
        VkDeviceMemory memory;
        CHECK(vkAllocateMemory(dev, &info, NULL, &memory));
        return memory;
    }
    fprintf(stderr, "no memory type\n");
    exit(1);
}

typedef struct { VkBuffer buffer; VkDeviceMemory memory; uint8_t *bytes; } Buffer;
static Buffer make_buffer(VkDeviceSize size) {
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    Buffer result;
    CHECK(vkCreateBuffer(dev, &info, NULL, &result.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, result.buffer, &req);
    result.memory = allocate(req.size, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, result.buffer, result.memory, 0));
    CHECK(vkMapMemory(dev, result.memory, 0, VK_WHOLE_SIZE, 0, (void **)&result.bytes));
    memset(result.bytes, 0xee, (size_t)size);
    return result;
}

typedef struct { VkImage image; VkDeviceMemory memory; } Image;
static Image make_image(VkImageType type, VkFormat format, VkExtent3D extent, uint32_t levels, uint32_t layers, VkImageUsageFlags usage) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = type, .format = format, .extent = extent,
        .mipLevels = levels, .arrayLayers = layers, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage | VK_IMAGE_USAGE_HOST_TRANSFER_BIT_EXT};
    Image result;
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    result.memory = allocate(req.size, req.memoryTypeBits, 0);
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    return result;
}
static void drop_image(Image image) { vkDestroyImage(dev, image.image, NULL); vkFreeMemory(dev, image.memory, NULL); }

static PFN_vkCopyMemoryToImageEXT copy_to_image;
static PFN_vkCopyImageToMemoryEXT copy_from_image;
static PFN_vkCopyImageToImageEXT copy_image_to_image;
static PFN_vkTransitionImageLayoutEXT transition;
static PFN_vkGetImageSubresourceLayout2EXT subresource_layout2;

static void to_general(VkImage image, VkImageAspectFlags aspect) {
    VkHostImageLayoutTransitionInfoEXT info = {.sType = VK_STRUCTURE_TYPE_HOST_IMAGE_LAYOUT_TRANSITION_INFO_EXT, .image = image,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .subresourceRange = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
    CHECK(transition(dev, 1, &info));
}

static void host_write(VkImage image, const void *data, VkImageSubresourceLayers sub, VkOffset3D offset, VkExtent3D extent,
    uint32_t row_length, uint32_t image_height, VkHostImageCopyFlagsEXT flags) {
    VkMemoryToImageCopyEXT region = {.sType = VK_STRUCTURE_TYPE_MEMORY_TO_IMAGE_COPY_EXT, .pHostPointer = data,
        .memoryRowLength = row_length, .memoryImageHeight = image_height, .imageSubresource = sub, .imageOffset = offset,
        .imageExtent = extent};
    VkCopyMemoryToImageInfoEXT info = {.sType = VK_STRUCTURE_TYPE_COPY_MEMORY_TO_IMAGE_INFO_EXT, .flags = flags, .dstImage = image,
        .dstImageLayout = VK_IMAGE_LAYOUT_GENERAL, .regionCount = 1, .pRegions = &region};
    CHECK(copy_to_image(dev, &info));
}

static void host_read(VkImage image, void *data, VkImageSubresourceLayers sub, VkOffset3D offset, VkExtent3D extent,
    uint32_t row_length, uint32_t image_height, VkHostImageCopyFlagsEXT flags) {
    VkImageToMemoryCopyEXT region = {.sType = VK_STRUCTURE_TYPE_IMAGE_TO_MEMORY_COPY_EXT, .pHostPointer = data,
        .memoryRowLength = row_length, .memoryImageHeight = image_height, .imageSubresource = sub, .imageOffset = offset,
        .imageExtent = extent};
    VkCopyImageToMemoryInfoEXT info = {.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_MEMORY_INFO_EXT, .flags = flags, .srcImage = image,
        .srcImageLayout = VK_IMAGE_LAYOUT_GENERAL, .regionCount = 1, .pRegions = &region};
    CHECK(copy_from_image(dev, &info));
}

static VkQueue queue;
static VkCommandPool command_pool;

// Runs `record` on the device and waits.
static void run(void (*record)(VkCommandBuffer, void *), void *context) {
    VkCommandBufferAllocateInfo allocate_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &allocate_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(command, &begin));
    record(command, context);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
    vkFreeCommandBuffers(dev, command_pool, 1, &command);
}

// Copies a subresource's region of an image in GENERAL into a buffer at an offset, rows tight.
typedef struct { VkImage image; VkBuffer buffer; VkBufferImageCopy regions[8]; uint32_t count; } ToBuffer;
static void record_to_buffer(VkCommandBuffer command, void *context) {
    ToBuffer *copy = context;
    VkMemoryBarrier host_writes = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_HOST_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &host_writes, 0, NULL, 0, NULL);
    vkCmdCopyImageToBuffer(command, copy->image, VK_IMAGE_LAYOUT_GENERAL, copy->buffer, copy->count, copy->regions);
}

typedef struct { VkImage image; VkClearColorValue color; } Clear;
static void record_clear(VkCommandBuffer command, void *context) {
    Clear *clear = context;
    VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 2, 1};
    vkCmdClearColorImage(command, clear->image, VK_IMAGE_LAYOUT_GENERAL, &clear->color, 1, &range);
}

// Texel values: level, layer and position packed into RGBA8.
static uint32_t texel(uint32_t level, uint32_t layer, uint32_t x, uint32_t y) { return (level << 24) | (layer << 16) | (y << 8) | x; }

int main(void) {
    const int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[3];
    uint32_t enabled_count = 0;
    const int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    enabled[enabled_count++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip host image copy",
        .apiVersion = VK_API_VERSION_1_0};
    VkInstanceCreateInfo create = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pNext = validate ? &debug : NULL,
        .flags = portable ? VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR : 0, .pApplicationInfo = &app,
        .enabledLayerCount = validate ? 1 : 0, .ppEnabledLayerNames = &layer_name,
        .enabledExtensionCount = enabled_count, .ppEnabledExtensionNames = enabled};
    VkInstance instance;
    CHECK(vkCreateInstance(&create, NULL, &instance));
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    if (validate) {
        PFN_vkCreateDebugUtilsMessengerEXT make =
            (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT");
        if (!make) return 1;
        CHECK(make(instance, &debug, NULL, &messenger));
    }
    CHECK(vkEnumeratePhysicalDevices(instance, &count, NULL));
    VkPhysicalDevice *physical = calloc(count ? count : 1, sizeof *physical);
    CHECK(vkEnumeratePhysicalDevices(instance, &count, physical));
    VkPhysicalDevice adapter = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties props;
    const char *filter = getenv("TEZHIP_ADAPTER_CONTAINS");
    for (uint32_t i = 0; i < count && !adapter; ++i) {
        vkGetPhysicalDeviceProperties(physical[i], &props);
        if (!filter || strstr(props.deviceName, filter)) adapter = physical[i];
    }
    free(physical);
    if (!adapter) { fprintf(stderr, "no matching Vulkan device\n"); return 1; }

    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *names[4] = {"VK_EXT_host_image_copy", "VK_KHR_copy_commands2", "VK_KHR_format_feature_flags2", "VK_KHR_portability_subset"};
    for (int k = 0; k < 3; ++k) if (!has_extension(device_extensions, device_count, names[k])) { fprintf(stderr, "no %s\n", names[k]); return 1; }
    const int subset = has_extension(device_extensions, device_count, names[3]);
    free(device_extensions);
    // The extensions' queries, as a portability-subset device may be Vulkan 1.0.
    PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    PFN_vkGetPhysicalDeviceProperties2KHR properties2 =
        (PFN_vkGetPhysicalDeviceProperties2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2KHR");
    PFN_vkGetPhysicalDeviceFormatProperties2KHR format_properties2 =
        (PFN_vkGetPhysicalDeviceFormatProperties2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFormatProperties2KHR");
    if (!features2 || !properties2 || !format_properties2) { fprintf(stderr, "no physical-device queries\n"); return 1; }
    VkPhysicalDeviceHostImageCopyFeaturesEXT offered = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &offered};
    features2(adapter, &all);
    if (!offered.hostImageCopy) { fprintf(stderr, "hostImageCopy is not reported\n"); return 1; }
    // Properties: GENERAL among the copy layouts.
    VkImageLayout src_layouts[64], dst_layouts[64];
    VkPhysicalDeviceHostImageCopyPropertiesEXT copy_props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 props2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &copy_props};
    properties2(adapter, &props2);
    EXPECT(copy_props.copySrcLayoutCount > 0 && copy_props.copySrcLayoutCount <= 64 && copy_props.copyDstLayoutCount > 0 &&
        copy_props.copyDstLayoutCount <= 64);
    copy_props.pCopySrcLayouts = src_layouts; copy_props.pCopyDstLayouts = dst_layouts;
    properties2(adapter, &props2);
    int general_src = 0, general_dst = 0;
    for (uint32_t k = 0; k < copy_props.copySrcLayoutCount; ++k) general_src |= src_layouts[k] == VK_IMAGE_LAYOUT_GENERAL;
    for (uint32_t k = 0; k < copy_props.copyDstLayoutCount; ++k) general_dst |= dst_layouts[k] == VK_IMAGE_LAYOUT_GENERAL;
    EXPECT(general_src && general_dst);
    VkFormatProperties3KHR features3 = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3_KHR};
    VkFormatProperties2 format_props = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext = &features3};
    format_properties2(adapter, VK_FORMAT_R8G8B8A8_UNORM, &format_props);
    EXPECT(features3.optimalTilingFeatures & VK_FORMAT_FEATURE_2_HOST_IMAGE_TRANSFER_BIT_EXT);
    format_properties2(adapter, VK_FORMAT_D32_SFLOAT, &format_props);
    const int depth_copies = strstr(props.deviceName, "Tezhip") != NULL;
    EXPECT(!depth_copies || (features3.optimalTilingFeatures & VK_FORMAT_FEATURE_2_HOST_IMAGE_TRANSFER_BIT_EXT));

    VkPhysicalDeviceHostImageCopyFeaturesEXT host_copy = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_IMAGE_COPY_FEATURES_EXT,
        .hostImageCopy = VK_TRUE};
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &host_copy, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = subset ? 4 : 3, .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    vkGetDeviceQueue(dev, 0, 0, &queue);
    copy_to_image = (PFN_vkCopyMemoryToImageEXT)vkGetDeviceProcAddr(dev, "vkCopyMemoryToImageEXT");
    copy_from_image = (PFN_vkCopyImageToMemoryEXT)vkGetDeviceProcAddr(dev, "vkCopyImageToMemoryEXT");
    copy_image_to_image = (PFN_vkCopyImageToImageEXT)vkGetDeviceProcAddr(dev, "vkCopyImageToImageEXT");
    transition = (PFN_vkTransitionImageLayoutEXT)vkGetDeviceProcAddr(dev, "vkTransitionImageLayoutEXT");
    subresource_layout2 = (PFN_vkGetImageSubresourceLayout2EXT)vkGetDeviceProcAddr(dev, "vkGetImageSubresourceLayout2EXT");
    EXPECT(copy_to_image && copy_from_image && copy_image_to_image && transition && subresource_layout2);
    VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    CHECK(vkCreateCommandPool(dev, &pool_info, NULL, &command_pool));

    // The RGBA8 array image: level 0 is 16x16, level 1 8x8; three layers.
    const VkImageUsageFlags transfers = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    Image a = make_image(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, (VkExtent3D){16, 16, 1}, 2, 3, transfers);
    to_general(a.image, VK_IMAGE_ASPECT_COLOR_BIT);
    static uint32_t level0[16 * 16], level1[3][8 * 8], padded[2][6][8];
    for (uint32_t y = 0; y < 16; ++y) for (uint32_t x = 0; x < 16; ++x) level0[16 * y + x] = texel(0, 0, x, y);
    for (uint32_t l = 0; l < 3; ++l) for (uint32_t y = 0; y < 8; ++y) for (uint32_t x = 0; x < 8; ++x) level1[l][8 * y + x] = texel(1, l, x, y);
    host_write(a.image, level0, (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, (VkOffset3D){0, 0, 0},
        (VkExtent3D){16, 16, 1}, 0, 0, 0);
    host_write(a.image, level1, (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 3}, (VkOffset3D){0, 0, 0},
        (VkExtent3D){8, 8, 1}, 0, 0, 0);
    // The region of level 1 layers 1-2, rows 8 texels apart and layers 6 rows apart.
    for (uint32_t l = 0; l < 2; ++l) for (uint32_t y = 0; y < 6; ++y) for (uint32_t x = 0; x < 8; ++x) padded[l][y][x] = 0xa0000000u | (l << 16) | (y << 8) | x;
    host_write(a.image, padded, (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, 2}, (VkOffset3D){1, 1, 0},
        (VkExtent3D){5, 4, 1}, 8, 6, 0);
    Buffer back = make_buffer(4 * (16 * 16 + 3 * 8 * 8));
    ToBuffer copy = {.image = a.image, .buffer = back.buffer, .count = 2};
    copy.regions[0] = (VkBufferImageCopy){.bufferOffset = 0, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {16, 16, 1}};
    copy.regions[1] = (VkBufferImageCopy){.bufferOffset = 4 * 256, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 3}, .imageExtent = {8, 8, 1}};
    run(record_to_buffer, &copy);
    const uint32_t *words = (const uint32_t *)back.bytes;
    for (uint32_t k = 0; k < 256; ++k) if (words[k] != level0[k] && failures++ < 8) fprintf(stderr, "level 0 texel %u: %#x\n", k, words[k]);
    for (uint32_t l = 0; l < 3; ++l) for (uint32_t y = 0; y < 8; ++y) for (uint32_t x = 0; x < 8; ++x) {
        const int inside = l >= 1 && x >= 1 && x < 6 && y >= 1 && y < 5;
        const uint32_t want = inside ? padded[l - 1][y - 1][x - 1] : texel(1, l, x, y);
        const uint32_t got = words[256 + 64 * l + 8 * y + x];
        if (got != want && failures++ < 8) fprintf(stderr, "level 1 layer %u (%u, %u): %#x, expected %#x\n", l, x, y, got, want);
    }

    // The device clears level 0 layer 2; the host reads a region with rows 9 texels apart.
    Clear clear = {.image = a.image, .color = {.uint32 = {0, 0, 0, 0}}};
    clear.color.float32[0] = 1.0f; clear.color.float32[1] = 0.0f; clear.color.float32[2] = 1.0f; clear.color.float32[3] = 1.0f;
    run(record_clear, &clear);
    uint32_t region[3][9];
    memset(region, 0x55, sizeof region);
    host_read(a.image, region, (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 1}, (VkOffset3D){2, 5, 0},
        (VkExtent3D){6, 3, 1}, 9, 0, 0);
    for (uint32_t y = 0; y < 3; ++y) for (uint32_t x = 0; x < 9; ++x) {
        const uint32_t want = x < 6 ? 0xffff00ffu : 0x55555555u;
        if (region[y][x] != want && failures++ < 8) fprintf(stderr, "cleared (%u, %u): %#x, expected %#x\n", x, y, region[y][x], want);
    }

    // Image to image, and the memcpy layout.
    Image b = make_image(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, (VkExtent3D){16, 16, 1}, 2, 3, transfers);
    to_general(b.image, VK_IMAGE_ASPECT_COLOR_BIT);
    VkImageCopy2 image_region = {.sType = VK_STRUCTURE_TYPE_IMAGE_COPY_2, .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, 1},
        .srcOffset = {0, 0, 0}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 2, 1}, .dstOffset = {2, 3, 0}, .extent = {4, 4, 1}};
    VkCopyImageToImageInfoEXT image_copy = {.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_IMAGE_INFO_EXT, .srcImage = a.image,
        .srcImageLayout = VK_IMAGE_LAYOUT_GENERAL, .dstImage = b.image, .dstImageLayout = VK_IMAGE_LAYOUT_GENERAL, .regionCount = 1,
        .pRegions = &image_region};
    CHECK(copy_image_to_image(dev, &image_copy));
    uint32_t moved[8 * 8];
    host_read(b.image, moved, (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 1, 2, 1}, (VkOffset3D){0, 0, 0}, (VkExtent3D){8, 8, 1}, 0, 0, 0);
    for (uint32_t y = 3; y < 7; ++y) for (uint32_t x = 2; x < 6; ++x) {
        const uint32_t sx = x - 2, sy = y - 3;
        const int inside = sx >= 1 && sx < 6 && sy >= 1 && sy < 5;
        const uint32_t want = inside ? padded[0][sy - 1][sx - 1] : texel(1, 1, sx, sy);
        if (moved[8 * y + x] != want && failures++ < 8) fprintf(stderr, "image to image (%u, %u): %#x, expected %#x\n", x, y, moved[8 * y + x], want);
    }
    // The memcpy layout, between single-layer images (whole subresources).
    Image single = make_image(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, (VkExtent3D){16, 16, 1}, 1, 1, transfers);
    Image other = make_image(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, (VkExtent3D){16, 16, 1}, 1, 1, transfers);
    to_general(single.image, VK_IMAGE_ASPECT_COLOR_BIT);
    to_general(other.image, VK_IMAGE_ASPECT_COLOR_BIT);
    const VkImageSubresourceLayers whole = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    host_write(single.image, level0, whole, (VkOffset3D){0, 0, 0}, (VkExtent3D){16, 16, 1}, 0, 0, 0);
    VkSubresourceHostMemcpySizeEXT memcpy_size = {.sType = VK_STRUCTURE_TYPE_SUBRESOURCE_HOST_MEMCPY_SIZE_EXT};
    VkSubresourceLayout2EXT layout2 = {.sType = VK_STRUCTURE_TYPE_SUBRESOURCE_LAYOUT_2_EXT, .pNext = &memcpy_size};
    VkImageSubresource2EXT subresource2 = {.sType = VK_STRUCTURE_TYPE_IMAGE_SUBRESOURCE_2_EXT,
        .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0}};
    subresource_layout2(dev, single.image, &subresource2, &layout2);
    EXPECT(memcpy_size.size >= 16 * 16 * 4);
    uint8_t *opaque = malloc((size_t)memcpy_size.size);
    host_read(single.image, opaque, whole, (VkOffset3D){0, 0, 0}, (VkExtent3D){16, 16, 1}, 0, 0, VK_HOST_IMAGE_COPY_MEMCPY_EXT);
    host_write(other.image, opaque, whole, (VkOffset3D){0, 0, 0}, (VkExtent3D){16, 16, 1}, 0, 0, VK_HOST_IMAGE_COPY_MEMCPY_EXT);
    free(opaque);
    uint32_t through[16 * 16];
    host_read(other.image, through, whole, (VkOffset3D){0, 0, 0}, (VkExtent3D){16, 16, 1}, 0, 0, 0);
    for (uint32_t k = 0; k < 256; ++k) if (through[k] != level0[k] && failures++ < 8) fprintf(stderr, "memcpy texel %u: %#x\n", k, through[k]);
    drop_image(other); drop_image(single);

    // A BC1 image of 8x8 texels (2x2 blocks of 8 bytes), back by a device copy.
    Image bc = make_image(VK_IMAGE_TYPE_2D, VK_FORMAT_BC1_RGBA_UNORM_BLOCK, (VkExtent3D){8, 8, 1}, 1, 1, transfers);
    to_general(bc.image, VK_IMAGE_ASPECT_COLOR_BIT);
    uint8_t blocks[4 * 8];
    for (int k = 0; k < 32; ++k) blocks[k] = (uint8_t)(k * 13 + 5);
    host_write(bc.image, blocks, (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, (VkOffset3D){0, 0, 0}, (VkExtent3D){8, 8, 1}, 0, 0, 0);
    ToBuffer bc_copy = {.image = bc.image, .buffer = back.buffer, .count = 1};
    bc_copy.regions[0] = (VkBufferImageCopy){.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {8, 8, 1}};
    run(record_to_buffer, &bc_copy);
    if (memcmp(back.bytes, blocks, sizeof blocks) && failures++ < 8) fprintf(stderr, "BC1 blocks differ\n");

    // A D32 image's depths, in and out on the host, on Tezhip's drivers.
    if (depth_copies) {
        Image depth = make_image(VK_IMAGE_TYPE_2D, VK_FORMAT_D32_SFLOAT, (VkExtent3D){8, 8, 1}, 1, 1, transfers);
        to_general(depth.image, VK_IMAGE_ASPECT_DEPTH_BIT);
        float depths[64], depths_back[64];
        for (int k = 0; k < 64; ++k) depths[k] = (float)k / 64.0f;
        host_write(depth.image, depths, (VkImageSubresourceLayers){VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, (VkOffset3D){0, 0, 0},
            (VkExtent3D){8, 8, 1}, 0, 0, 0);
        host_read(depth.image, depths_back, (VkImageSubresourceLayers){VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, (VkOffset3D){0, 0, 0},
            (VkExtent3D){8, 8, 1}, 0, 0, 0);
        if (memcmp(depths, depths_back, sizeof depths) && failures++ < 8) fprintf(stderr, "D32 depths differ\n");
        drop_image(depth);
    }

    // A 3D image of 4x4x4: slices 1-2 written as one region with padded slices, back by a device copy.
    Image volume = make_image(VK_IMAGE_TYPE_3D, VK_FORMAT_R8G8B8A8_UNORM, (VkExtent3D){4, 4, 4}, 1, 1, transfers);
    to_general(volume.image, VK_IMAGE_ASPECT_COLOR_BIT);
    static uint32_t zeros[64], slices[2][5][4];
    host_write(volume.image, zeros, (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, (VkOffset3D){0, 0, 0}, (VkExtent3D){4, 4, 4}, 0, 0, 0);
    for (uint32_t z = 0; z < 2; ++z) for (uint32_t y = 0; y < 5; ++y) for (uint32_t x = 0; x < 4; ++x) slices[z][y][x] = 0xc0000000u | (z << 16) | (y << 8) | x;
    host_write(volume.image, slices, (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, (VkOffset3D){0, 0, 1}, (VkExtent3D){4, 4, 2}, 0, 5, 0);
    ToBuffer volume_copy = {.image = volume.image, .buffer = back.buffer, .count = 1};
    volume_copy.regions[0] = (VkBufferImageCopy){.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {4, 4, 4}};
    run(record_to_buffer, &volume_copy);
    for (uint32_t z = 0; z < 4; ++z) for (uint32_t y = 0; y < 4; ++y) for (uint32_t x = 0; x < 4; ++x) {
        const uint32_t want = z >= 1 && z < 3 ? slices[z - 1][y][x] : 0u;
        const uint32_t got = words[16 * z + 4 * y + x];
        if (got != want && failures++ < 8) fprintf(stderr, "3D (%u, %u, %u): %#x, expected %#x\n", x, y, z, got, want);
    }

    drop_image(volume); drop_image(bc); drop_image(b); drop_image(a);
    vkDestroyBuffer(dev, back.buffer, NULL);
    vkFreeMemory(dev, back.memory, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (failures) { fprintf(stderr, "%d texels wrong\n", failures); return 1; }
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    printf("host image copy: writes, reads, image to image and memcpy layouts of array, BC1, D32 and 3D images on %s\n", props.deviceName);
    return 0;
}
