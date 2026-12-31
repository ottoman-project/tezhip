// Color formats on a Vulkan driver. For each of 49 formats (8-, 16- and 32-bit formats
// of one, two and four channels, normalized, integer and float, RGB10A2 and B10G11R11,
// A8B8G8R8, the 16-bit packed R5G6B5, A1R5G5B5, R5G5B5A1 and R4G4B4A4, and E5B9G9R9),
// a 4x4 image is cleared by a render pass's load action and then, within the pass, its
// 2x2 middle by vkCmdClearAttachments to a second value; another by vkCmdClearColorImage,
// and a third takes known bytes from a buffer, which vkCmdCopyImage copies into a fourth
// image of the next format in the table with the same texel size. A fifth, cleared by
// vkCmdClearColorImage to the second value, takes the first's top-left 3x3 by
// vkCmdBlitImage, mirrored on both axes. All five are copied back to the buffer and checked
// byte for byte: the clears and the blit against this file's encoding of the values, the
// upload and the copy against the uploaded bytes, which a copy between formats keeps. The
// values avoid rounding ties, so every conformant conversion gives the same bytes.
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 4, texels = side * side };
enum { unorm, snorm, uint_, sint, sfloat, packed_unorm, packed_uint, packed_ufloat, packed16, packed_shared };
typedef struct { VkFormat format; const char *name; int channels, bits, kind; } Format;
static Format formats[] = {
    {VK_FORMAT_R8_UNORM, "R8_UNORM", 1, 8, unorm}, {VK_FORMAT_R8_SNORM, "R8_SNORM", 1, 8, snorm},
    {VK_FORMAT_R8_UINT, "R8_UINT", 1, 8, uint_}, {VK_FORMAT_R8_SINT, "R8_SINT", 1, 8, sint},
    {VK_FORMAT_R8G8_UNORM, "R8G8_UNORM", 2, 8, unorm}, {VK_FORMAT_R8G8_SNORM, "R8G8_SNORM", 2, 8, snorm},
    {VK_FORMAT_R8G8_UINT, "R8G8_UINT", 2, 8, uint_}, {VK_FORMAT_R8G8_SINT, "R8G8_SINT", 2, 8, sint},
    {VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM", 4, 8, unorm}, {VK_FORMAT_R8G8B8A8_SNORM, "R8G8B8A8_SNORM", 4, 8, snorm},
    {VK_FORMAT_R8G8B8A8_UINT, "R8G8B8A8_UINT", 4, 8, uint_}, {VK_FORMAT_R8G8B8A8_SINT, "R8G8B8A8_SINT", 4, 8, sint},
    {VK_FORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM", 4, 8, unorm},
    {VK_FORMAT_A2B10G10R10_UNORM_PACK32, "A2B10G10R10_UNORM", 4, 10, packed_unorm},
    {VK_FORMAT_A2B10G10R10_UINT_PACK32, "A2B10G10R10_UINT", 4, 10, packed_uint},
    {VK_FORMAT_R16_UNORM, "R16_UNORM", 1, 16, unorm}, {VK_FORMAT_R16_SNORM, "R16_SNORM", 1, 16, snorm},
    {VK_FORMAT_R16_UINT, "R16_UINT", 1, 16, uint_}, {VK_FORMAT_R16_SINT, "R16_SINT", 1, 16, sint},
    {VK_FORMAT_R16_SFLOAT, "R16_SFLOAT", 1, 16, sfloat},
    {VK_FORMAT_R16G16_UNORM, "R16G16_UNORM", 2, 16, unorm}, {VK_FORMAT_R16G16_SNORM, "R16G16_SNORM", 2, 16, snorm},
    {VK_FORMAT_R16G16_UINT, "R16G16_UINT", 2, 16, uint_}, {VK_FORMAT_R16G16_SINT, "R16G16_SINT", 2, 16, sint},
    {VK_FORMAT_R16G16_SFLOAT, "R16G16_SFLOAT", 2, 16, sfloat},
    {VK_FORMAT_R16G16B16A16_UNORM, "R16G16B16A16_UNORM", 4, 16, unorm},
    {VK_FORMAT_R16G16B16A16_SNORM, "R16G16B16A16_SNORM", 4, 16, snorm},
    {VK_FORMAT_R16G16B16A16_UINT, "R16G16B16A16_UINT", 4, 16, uint_},
    {VK_FORMAT_R16G16B16A16_SINT, "R16G16B16A16_SINT", 4, 16, sint},
    {VK_FORMAT_R16G16B16A16_SFLOAT, "R16G16B16A16_SFLOAT", 4, 16, sfloat},
    {VK_FORMAT_R32_UINT, "R32_UINT", 1, 32, uint_}, {VK_FORMAT_R32_SINT, "R32_SINT", 1, 32, sint},
    {VK_FORMAT_R32_SFLOAT, "R32_SFLOAT", 1, 32, sfloat},
    {VK_FORMAT_R32G32_UINT, "R32G32_UINT", 2, 32, uint_}, {VK_FORMAT_R32G32_SINT, "R32G32_SINT", 2, 32, sint},
    {VK_FORMAT_R32G32_SFLOAT, "R32G32_SFLOAT", 2, 32, sfloat},
    {VK_FORMAT_R32G32B32A32_UINT, "R32G32B32A32_UINT", 4, 32, uint_},
    {VK_FORMAT_R32G32B32A32_SINT, "R32G32B32A32_SINT", 4, 32, sint},
    {VK_FORMAT_R32G32B32A32_SFLOAT, "R32G32B32A32_SFLOAT", 4, 32, sfloat},
    {VK_FORMAT_B10G11R11_UFLOAT_PACK32, "B10G11R11_UFLOAT", 3, 11, packed_ufloat},
    {VK_FORMAT_A8B8G8R8_UNORM_PACK32, "A8B8G8R8_UNORM", 4, 8, unorm}, {VK_FORMAT_A8B8G8R8_SNORM_PACK32, "A8B8G8R8_SNORM", 4, 8, snorm},
    {VK_FORMAT_A8B8G8R8_UINT_PACK32, "A8B8G8R8_UINT", 4, 8, uint_}, {VK_FORMAT_A8B8G8R8_SINT_PACK32, "A8B8G8R8_SINT", 4, 8, sint},
    {VK_FORMAT_R5G6B5_UNORM_PACK16, "R5G6B5_UNORM", 3, 5, packed16}, {VK_FORMAT_A1R5G5B5_UNORM_PACK16, "A1R5G5B5_UNORM", 4, 5, packed16},
    {VK_FORMAT_R5G5B5A1_UNORM_PACK16, "R5G5B5A1_UNORM", 4, 5, packed16}, {VK_FORMAT_R4G4B4A4_UNORM_PACK16, "R4G4B4A4_UNORM", 4, 4, packed16},
    {VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, "E5B9G9R9_UFLOAT", 3, 9, packed_shared},
};
enum { most_formats = sizeof formats / sizeof formats[0] };
// How many the driver has (main drops those it need not render to).
static int format_count = most_formats;

static int texel_bytes(const Format *f) {
    return f->kind == packed16 ? 2 : f->kind >= packed_unorm ? 4 : f->channels * f->bits / 8;
}

// A 16-bit packed format's channels: R, G, B, A as (shift, width), width 0 for none.
static void packed16_layout(VkFormat format, int shift[4], int width[4]) {
    static const int r5g6b5[8] = {11, 5, 5, 6, 0, 5, 0, 0}, a1r5g5b5[8] = {10, 5, 5, 5, 0, 5, 15, 1},
        r5g5b5a1[8] = {11, 5, 6, 5, 1, 5, 0, 1}, r4g4b4a4[8] = {12, 4, 8, 4, 4, 4, 0, 4};
    const int *layout = format == VK_FORMAT_R5G6B5_UNORM_PACK16 ? r5g6b5 : format == VK_FORMAT_A1R5G5B5_UNORM_PACK16 ? a1r5g5b5
        : format == VK_FORMAT_R5G5B5A1_UNORM_PACK16 ? r5g5b5a1 : r4g4b4a4;
    for (int k = 0; k < 4; ++k) { shift[k] = layout[2 * k]; width[k] = layout[2 * k + 1]; }
}
// The next format after `f` in the table, wrapping around, with the same texel size;
// every size occurs at least twice.
static int partner(int f) {
    for (int step = 1; step < format_count; ++step) {
        const int g = (f + step) % format_count;
        if (texel_bytes(&formats[g]) == texel_bytes(&formats[f])) return g;
    }
    return f;
}

// The clear values: the pass's, then vkCmdClearColorImage's, by the format's numbers.
static VkClearColorValue clear_value(const Format *f, int second) {
    VkClearColorValue v;
    memset(&v, 0, sizeof v);
    if (f->kind == uint_ || f->kind == packed_uint) {
        const uint32_t a[4] = {7, 3, 1, 2}, b[4] = {1, 0, 9, 3};
        memcpy(v.uint32, second ? b : a, sizeof a);
    } else if (f->kind == sint) {
        const int32_t a[4] = {-7, 3, -1, 2}, b[4] = {-1, 0, 9, -4};
        memcpy(v.int32, second ? b : a, sizeof a);
    } else if (f->kind == snorm) {
        const float a[4] = {-0.25f, 0.75f, -0.125f, 1.0f}, b[4] = {1.0f, 0.0f, 0.25f, -0.75f};
        memcpy(v.float32, second ? b : a, sizeof a);
    } else {
        const float a[4] = {0.25f, 0.75f, 0.125f, 1.0f}, b[4] = {1.0f, 0.0f, 0.25f, 0.75f};
        memcpy(v.float32, second ? b : a, sizeof a);
    }
    return v;
}

static uint16_t half_of(float value) {
    // Exact for the values used: zero and powers of two times 1, 1.5.
    if (value == 0) return 0;
    uint32_t bits;
    memcpy(&bits, &value, 4);
    uint32_t sign = bits >> 31, exponent = (bits >> 23) & 0xff, mantissa = bits & 0x7fffff;
    return (uint16_t)((sign << 15) | ((exponent - 127 + 15) << 10) | (mantissa >> 13));
}
// An unsigned float of `mantissa_bits` mantissa bits and a 5-bit exponent.
static uint32_t ufloat_of(float value, int mantissa_bits) {
    if (value == 0) return 0;
    uint32_t bits;
    memcpy(&bits, &value, 4);
    uint32_t exponent = (bits >> 23) & 0xff, mantissa = bits & 0x7fffff;
    return ((exponent - 127 + 15) << mantissa_bits) | (mantissa >> (23 - mantissa_bits));
}

// The texel bytes of `v` in format `f`.
static void encode(const Format *f, VkClearColorValue v, uint8_t *out) {
    memset(out, 0, 16);
    if (f->kind == packed_unorm || f->kind == packed_uint) {
        uint32_t c[4];
        for (int k = 0; k < 4; ++k) {
            uint32_t max = k == 3 ? 3 : 1023;
            c[k] = f->kind == packed_uint ? v.uint32[k] & max : (uint32_t)lroundf(v.float32[k] * (float)max);
        }
        uint32_t word = c[0] | (c[1] << 10) | (c[2] << 20) | (c[3] << 30);
        memcpy(out, &word, 4);
        return;
    }
    if (f->kind == packed_ufloat) {
        uint32_t word = ufloat_of(v.float32[0], 6) | (ufloat_of(v.float32[1], 6) << 11) | (ufloat_of(v.float32[2], 5) << 22);
        memcpy(out, &word, 4);
        return;
    }
    if (f->kind == packed16) {
        int shift[4], width[4];
        packed16_layout(f->format, shift, width);
        uint32_t word = 0;
        for (int k = 0; k < 4; ++k)
            if (width[k]) word |= (uint32_t)lroundf(v.float32[k] * (float)((1u << width[k]) - 1)) << shift[k];
        const uint16_t half = (uint16_t)word;
        memcpy(out, &half, 2);
        return;
    }
    if (f->kind == packed_shared) {
        // Vulkan's shared-exponent encoding: 9-bit mantissas, a 5-bit exponent biased by 15.
        const float largest = fmaxf(v.float32[0], fmaxf(v.float32[1], v.float32[2]));
        int exponent = (largest > 0 ? (int)floorf(log2f(largest)) : -16) + 16;
        if (exponent < 0) exponent = 0;
        if ((int)floorf(largest / ldexpf(1, exponent - 24) + 0.5f) == 512) ++exponent;
        uint32_t word = (uint32_t)exponent << 27;
        for (int k = 0; k < 3; ++k) word |= (uint32_t)floorf(v.float32[k] / ldexpf(1, exponent - 24) + 0.5f) << (9 * k);
        memcpy(out, &word, 4);
        return;
    }
    const int swap = f->format == VK_FORMAT_B8G8R8A8_UNORM;
    for (int k = 0; k < f->channels; ++k) {
        const int c = swap && k < 3 ? 2 - k : k;
        uint32_t value = 0;
        if (f->kind == unorm) value = (uint32_t)lroundf(v.float32[c] * (float)((1u << f->bits) - 1));
        else if (f->kind == snorm) value = (uint32_t)lroundf(v.float32[c] * (float)((1u << (f->bits - 1)) - 1));
        else if (f->kind == uint_ || f->kind == sint) value = v.uint32[c];
        else if (f->bits == 16) value = half_of(v.float32[c]);
        else memcpy(&value, &v.float32[c], 4);
        memcpy(out + k * f->bits / 8, &value, (size_t)f->bits / 8);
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

int main(void) {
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip formats",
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

    // One buffer: per format, the uploaded texels, then the five readbacks.
    const VkDeviceSize slot = texels * 16, per_format = slot * 6;
    // Vulkan requires rendering to neither R5G5B5A1, R4G4B4A4 nor E5B9G9R9, which some GPUs lack; Metal has all three.
    int kept = 0;
    for (int f = 0; f < most_formats; ++f) {
        const VkFormat format = formats[f].format;
        VkFormatProperties held;
        vkGetPhysicalDeviceFormatProperties(adapter, format, &held);
        const int optional = format == VK_FORMAT_R5G5B5A1_UNORM_PACK16 || format == VK_FORMAT_R4G4B4A4_UNORM_PACK16 ||
            format == VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
        if (optional && !(held.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) && !(filter && strstr(filter, "Metal"))) {
            printf("formats: %s takes no rendering, skipped\n", formats[f].name);
            continue;
        }
        formats[kept++] = formats[f];
    }
    format_count = kept;
    VkBufferCreateInfo bc = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = per_format * format_count,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer buffer;
    CHECK(vkCreateBuffer(dev, &bc, NULL, &buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, buffer, &req);
    VkDeviceMemory buffer_memory = bind(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, buffer, buffer_memory, 0));
    uint8_t *mapped;
    CHECK(vkMapMemory(dev, buffer_memory, 0, VK_WHOLE_SIZE, 0, (void **)&mapped));
    memset(mapped, 0xcd, (size_t)(per_format * format_count));

    VkCommandPoolCreateInfo cpc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &cpc, NULL, &command_pool));
    VkCommandBufferAllocateInfo cba = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &cba, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));

    VkImage images[most_formats][5];
    VkDeviceMemory memories[most_formats][5];
    VkImageView views[most_formats];
    VkRenderPass passes[most_formats];
    VkFramebuffer framebuffers[most_formats];
    for (int f = 0; f < format_count; ++f) {
        const Format *fmt = &formats[f];
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(adapter, fmt->format, &props);
        const VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
            VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
        if ((props.optimalTilingFeatures & needed) != needed) {
            fprintf(stderr, "%s lacks attachment, transfer or blit features\n", fmt->name);
            return 1;
        }
        for (int i = 0; i < 5; ++i) {
            VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                .format = i == 3 ? formats[partner(f)].format : fmt->format,
                .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                (i == 0 ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0)};
            CHECK(vkCreateImage(dev, &ic, NULL, &images[f][i]));
            vkGetImageMemoryRequirements(dev, images[f][i], &req);
            memories[f][i] = bind(req, 0);
            CHECK(vkBindImageMemory(dev, images[f][i], memories[f][i], 0));
        }
        VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = images[f][0],
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt->format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        CHECK(vkCreateImageView(dev, &vc, NULL, &views[f]));
        VkAttachmentDescription color = {.format = fmt->format, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
        VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
            .pColorAttachments = &ref};
        VkSubpassDependency dependencies[2] = {
            {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
             .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT},
            {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
             .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
             .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT}};
        VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &color,
            .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 2, .pDependencies = dependencies};
        CHECK(vkCreateRenderPass(dev, &rc, NULL, &passes[f]));
        VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = passes[f], .attachmentCount = 1,
            .pAttachments = &views[f], .width = side, .height = side, .layers = 1};
        CHECK(vkCreateFramebuffer(dev, &fc, NULL, &framebuffers[f]));

        // The uploaded texels: distinct bytes per texel.
        uint8_t *at = mapped + f * per_format;
        const int bytes = texel_bytes(fmt);
        for (int b = 0; b < texels * bytes; ++b) at[b] = (uint8_t)(b * 7 + f);
        // Image 0: a pass clears it. Image 1: vkCmdClearColorImage. Image 2: the upload.
        VkClearValue clear = {.color = clear_value(fmt, 0)};
        VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = passes[f],
            .framebuffer = framebuffers[f], .renderArea = {{0, 0}, {side, side}}, .clearValueCount = 1, .pClearValues = &clear};
        vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
        VkClearAttachment middle = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = 0,
            .clearValue = {.color = clear_value(fmt, 1)}};
        VkClearRect middle_rect = {{{1, 1}, {2, 2}}, 0, 1};
        vkCmdClearAttachments(cmd, 1, &middle, 1, &middle_rect);
        vkCmdEndRenderPass(cmd);
        VkImageMemoryBarrier to_dst[4];
        for (int i = 0; i < 4; ++i)
            to_dst[i] = (VkImageMemoryBarrier){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = images[f][1 + i],
                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 4, to_dst);
        VkClearColorValue second = clear_value(fmt, 1);
        VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, images[f][1], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &second, 1, &range);
        // Image 4: cleared to the second value, then the pass-cleared image's top-left 3x3,
        // mirrored on both axes, blitted over its own.
        vkCmdClearColorImage(cmd, images[f][4], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &second, 1, &range);
        VkMemoryBarrier cleared = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &cleared, 0, NULL, 0, NULL);
        VkImageBlit mirror = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{0, 0, 0}, {3, 3, 1}},
            .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{3, 3, 0}, {0, 0, 1}}};
        vkCmdBlitImage(cmd, images[f][0], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images[f][4], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
            &mirror, VK_FILTER_NEAREST);
        VkBufferImageCopy upload = {.bufferOffset = f * per_format, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageExtent = {side, side, 1}};
        vkCmdCopyBufferToImage(cmd, buffer, images[f][2], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &upload);
        VkImageMemoryBarrier to_src[4];
        for (int i = 0; i < 4; ++i) {
            to_src[i] = to_dst[i];
            to_src[i].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            to_src[i].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            to_src[i].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            to_src[i].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        }
        // Images 1 and 2 to transfer sources; image 3 stays a destination for the copy.
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 2, to_src);
        VkImageCopy between = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .extent = {side, side, 1}};
        vkCmdCopyImage(cmd, images[f][2], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images[f][3], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
            &between);
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 2, &to_src[2]);
        for (int i = 0; i < 5; ++i) {
            VkBufferImageCopy back = {.bufferOffset = f * per_format + (i + 1) * slot, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                .imageExtent = {side, side, 1}};
            vkCmdCopyImageToBuffer(cmd, images[f][i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &back);
        }
    }
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fci, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10ull * 1000 * 1000 * 1000));

    int wrong = 0;
    for (int f = 0; f < format_count; ++f) {
        const Format *fmt = &formats[f];
        const int bytes = texel_bytes(fmt);
        const uint8_t *at = mapped + f * per_format;
        uint8_t want[2][16];
        encode(fmt, clear_value(fmt, 0), want[0]);
        encode(fmt, clear_value(fmt, 1), want[1]);
        static const char *what[5] = {"pass clear", "image clear", "upload", "copy to the next format of its size", "mirrored blit"};
        for (int i = 0; i < 5; ++i) {
            const uint8_t *got = at + (i + 1) * slot;
            for (int t = 0; t < texels; ++t) {
                const int x = t % side, y = t / side;
                // The pass's clear, but the second value in the middle 2x2.
                const int middle = i == 0 && x >= 1 && x < 3 && y >= 1 && y < 3;
                const uint8_t *expected = middle ? want[1] : i < 2 ? want[i] : at + t * bytes;
                // The blit: the second value but where the first image's (2 - x, 2 - y)
                // within its top-left 3x3 has the first.
                if (i == 4) expected = x < 3 && y < 3 && !(x <= 1 && y <= 1) ? want[0] : want[1];
                if (memcmp(got + t * bytes, expected, (size_t)bytes)) {
                    if (wrong++ < 12) {
                        fprintf(stderr, "%s %s texel %d:", fmt->name, what[i], t);
                        for (int b = 0; b < bytes; ++b) fprintf(stderr, " %02x", got[t * bytes + b]);
                        fprintf(stderr, ", expected");
                        for (int b = 0; b < bytes; ++b) fprintf(stderr, " %02x", expected[b]);
                        fprintf(stderr, "\n");
                    }
                    break;
                }
            }
        }
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    for (int f = 0; f < format_count; ++f) {
        vkDestroyFramebuffer(dev, framebuffers[f], NULL);
        vkDestroyRenderPass(dev, passes[f], NULL);
        vkDestroyImageView(dev, views[f], NULL);
        for (int i = 0; i < 5; ++i) {
            vkDestroyImage(dev, images[f][i], NULL);
            vkFreeMemory(dev, memories[f][i], NULL);
        }
    }
    vkDestroyBuffer(dev, buffer, NULL);
    vkFreeMemory(dev, buffer_memory, NULL);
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
    printf("formats: %d formats cleared, uploaded, copied between formats, blitted and read back\n", format_count);
    return 0;
}
