// Storage images in the rest of Vulkan's shaderStorageImageExtendedFormats on a Vulkan driver: R8
// and RG8 SNORM, RG8 UNORM, UINT and SINT, A2B10G10R10 UNORM and UINT, R16, RG16 and RGBA16 UNORM
// and SNORM, RG16 UINT, SINT and SFLOAT, and B10G11R11 UFLOAT. For each format, in optimal and (where
// the driver takes it) linear tiling, a 4x4 storage image is written and read back in one compute
// shader (storage_formats.comp) of unknown format, and of the format declared (the test patches
// OpTypeImage's format operand, and the module's StorageImageReadWithoutFormat capability to
// StorageImageExtendedFormats). The image's bytes, copied out, must decode to the values written
// within the format's precision, and the loads must give those decoded values, with the formats'
// missing components 0 and alpha 1.
//
// A driver without the feature passes untested unless REQUIRE is given.
// DUMP (optional) receives the RG16 UNORM declared module.
//
// usage: vulkan_storage_formats FLOAT.comp.spv UINT.comp.spv INT.comp.spv [require] [DUMP]
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 4, texels = side * side };

// A format's numbers: unsigned and signed normalized, floats, unsigned and signed integers.
enum { unorm, snorm, floats, uints, sints };
// How its texels are laid out: components of 8 or 16 bits, A2B10G10R10, B10G11R11.
enum { bytes8, bytes16, packed1010102, packed111110 };

typedef struct {
    VkFormat format;
    const char *name;
    int numbers, layout, components;
    uint32_t spirv;  // SPIR-V's ImageFormat
} Format;

static const Format formats[] = {
    {VK_FORMAT_R8_SNORM, "R8_SNORM", snorm, bytes8, 1, 20},
    {VK_FORMAT_R8G8_UNORM, "R8G8_UNORM", unorm, bytes8, 2, 13},
    {VK_FORMAT_R8G8_SNORM, "R8G8_SNORM", snorm, bytes8, 2, 18},
    {VK_FORMAT_R8G8_UINT, "R8G8_UINT", uints, bytes8, 2, 37},
    {VK_FORMAT_R8G8_SINT, "R8G8_SINT", sints, bytes8, 2, 27},
    {VK_FORMAT_A2B10G10R10_UNORM_PACK32, "A2B10G10R10_UNORM", unorm, packed1010102, 4, 11},
    {VK_FORMAT_A2B10G10R10_UINT_PACK32, "A2B10G10R10_UINT", uints, packed1010102, 4, 34},
    {VK_FORMAT_R16_UNORM, "R16_UNORM", unorm, bytes16, 1, 14},
    {VK_FORMAT_R16_SNORM, "R16_SNORM", snorm, bytes16, 1, 19},
    {VK_FORMAT_R16G16_UNORM, "R16G16_UNORM", unorm, bytes16, 2, 12},
    {VK_FORMAT_R16G16_SNORM, "R16G16_SNORM", snorm, bytes16, 2, 17},
    {VK_FORMAT_R16G16_UINT, "R16G16_UINT", uints, bytes16, 2, 36},
    {VK_FORMAT_R16G16_SINT, "R16G16_SINT", sints, bytes16, 2, 26},
    {VK_FORMAT_R16G16_SFLOAT, "R16G16_SFLOAT", floats, bytes16, 2, 7},
    {VK_FORMAT_R16G16B16A16_UNORM, "R16G16B16A16_UNORM", unorm, bytes16, 4, 10},
    {VK_FORMAT_R16G16B16A16_SNORM, "R16G16B16A16_SNORM", snorm, bytes16, 4, 16},
    {VK_FORMAT_B10G11R11_UFLOAT_PACK32, "B10G11R11_UFLOAT", floats, packed111110, 3, 8},
};
enum { format_count = sizeof formats / sizeof formats[0] };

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

typedef struct { uint32_t *words; size_t count; } Module;

static Module load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END);
    size_t bytes = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    Module m = {malloc(bytes), bytes / 4};
    if (!m.words || fread(m.words, 1, bytes, f) != bytes) exit(1);
    fclose(f);
    return m;
}

// `source` with its storage images declared as `format` (0 leaves them unknown).
static VkShaderModule shader(Module source, uint32_t format, const char *dump) {
    uint32_t *words = malloc(source.count * 4);
    memcpy(words, source.words, source.count * 4);
    for (size_t at = 5; at < source.count && format;) {
        uint32_t op = words[at] & 0xffff, count = words[at] >> 16;
        if (count == 0) break;
        if (op == 17 && words[at + 1] == 55) words[at + 1] = 49;              // ReadWithoutFormat → StorageImageExtendedFormats
        else if (op == 17 && words[at + 1] == 56) words[at + 1] = 1;          // WriteWithoutFormat → Shader again
        else if (op == 25 && count >= 9 && words[at + 7] == 2) words[at + 8] = format;
        at += count;
    }
    if (dump) {
        FILE *f = fopen(dump, "wb");
        if (f) { fwrite(words, 4, source.count, f); fclose(f); }
    }
    VkShaderModuleCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = source.count * 4, .pCode = words};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(dev, &info, NULL, &module));
    free(words);
    return module;
}

static int has_extension(const VkExtensionProperties *list, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; ++i) if (!strcmp(list[i].extensionName, name)) return 1;
    return 0;
}

static float half_value(uint32_t h) {
    int exponent = (h >> 10) & 31, mantissa = h & 1023;
    float magnitude = exponent == 0 ? ldexpf((float)mantissa, -24) : exponent == 31 ? INFINITY : ldexpf((float)(mantissa | 1024), exponent - 25);
    return (h & 0x8000) ? -magnitude : magnitude;
}

// An unsigned float of `bits` mantissa bits and 5 exponent bits.
static float small_float(uint32_t v, int bits) {
    int exponent = (int)(v >> bits) & 31, mantissa = (int)(v & ((1u << bits) - 1));
    if (exponent == 0) return ldexpf((float)mantissa, -14 - bits);
    if (exponent == 31) return INFINITY;
    return ldexpf((float)(mantissa | (1 << bits)), exponent - 15 - bits);
}

// Texel `t`'s stored components, decoded: floats in `f`, integers in `i`.
static void decode(const Format *format, const uint8_t *texel, float f[4], int64_t i[4]) {
    for (int c = 0; c < 4; ++c) { f[c] = c == 3 ? 1 : 0; i[c] = c == 3 ? 1 : 0; }
    uint32_t raw[4] = {0};
    int widths[4] = {0};
    if (format->layout == bytes8) for (int c = 0; c < format->components; ++c) { raw[c] = texel[c]; widths[c] = 8; }
    if (format->layout == bytes16) for (int c = 0; c < format->components; ++c) { raw[c] = texel[2 * c] | (uint32_t)texel[2 * c + 1] << 8; widths[c] = 16; }
    uint32_t word = texel[0] | (uint32_t)texel[1] << 8 | (uint32_t)texel[2] << 16 | (uint32_t)texel[3] << 24;
    if (format->layout == packed1010102) {
        raw[0] = word & 1023; raw[1] = (word >> 10) & 1023; raw[2] = (word >> 20) & 1023; raw[3] = word >> 30;
        widths[0] = widths[1] = widths[2] = 10; widths[3] = 2;
    }
    if (format->layout == packed111110) {
        f[0] = small_float(word & 2047, 6); f[1] = small_float((word >> 11) & 2047, 6); f[2] = small_float(word >> 22, 5);
        return;
    }
    for (int c = 0; c < format->components; ++c) {
        uint32_t top = (1u << widths[c]) - 1;
        int64_t signed_value = (raw[c] & (1u << (widths[c] - 1))) ? (int64_t)raw[c] - (int64_t)top - 1 : (int64_t)raw[c];
        if (format->numbers == unorm) f[c] = (float)raw[c] / (float)top;
        if (format->numbers == snorm) f[c] = fmaxf((float)signed_value / (float)(top >> 1), -1.0f);
        if (format->numbers == floats) f[c] = half_value(raw[c]);
        if (format->numbers == uints) i[c] = raw[c];
        if (format->numbers == sints) i[c] = signed_value;
    }
}

static uint32_t texel_bytes(const Format *format) {
    return format->layout == bytes8 ? (uint32_t)format->components : format->layout == bytes16 ? 2u * (uint32_t)format->components : 4u;
}

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: %s FLOAT.comp.spv UINT.comp.spv INT.comp.spv [require] [DUMP]\n", argv[0]); return 2; }
    const int require = argc > 4 && !strcmp(argv[4], "require");
    const char *dump = argc > 5 ? argv[5] : NULL;
    const Module modules[3] = {load(argv[1]), load(argv[2]), load(argv[3])};
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *extensions = calloc(count ? count : 1, sizeof *extensions);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, extensions));
    const char *portability = "VK_KHR_portability_enumeration";
    const int portable = has_extension(extensions, count, portability);
    free(extensions);
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0};
    VkInstanceCreateInfo create = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .flags = portable ? VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR : 0, .pApplicationInfo = &app,
        .enabledExtensionCount = portable ? 1 : 0, .ppEnabledExtensionNames = &portability};
    VkInstance instance;
    CHECK(vkCreateInstance(&create, NULL, &instance));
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
    VkPhysicalDeviceFeatures offered;
    vkGetPhysicalDeviceFeatures(adapter, &offered);
    if (!offered.shaderStorageImageExtendedFormats || !offered.shaderStorageImageReadWithoutFormat ||
        !offered.shaderStorageImageWriteWithoutFormat) {
        if (require) { fprintf(stderr, "shaderStorageImageExtendedFormats or the formatless reads and writes not offered\n"); return 1; }
        printf("storage_formats: shaderStorageImageExtendedFormats not offered, nothing tested\n");
        return 0;
    }
    // The feature requires storage images of every one of these formats in optimal tiling.
    int missing = 0;
    for (int k = 0; k < format_count; ++k) {
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(adapter, formats[k].format, &properties);
        if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) {
            fprintf(stderr, "%s: no optimal storage images\n", formats[k].name);
            ++missing;
        }
    }
    if (missing) return 1;
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *subset = "VK_KHR_portability_subset";
    const int needs_subset = has_extension(device_extensions, device_count, subset);
    free(device_extensions);
    VkPhysicalDeviceFeatures enabled = {.shaderStorageImageExtendedFormats = VK_TRUE, .shaderStorageImageReadWithoutFormat = VK_TRUE,
        .shaderStorageImageWriteWithoutFormat = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset, .pEnabledFeatures = &enabled};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    VkDescriptorSetLayoutBinding bindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2,
        .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_info, NULL, &set_layout));
    VkPushConstantRange push = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 8};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &push};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = sizes};
    VkDescriptorPool descriptors;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptors));
    // The loads (16 texels of 16 bytes), then the image's bytes (16 texels of 8 bytes at most).
    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 256 + 128,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer readback;
    CHECK(vkCreateBuffer(dev, &buffer_info, NULL, &readback));
    VkMemoryRequirements buffer_req;
    vkGetBufferMemoryRequirements(dev, readback, &buffer_req);
    VkDeviceMemory readback_memory = bind(buffer_req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, readback, readback_memory, 0));
    uint8_t *mapped;
    CHECK(vkMapMemory(dev, readback_memory, 0, VK_WHOLE_SIZE, 0, (void **)&mapped));
    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));

    int failures = 0, runs = 0, linear_runs = 0;
    for (int k = 0; k < format_count; ++k) {
        const Format *format = &formats[k];
        const int kind = format->numbers == uints ? 1 : format->numbers == sints ? 2 : 0;
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(adapter, format->format, &properties);
        const int linear = (properties.linearTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
        for (int tiling = 0; tiling < (linear ? 2 : 1); ++tiling)
        for (int declared = 0; declared < 2; ++declared) {
            VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                .format = format->format, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
                .tiling = tiling ? VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL,
                .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
            VkImage image;
            CHECK(vkCreateImage(dev, &image_info, NULL, &image));
            VkMemoryRequirements req;
            vkGetImageMemoryRequirements(dev, image, &req);
            VkDeviceMemory image_memory = bind(req, tiling ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT : 0);
            CHECK(vkBindImageMemory(dev, image, image_memory, 0));
            VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image,
                .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format->format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            VkImageView view;
            CHECK(vkCreateImageView(dev, &view_info, NULL, &view));
            VkDescriptorSetAllocateInfo set_alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptors,
                .descriptorSetCount = 1, .pSetLayouts = &set_layout};
            VkDescriptorSet set;
            CHECK(vkAllocateDescriptorSets(dev, &set_alloc, &set));
            VkDescriptorImageInfo image_descriptor = {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
            VkDescriptorBufferInfo buffer_descriptor = {readback, 0, 256};
            VkWriteDescriptorSet writes[2] = {
                {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &image_descriptor},
                {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
                    .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &buffer_descriptor}};
            vkUpdateDescriptorSets(dev, 2, writes, 0, NULL);
            VkShaderModule module = shader(modules[kind], declared ? format->spirv : 0,
                declared && format->format == VK_FORMAT_R16G16_UNORM ? dump : NULL);
            VkComputePipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
                .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                    .module = module, .pName = "main"}, .layout = layout};
            VkPipeline pipeline;
            CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));

            memset(mapped, 0xcd, 256 + 128);
            CHECK(vkResetCommandBuffer(command, 0));
            VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            CHECK(vkBeginCommandBuffer(command, &begin));
            VkImageMemoryBarrier to_general = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL,
                1, &to_general);
            vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
            vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
            // Normalized values in [0, 1], in [-1, 1] for SNORM.
            const float scale_bias[2] = {format->numbers == snorm ? 2.0f : 1.0f, format->numbers == snorm ? -1.0f : 0.0f};
            vkCmdPushConstants(command, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 8, scale_bias);
            vkCmdDispatch(command, 1, 1, 1);
            VkMemoryBarrier written = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_HOST_READ_BIT};
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                0, 1, &written, 0, NULL, 0, NULL);
            VkBufferImageCopy region = {.bufferOffset = 256, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
            vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_GENERAL, readback, 1, &region);
            VkMemoryBarrier copied = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &copied, 0, NULL, 0, NULL);
            CHECK(vkEndCommandBuffer(command));
            VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
            CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
            CHECK(vkQueueWaitIdle(queue));

            int wrong = 0;
            for (int t = 0; t < texels && wrong < 3; ++t) {
                const int x = t % side, y = t / side;
                float stored[4];
                int64_t stored_int[4];
                decode(format, mapped + 256 + t * texel_bytes(format), stored, stored_int);
                const float unit[4] = {x / 3.0f, y / 3.0f, (x + y) / 6.0f, 1.0f - x / 3.0f};
                const int64_t uint_value[4] = {x + 4 * y, y, 3, x}, int_value[4] = {x + 4 * y - 8, -y, 5, -x};
                const float *loaded_float = (const float *)(mapped + t * 16);
                const int32_t *loaded_int = (const int32_t *)(mapped + t * 16);
                const uint32_t *loaded_uint = (const uint32_t *)(mapped + t * 16);
                for (int c = 0; c < 4; ++c) {
                    const int present = c < format->components;
                    if (kind == 0) {
                        const float written_value = unit[c] * scale_bias[0] + scale_bias[1];
                        const float want = present ? written_value : c == 3 ? 1.0f : 0.0f;
                        // A unit in the last place of the normalized formats; half floats' 11 bits; the small floats' 6 or 7.
                        const float within = format->numbers == unorm ? 1.0f / (format->layout == bytes8 ? 255 : format->layout == bytes16 ? 65535 : 1023)
                            : format->numbers == snorm ? 1.0f / (format->layout == bytes8 ? 127 : 32767)
                            : format->layout == bytes16 ? fabsf(want) / 1024 + 1e-6f : fabsf(want) / 32 + 1e-4f;
                        const float load_within = 1e-5f + fabsf(stored[c]) * 1e-6f;
                        if (fabsf(stored[c] - want) > within + 1e-6f || fabsf(loaded_float[c] - stored[c]) > load_within) {
                            fprintf(stderr, "%s %s %s texel %d component %d: wrote %g, stored %g, loaded %g\n", format->name,
                                tiling ? "linear" : "optimal", declared ? "declared" : "unknown", t, c, (double)want, (double)stored[c],
                                (double)loaded_float[c]);
                            ++wrong;
                            break;
                        }
                    } else {
                        const int64_t want = present ? (kind == 1 ? uint_value[c] : int_value[c]) : c == 3 ? 1 : 0;
                        const int64_t loaded = kind == 1 ? (int64_t)loaded_uint[c] : (int64_t)loaded_int[c];
                        if (stored_int[c] != want || loaded != want) {
                            fprintf(stderr, "%s %s %s texel %d component %d: wrote %lld, stored %lld, loaded %lld\n", format->name,
                                tiling ? "linear" : "optimal", declared ? "declared" : "unknown", t, c, (long long)want,
                                (long long)stored_int[c], (long long)loaded);
                            ++wrong;
                            break;
                        }
                    }
                }
            }
            if (wrong) ++failures;
            ++runs;
            if (tiling) ++linear_runs;
            vkDestroyPipeline(dev, pipeline, NULL);
            vkDestroyShaderModule(dev, module, NULL);
            CHECK(vkFreeDescriptorSets(dev, descriptors, 1, &set));
            vkDestroyImageView(dev, view, NULL);
            vkDestroyImage(dev, image, NULL);
            vkFreeMemory(dev, image_memory, NULL);
        }
    }
    if (failures) { fprintf(stderr, "%d of %d runs wrong\n", failures, runs); return 1; }
    printf("storage_formats: %d formats written and read back, %d runs (%d linear)\n", format_count, runs, linear_runs);
    vkDestroyDevice(dev, NULL);
    vkDestroyInstance(instance, NULL);
    return 0;
}
