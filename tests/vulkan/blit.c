// Scaled image copies (vkCmdBlitImage) on a Vulkan driver, every result checked:
//  - nearest, twice the size and mirrored on both axes: an 8x8 RGBA8 pattern onto the top
//    16x16 of a 16x20 image, whose last four rows keep their clear color;
//  - nearest, a 6x3 rectangle at (1, 2) onto an 8x5 one at (3, 1) of a 12x8 image, mirrored
//    horizontally (scales of 3/4 and 3/5, so no pixel centre maps onto a texel edge);
//  - linear, level 0 to level 1 to level 2 of layer 1 of an image of 3 levels and 2 layers,
//    each texel the mean of four (within 1), while layer 0's level 1 keeps its clear;
//  - nearest, a 4x4 R32_UINT image onto one three times larger, integers kept exactly;
//  - sRGB decoded into UNORM, and UNORM encoded into sRGB, 1:1 (within 1);
//  - 3D: a 4x4x8 volume onto 4 slices with depth mirrored (nearest, each slice from source
//    slice 7 - 2k), its slice 2 onto a 2D image, a 2D image onto slices 1 and 2 of a cleared
//    volume, and the volume onto 2 slices linearly, each the mean of two source slices.
// The driver must report the blit features for those formats and linear filtering for
// RGBA8. Images stay in the general layout, with a barrier between dependent transfers.
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties memory_properties;

static VkDeviceMemory bind(VkMemoryRequirements req, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i)
        if ((req.memoryTypeBits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & flags) == flags) {
            VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = i};
            VkDeviceMemory memory;
            CHECK(vkAllocateMemory(dev, &info, NULL, &memory));
            return memory;
        }
    fprintf(stderr, "no memory type\n");
    exit(1);
}
typedef struct { VkImage image; VkDeviceMemory memory; } Image;
static Image make_image(VkFormat format, uint32_t width, uint32_t height, uint32_t levels, uint32_t layers) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {width, height, 1}, .mipLevels = levels, .arrayLayers = layers, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    Image result;
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    result.memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    return result;
}
static VkCommandBuffer cmd;
// Makes the transfers so far visible to those that follow.
static void transfer_barrier(void) {
    VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &barrier, 0, NULL, 0, NULL);
}
static void blit(Image from, uint32_t from_level, uint32_t from_layer, int x0, int y0, int x1, int y1, Image to, uint32_t to_level,
                 uint32_t to_layer, int u0, int v0, int u1, int v1, VkFilter filter) {
    VkImageBlit region = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, from_level, from_layer, 1},
        .srcOffsets = {{x0, y0, 0}, {x1, y1, 1}}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, to_level, to_layer, 1},
        .dstOffsets = {{u0, v0, 0}, {u1, v1, 1}}};
    vkCmdBlitImage(cmd, from.image, VK_IMAGE_LAYOUT_GENERAL, to.image, VK_IMAGE_LAYOUT_GENERAL, 1, &region, filter);
}
// A 4x4 volume of `depth` slices, one level.
static Image make_volume(uint32_t depth) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_3D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {4, 4, depth}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    Image result;
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    result.memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    return result;
}
// A 4x4 blit between depth ranges (z0 to z1 of `from`, w0 to w1 of `to`).
static void blit_depth(Image from, int z0, int z1, Image to, int w0, int w1, VkFilter filter) {
    VkImageBlit region = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{0, 0, z0}, {4, 4, z1}},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{0, 0, w0}, {4, 4, w1}}};
    vkCmdBlitImage(cmd, from.image, VK_IMAGE_LAYOUT_GENERAL, to.image, VK_IMAGE_LAYOUT_GENERAL, 1, &region, filter);
}
// A whole 4x4 volume of `depth` slices to or from the buffer.
static void copy_volume(Image image, uint32_t depth, VkBuffer buffer, VkDeviceSize at, int upload) {
    VkBufferImageCopy region = {.bufferOffset = at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {4, 4, depth}};
    if (upload) vkCmdCopyBufferToImage(cmd, buffer, image.image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
    else vkCmdCopyImageToBuffer(cmd, image.image, VK_IMAGE_LAYOUT_GENERAL, buffer, 1, &region);
}
static void copy(Image image, uint32_t level, uint32_t layer, uint32_t width, uint32_t height, VkBuffer buffer, VkDeviceSize at,
                 int upload) {
    VkBufferImageCopy region = {.bufferOffset = at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, layer, 1},
        .imageExtent = {width, height, 1}};
    if (upload) vkCmdCopyBufferToImage(cmd, buffer, image.image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
    else vkCmdCopyImageToBuffer(cmd, image.image, VK_IMAGE_LAYOUT_GENERAL, buffer, 1, &region);
}
static float srgb_decode(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static float srgb_encode(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1 / 2.4f) - 0.055f; }

static int wrong;
static void expect(const char *what, int x, int y, const uint8_t *got, const uint8_t *want, int tolerance) {
    for (int c = 0; c < 4; ++c)
        if (abs(got[c] - want[c]) > tolerance) {
            if (wrong++ < 12)
                fprintf(stderr, "%s (%d,%d): got %u %u %u %u, expected %u %u %u %u\n", what, x, y, got[0], got[1], got[2], got[3],
                    want[0], want[1], want[2], want[3]);
            return;
        }
}

static atomic_uint validation_errors;
static VKAPI_ATTR VkBool32 VKAPI_CALL validation_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT types, const VkDebugUtilsMessengerCallbackDataEXT *data, void *owner) {
    (void)types; (void)owner;
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        fprintf(stderr, "Vulkan validation: %s\n", data->pMessage);
        atomic_fetch_add(&validation_errors, 1);
    }
    return VK_FALSE;
}
static int has_extension(const VkExtensionProperties *list, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; ++i) if (!strcmp(list[i].extensionName, name)) return 1;
    return 0;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[3];
    uint32_t enabled_count = 0;
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) {
        enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
        enabled[enabled_count++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
    }
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip blit",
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
    const char *filter = getenv("TEZHIP_ADAPTER_CONTAINS");
    for (uint32_t i = 0; i < count && !adapter; ++i) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(physical[i], &props);
        if (!filter || strstr(props.deviceName, filter)) adapter = physical[i];
    }
    free(physical);
    if (!adapter) { fprintf(stderr, "no matching Vulkan device\n"); return 1; }
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(adapter, &props);
    const VkFormatFeatureFlags blit_features = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
    const VkFormat needed[3] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R32_UINT};
    for (int i = 0; i < 3; ++i) {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(adapter, needed[i], &fp);
        const VkFormatFeatureFlags want = blit_features | (i == 0 ? VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT : 0);
        if ((fp.optimalTilingFeatures & want) != want) {
            fprintf(stderr, "format %d lacks the blit features\n", needed[i]);
            return 1;
        }
    }
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *subset = "VK_KHR_portability_subset";
    int needs_subset = has_extension(device_extensions, device_count, subset);
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    enum { image_count = 15 };
    Image source = make_image(VK_FORMAT_R8G8B8A8_UNORM, 8, 8, 3, 2);
    Image wide = make_image(VK_FORMAT_R8G8B8A8_UNORM, 16, 20, 1, 1);
    Image odd = make_image(VK_FORMAT_R8G8B8A8_UNORM, 12, 8, 1, 1);
    Image ints = make_image(VK_FORMAT_R32_UINT, 4, 4, 1, 1);
    Image ints_big = make_image(VK_FORMAT_R32_UINT, 12, 12, 1, 1);
    Image srgb_in = make_image(VK_FORMAT_R8G8B8A8_SRGB, 4, 4, 1, 1);
    Image unorm_out = make_image(VK_FORMAT_R8G8B8A8_UNORM, 4, 4, 1, 1);
    Image unorm_in = make_image(VK_FORMAT_R8G8B8A8_UNORM, 4, 4, 1, 1);
    Image srgb_out = make_image(VK_FORMAT_R8G8B8A8_SRGB, 4, 4, 1, 1);
    Image volume = make_volume(8), halved = make_volume(4), filled = make_volume(4), blended = make_volume(2);
    Image slice = make_image(VK_FORMAT_R8G8B8A8_UNORM, 4, 4, 1, 1), flat = make_image(VK_FORMAT_R8G8B8A8_UNORM, 4, 4, 1, 1);
    Image images[image_count] = {source, wide, odd, ints, ints_big, srgb_in, unorm_out, unorm_in, srgb_out, volume, halved, filled,
        blended, slice, flat};

    // One buffer: the uploads (pattern 0 for layer 0, pattern 1 for layer 1, the integers,
    // the sRGB and UNORM bytes), then the readbacks.
    enum { p0 = 0, p1 = 256, up_ints = 512, up_srgb = 576, up_unorm = 640, rb_wide = 704, rb_odd = rb_wide + 16 * 20 * 4,
           rb_l0m1 = rb_odd + 12 * 8 * 4, rb_l1m1 = rb_l0m1 + 64, rb_l1m2 = rb_l1m1 + 64, rb_ints = rb_l1m2 + 16,
           rb_unorm = rb_ints + 12 * 12 * 4, rb_srgb = rb_unorm + 64, up_volume = rb_srgb + 64, up_flat = up_volume + 512,
           rb_halved = up_flat + 64, rb_slice = rb_halved + 256, rb_filled = rb_slice + 64, rb_blended = rb_filled + 256,
           total = rb_blended + 128 };
    VkBufferCreateInfo bc = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = total,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer buffer;
    CHECK(vkCreateBuffer(dev, &bc, NULL, &buffer));
    VkMemoryRequirements breq;
    vkGetBufferMemoryRequirements(dev, buffer, &breq);
    VkDeviceMemory buffer_memory = bind(breq, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, buffer, buffer_memory, 0));
    uint8_t *mapped;
    CHECK(vkMapMemory(dev, buffer_memory, 0, VK_WHOLE_SIZE, 0, (void **)&mapped));
    memset(mapped, 0, total);
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) {
        uint8_t *a = mapped + p0 + 4 * (y * 8 + x), *b = mapped + p1 + 4 * (y * 8 + x);
        a[0] = (uint8_t)(x * 32 + 5), a[1] = (uint8_t)(y * 32 + 7), a[2] = (uint8_t)((x ^ y) * 16 + 3), a[3] = 255;
        b[0] = (uint8_t)(x * 20 + 10), b[1] = (uint8_t)(y * 20 + 20), b[2] = (uint8_t)(200 - x * 10 - y * 3), b[3] = 128;
    }
    // Volume texel (x, y, z): (60x + 3, 60y + 5, 30z + 7, 255); the flat image (40x + 9, 40y + 11, 99, 200).
    for (int z = 0; z < 8; ++z) for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
        uint8_t *v = mapped + up_volume + 4 * ((z * 4 + y) * 4 + x);
        v[0] = (uint8_t)(60 * x + 3), v[1] = (uint8_t)(60 * y + 5), v[2] = (uint8_t)(30 * z + 7), v[3] = 255;
        if (z == 0) {
            uint8_t *f = mapped + up_flat + 4 * (y * 4 + x);
            f[0] = (uint8_t)(40 * x + 9), f[1] = (uint8_t)(40 * y + 11), f[2] = 99, f[3] = 200;
        }
    }
    for (uint32_t i = 0; i < 16; ++i) {
        const uint32_t value = 1000 + i;
        memcpy(mapped + up_ints + 4 * i, &value, 4);
        for (int c = 0; c < 3; ++c) mapped[up_srgb + 4 * i + c] = mapped[up_unorm + 4 * i + c] = (uint8_t)(16 * i + 8 + c * 2);
        mapped[up_srgb + 4 * i + 3] = mapped[up_unorm + 4 * i + 3] = 77;
    }

    VkCommandPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &pc, NULL, &command_pool));
    VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    CHECK(vkAllocateCommandBuffers(dev, &ca, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkImageMemoryBarrier general[image_count];
    for (int i = 0; i < image_count; ++i)
        general[i] = (VkImageMemoryBarrier){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = images[i].image,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, image_count,
        general);
    // Clears: magenta for wide and odd, grey for every level and layer of source.
    const VkClearColorValue magenta = {.float32 = {1, 0, 1, 1}}, grey = {.float32 = {0.502f, 0.502f, 0.502f, 0.502f}};
    const VkImageSubresourceRange everything = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    vkCmdClearColorImage(cmd, wide.image, VK_IMAGE_LAYOUT_GENERAL, &magenta, 1, &everything);
    vkCmdClearColorImage(cmd, odd.image, VK_IMAGE_LAYOUT_GENERAL, &magenta, 1, &everything);
    vkCmdClearColorImage(cmd, source.image, VK_IMAGE_LAYOUT_GENERAL, &grey, 1, &everything);
    vkCmdClearColorImage(cmd, filled.image, VK_IMAGE_LAYOUT_GENERAL, &magenta, 1, &everything);
    transfer_barrier();
    copy_volume(volume, 8, buffer, up_volume, 1);
    copy(flat, 0, 0, 4, 4, buffer, up_flat, 1);
    copy(source, 0, 0, 8, 8, buffer, p0, 1);
    copy(source, 0, 1, 8, 8, buffer, p1, 1);
    copy(ints, 0, 0, 4, 4, buffer, up_ints, 1);
    copy(srgb_in, 0, 0, 4, 4, buffer, up_srgb, 1);
    copy(unorm_in, 0, 0, 4, 4, buffer, up_unorm, 1);
    transfer_barrier();
    blit(source, 0, 0, 0, 0, 8, 8, wide, 0, 0, 16, 16, 0, 0, VK_FILTER_NEAREST);
    blit(source, 0, 0, 1, 2, 7, 5, odd, 0, 0, 11, 1, 3, 6, VK_FILTER_NEAREST);
    blit(source, 0, 1, 0, 0, 8, 8, source, 1, 1, 0, 0, 4, 4, VK_FILTER_LINEAR);
    blit(ints, 0, 0, 0, 0, 4, 4, ints_big, 0, 0, 0, 0, 12, 12, VK_FILTER_NEAREST);
    blit(srgb_in, 0, 0, 0, 0, 4, 4, unorm_out, 0, 0, 0, 0, 4, 4, VK_FILTER_NEAREST);
    blit(unorm_in, 0, 0, 0, 0, 4, 4, srgb_out, 0, 0, 0, 0, 4, 4, VK_FILTER_NEAREST);
    blit_depth(volume, 0, 8, halved, 4, 0, VK_FILTER_NEAREST);
    blit_depth(volume, 2, 3, slice, 0, 1, VK_FILTER_NEAREST);
    blit_depth(flat, 0, 1, filled, 1, 3, VK_FILTER_NEAREST);
    blit_depth(volume, 0, 8, blended, 0, 2, VK_FILTER_LINEAR);
    transfer_barrier();
    blit(source, 1, 1, 0, 0, 4, 4, source, 2, 1, 0, 0, 2, 2, VK_FILTER_LINEAR);
    transfer_barrier();
    copy(wide, 0, 0, 16, 20, buffer, rb_wide, 0);
    copy(odd, 0, 0, 12, 8, buffer, rb_odd, 0);
    copy(source, 1, 0, 4, 4, buffer, rb_l0m1, 0);
    copy(source, 1, 1, 4, 4, buffer, rb_l1m1, 0);
    copy(source, 2, 1, 2, 2, buffer, rb_l1m2, 0);
    copy(ints_big, 0, 0, 12, 12, buffer, rb_ints, 0);
    copy(unorm_out, 0, 0, 4, 4, buffer, rb_unorm, 0);
    copy(srgb_out, 0, 0, 4, 4, buffer, rb_srgb, 0);
    copy_volume(halved, 4, buffer, rb_halved, 0);
    copy(slice, 0, 0, 4, 4, buffer, rb_slice, 0);
    copy_volume(filled, 4, buffer, rb_filled, 0);
    copy_volume(blended, 2, buffer, rb_blended, 0);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkFenceCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fc, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 5000000000ull));

    const uint8_t magenta_bytes[4] = {255, 0, 255, 255}, grey_bytes[4] = {128, 128, 128, 128};
    // Twice the size, mirrored on both axes; the last four rows keep the clear.
    for (int y = 0; y < 20; ++y) for (int x = 0; x < 16; ++x) {
        const uint8_t *want = y < 16 ? mapped + p0 + 4 * ((7 - y / 2) * 8 + (7 - x / 2)) : magenta_bytes;
        expect("mirrored", x, y, mapped + rb_wide + 4 * (y * 16 + x), want, 0);
    }
    // (1, 2)-(7, 5) onto (11, 1)-(3, 6): x mirrored at 3/4, y at 3/5.
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 12; ++x) {
        const uint8_t *want = magenta_bytes;
        if (x >= 3 && x < 11 && y >= 1 && y < 6) {
            const int sx = 1 + (int)floor((10.5 - x) * 0.75), sy = 2 + (int)floor((y - 0.5) * 0.6);
            want = mapped + p0 + 4 * (sy * 8 + sx);
        }
        expect("scaled", x, y, mapped + rb_odd + 4 * (y * 12 + x), want, 0);
    }
    // Linear halvings: each texel the mean of the four it covers; layer 0 untouched.
    for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
        uint8_t want[4];
        for (int c = 0; c < 4; ++c) {
            int sum = 0;
            for (int k = 0; k < 4; ++k) sum += mapped[p1 + 4 * ((2 * y + k / 2) * 8 + 2 * x + k % 2) + c];
            want[c] = (uint8_t)((sum + 2) / 4);
        }
        expect("level 1", x, y, mapped + rb_l1m1 + 4 * (y * 4 + x), want, 1);
        expect("layer 0 level 1", x, y, mapped + rb_l0m1 + 4 * (y * 4 + x), grey_bytes, 0);
    }
    for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) {
        uint8_t want[4];
        for (int c = 0; c < 4; ++c) {
            int sum = 0;
            for (int k = 0; k < 4; ++k) sum += mapped[rb_l1m1 + 4 * ((2 * y + k / 2) * 4 + 2 * x + k % 2) + c];
            want[c] = (uint8_t)((sum + 2) / 4);
        }
        expect("level 2", x, y, mapped + rb_l1m2 + 4 * (y * 2 + x), want, 1);
    }
    // Integers, three times larger.
    for (int y = 0; y < 12; ++y) for (int x = 0; x < 12; ++x) {
        uint32_t got;
        memcpy(&got, mapped + rb_ints + 4 * (y * 12 + x), 4);
        const uint32_t want = 1000 + (uint32_t)((y / 3) * 4 + x / 3);
        if (got != want && wrong++ < 12) fprintf(stderr, "integers (%d,%d): got %u, expected %u\n", x, y, got, want);
    }
    // sRGB decoded and encoded; alpha is linear in both.
    for (int i = 0; i < 16; ++i) {
        uint8_t decoded[4], encoded[4];
        for (int c = 0; c < 3; ++c) {
            const float value = mapped[up_srgb + 4 * i + c] / 255.0f;
            decoded[c] = (uint8_t)lroundf(srgb_decode(value) * 255);
            encoded[c] = (uint8_t)lroundf(srgb_encode(value) * 255);
        }
        decoded[3] = encoded[3] = 77;
        expect("sRGB to UNORM", i % 4, i / 4, mapped + rb_unorm + 4 * i, decoded, 1);
        expect("UNORM to sRGB", i % 4, i / 4, mapped + rb_srgb + 4 * i, encoded, 1);
    }
    // 3D: each blitted slice keeps the volume's x and y; its z is the source slice's.
    for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) {
        const uint8_t r = (uint8_t)(60 * x + 3), g = (uint8_t)(60 * y + 5);
        for (int k = 0; k < 4; ++k) {
            const uint8_t halved_want[4] = {r, g, (uint8_t)(30 * (7 - 2 * k) + 7), 255};
            expect("3D halved, depth mirrored", x, y + 4 * k, mapped + rb_halved + 4 * ((k * 4 + y) * 4 + x), halved_want, 0);
            const uint8_t flat_want[4] = {(uint8_t)(40 * x + 9), (uint8_t)(40 * y + 11), 99, 200};
            expect("2D into 3D slices", x, y + 4 * k, mapped + rb_filled + 4 * ((k * 4 + y) * 4 + x),
                k == 1 || k == 2 ? flat_want : magenta_bytes, 0);
        }
        const uint8_t slice_want[4] = {r, g, 30 * 2 + 7, 255};
        expect("3D slice into 2D", x, y, mapped + rb_slice + 4 * (y * 4 + x), slice_want, 0);
        // Linear in depth: slice k samples z = 2 + 4k, between source slices 1 + 4k and 2 + 4k.
        for (int k = 0; k < 2; ++k) {
            const uint8_t blended_want[4] = {r, g, (uint8_t)(30 * (1 + 4 * k) + 7 + 15), 255};
            expect("3D linear in depth", x, y + 4 * k, mapped + rb_blended + 4 * ((k * 4 + y) * 4 + x), blended_want, 1);
        }
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyBuffer(dev, buffer, NULL);
    vkFreeMemory(dev, buffer_memory, NULL);
    for (int i = 0; i < image_count; ++i) {
        vkDestroyImage(dev, images[i].image, NULL);
        vkFreeMemory(dev, images[i].memory, NULL);
    }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy) destroy(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (wrong || atomic_load(&validation_errors)) {
        fprintf(stderr, "%d checks wrong, %u validation errors\n", wrong, atomic_load(&validation_errors));
        return 1;
    }
    printf("blit: mirrored, scaled, filtered between levels and layers, integer and sRGB blits read back\n");
    return 0;
}
