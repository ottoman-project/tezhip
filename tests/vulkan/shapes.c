// 1D and 3D images on a Vulkan driver, each level, layer and depth slice a solid color of
// its own, every result checked:
//  - a 64-texel 1D image of 3 levels and 2 layers, uploaded per level and layer, sampled
//    through a 1D-array view and a 1D view of layer 1;
//  - a 16x16x8 3D image of 2 levels, uploaded per slice (level 0 slices 0-3 in one copy,
//    4-7 in another); vkCmdClearColorImage clears level 1, and it is sampled through a 3D
//    view; level 0's slices 2-5 are copied into slices 0-3 of a second 3D image, and its
//    slices 6-7 back to a buffer;
//  - a 32-texel 1D color attachment, cleared by its pass and, inside the pass, texels 8-15
//    by vkCmdClearAttachments.
//
// usage: vulkan_shapes FULLSCREEN.vert.spv SHAPES.frag.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { line_width = 64, line_levels = 3, line_layers = 2, volume_side = 16, volume_depth = 8, target_width = 8, target_height = 4,
       attachment_width = 32 };
// Each (kind, level, layer or slice)'s color: distinct bytes, alpha opaque.
static void color_of(int kind, int level, int index, uint8_t out[4]) {
    out[0] = (uint8_t)(40 * kind + 11 * level + 7);
    out[1] = (uint8_t)(23 * index + 5 * level + 3);
    out[2] = (uint8_t)(200 - 9 * index - 30 * kind);
    out[3] = 255;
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
    if (argc != 3) return 2;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip shapes",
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
    if (props.limits.maxImageDimension1D < line_width || props.limits.maxImageDimension3D < volume_side) {
        fprintf(stderr, "needs 1D and 3D images\n");
        return 1;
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

    const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    const VkImageUsageFlags sampled = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkImageCreateInfo infos[4] = {
        {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_1D, .format = format, .extent = {line_width, 1, 1},
         .mipLevels = line_levels, .arrayLayers = line_layers, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
         .usage = sampled},
        {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_3D, .format = format,
         .extent = {volume_side, volume_side, volume_depth}, .mipLevels = 2, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
         .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = sampled},
        {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_3D, .format = format,
         .extent = {volume_side, volume_side, 4}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
         .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT},
        {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_1D, .format = format, .extent = {attachment_width, 1, 1},
         .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
         .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT}};
    VkImage images[4];
    VkDeviceMemory memories[4];
    for (int i = 0; i < 4; ++i) {
        CHECK(vkCreateImage(dev, &infos[i], NULL, &images[i]));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(dev, images[i], &req);
        memories[i] = bind(req, 0);
        CHECK(vkBindImageMemory(dev, images[i], memories[i], 0));
    }
    VkImage lines = images[0], volume = images[1], layers = images[2], attachment = images[3];

    // Uploads: the 1D image's (level, layer)s, then the 3D image's level 0 and 1 slices; then
    // readbacks of the target, the 2D-array layers, slices 6-7 and the attachment.
    enum { line_at = 0, volume_at = 4096, target_at = volume_at + volume_side * volume_side * volume_depth * 4 + 8 * 8 * 4 * 4,
           layers_at = target_at + target_width * target_height * 4, slices_at = layers_at + volume_side * volume_side * 4 * 4,
           attachment_at = slices_at + volume_side * volume_side * 2 * 4, total = attachment_at + attachment_width * 4 };
    Buffer buffer = make_buffer(total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkBufferImageCopy line_copies[line_levels * line_layers];
    uint32_t at = line_at;
    for (int level = 0; level < line_levels; ++level) for (int layer = 0; layer < line_layers; ++layer) {
        const uint32_t width = line_width >> level;
        uint8_t c[4];
        color_of(1, level, layer, c);
        for (uint32_t x = 0; x < width; ++x) memcpy(buffer.mapped + at + 4 * x, c, 4);
        line_copies[level * line_layers + layer] = (VkBufferImageCopy){.bufferOffset = at,
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)level, (uint32_t)layer, 1}, .imageExtent = {width, 1, 1}};
        at += 4 * width;
    }
    // Level 0 slices in two copies of four, then level 1's eight-by-eight slices in one.
    for (int level = 0; level < 2; ++level) {
        const uint32_t side = volume_side >> level, depth = volume_depth >> level;
        const uint32_t base = level == 0 ? volume_at : volume_at + volume_side * volume_side * volume_depth * 4;
        for (uint32_t z = 0; z < depth; ++z) {
            uint8_t c[4];
            color_of(2, level, (int)z, c);
            for (uint32_t t = 0; t < side * side; ++t) memcpy(buffer.mapped + base + 4 * (z * side * side + t), c, 4);
        }
    }
    const uint32_t level1_at = volume_at + volume_side * volume_side * volume_depth * 4;
    VkBufferImageCopy volume_copies[3] = {
        {.bufferOffset = volume_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageOffset = {0, 0, 0},
         .imageExtent = {volume_side, volume_side, 4}},
        {.bufferOffset = volume_at + volume_side * volume_side * 4 * 4, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
         .imageOffset = {0, 0, 4}, .imageExtent = {volume_side, volume_side, 4}},
        {.bufferOffset = level1_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1},
         .imageExtent = {volume_side / 2, volume_side / 2, volume_depth / 2}}};

    VkSamplerCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 16};
    VkSampler sampler;
    CHECK(vkCreateSampler(dev, &sc, NULL, &sampler));
    VkImageViewCreateInfo vcs[3] = {
        {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = lines, .viewType = VK_IMAGE_VIEW_TYPE_1D_ARRAY, .format = format,
         .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, line_levels, 0, line_layers}},
        {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = volume, .viewType = VK_IMAGE_VIEW_TYPE_3D, .format = format,
         .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 0, 1}},
        {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = lines, .viewType = VK_IMAGE_VIEW_TYPE_1D, .format = format,
         .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 1, 1}}};
    VkImageView views[3];
    for (int i = 0; i < 3; ++i) CHECK(vkCreateImageView(dev, &vcs[i], NULL, &views[i]));
    VkDescriptorSetLayoutBinding bindings[3];
    for (uint32_t b = 0; b < 3; ++b)
        bindings[b] = (VkDescriptorSetLayoutBinding){b, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo slc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3,
        .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &slc, NULL, &set_layout));
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3};
    VkDescriptorPoolCreateInfo dpc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
        .pPoolSizes = &size};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &dpc, NULL, &pool));
    VkDescriptorSetAllocateInfo dsa = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &dsa, &set));
    VkDescriptorImageInfo image_infos[3];
    // The sampled images stay in the general layout their copies used.
    for (int i = 0; i < 3; ++i) image_infos[i] = (VkDescriptorImageInfo){sampler, views[i], VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .descriptorCount = 3,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = image_infos};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);

    // The 8x4 target and its pass, and the 1D attachment's pass.
    VkImageCreateInfo tc = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {target_width, target_height, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage target;
    CHECK(vkCreateImage(dev, &tc, NULL, &target));
    VkMemoryRequirements treq;
    vkGetImageMemoryRequirements(dev, target, &treq);
    VkDeviceMemory target_memory = bind(treq, 0);
    CHECK(vkBindImageMemory(dev, target, target_memory, 0));
    VkImageViewCreateInfo tvc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = target, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView target_view;
    CHECK(vkCreateImageView(dev, &tvc, NULL, &target_view));
    VkImageViewCreateInfo avc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = attachment, .viewType = VK_IMAGE_VIEW_TYPE_1D,
        .format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView attachment_view;
    CHECK(vkCreateImageView(dev, &avc, NULL, &attachment_view));
    VkAttachmentDescription color = {.format = format, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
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
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &rc, NULL, &pass));
    VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 1,
        .pAttachments = &target_view, .width = target_width, .height = target_height, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &fc, NULL, &framebuffer));
    VkFramebufferCreateInfo afc = fc;
    afc.pAttachments = &attachment_view;
    afc.width = attachment_width;
    afc.height = 1;
    VkFramebuffer attachment_framebuffer;
    CHECK(vkCreateFramebuffer(dev, &afc, NULL, &attachment_framebuffer));

    VkPipelineLayoutCreateInfo plc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &plc, NULL, &layout));
    VkShaderModule vertex = shader(argv[1]), fragment = shader(argv[2]);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment,
         .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, target_width, target_height, 0, 1};
    VkRect2D scissor = {{0, 0}, {target_width, target_height}};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
        .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkGraphicsPipelineCreateInfo gpc = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
        .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = layout, .renderPass = pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpc, NULL, &pipeline));

    VkCommandPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &pc, NULL, &command_pool));
    VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &ca, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkImageMemoryBarrier general[3];
    for (int i = 0; i < 3; ++i)
        general[i] = (VkImageMemoryBarrier){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = images[i],
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 3, general);
    vkCmdCopyBufferToImage(cmd, buffer.buffer, lines, VK_IMAGE_LAYOUT_GENERAL, line_levels * line_layers, line_copies);
    vkCmdCopyBufferToImage(cmd, buffer.buffer, volume, VK_IMAGE_LAYOUT_GENERAL, 3, volume_copies);
    VkMemoryBarrier written = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1,
        &written, 0, NULL, 0, NULL);
    // Level 1 of the 3D image cleared; level 0's slices 2-5 into the second 3D image.
    const VkClearColorValue cleared = {.float32 = {0.25f, 0.502f, 0.75f, 1.0f}};
    const VkImageSubresourceRange level1 = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, 0, 1};
    vkCmdClearColorImage(cmd, volume, VK_IMAGE_LAYOUT_GENERAL, &cleared, 1, &level1);
    VkImageCopy into_layers = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffset = {0, 0, 2},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .extent = {volume_side, volume_side, 4}};
    vkCmdCopyImage(cmd, volume, VK_IMAGE_LAYOUT_GENERAL, layers, VK_IMAGE_LAYOUT_GENERAL, 1, &into_layers);
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1,
        &written, 0, NULL, 0, NULL);
    VkBufferImageCopy layer_back = {.bufferOffset = layers_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {volume_side, volume_side, 4}};
    vkCmdCopyImageToBuffer(cmd, layers, VK_IMAGE_LAYOUT_GENERAL, buffer.buffer, 1, &layer_back);
    VkBufferImageCopy slices_back = {.bufferOffset = slices_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageOffset = {0, 0, 6}, .imageExtent = {volume_side, volume_side, 2}};
    vkCmdCopyImageToBuffer(cmd, volume, VK_IMAGE_LAYOUT_GENERAL, buffer.buffer, 1, &slices_back);
    // Sample them.
    VkClearValue black = {.color = {.float32 = {0, 0, 0, 0}}};
    VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {target_width, target_height}}, .clearValueCount = 1, .pClearValues = &black};
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, NULL);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    // The 1D attachment: cleared to one color, texels 8-15 to another.
    VkClearValue first = {.color = {.float32 = {1, 0, 0, 1}}};
    VkRenderPassBeginInfo ab = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
        .framebuffer = attachment_framebuffer, .renderArea = {{0, 0}, {attachment_width, 1}}, .clearValueCount = 1, .pClearValues = &first};
    vkCmdBeginRenderPass(cmd, &ab, VK_SUBPASS_CONTENTS_INLINE);
    VkClearAttachment second = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = 0,
        .clearValue = {.color = {.float32 = {0, 1, 0, 1}}}};
    VkClearRect rect = {{{8, 0}, {8, 1}}, 0, 1};
    vkCmdClearAttachments(cmd, 1, &second, 1, &rect);
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy target_back = {.bufferOffset = target_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {target_width, target_height, 1}};
    vkCmdCopyImageToBuffer(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer.buffer, 1, &target_back);
    VkBufferImageCopy attachment_back = {.bufferOffset = attachment_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {attachment_width, 1, 1}};
    vkCmdCopyImageToBuffer(cmd, attachment, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer.buffer, 1, &attachment_back);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fci, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 5000000000ull));

    int wrong = 0;
    const uint8_t clear_bytes[4] = {64, 128, 191, 255}, zero[4] = {0, 0, 0, 0};
    for (int y = 0; y < target_height; ++y) for (int x = 0; x < target_width; ++x) {
        uint8_t want[4];
        if (y == 0 && x < 6) color_of(1, x / 2, x % 2, want);
        else if (y == 1) color_of(2, 0, x, want);
        else if (y == 2 && x < 4) memcpy(want, clear_bytes, 4);
        else if (y == 3) color_of(1, 0, 1, want);
        else memcpy(want, zero, 4);
        const uint8_t *got = buffer.mapped + target_at + 4 * (y * target_width + x);
        // The clear's 0.75 rounds to 191 or 192 by the conversion's rounding.
        const int close = y == 2 && x < 4 && abs(got[2] - want[2]) <= 1 && got[0] == want[0] && got[1] == want[1] && got[3] == want[3];
        if (memcmp(got, want, 4) && !close && wrong++ < 12)
            fprintf(stderr, "target (%d,%d): got %u %u %u %u, expected %u %u %u %u\n", x, y, got[0], got[1], got[2], got[3], want[0],
                want[1], want[2], want[3]);
    }
    for (int layer = 0; layer < 4; ++layer) {
        uint8_t want[4];
        color_of(2, 0, 2 + layer, want);
        for (int t = 0; t < volume_side * volume_side; ++t) {
            const uint8_t *got = buffer.mapped + layers_at + 4 * (layer * volume_side * volume_side + t);
            if (memcmp(got, want, 4)) {
                if (wrong++ < 12) fprintf(stderr, "second image slice %d texel %d: got %u %u %u %u\n", layer, t, got[0], got[1], got[2], got[3]);
                break;
            }
        }
    }
    for (int z = 0; z < 2; ++z) {
        uint8_t want[4];
        color_of(2, 0, 6 + z, want);
        for (int t = 0; t < volume_side * volume_side; ++t) {
            const uint8_t *got = buffer.mapped + slices_at + 4 * (z * volume_side * volume_side + t);
            if (memcmp(got, want, 4)) {
                if (wrong++ < 12) fprintf(stderr, "slice %d texel %d: got %u %u %u %u\n", 6 + z, t, got[0], got[1], got[2], got[3]);
                break;
            }
        }
    }
    for (int x = 0; x < attachment_width; ++x) {
        const uint8_t want[4] = {x >= 8 && x < 16 ? 0 : 255, x >= 8 && x < 16 ? 255 : 0, 0, 255};
        const uint8_t *got = buffer.mapped + attachment_at + 4 * x;
        if (memcmp(got, want, 4) && wrong++ < 12)
            fprintf(stderr, "1D attachment texel %d: got %u %u %u %u, expected %u %u %u %u\n", x, got[0], got[1], got[2], got[3], want[0],
                want[1], want[2], want[3]);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyFramebuffer(dev, attachment_framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    for (int i = 0; i < 3; ++i) vkDestroyImageView(dev, views[i], NULL);
    vkDestroyImageView(dev, target_view, NULL);
    vkDestroyImageView(dev, attachment_view, NULL);
    vkDestroySampler(dev, sampler, NULL);
    vkDestroyImage(dev, target, NULL);
    vkFreeMemory(dev, target_memory, NULL);
    for (int i = 0; i < 4; ++i) {
        vkDestroyImage(dev, images[i], NULL);
        vkFreeMemory(dev, memories[i], NULL);
    }
    vkDestroyBuffer(dev, buffer.buffer, NULL);
    vkFreeMemory(dev, buffer.memory, NULL);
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
    printf("shapes: 1D and 3D images uploaded, sampled, cleared, copied between slices and layers, and a 1D attachment\n");
    return 0;
}
