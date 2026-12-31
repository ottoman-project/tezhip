// Uniform texel buffers of R32G32B32 UINT, SINT and SFLOAT, every result checked. Metal has no pixel
// format for them, so Tezhip views each as R32's texels, three to one of the view's, and every stage
// tells such a view apart by its binding (KirMsl.texel_triples). A dispatch (rgb32.comp) of 32
// invocations reads views of 24 texels at offsets of one buffer, beside an RGBA8 view and a combined
// image sampler in the same set, and stores what it fetched with the views' sizes.
//
//  - Texels 0 to 23 are checked on every device: UINT (3i + 1, 3i + 2, 3i + 3, 1), SINT
//    (-(i + 1), 7i, -100, 1), SFLOAT (i / 2, -i, 1000 + i, 1), RGBA8 (i, 2i, 255 - i, 128).
//  - With `robust2`, the device enables robustBufferAccess2 (VK_EXT_robustness2), so texels 24 to 31
//    are (0, 0, 0, 1), as for a format without alpha; without, they are undefined and not looked at.
//  - With `optional`, a device whose formats lack the feature passes, saying so (host Vulkan over
//    MoltenVK, which has none); without, the feature must be there.
//
// usage: vulkan_rgb32 RGB32.comp.spv [robust2] [optional]
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

// Texels a view holds, and invocations, which read past the views from `texels` on.
enum { texels = 24, invocations = 32, rows = 5 };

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

static int has_extension(const VkExtensionProperties *list, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; ++i) if (!strcmp(list[i].extensionName, name)) return 1;
    return 0;
}

static uint32_t float_bits(float value) { uint32_t bits; memcpy(&bits, &value, 4); return bits; }

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s RGB32.comp.spv [robust2] [optional]\n", argv[0]); return 2; }
    int robust2 = 0, optional = 0;
    for (int k = 2; k < argc; ++k) {
        if (!strcmp(argv[k], "robust2")) robust2 = 1;
        else if (!strcmp(argv[k], "optional")) optional = 1;
        else { fprintf(stderr, "unknown argument %s\n", argv[k]); return 2; }
    }
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *extensions = calloc(count ? count : 1, sizeof *extensions);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, extensions));
    const char *portability = "VK_KHR_portability_enumeration";
    int portable = has_extension(extensions, count, portability);
    free(extensions);
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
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

    // The three formats are uniform texel buffers, or (optional) the device says none is.
    const VkFormat formats[3] = {VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32_SINT, VK_FORMAT_R32G32B32_SFLOAT};
    int offered = 0;
    for (int k = 0; k < 3; ++k) {
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(adapter, formats[k], &properties);
        offered += (properties.bufferFeatures & VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT) != 0;
    }
    if (offered != 3) {
        if (optional && offered == 0) { printf("rgb32: the device offers no RGB32 texel buffers\n"); return 0; }
        fprintf(stderr, "%d of the 3 RGB32 formats are uniform texel buffers\n", offered);
        return 1;
    }

    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    int needs_subset = has_extension(device_extensions, device_count, "VK_KHR_portability_subset");
    int has_robust2 = has_extension(device_extensions, device_count, "VK_EXT_robustness2");
    free(device_extensions);
    VkPhysicalDeviceRobustness2FeaturesEXT robustness2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
    if (robust2) {
        if (!has_robust2) { fprintf(stderr, "no VK_EXT_robustness2\n"); return 1; }
        VkPhysicalDeviceFeatures2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &robustness2};
        vkGetPhysicalDeviceFeatures2(adapter, &all);
        if (!robustness2.robustBufferAccess2 || !all.features.robustBufferAccess) { fprintf(stderr, "no robustBufferAccess2\n"); return 1; }
        robustness2 = (VkPhysicalDeviceRobustness2FeaturesEXT){.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT,
            .robustBufferAccess2 = VK_TRUE};
    }
    const char *device_names[2];
    uint32_t named = 0;
    if (robust2) device_names[named++] = "VK_EXT_robustness2";
    if (needs_subset) device_names[named++] = "VK_KHR_portability_subset";
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures features = {.robustBufferAccess = robust2 ? VK_TRUE : VK_FALSE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = robust2 ? &robustness2 : NULL,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues, .enabledExtensionCount = named, .ppEnabledExtensionNames = device_names,
        .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    VkPhysicalDeviceProperties device_properties;
    vkGetPhysicalDeviceProperties(adapter, &device_properties);
    if (device_properties.limits.minTexelBufferOffsetAlignment > 512) { fprintf(stderr, "texel offsets too coarse\n"); return 1; }

    // The views: UINT at 0, SINT at 512, SFLOAT at 1,024 (12 bytes a texel), RGBA8 at 1,536.
    const VkDeviceSize offsets[4] = {0, 512, 1024, 1536};
    const VkFormat view_formats[4] = {VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32_SINT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R8G8B8A8_UNORM};
    const VkDeviceSize texel_bytes[4] = {12, 12, 12, 4};
    Buffer inputs = make_buffer(2048, VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT);
    for (int i = 0; i < texels; ++i) {
        uint32_t *u = (uint32_t *)(inputs.mapped + offsets[0]) + 3 * i;
        u[0] = 3u * (uint32_t)i + 1u; u[1] = 3u * (uint32_t)i + 2u; u[2] = 3u * (uint32_t)i + 3u;
        int32_t *s = (int32_t *)(inputs.mapped + offsets[1]) + 3 * i;
        s[0] = -(i + 1); s[1] = 7 * i; s[2] = -100;
        float *f = (float *)(inputs.mapped + offsets[2]) + 3 * i;
        f[0] = (float)i / 2; f[1] = (float)-i; f[2] = 1000.0f + (float)i;
        uint8_t *c = inputs.mapped + offsets[3] + 4 * i;
        c[0] = (uint8_t)i; c[1] = (uint8_t)(2 * i); c[2] = (uint8_t)(255 - i); c[3] = 128;
    }
    VkBufferView views[4];
    for (int k = 0; k < 4; ++k) {
        VkBufferViewCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, .buffer = inputs.buffer,
            .format = view_formats[k], .offset = offsets[k], .range = texels * texel_bytes[k]};
        CHECK(vkCreateBufferView(dev, &info, NULL, &views[k]));
    }
    Buffer out = make_buffer(invocations * rows * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

    // A 1x1 RGBA8 image of (64, 128, 192, 255), uploaded from a buffer, and a nearest sampler.
    Buffer pixel = make_buffer(4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    pixel.mapped[0] = 64; pixel.mapped[1] = 128; pixel.mapped[2] = 192; pixel.mapped[3] = 255;
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {1, 1, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements image_req;
    vkGetImageMemoryRequirements(dev, image, &image_req);
    VkDeviceMemory image_memory = bind(image_req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    CHECK(vkBindImageMemory(dev, image, image_memory, 0));
    VkImageViewCreateInfo image_view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView image_view;
    CHECK(vkCreateImageView(dev, &image_view_info, NULL, &image_view));
    VkSamplerCreateInfo sampler_info = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkSampler sampler;
    CHECK(vkCreateSampler(dev, &sampler_info, NULL, &sampler));

    VkDescriptorSetLayoutBinding bindings[6];
    for (uint32_t k = 0; k < 4; ++k)
        bindings[k] = (VkDescriptorSetLayoutBinding){k, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    bindings[4] = (VkDescriptorSetLayoutBinding){4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    bindings[5] = (VkDescriptorSetLayoutBinding){5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 6,
        .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &layout_info, NULL, &set_layout));
    VkPipelineLayoutCreateInfo pipeline_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &pipeline_layout_info, NULL, &pipeline_layout));
    VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 4}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 3,
        .pPoolSizes = sizes};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSetAllocateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &set_info, &set));
    VkDescriptorImageInfo image_descriptor = {sampler, image_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorBufferInfo out_descriptor = {out.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[6];
    for (uint32_t k = 0; k < 4; ++k)
        writes[k] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = k,
            .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, .pTexelBufferView = &views[k]};
    writes[4] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 4,
        .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &image_descriptor};
    writes[5] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 5,
        .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &out_descriptor};
    vkUpdateDescriptorSets(dev, 6, writes, 0, NULL);

    VkComputePipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = shader(argv[1]), .pName = "main"}, .layout = pipeline_layout};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    VkImageMemoryBarrier to_copy = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_copy);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {1, 1, 1}};
    vkCmdCopyBufferToImage(command, pixel.buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    VkImageMemoryBarrier to_read = to_copy;
    to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &to_read);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &set, 0, NULL);
    vkCmdDispatch(command, 1, 1, 1);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    int bad = 0;
    const uint32_t *got = (const uint32_t *)out.mapped;
    const uint32_t one = float_bits(1.0f);
    for (int i = 0; i < invocations; ++i) {
        const uint32_t *row = got + 4 * rows * i;
        uint32_t want[rows][4];
        if (i < texels) {
            uint32_t u[4] = {3u * (uint32_t)i + 1u, 3u * (uint32_t)i + 2u, 3u * (uint32_t)i + 3u, 1};
            uint32_t s[4] = {(uint32_t)-(i + 1), (uint32_t)(7 * i), (uint32_t)-100, 1};
            uint32_t f[4] = {float_bits((float)i / 2), float_bits((float)-i), float_bits(1000.0f + (float)i), one};
            memcpy(want[0], u, 16); memcpy(want[1], s, 16); memcpy(want[2], f, 16);
        } else if (robust2) {
            // robustBufferAccess2: (0, 0, 0, 1) past a view of a format without alpha.
            uint32_t u[4] = {0, 0, 0, 1}, f[4] = {0, 0, 0, one};
            memcpy(want[0], u, 16); memcpy(want[1], u, 16); memcpy(want[2], f, 16);
        } else {
            continue;
        }
        // Sizes, and the RGBA8 texel packed again (past the view, robust2's zeros: RGBA8 has alpha).
        uint32_t packed = i < texels ? (uint32_t)i | (uint32_t)(2 * i) << 8 | (uint32_t)(255 - i) << 16 | 128u << 24 : 0;
        uint32_t sizes[4] = {texels, texels, texels, packed};
        uint32_t sampled[4] = {float_bits(64.0f / 255), float_bits(128.0f / 255), float_bits(192.0f / 255), one};
        memcpy(want[3], sizes, 16); memcpy(want[4], sampled, 16);
        for (int r = 0; r < rows; ++r)
            for (int c = 0; c < 4; ++c) {
                // The sampled texel's normalized values may differ in their last bit.
                uint32_t diff = row[4 * r + c] > want[r][c] ? row[4 * r + c] - want[r][c] : want[r][c] - row[4 * r + c];
                if (r == 4 ? diff > 1 : diff != 0) {
                    if (bad < 12) fprintf(stderr, "invocation %d row %d component %d: 0x%08x, wanted 0x%08x\n", i, r, c, row[4 * r + c], want[r][c]);
                    ++bad;
                }
            }
    }
    if (bad) { fprintf(stderr, "%d words wrong\n", bad); return 1; }
    printf("rgb32: %d texels of 3 RGB32 views, an RGBA8 view and a sampled image%s\n", texels, robust2 ? ", and robustBufferAccess2's past them" : "");
    vkDestroyDevice(dev, NULL);
    vkDestroyInstance(instance, NULL);
    return 0;
}
