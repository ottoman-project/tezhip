// ETC2 and EAC images on a Vulkan driver, every result checked. For each of the ten
// formats (VkFormat 147 to 156) a 16x16 image takes 16 blocks from a buffer: ETC2's color blocks drawn
// from a seeded generator until each of its modes appears (individual, differential, T, H and planar;
// RGB8A1's punch-through blocks opaque and not), EAC's with multipliers 0 among them. A compute shader
// (etc2.comp) samples every texel, which this file decodes as the Khronos Data Format Specification
// describes ETC2 and EAC (within 0.01; sRGB forms decoded to linear), and each image is copied back to a
// buffer, block for block. With `conditional`, where the device offers VK_EXT_conditional_rendering, the uploads
// are recorded inside a block whose predicate fails: copies are not conditional, so every result must still hold
// (host Vulkan decodes the blocks of a host without ETC2 by Tezhip's own dispatches, which no block may hold for).
//
// usage: vulkan_etc2 ETC2.comp.spv [conditional]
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
static VkShaderModule shader(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END);
    size_t bytes = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint32_t *code = malloc(bytes);
    if (!code || fread(code, 1, bytes, f) != bytes) exit(1);
    fclose(f);
    VkShaderModuleCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes, .pCode = code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(dev, &info, NULL, &module));
    free(code);
    return module;
}
typedef struct { VkBuffer buffer; VkDeviceMemory memory; uint8_t *mapped; } Buffer;
static Buffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    Buffer result;
    CHECK(vkCreateBuffer(dev, &info, NULL, &result.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, result.buffer, &req);
    result.memory = bind(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, result.buffer, result.memory, 0));
    CHECK(vkMapMemory(dev, result.memory, 0, VK_WHOLE_SIZE, 0, (void **)&result.mapped));
    memset(result.mapped, 0, (size_t)size);
    return result;
}

// The Khronos Data Format Specification's ETC2 and EAC decoding. A block is 64 bits, its first byte the
// most significant; texel (x, y) of a block is its pixel 4x + y (pixels run down columns).
static uint64_t be64(const uint8_t *b) { uint64_t v = 0; for (int k = 0; k < 8; ++k) v = v << 8 | b[k]; return v; }
static int bits(uint64_t v, int hi, int lo) { return (int)((v >> lo) & ((1ull << (hi - lo + 1)) - 1)); }
static int sign3(int x) { return x >= 4 ? x - 8 : x; }
static int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static int ext4(int x) { return x << 4 | x; }
static int ext5(int x) { return x << 3 | x >> 2; }
static int ext6(int x) { return x << 2 | x >> 4; }
static int ext7(int x) { return x << 1 | x >> 6; }
static const int etc1_tables[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};
static const int distances[8] = {3, 6, 11, 16, 23, 32, 41, 64};
enum { mode_individual, mode_differential, mode_tee, mode_aitch, mode_planar };
// A color block's mode; a punch-through block (RGB8A1) has no individual mode (its bit 33 is opaque).
static int etc2_mode(const uint8_t *b, int punch) {
    const uint64_t v = be64(b);
    if (!punch && !bits(v, 33, 33)) return mode_individual;
    const int r = bits(v, 63, 59) + sign3(bits(v, 58, 56)), g = bits(v, 55, 51) + sign3(bits(v, 50, 48));
    const int blue = bits(v, 47, 43) + sign3(bits(v, 42, 40));
    if (r < 0 || r > 31) return mode_tee;
    if (g < 0 || g > 31) return mode_aitch;
    if (blue < 0 || blue > 31) return mode_planar;
    return mode_differential;
}
// Texel (x, y) of a color block as 0 to 255, alpha 0 or 255.
static void etc2_color(const uint8_t *b, int x, int y, int punch, int out[4]) {
    const uint64_t v = be64(b);
    const int k = 4 * x + y, index = bits(v, 16 + k, 16 + k) << 1 | bits(v, k, k);
    const int transparent_allowed = punch && !bits(v, 33, 33);
    const int mode = etc2_mode(b, punch);
    out[3] = 255;
    if (mode == mode_individual || mode == mode_differential) {
        const int second = bits(v, 32, 32) ? y >= 2 : x >= 2;
        int base[3];
        for (int c = 0; c < 3; ++c) {
            const int at = 63 - 8 * c;
            if (mode == mode_individual) base[c] = ext4(second ? bits(v, at - 4, at - 7) : bits(v, at, at - 4 + 1));
            else base[c] = ext5(bits(v, at, at - 4) + (second ? sign3(bits(v, at - 5, at - 7)) : 0));
        }
        const int table = second ? bits(v, 36, 34) : bits(v, 39, 37);
        int modifier;
        if (transparent_allowed) {
            if (index == 2) { out[0] = out[1] = out[2] = out[3] = 0; return; }
            modifier = index == 0 ? 0 : index == 1 ? etc1_tables[table][1] : -etc1_tables[table][1];
        } else {
            const int m[4] = {etc1_tables[table][0], etc1_tables[table][1], -etc1_tables[table][0], -etc1_tables[table][1]};
            modifier = m[index];
        }
        for (int c = 0; c < 3; ++c) out[c] = clamp255(base[c] + modifier);
        return;
    }
    if (mode == mode_planar) {
        const int o[3] = {ext6(bits(v, 62, 57)), ext7(bits(v, 56, 56) << 6 | bits(v, 54, 49)),
                          ext6(bits(v, 48, 48) << 5 | bits(v, 44, 43) << 3 | bits(v, 41, 39))};
        const int h[3] = {ext6(bits(v, 38, 34) << 1 | bits(v, 32, 32)), ext7(bits(v, 31, 25)), ext6(bits(v, 24, 19))};
        const int w[3] = {ext6(bits(v, 18, 13)), ext7(bits(v, 12, 6)), ext6(bits(v, 5, 0))};
        for (int c = 0; c < 3; ++c) out[c] = clamp255((x * (h[c] - o[c]) + y * (w[c] - o[c]) + 4 * o[c] + 2) >> 2);
        return;
    }
    int c1[3], c2[3], d;
    if (mode == mode_tee) {
        c1[0] = ext4(bits(v, 60, 59) << 2 | bits(v, 57, 56)), c1[1] = ext4(bits(v, 55, 52)), c1[2] = ext4(bits(v, 51, 48));
        c2[0] = ext4(bits(v, 47, 44)), c2[1] = ext4(bits(v, 43, 40)), c2[2] = ext4(bits(v, 39, 36));
        d = distances[bits(v, 35, 34) << 1 | bits(v, 32, 32)];
    } else {
        const int r1 = bits(v, 62, 59), g1 = bits(v, 58, 56) << 1 | bits(v, 52, 52), b1 = bits(v, 51, 51) << 3 | bits(v, 49, 47);
        const int r2 = bits(v, 46, 43), g2 = bits(v, 42, 39), b2 = bits(v, 38, 35);
        c1[0] = ext4(r1), c1[1] = ext4(g1), c1[2] = ext4(b1), c2[0] = ext4(r2), c2[1] = ext4(g2), c2[2] = ext4(b2);
        const int greater = (r1 << 8 | g1 << 4 | b1) >= (r2 << 8 | g2 << 4 | b2);
        d = distances[bits(v, 34, 34) << 2 | bits(v, 32, 32) << 1 | greater];
    }
    if (transparent_allowed && index == 2) { out[0] = out[1] = out[2] = out[3] = 0; return; }
    for (int c = 0; c < 3; ++c) {
        int paint[4];
        if (mode == mode_tee) paint[0] = c1[c], paint[1] = c2[c] + d, paint[2] = c2[c], paint[3] = c2[c] - d;
        else paint[0] = c1[c] + d, paint[1] = c1[c] - d, paint[2] = c2[c] + d, paint[3] = c2[c] - d;
        out[c] = clamp255(paint[index]);
    }
}
static const int eac_tables[16][8] = {
    {-3, -6, -9, -15, 2, 5, 8, 14}, {-3, -7, -10, -13, 2, 6, 9, 12}, {-2, -5, -8, -13, 1, 4, 7, 12}, {-2, -4, -6, -13, 1, 3, 5, 12},
    {-3, -6, -8, -12, 2, 5, 7, 11}, {-3, -7, -9, -11, 2, 6, 8, 10}, {-4, -7, -8, -11, 3, 6, 7, 10}, {-3, -5, -8, -11, 2, 4, 7, 10},
    {-2, -6, -8, -10, 1, 5, 7, 9}, {-2, -5, -8, -10, 1, 4, 7, 9}, {-2, -4, -8, -10, 1, 3, 7, 9}, {-2, -5, -7, -10, 1, 4, 6, 9},
    {-3, -4, -7, -10, 2, 3, 6, 9}, {-1, -2, -3, -10, 0, 1, 2, 9}, {-4, -6, -8, -9, 3, 5, 7, 8}, {-3, -5, -7, -9, 2, 4, 6, 8}};
static int eac_modifier(uint64_t v, int x, int y) {
    const int k = 4 * x + y;
    return eac_tables[bits(v, 51, 48)][bits(v, 47 - 3 * k, 45 - 3 * k)];
}
// EAC's 8-bit alpha (ETC2 RGBA8) as 0 to 255.
static int eac_alpha(const uint8_t *b, int x, int y) {
    const uint64_t v = be64(b);
    return clamp255(bits(v, 63, 56) + eac_modifier(v, x, y) * bits(v, 55, 52));
}
// EAC's 11-bit channels as floats: unsigned [0, 2047] to [0, 1], signed [-1023, 1023] to [-1, 1].
static float eac_r11(const uint8_t *b, int x, int y, int is_signed) {
    const uint64_t v = be64(b);
    const int multiplier = bits(v, 55, 52), modifier = eac_modifier(v, x, y);
    if (!is_signed) {
        int value = bits(v, 63, 56) * 8 + 4 + (multiplier ? modifier * multiplier * 8 : modifier);
        value = value < 0 ? 0 : value > 2047 ? 2047 : value;
        return (float)value / 2047;
    }
    int value = (int8_t)bits(v, 63, 56) * 8 + (multiplier ? modifier * multiplier * 8 : modifier);
    value = value < -1023 ? -1023 : value > 1023 ? 1023 : value;
    return (float)value / 1023;
}
static float srgb_decode(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

enum { rgb8, rgb8_srgb, rgb8a1, rgb8a1_srgb, rgba8, rgba8_srgb, r11, r11_snorm, rg11, rg11_snorm, format_count };
static const VkFormat formats[format_count] = {VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK,
    VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK, VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK,
    VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK, VK_FORMAT_EAC_R11_UNORM_BLOCK, VK_FORMAT_EAC_R11_SNORM_BLOCK, VK_FORMAT_EAC_R11G11_UNORM_BLOCK,
    VK_FORMAT_EAC_R11G11_SNORM_BLOCK};
static const char *names[format_count] = {"ETC2_RGB8", "ETC2_RGB8_SRGB", "ETC2_RGB8A1", "ETC2_RGB8A1_SRGB", "ETC2_RGBA8", "ETC2_RGBA8_SRGB",
    "EAC_R11", "EAC_R11_SNORM", "EAC_RG11", "EAC_RG11_SNORM"};
static size_t block_bytes(int f) { return f == rgba8 || f == rgba8_srgb || f == rg11 || f == rg11_snorm ? 16 : 8; }

// Texel (x, y) of a block of format `f`, as Vulkan samples it.
static void decode(int f, const uint8_t *b, int x, int y, float out[4]) {
    out[0] = out[1] = out[2] = 0, out[3] = 1;
    int c[4];
    switch (f) {
    case rgb8: case rgb8_srgb: case rgb8a1: case rgb8a1_srgb: case rgba8: case rgba8_srgb: {
        const int alpha_block = f == rgba8 || f == rgba8_srgb;
        etc2_color(alpha_block ? b + 8 : b, x, y, f == rgb8a1 || f == rgb8a1_srgb, c);
        for (int k = 0; k < 4; ++k) out[k] = (float)c[k] / 255;
        if (alpha_block) out[3] = (float)eac_alpha(b, x, y) / 255;
        if (f == rgb8_srgb || f == rgb8a1_srgb || f == rgba8_srgb) for (int k = 0; k < 3; ++k) out[k] = srgb_decode(out[k]);
        break;
    }
    case r11: case r11_snorm: out[0] = eac_r11(b, x, y, f == r11_snorm); break;
    case rg11: case rg11_snorm: out[0] = eac_r11(b, x, y, f == rg11_snorm), out[1] = eac_r11(b + 8, x, y, f == rg11_snorm); break;
    }
}

static uint64_t seed = 0x9e3779b97f4a7c15ull;
static uint8_t next_byte(void) { seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17; return (uint8_t)(seed >> 24); }
// Block j of format f: a color block in mode j % 5 (punch-through: j % 4 from differential, opaque for even j),
// EAC blocks with multiplier 0 every fourth block and no signed base of -128.
static void make_block(int f, int j, uint8_t *out) {
    const int punch = f == rgb8a1 || f == rgb8a1_srgb;
    const int color = f <= rgba8_srgb, alpha_block = f == rgba8 || f == rgba8_srgb;
    for (size_t k = 0; k < block_bytes(f); ++k) out[k] = next_byte();
    if (color) {
        uint8_t *block = alpha_block ? out + 8 : out;
        const int wanted = punch ? mode_differential + j % 4 : j % 5;
        do {
            for (int k = 0; k < 8; ++k) block[k] = next_byte();
            if (punch) block[3] = (uint8_t)((block[3] & ~2) | (j % 2 == 0 ? 2 : 0));
        } while (etc2_mode(block, punch) != wanted);
    }
    const int eac_blocks = alpha_block ? 1 : f >= r11 ? (int)(block_bytes(f) / 8) : 0;
    for (int e = 0; e < eac_blocks; ++e) {
        uint8_t *block = out + 8 * e;
        if (j % 4 == 0) block[1] &= 0x0f;
        if ((f == r11_snorm || f == rg11_snorm) && block[0] == 0x80) block[0] = 0x81;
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
    if (argc != 2 && (argc != 3 || strcmp(argv[2], "conditional"))) return 2;
    const int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[3];
    uint32_t enabled_count = 0;
    const int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip ETC2",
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
    const int needs_subset = has_extension(device_extensions, device_count, subset);
    const int conditional = argc == 3 && has_extension(device_extensions, device_count, VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME);
    free(device_extensions);
    const char *device_names[2];
    uint32_t device_name_count = 0;
    if (needs_subset) device_names[device_name_count++] = subset;
    if (conditional) device_names[device_name_count++] = VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME;
    VkPhysicalDeviceConditionalRenderingFeaturesEXT conditional_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CONDITIONAL_RENDERING_FEATURES_EXT, .conditionalRendering = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    if (!supported.textureCompressionETC2) { fprintf(stderr, "needs textureCompressionETC2\n"); return 1; }
    VkPhysicalDeviceFeatures features = {.textureCompressionETC2 = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = conditional ? &conditional_features : NULL,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues, .enabledExtensionCount = device_name_count,
        .ppEnabledExtensionNames = device_names, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    for (int f = 0; f < format_count; ++f) {
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(adapter, formats[f], &properties);
        const VkFormatFeatureFlags needs = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
            VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        if ((properties.optimalTilingFeatures & needs) != needs) { fprintf(stderr, "%s lacks its features\n", names[f]); return 1; }
    }

    // Per format: the 16 blocks uploaded (256 bytes at most), and the image copied back.
    enum { per_format = 256, readback = format_count * per_format };
    Buffer buffer = make_buffer(2 * readback, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    for (int f = 0; f < format_count; ++f)
        for (int j = 0; j < 16; ++j) make_block(f, j, buffer.mapped + f * per_format + (size_t)j * block_bytes(f));
    Buffer out = make_buffer(format_count * 256 * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

    VkImage images[format_count];
    VkDeviceMemory memories[format_count];
    VkImageView views[format_count];
    for (int f = 0; f < format_count; ++f) {
        VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = formats[f],
            .extent = {16, 16, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
        CHECK(vkCreateImage(dev, &info, NULL, &images[f]));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(dev, images[f], &req);
        memories[f] = bind(req, 0);
        CHECK(vkBindImageMemory(dev, images[f], memories[f], 0));
        VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = images[f],
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = formats[f], .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        CHECK(vkCreateImageView(dev, &view, NULL, &views[f]));
    }

    VkSamplerCreateInfo sampler_info = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    VkSampler sampler;
    CHECK(vkCreateSampler(dev, &sampler_info, NULL, &sampler));
    VkDescriptorSetLayoutBinding bindings[2] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2,
        .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &layout_info, NULL, &set_layout));
    VkPushConstantRange push = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
    VkPipelineLayoutCreateInfo pipeline_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &push};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &pipeline_layout_info, NULL, &pipeline_layout));
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, format_count}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, format_count}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = format_count,
        .poolSizeCount = 2, .pPoolSizes = sizes};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSet sets[format_count];
    for (int f = 0; f < format_count; ++f) {
        VkDescriptorSetAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
            .descriptorSetCount = 1, .pSetLayouts = &set_layout};
        CHECK(vkAllocateDescriptorSets(dev, &allocate, &sets[f]));
        VkDescriptorImageInfo image = {sampler, views[f], VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorBufferInfo storage = {out.buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet writes[2] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[f], .dstBinding = 0, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &image},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[f], .dstBinding = 1, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &storage}};
        vkUpdateDescriptorSets(dev, 2, writes, 0, NULL);
    }
    VkShaderModule module = shader(argv[1]);
    VkComputePipelineCreateInfo compute_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module,
            .pName = "main"}, .layout = pipeline_layout};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &compute_info, NULL, &pipeline));

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    // A block whose predicate (0) fails, around the uploads.
    Buffer predicate = {VK_NULL_HANDLE, VK_NULL_HANDLE, NULL};
    PFN_vkCmdEndConditionalRenderingEXT end_conditional = NULL;
    if (conditional) {
        predicate = make_buffer(4, VK_BUFFER_USAGE_CONDITIONAL_RENDERING_BIT_EXT);
        PFN_vkCmdBeginConditionalRenderingEXT begin_conditional =
            (PFN_vkCmdBeginConditionalRenderingEXT)vkGetDeviceProcAddr(dev, "vkCmdBeginConditionalRenderingEXT");
        end_conditional = (PFN_vkCmdEndConditionalRenderingEXT)vkGetDeviceProcAddr(dev, "vkCmdEndConditionalRenderingEXT");
        if (!begin_conditional || !end_conditional) { fprintf(stderr, "no conditional rendering commands\n"); return 1; }
        VkConditionalRenderingBeginInfoEXT block = {.sType = VK_STRUCTURE_TYPE_CONDITIONAL_RENDERING_BEGIN_INFO_EXT,
            .buffer = predicate.buffer};
        begin_conditional(command, &block);
    }
    for (int f = 0; f < format_count; ++f) {
        VkImageMemoryBarrier to_general = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = images[f], .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_general);
        VkBufferImageCopy upload = {.bufferOffset = (VkDeviceSize)f * per_format, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageExtent = {16, 16, 1}};
        vkCmdCopyBufferToImage(command, buffer.buffer, images[f], VK_IMAGE_LAYOUT_GENERAL, 1, &upload);
    }
    if (conditional) end_conditional(command);
    VkMemoryBarrier uploaded = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 1, &uploaded, 0, NULL, 0, NULL);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    for (int f = 0; f < format_count; ++f) {
        const uint32_t base = (uint32_t)f * 256;
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &sets[f], 0, NULL);
        vkCmdPushConstants(command, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &base);
        vkCmdDispatch(command, 1, 1, 1);
        VkBufferImageCopy back = {.bufferOffset = readback + (VkDeviceSize)f * per_format,
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {16, 16, 1}};
        vkCmdCopyImageToBuffer(command, images[f], VK_IMAGE_LAYOUT_GENERAL, buffer.buffer, 1, &back);
    }
    VkMemoryBarrier done = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
        &done, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    int failures = 0;
    const float *texels = (const float *)out.mapped;
    for (int f = 0; f < format_count; ++f) {
        const uint8_t *blocks = buffer.mapped + f * per_format;
        if (memcmp(buffer.mapped + readback + f * per_format, blocks, 16 * block_bytes(f)) != 0) {
            fprintf(stderr, "%s: the image copied back differs from its blocks\n", names[f]);
            ++failures;
        }
        int reported = 0;
        for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
            float want[4];
            decode(f, blocks + (size_t)((y / 4) * 4 + x / 4) * block_bytes(f), x % 4, y % 4, want);
            const float *got = texels + 4 * ((size_t)f * 256 + (size_t)y * 16 + (size_t)x);
            for (int k = 0; k < 4; ++k)
                if (fabsf(got[k] - want[k]) > 0.01f) {
                    if (reported++ < 4)
                        fprintf(stderr, "%s texel (%d, %d) block mode %d: got %.4f %.4f %.4f %.4f, expected %.4f %.4f %.4f %.4f\n", names[f], x, y,
                            f <= rgba8_srgb ? etc2_mode(blocks + (size_t)((y / 4) * 4 + x / 4) * block_bytes(f) + (f == rgba8 || f == rgba8_srgb ? 8 : 0),
                                f == rgb8a1 || f == rgb8a1_srgb) : -1,
                            got[0], got[1], got[2], got[3], want[0], want[1], want[2], want[3]);
                    ++failures;
                    break;
                }
        }
    }

    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyShaderModule(dev, module, NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroySampler(dev, sampler, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    for (int f = 0; f < format_count; ++f) {
        vkDestroyImageView(dev, views[f], NULL);
        vkDestroyImage(dev, images[f], NULL);
        vkFreeMemory(dev, memories[f], NULL);
    }
    vkDestroyBuffer(dev, out.buffer, NULL);
    vkFreeMemory(dev, out.memory, NULL);
    vkDestroyBuffer(dev, buffer.buffer, NULL);
    vkFreeMemory(dev, buffer.memory, NULL);
    if (predicate.buffer) {
        vkDestroyBuffer(dev, predicate.buffer, NULL);
        vkFreeMemory(dev, predicate.memory, NULL);
    }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy) destroy(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "validation reported %u errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("etc2: ok%s\n", conditional ? " (uploaded inside a failing conditional rendering block)" :
        argc == 3 ? " (no conditional rendering: uploaded plainly)" : "");
    return 0;
}
