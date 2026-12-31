// Copies from the extensible structures (VK_KHR_copy_commands2), 64-bit format features
// (VK_KHR_format_feature_flags2) and the tools query (VK_EXT_tooling_info) on a Vulkan
// driver, every result checked. Each copy command takes more regions than Tezhip converts at
// once (16), so its regions span chunks:
//  - vkCmdCopyBufferToImage2KHR uploads a 32x32 RGBA8 pattern a row a region (32 regions),
//    rows reversed;
//  - vkCmdCopyImage2KHR copies its rows 0-19 into another image's rows 19-0 (20 regions),
//    the rows after keeping that image's clear;
//  - vkCmdBlitImage2KHR blits that image's columns 0-16 into a third image's columns 16-0,
//    each turned upside down (17 regions), the columns after keeping the clear;
//  - vkCmdCopyImageToBuffer2KHR reads the third image back a row a region (32 regions);
//  - vkCmdCopyBuffer2KHR gathers 40 words from scattered places (40 regions);
//  - vkCmdResolveImage2KHR resolves 17 2x2 squares of a cleared 4-sample image into an image
//    cleared to another color (17 regions), read back whole.
// VkFormatProperties3 holds VkFormatProperties' bits, and on a device reporting
// shaderStorageImageReadWithoutFormat and WriteWithoutFormat the storage formats' bits for
// reading and writing without a format; the tools query answers (none on Tezhip without the
// layer).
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

enum { side = 32, row_bytes = side * 4, image_bytes = side * row_bytes };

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
static Image make_image(VkSampleCountFlagBits samples) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = samples,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
        (samples != VK_SAMPLE_COUNT_1_BIT ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0)};
    Image result;
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    result.memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    return result;
}
static VkCommandBuffer cmd;
static void transfer_barrier(void) {
    VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &barrier, 0, NULL, 0, NULL);
}
static void clear(Image image, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    VkClearColorValue color = {.float32 = {r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f}};
    VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd, image.image, VK_IMAGE_LAYOUT_GENERAL, &color, 1, &range);
}
static const VkImageSubresourceLayers color_layers = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};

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

// The uploaded pattern's texel (x, y).
static void pattern(int x, int y, uint8_t *out) {
    out[0] = (uint8_t)(x * 8 + 1); out[1] = (uint8_t)(y * 8 + 2); out[2] = (uint8_t)((x * 31 + y * 17) & 0xff); out[3] = 255;
}

static int wrong;
static void expect(const char *what, int x, int y, const uint8_t *got, const uint8_t *want) {
    if (!memcmp(got, want, 4)) return;
    if (wrong++ < 12)
        fprintf(stderr, "%s (%d,%d): got %u %u %u %u, expected %u %u %u %u\n", what, x, y, got[0], got[1], got[2], got[3],
            want[0], want[1], want[2], want[3]);
}

int main(void) {
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    // VK_KHR_get_physical_device_properties2 for the format query, which a 1.0 device (Tezhip
    // over host Vulkan 1.0) takes only by the extension's name.
    const char *enabled[3] = {VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME};
    uint32_t enabled_count = 1;
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip copies 2",
        .apiVersion = VK_API_VERSION_1_1};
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
    const int tezhip = strstr(props.deviceName, "Tezhip") != NULL;

    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *names[4] = {"VK_KHR_copy_commands2", "VK_KHR_format_feature_flags2", "VK_EXT_tooling_info"};
    for (int k = 0; k < 3; ++k)
        if (!has_extension(device_extensions, device_count, names[k])) { fprintf(stderr, "%s is not offered\n", names[k]); return 1; }
    uint32_t name_count = 3;
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) names[name_count++] = "VK_KHR_portability_subset";
    free(device_extensions);

    // The tools between the application and the driver: the layer's own when validating.
    PFN_vkGetPhysicalDeviceToolPropertiesEXT tools =
        (PFN_vkGetPhysicalDeviceToolPropertiesEXT)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceToolPropertiesEXT");
    EXPECT(tools != NULL);
    uint32_t tool_count = 99;
    CHECK(tools(adapter, &tool_count, NULL));
    if (tezhip && !validate) EXPECT(tool_count == 0);

    // 64-bit format features: VkFormatProperties' bits, then the storage formats' bits for
    // reading and writing without a format where the device reports those features, and
    // depth comparison for a sampled depth format.
    VkPhysicalDeviceFeatures features;
    vkGetPhysicalDeviceFeatures(adapter, &features);
    PFN_vkGetPhysicalDeviceFormatProperties2KHR format_properties2 =
        (PFN_vkGetPhysicalDeviceFormatProperties2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFormatProperties2KHR");
    EXPECT(format_properties2 != NULL);
    const VkFormat formats[3] = {VK_FORMAT_R32_UINT, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT};
    for (int f = 0; f < 3; ++f) {
        VkFormatProperties3 three = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
        VkFormatProperties2 two = {.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext = &three};
        format_properties2(adapter, formats[f], &two);
        const VkFormatProperties one = two.formatProperties;
        EXPECT((three.linearTilingFeatures & 0x7fffffffu) == (one.linearTilingFeatures & 0x7fffffffu));
        EXPECT((three.optimalTilingFeatures & 0x7fffffffu) == (one.optimalTilingFeatures & 0x7fffffffu));
        EXPECT((three.bufferFeatures & 0x7fffffffu) == (one.bufferFeatures & 0x7fffffffu));
        if (one.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) {
            if (features.shaderStorageImageReadWithoutFormat)
                EXPECT(three.optimalTilingFeatures & VK_FORMAT_FEATURE_2_STORAGE_READ_WITHOUT_FORMAT_BIT);
            if (features.shaderStorageImageWriteWithoutFormat)
                EXPECT(three.optimalTilingFeatures & VK_FORMAT_FEATURE_2_STORAGE_WRITE_WITHOUT_FORMAT_BIT);
        }
        if (formats[f] == VK_FORMAT_D32_SFLOAT && (one.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
            EXPECT(three.optimalTilingFeatures & VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT);
        if (formats[f] == VK_FORMAT_R32_UINT && tezhip) {
            EXPECT(three.optimalTilingFeatures & VK_FORMAT_FEATURE_2_STORAGE_READ_WITHOUT_FORMAT_BIT);
            EXPECT(three.bufferFeatures & VK_FORMAT_FEATURE_2_STORAGE_WRITE_WITHOUT_FORMAT_BIT);
        }
    }

    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    PFN_vkCmdCopyBuffer2KHR copy_buffer2 = (PFN_vkCmdCopyBuffer2KHR)vkGetDeviceProcAddr(dev, "vkCmdCopyBuffer2KHR");
    PFN_vkCmdCopyImage2KHR copy_image2 = (PFN_vkCmdCopyImage2KHR)vkGetDeviceProcAddr(dev, "vkCmdCopyImage2KHR");
    PFN_vkCmdCopyBufferToImage2KHR upload2 = (PFN_vkCmdCopyBufferToImage2KHR)vkGetDeviceProcAddr(dev, "vkCmdCopyBufferToImage2KHR");
    PFN_vkCmdCopyImageToBuffer2KHR download2 = (PFN_vkCmdCopyImageToBuffer2KHR)vkGetDeviceProcAddr(dev, "vkCmdCopyImageToBuffer2KHR");
    PFN_vkCmdBlitImage2KHR blit2 = (PFN_vkCmdBlitImage2KHR)vkGetDeviceProcAddr(dev, "vkCmdBlitImage2KHR");
    PFN_vkCmdResolveImage2KHR resolve2 = (PFN_vkCmdResolveImage2KHR)vkGetDeviceProcAddr(dev, "vkCmdResolveImage2KHR");
    EXPECT(copy_buffer2 && copy_image2 && upload2 && download2 && blit2 && resolve2);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // One host-visible buffer: the upload, the readback, the resolve's readback, the words
    // and their gathered copies.
    enum { up = 0, down = up + image_bytes, resolved_down = down + image_bytes, words = resolved_down + image_bytes,
           word_count = 256, gathered = words + word_count * 4, gather_count = 40, total = gathered + gather_count * 4 };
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
    memset(mapped, 0xcd, total);
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) pattern(x, y, mapped + up + y * row_bytes + x * 4);
    uint32_t *word_values = (uint32_t *)(mapped + words);
    for (int k = 0; k < word_count; ++k) word_values[k] = 0x9e3779b9u * (uint32_t)(k + 1);

    Image uploaded = make_image(VK_SAMPLE_COUNT_1_BIT), copied = make_image(VK_SAMPLE_COUNT_1_BIT),
          blitted = make_image(VK_SAMPLE_COUNT_1_BIT), many = make_image(VK_SAMPLE_COUNT_4_BIT), resolved = make_image(VK_SAMPLE_COUNT_1_BIT);
    Image images[5] = {uploaded, copied, blitted, many, resolved};

    VkCommandPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(dev, &pc, NULL, &pool));
    VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    CHECK(vkAllocateCommandBuffers(dev, &ca, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkImageMemoryBarrier to_general[5];
    for (int i = 0; i < 5; ++i)
        to_general[i] = (VkImageMemoryBarrier){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = images[i].image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 5, to_general);
    clear(copied, 10, 20, 30, 40);
    clear(blitted, 50, 60, 70, 80);
    clear(many, 200, 100, 50, 255);
    clear(resolved, 1, 2, 3, 4);

    // Rows uploaded reversed, a row a region.
    VkBufferImageCopy2 rows[side];
    for (int y = 0; y < side; ++y)
        rows[y] = (VkBufferImageCopy2){.sType = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2, .bufferOffset = up + (VkDeviceSize)y * row_bytes,
            .imageSubresource = color_layers, .imageOffset = {0, side - 1 - y, 0}, .imageExtent = {side, 1, 1}};
    VkCopyBufferToImageInfo2 upload = {.sType = VK_STRUCTURE_TYPE_COPY_BUFFER_TO_IMAGE_INFO_2, .srcBuffer = buffer,
        .dstImage = uploaded.image, .dstImageLayout = VK_IMAGE_LAYOUT_GENERAL, .regionCount = side, .pRegions = rows};
    upload2(cmd, &upload);
    transfer_barrier();

    // Rows 0-19 into rows 19-0.
    VkImageCopy2 row_copies[20];
    for (int y = 0; y < 20; ++y)
        row_copies[y] = (VkImageCopy2){.sType = VK_STRUCTURE_TYPE_IMAGE_COPY_2, .srcSubresource = color_layers, .srcOffset = {0, y, 0},
            .dstSubresource = color_layers, .dstOffset = {0, 19 - y, 0}, .extent = {side, 1, 1}};
    VkCopyImageInfo2 copy = {.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2, .srcImage = uploaded.image,
        .srcImageLayout = VK_IMAGE_LAYOUT_GENERAL, .dstImage = copied.image, .dstImageLayout = VK_IMAGE_LAYOUT_GENERAL,
        .regionCount = 20, .pRegions = row_copies};
    copy_image2(cmd, &copy);
    transfer_barrier();

    // Columns 0-16 into columns 16-0, each upside down.
    VkImageBlit2 columns[17];
    for (int x = 0; x < 17; ++x)
        columns[x] = (VkImageBlit2){.sType = VK_STRUCTURE_TYPE_IMAGE_BLIT_2, .srcSubresource = color_layers,
            .srcOffsets = {{x, 0, 0}, {x + 1, side, 1}}, .dstSubresource = color_layers,
            .dstOffsets = {{16 - x, side, 0}, {17 - x, 0, 1}}};
    VkBlitImageInfo2 blit = {.sType = VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2, .srcImage = copied.image,
        .srcImageLayout = VK_IMAGE_LAYOUT_GENERAL, .dstImage = blitted.image, .dstImageLayout = VK_IMAGE_LAYOUT_GENERAL,
        .regionCount = 17, .pRegions = columns, .filter = VK_FILTER_NEAREST};
    blit2(cmd, &blit);

    // 17 squares of 2x2 resolved, on a diagonal-ish walk.
    VkImageResolve2 squares[17];
    for (int k = 0; k < 17; ++k)
        squares[k] = (VkImageResolve2){.sType = VK_STRUCTURE_TYPE_IMAGE_RESOLVE_2, .srcSubresource = color_layers,
            .srcOffset = {(k * 6) % 30, (k * 2) % 30, 0}, .dstSubresource = color_layers,
            .dstOffset = {(k * 6) % 30, (k * 2) % 30, 0}, .extent = {2, 2, 1}};
    VkResolveImageInfo2 resolve = {.sType = VK_STRUCTURE_TYPE_RESOLVE_IMAGE_INFO_2, .srcImage = many.image,
        .srcImageLayout = VK_IMAGE_LAYOUT_GENERAL, .dstImage = resolved.image, .dstImageLayout = VK_IMAGE_LAYOUT_GENERAL,
        .regionCount = 17, .pRegions = squares};
    resolve2(cmd, &resolve);

    // 40 words gathered from scattered places.
    VkBufferCopy2 gathers[gather_count];
    for (int k = 0; k < gather_count; ++k)
        gathers[k] = (VkBufferCopy2){.sType = VK_STRUCTURE_TYPE_BUFFER_COPY_2, .srcOffset = words + (VkDeviceSize)((k * 37) % word_count) * 4,
            .dstOffset = gathered + (VkDeviceSize)k * 4, .size = 4};
    VkCopyBufferInfo2 gather = {.sType = VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2, .srcBuffer = buffer, .dstBuffer = buffer,
        .regionCount = gather_count, .pRegions = gathers};
    copy_buffer2(cmd, &gather);
    transfer_barrier();

    // Both images read back a row a region.
    VkBufferImageCopy2 back[side], resolved_back[side];
    for (int y = 0; y < side; ++y) {
        back[y] = (VkBufferImageCopy2){.sType = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2, .bufferOffset = down + (VkDeviceSize)y * row_bytes,
            .imageSubresource = color_layers, .imageOffset = {0, y, 0}, .imageExtent = {side, 1, 1}};
        resolved_back[y] = back[y];
        resolved_back[y].bufferOffset = resolved_down + (VkDeviceSize)y * row_bytes;
    }
    VkCopyImageToBufferInfo2 download = {.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_BUFFER_INFO_2, .srcImage = blitted.image,
        .srcImageLayout = VK_IMAGE_LAYOUT_GENERAL, .dstBuffer = buffer, .regionCount = side, .pRegions = back};
    download2(cmd, &download);
    download.srcImage = resolved.image;
    download.pRegions = resolved_back;
    download2(cmd, &download);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    // The blitted image: column x < 17 is the copied image's column 16 - x upside down; the
    // copied image's row y < 20 is the upload's row 19 - y, i.e. the pattern's row 12 + y
    // (rows were uploaded reversed); others keep their clears.
    const uint8_t copied_clear[4] = {10, 20, 30, 40}, blitted_clear[4] = {50, 60, 70, 80};
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            uint8_t want[4];
            if (x >= 17) memcpy(want, blitted_clear, 4);
            else {
                const int cx = 16 - x, cy = side - 1 - y;
                if (cy < 20) pattern(cx, side - 1 - (19 - cy), want);
                else memcpy(want, copied_clear, 4);
            }
            expect("copied, blitted", x, y, mapped + down + y * row_bytes + x * 4, want);
        }
    const uint8_t many_color[4] = {200, 100, 50, 255}, resolved_clear[4] = {1, 2, 3, 4};
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            int inside = 0;
            for (int k = 0; k < 17; ++k) {
                const int sx = (k * 6) % 30, sy = (k * 2) % 30;
                if (x >= sx && x < sx + 2 && y >= sy && y < sy + 2) inside = 1;
            }
            expect("resolved", x, y, mapped + resolved_down + y * row_bytes + x * 4, inside ? many_color : resolved_clear);
        }
    const uint32_t *gathered_values = (const uint32_t *)(mapped + gathered);
    for (int k = 0; k < gather_count; ++k)
        if (gathered_values[k] != 0x9e3779b9u * (uint32_t)((k * 37) % word_count + 1) && wrong++ < 12)
            fprintf(stderr, "gathered word %d: got %08x\n", k, gathered_values[k]);

    vkDestroyCommandPool(dev, pool, NULL);
    for (int i = 0; i < 5; ++i) {
        vkDestroyImage(dev, images[i].image, NULL);
        vkFreeMemory(dev, images[i].memory, NULL);
    }
    vkDestroyBuffer(dev, buffer, NULL);
    vkFreeMemory(dev, buffer_memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (wrong) { fprintf(stderr, "%d results wrong\n", wrong); return 1; }
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    printf("copies 2: %u regions across six commands, 64-bit format features and the tools query check out on %s\n",
        32 + 20 + 17 + 17 + gather_count + 2 * side, props.deviceName);
    return 0;
}
