// Block-compressed images (BC1 to BC7) on a Vulkan driver, every result checked. For each of
// ten formats a 6x5 image of two levels (level 1 is 3x2: blocks cut off at the edges) takes
// hand-made blocks from a buffer with a row length of 12 texels at an offset, is copied
// whole into a second image, and both are read back block for block. A compute shader
// (compressed.comp) samples every texel of the BC1 to BC5 images, which this file decodes
// as Vulkan specifies (within 0.01; BC1's RGB forms read a three-color block's black as
// opaque), and the BC1 RGB image is blitted into an RGBA8 one and read back. Copies between
// formats of one block size keep the blocks: BC1 RGBA's level 0 into a 2x2 R32G32 UINT image
// (a texel per block), that into a 6x5 BC4 image (a block per texel, the last ones cut off
// at its edges), and BC4 SNORM's into a BC1 RGB image. MoltenVK 1.4.1 drops the blocks cut
// off at an image's edge in copies between block and color formats, so those two copies
// take the top-left block alone unless TEZHIP_EDGE_COPIES=1 (Tezhip's Metal suite). MoltenVK 1.4.1's
// blits read that black as transparent, so the blit's alpha is checked only with
// TEZHIP_OPAQUE_BLIT=1 (Tezhip's Metal suite; host Vulkan blits natively through MoltenVK).
//
// usage: vulkan_compressed COMPRESSED.comp.spv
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
static void memory_barrier(VkCommandBuffer command, VkAccessFlags src_access, VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
                           VkPipelineStageFlags dst_stage) {
    VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = src_access, .dstAccessMask = dst_access};
    vkCmdPipelineBarrier(command, src_stage, dst_stage, 0, 1, &barrier, 0, NULL, 0, NULL);
}

// Vulkan's decoding of BC1 to BC5 blocks (texel i of a block, i = 4y + x), as floats.
static void rgb565(uint16_t c, float out[3]) {
    out[0] = (float)((c >> 11) & 31) / 31.0f, out[1] = (float)((c >> 5) & 63) / 63.0f, out[2] = (float)(c & 31) / 31.0f;
}
static void bc1(const uint8_t *b, int i, int rgb_only, int four, float out[4]) {
    const uint16_t c0 = (uint16_t)(b[0] | b[1] << 8), c1 = (uint16_t)(b[2] | b[3] << 8);
    const uint32_t indices = (uint32_t)b[4] | (uint32_t)b[5] << 8 | (uint32_t)b[6] << 16 | (uint32_t)b[7] << 24;
    const int index = (int)((indices >> (2 * i)) & 3);
    float e0[3], e1[3];
    rgb565(c0, e0);
    rgb565(c1, e1);
    out[3] = 1;
    for (int k = 0; k < 3; ++k) {
        if (four || c0 > c1) {
            const float palette[4] = {e0[k], e1[k], (2 * e0[k] + e1[k]) / 3, (e0[k] + 2 * e1[k]) / 3};
            out[k] = palette[index];
        } else {
            const float palette[4] = {e0[k], e1[k], (e0[k] + e1[k]) / 2, 0};
            out[k] = palette[index];
        }
    }
    if (!four && c0 <= c1 && index == 3 && !rgb_only) out[3] = 0;
}
static float bc4(const uint8_t *b, int i, int is_signed) {
    uint64_t bits = 0;
    for (int k = 0; k < 6; ++k) bits |= (uint64_t)b[2 + k] << (8 * k);
    const int index = (int)((bits >> (3 * i)) & 7);
    const float r0 = is_signed ? fmaxf((float)(int8_t)b[0], -127) / 127 : (float)b[0] / 255;
    const float r1 = is_signed ? fmaxf((float)(int8_t)b[1], -127) / 127 : (float)b[1] / 255;
    const int eight = is_signed ? (int8_t)b[0] > (int8_t)b[1] : b[0] > b[1];
    if (index == 0) return r0;
    if (index == 1) return r1;
    if (eight) return ((float)(8 - index) * r0 + (float)(index - 1) * r1) / 7;
    if (index <= 5) return ((float)(6 - index) * r0 + (float)(index - 1) * r1) / 5;
    return index == 6 ? (is_signed ? -1.0f : 0.0f) : 1.0f;
}
static float srgb_decode(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
enum { f_bc1_rgb, f_bc1_rgba, f_bc1_srgb, f_bc2, f_bc3, f_bc4, f_bc4_snorm, f_bc5, f_bc5_snorm };
static void decode(int format, const uint8_t *b, int i, float out[4]) {
    out[0] = out[1] = out[2] = 0, out[3] = 1;
    switch (format) {
    case f_bc1_rgb: bc1(b, i, 1, 0, out); break;
    case f_bc1_rgba: bc1(b, i, 0, 0, out); break;
    case f_bc1_srgb:
        bc1(b, i, 0, 0, out);
        for (int k = 0; k < 3; ++k) out[k] = srgb_decode(out[k]);
        break;
    case f_bc2: bc1(b + 8, i, 0, 1, out); out[3] = (float)((b[i / 2] >> (4 * (i % 2))) & 15) / 15; break;
    case f_bc3: bc1(b + 8, i, 0, 1, out); out[3] = bc4(b, i, 0); break;
    case f_bc4: out[0] = bc4(b, i, 0); break;
    case f_bc4_snorm: out[0] = bc4(b, i, 1); break;
    case f_bc5: out[0] = bc4(b, i, 0), out[1] = bc4(b + 8, i, 0); break;
    case f_bc5_snorm: out[0] = bc4(b, i, 1), out[1] = bc4(b + 8, i, 1); break;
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

static int failures;

int main(int argc, char **argv) {
    if (argc != 2) return 2;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip compressed",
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
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    if (!supported.textureCompressionBC) { fprintf(stderr, "needs textureCompressionBC\n"); return 1; }
    VkPhysicalDeviceFeatures features = {.textureCompressionBC = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // Blocks: BC1 A is four-color (red to blue), B three-color (green to white, index 3 black);
    // level 0 holds A B / B A, level 1 B. BC2 and BC3 take explicit and interpolated alphas over
    // those colors; BC4 and BC5 channels of 8 (A) and 6 (B) interpolated values.
    static const uint8_t bc1_a[8] = {0x00, 0xf8, 0x1f, 0x00, 0xe4, 0x1b, 0x4e, 0xb1};
    static const uint8_t bc1_b[8] = {0xe0, 0x07, 0xff, 0xff, 0xe4, 0xe4, 0x39, 0x93};
    static const uint8_t alpha_a[8] = {200, 40, 0x88, 0xc6, 0xfa, 0x05, 0x39, 0x77};
    static const uint8_t alpha_b[8] = {40, 200, 0xd1, 0x58, 0x2c, 0x93, 0x1f, 0xe6};
    static const uint8_t snorm_a[8] = {100, 0xce, 0x88, 0xc6, 0xfa, 0x05, 0x39, 0x77};
    static const uint8_t snorm_b[8] = {0xce, 100, 0xd1, 0x58, 0x2c, 0x93, 0x1f, 0xe6};
    static const uint8_t explicit_alpha[8] = {0x10, 0x32, 0x54, 0x76, 0x98, 0xba, 0xdc, 0xfe};
    enum { bc1_rgb, bc1_rgba, bc1_srgb, bc2, bc3, bc4, bc4_snorm, bc5, bc5_snorm, bc6h, bc7, format_count };
    static const VkFormat formats[format_count] = {VK_FORMAT_BC1_RGB_UNORM_BLOCK, VK_FORMAT_BC1_RGBA_UNORM_BLOCK,
        VK_FORMAT_BC1_RGBA_SRGB_BLOCK, VK_FORMAT_BC2_UNORM_BLOCK, VK_FORMAT_BC3_UNORM_BLOCK, VK_FORMAT_BC4_UNORM_BLOCK,
        VK_FORMAT_BC4_SNORM_BLOCK, VK_FORMAT_BC5_UNORM_BLOCK, VK_FORMAT_BC5_SNORM_BLOCK, VK_FORMAT_BC6H_UFLOAT_BLOCK,
        VK_FORMAT_BC7_UNORM_BLOCK};
    static const char *names[format_count] = {"BC1_RGB", "BC1_RGBA", "BC1_SRGB", "BC2", "BC3", "BC4", "BC4_SNORM", "BC5", "BC5_SNORM",
        "BC6H", "BC7"};
    uint8_t blocks[format_count][2][16];
    for (int f = 0; f < format_count; ++f) {
        uint8_t *a = blocks[f][0], *b = blocks[f][1];
        memset(blocks[f], 0, sizeof blocks[f]);
        if (f <= bc1_srgb) { memcpy(a, bc1_a, 8); memcpy(b, bc1_b, 8); }
        else if (f == bc2) { memcpy(a, explicit_alpha, 8); memcpy(a + 8, bc1_a, 8); memcpy(b, explicit_alpha + 0, 8); memcpy(b + 8, bc1_b, 8); }
        else if (f == bc3) { memcpy(a, alpha_a, 8); memcpy(a + 8, bc1_a, 8); memcpy(b, alpha_b, 8); memcpy(b + 8, bc1_b, 8); }
        else if (f == bc4) { memcpy(a, alpha_a, 8); memcpy(b, alpha_b, 8); }
        else if (f == bc4_snorm) { memcpy(a, snorm_a, 8); memcpy(b, snorm_b, 8); }
        else if (f == bc5) { memcpy(a, alpha_a, 8); memcpy(a + 8, alpha_b, 8); memcpy(b, alpha_b, 8); memcpy(b + 8, alpha_a, 8); }
        else if (f == bc5_snorm) { memcpy(a, snorm_a, 8); memcpy(a + 8, snorm_b, 8); memcpy(b, snorm_b, 8); memcpy(b + 8, snorm_a, 8); }
        else for (int k = 0; k < 16; ++k) { a[k] = (uint8_t)(k * 37 + f); b[k] = (uint8_t)(k * 53 + 3 * f); }
    }
    for (int f = 0; f < format_count; ++f) {
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(adapter, formats[f], &properties);
        const VkFormatFeatureFlags needs = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT |
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if ((properties.optimalTilingFeatures & needs) != needs) { fprintf(stderr, "%s lacks its features\n", names[f]); return 1; }
    }

    // Per format: the upload (level 0's rows 12 texels, three blocks, apart from an offset of
    // 16 bytes, then level 1's block), and four readbacks (two levels of each image, tight).
    enum { per_format = 256, upload_0 = 16, upload_1 = 128, readback = format_count * per_format };
    enum { readback_per = 4 * 16 * 2 + 64, blit_readback = readback + format_count * readback_per, cross_readback = blit_readback + 6 * 5 * 4,
           total = cross_readback + 3 * 32 };
    Buffer buffer = make_buffer(total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    for (int f = 0; f < format_count; ++f) {
        const size_t bytes = f == bc1_rgb || f == bc1_rgba || f == bc1_srgb || f == bc4 || f == bc4_snorm ? 8 : 16;
        uint8_t *at = buffer.mapped + f * per_format;
        // Level 0: blocks (0,0) A, (1,0) B, (0,1) B, (1,1) A; the third block of each row is padding.
        memcpy(at + upload_0, blocks[f][0], bytes);
        memcpy(at + upload_0 + bytes, blocks[f][1], bytes);
        memcpy(at + upload_0 + 3 * bytes, blocks[f][1], bytes);
        memcpy(at + upload_0 + 4 * bytes, blocks[f][0], bytes);
        memcpy(at + upload_1, blocks[f][1], bytes);
    }
    Buffer out = make_buffer(format_count * 36 * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

    VkImage images[format_count][2];
    VkDeviceMemory memories[format_count][2];
    VkImageView views[format_count];
    for (int f = 0; f < format_count; ++f) for (int k = 0; k < 2; ++k) {
        VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = formats[f],
            .extent = {6, 5, 1}, .mipLevels = 2, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
        CHECK(vkCreateImage(dev, &info, NULL, &images[f][k]));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(dev, images[f][k], &req);
        memories[f][k] = bind(req, 0);
        CHECK(vkBindImageMemory(dev, images[f][k], memories[f][k], 0));
        if (k == 0) {
            VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = images[f][0],
                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = formats[f], .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 0, 1}};
            CHECK(vkCreateImageView(dev, &view, NULL, &views[f]));
        }
    }
    VkImageCreateInfo blit_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {6, 5, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VkImage blitted;
    CHECK(vkCreateImage(dev, &blit_info, NULL, &blitted));
    VkMemoryRequirements blit_req;
    vkGetImageMemoryRequirements(dev, blitted, &blit_req);
    VkDeviceMemory blit_memory = bind(blit_req, 0);
    CHECK(vkBindImageMemory(dev, blitted, blit_memory, 0));
    // The cross-format copies' images: R32G32 UINT 2x2, BC4 6x5, BC1 RGB 6x5.
    const VkFormat cross_formats[3] = {VK_FORMAT_R32G32_UINT, VK_FORMAT_BC4_UNORM_BLOCK, VK_FORMAT_BC1_RGB_UNORM_BLOCK};
    VkImage cross[3];
    VkDeviceMemory cross_memory[3];
    for (int k = 0; k < 3; ++k) {
        VkImageCreateInfo info = blit_info;
        info.format = cross_formats[k];
        info.extent = k == 0 ? (VkExtent3D){2, 2, 1} : (VkExtent3D){6, 5, 1};
        CHECK(vkCreateImage(dev, &info, NULL, &cross[k]));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(dev, cross[k], &req);
        cross_memory[k] = bind(req, 0);
        CHECK(vkBindImageMemory(dev, cross[k], cross_memory[k], 0));
    }

    // The sampling sets: one per sampled format (BC1 to BC5).
    enum { sampled = bc6h };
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
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, sampled}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, sampled}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = sampled, .poolSizeCount = 2,
        .pPoolSizes = sizes};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSet sets[sampled];
    for (int f = 0; f < sampled; ++f) {
        VkDescriptorSetAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
            .descriptorSetCount = 1, .pSetLayouts = &set_layout};
        CHECK(vkAllocateDescriptorSets(dev, &alloc, &sets[f]));
        VkDescriptorImageInfo image_info = {sampler, views[f], VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorBufferInfo out_info = {out.buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet writes[2] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[f], .dstBinding = 0, .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &image_info},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[f], .dstBinding = 1, .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &out_info}};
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
    VkCommandBufferAllocateInfo command_alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_alloc, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(command, &begin));
    VkImageMemoryBarrier general[2 * format_count + 4];
    for (int i = 0; i < 2 * format_count + 4; ++i)
        general[i] = (VkImageMemoryBarrier){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = i < 2 * format_count ? images[i / 2][i % 2] : i == 2 * format_count ? blitted : cross[i - 2 * format_count - 1],
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1}};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
        2 * format_count + 4, general);
    for (int f = 0; f < format_count; ++f) {
        VkBufferImageCopy uploads[2] = {
            {.bufferOffset = f * per_format + upload_0, .bufferRowLength = 12, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                .imageExtent = {6, 5, 1}},
            {.bufferOffset = f * per_format + upload_1, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1}, .imageExtent = {3, 2, 1}}};
        vkCmdCopyBufferToImage(command, buffer.buffer, images[f][0], VK_IMAGE_LAYOUT_GENERAL, 2, uploads);
    }
    memory_barrier(command, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    for (int f = 0; f < format_count; ++f) {
        VkImageCopy copies[2] = {
            {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                .extent = {6, 5, 1}},
            {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1},
                .extent = {3, 2, 1}}};
        vkCmdCopyImage(command, images[f][0], VK_IMAGE_LAYOUT_GENERAL, images[f][1], VK_IMAGE_LAYOUT_GENERAL, 2, copies);
    }
    const int edges = getenv("TEZHIP_EDGE_COPIES") != NULL;
    const VkImageCopy whole = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .extent = {6, 5, 1}};
    VkImageCopy blocks_to_texels = whole;
    if (!edges) blocks_to_texels.extent = (VkExtent3D){4, 4, 1};
    vkCmdCopyImage(command, images[bc1_rgba][0], VK_IMAGE_LAYOUT_GENERAL, cross[0], VK_IMAGE_LAYOUT_GENERAL, 1, &blocks_to_texels);
    vkCmdCopyImage(command, images[bc4_snorm][0], VK_IMAGE_LAYOUT_GENERAL, cross[2], VK_IMAGE_LAYOUT_GENERAL, 1, &whole);
    VkImageBlit blit = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{0, 0, 0}, {6, 5, 1}},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{0, 0, 0}, {6, 5, 1}}};
    vkCmdBlitImage(command, images[bc1_rgb][0], VK_IMAGE_LAYOUT_GENERAL, blitted, VK_IMAGE_LAYOUT_GENERAL, 1, &blit, VK_FILTER_NEAREST);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    for (int f = 0; f < sampled; ++f) {
        const uint32_t base = (uint32_t)(f * 36);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &sets[f], 0, NULL);
        vkCmdPushConstants(command, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &base);
        vkCmdDispatch(command, 1, 1, 1);
    }
    memory_barrier(command, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT);
    const VkImageCopy texels_to_blocks = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .extent = {edges ? 2u : 1u, edges ? 2u : 1u, 1}};
    vkCmdCopyImage(command, cross[0], VK_IMAGE_LAYOUT_GENERAL, cross[1], VK_IMAGE_LAYOUT_GENERAL, 1, &texels_to_blocks);
    memory_barrier(command, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT);
    for (int k = 0; k < 3; ++k) {
        VkBufferImageCopy read = {.bufferOffset = cross_readback + 32 * k, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageExtent = k == 0 ? (VkExtent3D){2, 2, 1} : (VkExtent3D){6, 5, 1}};
        vkCmdCopyImageToBuffer(command, cross[k], VK_IMAGE_LAYOUT_GENERAL, buffer.buffer, 1, &read);
    }
    for (int f = 0; f < format_count; ++f) for (int k = 0; k < 2; ++k) {
        const VkDeviceSize at = readback + f * readback_per + k * (4 * 16 + 16);
        VkBufferImageCopy reads[2] = {
            {.bufferOffset = at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {6, 5, 1}},
            {.bufferOffset = at + 4 * 16, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1}, .imageExtent = {3, 2, 1}}};
        vkCmdCopyImageToBuffer(command, images[f][k], VK_IMAGE_LAYOUT_GENERAL, buffer.buffer, 2, reads);
    }
    VkBufferImageCopy blit_read = {.bufferOffset = blit_readback, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {6, 5, 1}};
    vkCmdCopyImageToBuffer(command, blitted, VK_IMAGE_LAYOUT_GENERAL, buffer.buffer, 1, &blit_read);
    memory_barrier(command, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    // Block for block: level 0 tight (A B / B A), then level 1 (B).
    for (int f = 0; f < format_count; ++f) for (int k = 0; k < 2; ++k) {
        const size_t bytes = f == bc1_rgb || f == bc1_rgba || f == bc1_srgb || f == bc4 || f == bc4_snorm ? 8 : 16;
        const uint8_t *at = buffer.mapped + readback + f * readback_per + k * (4 * 16 + 16);
        const int order[5] = {0, 1, 1, 0, 1};
        for (int n = 0; n < 5; ++n) {
            const uint8_t *got = n < 4 ? at + n * bytes : at + 4 * 16;
            if (memcmp(got, blocks[f][order[n]], bytes) && failures++ < 16)
                fprintf(stderr, "%s %s block %d differs\n", names[f], k ? "copy" : "image", n);
        }
    }
    // The cross-format copies, each four blocks (or texels) A B / B A of its source.
    for (int k = 0; k < 3; ++k) {
        const int from = k == 2 ? bc4_snorm : bc1_rgba;
        const int order[4] = {0, 1, 1, 0};
        for (int n = 0; n < (k == 2 || edges ? 4 : 1); ++n)
            if (memcmp(buffer.mapped + cross_readback + 32 * k + 8 * n, blocks[from][order[n]], 8) && failures++ < 16)
                fprintf(stderr, "cross-format copy %d block %d differs\n", k, n);
    }
    // Every sampled texel against the decoding.
    const float *sampled_texels = (const float *)out.mapped;
    for (int f = 0; f < sampled; ++f) for (int t = 0; t < 36; ++t) {
        const int level = t >= 30, x = level ? (t - 30) % 3 : t % 6, y = level ? (t - 30) / 3 : t / 6;
        const int block = level ? 1 : ((x / 4) ^ (y / 4)) & 1;
        float want[4];
        decode(f, blocks[f][block], (y % 4) * 4 + x % 4, want);
        for (int c = 0; c < 4; ++c) {
            const float got = sampled_texels[(f * 36 + t) * 4 + c];
            // NVIDIA interpolates these blocks' endpoints within 1/60 of their distance, with its own driver too.
            const float slack = f == f_bc4_snorm || f == f_bc5_snorm ? 0.034f : f == f_bc4 || f == f_bc5 || (f == f_bc3 && c == 3) ? 0.018f : 0.01f;
            if (fabsf(got - want[c]) > slack && failures++ < 16)
                fprintf(stderr, "%s level %d (%d, %d) channel %d: %f, expected %f\n", names[f], level, x, y, c, got, want[c]);
        }
    }
    // The blit: BC1 RGB decoded into RGBA8.
    const int blit_channels = getenv("TEZHIP_OPAQUE_BLIT") ? 4 : 3;
    for (int t = 0; t < 30; ++t) {
        const int x = t % 6, y = t / 6;
        float want[4];
        decode(bc1_rgb, blocks[bc1_rgb][((x / 4) ^ (y / 4)) & 1], (y % 4) * 4 + x % 4, want);
        for (int c = 0; c < blit_channels; ++c) {
            const int got = buffer.mapped[blit_readback + 4 * t + c];
            if (abs(got - (int)lroundf(want[c] * 255)) > 2 && failures++ < 16)
                fprintf(stderr, "blit (%d, %d) channel %d: %d, expected %ld\n", x, y, c, got, lroundf(want[c] * 255));
        }
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyShaderModule(dev, module, NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroySampler(dev, sampler, NULL);
    for (int f = 0; f < format_count; ++f) {
        vkDestroyImageView(dev, views[f], NULL);
        for (int k = 0; k < 2; ++k) {
            vkDestroyImage(dev, images[f][k], NULL);
            vkFreeMemory(dev, memories[f][k], NULL);
        }
    }
    vkDestroyImage(dev, blitted, NULL);
    for (int k = 0; k < 3; ++k) {
        vkDestroyImage(dev, cross[k], NULL);
        vkFreeMemory(dev, cross_memory[k], NULL);
    }
    vkFreeMemory(dev, blit_memory, NULL);
    Buffer buffers[2] = {buffer, out};
    for (int k = 0; k < 2; ++k) {
        vkDestroyBuffer(dev, buffers[k].buffer, NULL);
        vkFreeMemory(dev, buffers[k].memory, NULL);
    }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("compressed: every block, sampled texel and blitted texel matches\n");
    return 0;
}
