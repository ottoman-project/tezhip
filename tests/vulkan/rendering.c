// Dynamic rendering (VK_KHR_dynamic_rendering), every texel checked. Pipelines are made with
// no render pass, from VkPipelineRenderingCreateInfo, and draw quads from push constants
// (quad.vert, quad.frag) into 32x32 attachments:
//  - an RGBA8 color and a D32 depth attachment, cleared: red over the left half at depth 0.5,
//    then green over all at 0.7 (behind the red);
//  - the same views again, loaded (another implicit pass over them): blue over the top rows
//    0-7 at 0.6, which shows over the green only;
//  - a secondary command buffer inheriting the formats (VkCommandBufferInheritanceRenderingInfo)
//    draws yellow over the bottom-right 8x8 at 0.1;
//  - an instance suspended at the end of one command buffer (magenta over the bottom-left 8x8)
//    and resumed at the start of the next, in one submission (cyan over x 8-11, rows 24-27);
//  - 4-sample RGBA8 color and D32S8 attachments, white at depth 0.25 writing stencil 7,
//    resolved by resolveImageView (color by average, depth by maximum, stencil by sample zero);
//  - the color view destroyed and another made, of another image, which takes the destroyed
//    view's handle in drivers that reuse handles last-freed-first (Tezhip: checked with
//    TEZHIP_REUSED_HANDLE, without the validation layer, which wraps handles), and that image cleared through it to gray (the implicit pass of
//    the destroyed view is not reused).
// Device features report dynamicRendering.
//
// usage: vulkan_rendering quad.vert.spv quad.frag.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { size = 32 };

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties memory_properties;
static atomic_uint validation_errors;
static int failures;
static PFN_vkCmdBeginRenderingKHR begin_rendering;
static PFN_vkCmdEndRenderingKHR end_rendering;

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
static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
    fprintf(stderr, "no memory type\n");
    exit(1);
}
static VkShaderModule load_shader(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) { fprintf(stderr, "cannot open %s\n", path); exit(1); }
    fseek(file, 0, SEEK_END);
    size_t length = (size_t)ftell(file);
    fseek(file, 0, SEEK_SET);
    void *code = malloc(length);
    if (fread(code, 1, length, file) != length) { fprintf(stderr, "cannot read %s\n", path); exit(1); }
    fclose(file);
    VkShaderModuleCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = length, .pCode = code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(dev, &info, NULL, &module));
    free(code);
    return module;
}

typedef struct { VkImage image; VkDeviceMemory memory; VkImageView view; VkImageAspectFlags aspects; VkFormat format; } Image;
static VkImageView make_view(VkImage image, VkFormat format, VkImageAspectFlags aspects) {
    VkImageViewCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {aspects, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &info, NULL, &view));
    return view;
}
static Image make_image(VkFormat format, VkSampleCountFlagBits samples, VkImageUsageFlags usage, VkImageAspectFlags aspects) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {size, size, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = samples, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    Image result = {.aspects = aspects, .format = format};
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    VkMemoryAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
        .memoryTypeIndex = memory_type(req.memoryTypeBits, 0)};
    CHECK(vkAllocateMemory(dev, &allocate, NULL, &result.memory));
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    result.view = make_view(result.image, format, aspects);
    return result;
}
static void drop_image(Image image) {
    vkDestroyImageView(dev, image.view, NULL);
    vkDestroyImage(dev, image.image, NULL);
    vkFreeMemory(dev, image.memory, NULL);
}

// A pipeline drawing quad.vert's quads in quad.frag's color, from `formats` alone.
static VkPipeline make_pipeline(VkPipelineLayout layout, VkShaderModule vertex, VkShaderModule fragment, VkFormat depth,
                                VkSampleCountFlagBits samples, int stencil) {
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vertex_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, size, size, 0, 1};
    VkRect2D scissor = {{0, 0}, {size, size}};
    VkPipelineViewportStateCreateInfo viewport_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo multisample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = samples};
    VkStencilOpState face = {.failOp = VK_STENCIL_OP_KEEP, .passOp = VK_STENCIL_OP_REPLACE, .depthFailOp = VK_STENCIL_OP_KEEP,
        .compareOp = VK_COMPARE_OP_ALWAYS, .compareMask = 0xff, .writeMask = 0xff, .reference = 7};
    VkPipelineDepthStencilStateCreateInfo depth_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS,
        .stencilTestEnable = stencil ? VK_TRUE : VK_FALSE, .front = face, .back = face};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blend_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    const VkFormat color = VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineRenderingCreateInfo rendering = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &color, .depthAttachmentFormat = depth,
        .stencilAttachmentFormat = stencil ? depth : VK_FORMAT_UNDEFINED};
    VkGraphicsPipelineCreateInfo info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rendering, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pDepthStencilState = &depth_state,
        .pColorBlendState = &blend_state, .layout = layout, .renderPass = VK_NULL_HANDLE};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &info, NULL, &pipeline));
    return pipeline;
}

// A quad over pixels [x0, x1) x [y0, y1) at `depth` in `rgb`.
static void quad(VkCommandBuffer command, VkPipelineLayout layout, float x0, float y0, float x1, float y1, float depth,
                 float r, float g, float b) {
    float push[9] = {x0 / 16 - 1, y0 / 16 - 1, x1 / 16 - 1, y1 / 16 - 1, r, g, b, 1, depth};
    vkCmdPushConstants(command, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, push);
    vkCmdDraw(command, 6, 1, 0, 0);
}

static VkRenderingAttachmentInfo attachment(VkImageView view, VkImageLayout layout, VkAttachmentLoadOp load, VkAttachmentStoreOp store,
                                            VkClearValue clear) {
    return (VkRenderingAttachmentInfo){.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view, .imageLayout = layout,
        .loadOp = load, .storeOp = store, .clearValue = clear};
}

static void barrier(VkCommandBuffer command, VkImage image, VkImageAspectFlags aspects, VkImageLayout from, VkImageLayout to,
                    VkPipelineStageFlags src_stages, VkAccessFlags src, VkPipelineStageFlags dst_stages, VkAccessFlags dst) {
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = src, .dstAccessMask = dst,
        .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image, .subresourceRange = {aspects, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(command, src_stages, dst_stages, 0, 0, NULL, 0, NULL, 1, &b);
}

// Attachment writes before the next instance's reads and writes.
static void between(VkCommandBuffer command) {
    const VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    VkMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};
    vkCmdPipelineBarrier(command, stages, stages, 0, 1, &b, 0, NULL, 0, NULL);
}

static void check_color(const char *what, const uint8_t *bytes, int x, int y, const uint8_t want[4]) {
    const uint8_t *got = bytes + 4 * (y * size + x);
    for (int c = 0; c < 4; ++c) {
        if (got[c] + 1 < want[c] || got[c] > want[c] + 1) {
            if (failures++ < 12)
                fprintf(stderr, "%s at (%d, %d): (%u, %u, %u, %u), expected (%u, %u, %u, %u)\n", what, x, y, got[0], got[1], got[2], got[3],
                    want[0], want[1], want[2], want[3]);
            return;
        }
    }
}

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: vulkan_rendering quad.vert.spv quad.frag.spv\n"); return 2; }
    const int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[3];
    uint32_t enabled_count = 0;
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    enabled[enabled_count++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip dynamic rendering",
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
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);

    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *wanted[] = {"VK_KHR_dynamic_rendering", "VK_KHR_depth_stencil_resolve", "VK_KHR_create_renderpass2", "VK_KHR_multiview",
        "VK_KHR_maintenance2"};
    const char *names[6];
    uint32_t name_count = 0;
    for (size_t k = 0; k < sizeof wanted / sizeof *wanted; ++k) {
        if (!has_extension(device_extensions, device_count, wanted[k])) { fprintf(stderr, "%s is not offered\n", wanted[k]); return 1; }
        names[name_count++] = wanted[k];
    }
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) names[name_count++] = "VK_KHR_portability_subset";
    free(device_extensions);
    PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    VkPhysicalDeviceDynamicRenderingFeatures dynamic = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
    VkPhysicalDeviceFeatures2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &dynamic};
    features2(adapter, &all);
    if (!dynamic.dynamicRendering) { fprintf(stderr, "dynamicRendering is not reported\n"); return 1; }
    dynamic.pNext = NULL;
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &dynamic, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    begin_rendering = (PFN_vkCmdBeginRenderingKHR)vkGetDeviceProcAddr(dev, "vkCmdBeginRenderingKHR");
    end_rendering = (PFN_vkCmdEndRenderingKHR)vkGetDeviceProcAddr(dev, "vkCmdEndRenderingKHR");
    if (!begin_rendering || !end_rendering) { fprintf(stderr, "no dynamic rendering commands\n"); return 1; }
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = 0};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBuffer commands[2], secondary;
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 2};
    CHECK(vkAllocateCommandBuffers(dev, &command_info, commands));
    command_info.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
    command_info.commandBufferCount = 1;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &secondary));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    // Readback: the color image, the color resolve, the depth resolve's depth and stencil.
    enum { color_at = 0, resolve_at = 4 * size * size, depth_at = 8 * size * size, stencil_at = 12 * size * size };
    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 13 * size * size,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer readback;
    CHECK(vkCreateBuffer(dev, &buffer_info, NULL, &readback));
    VkMemoryRequirements buffer_req;
    vkGetBufferMemoryRequirements(dev, readback, &buffer_req);
    VkMemoryAllocateInfo buffer_allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = buffer_req.size,
        .memoryTypeIndex = memory_type(buffer_req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    VkDeviceMemory readback_memory;
    CHECK(vkAllocateMemory(dev, &buffer_allocate, NULL, &readback_memory));
    CHECK(vkBindBufferMemory(dev, readback, readback_memory, 0));
    uint8_t *bytes;
    CHECK(vkMapMemory(dev, readback_memory, 0, VK_WHOLE_SIZE, 0, (void **)&bytes));

    VkShaderModule vertex = load_shader(argv[1]), fragment = load_shader(argv[2]);
    VkPushConstantRange push_range = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 36};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));
    VkPipeline single = make_pipeline(layout, vertex, fragment, VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_1_BIT, 0);
    VkPipeline multi = make_pipeline(layout, vertex, fragment, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_SAMPLE_COUNT_4_BIT, 1);

    const VkImageUsageFlags color_usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    const VkImageUsageFlags depth_usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    const VkImageAspectFlags depth_stencil = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    Image color = make_image(VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, color_usage, VK_IMAGE_ASPECT_COLOR_BIT);
    Image depth = make_image(VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_1_BIT, depth_usage, VK_IMAGE_ASPECT_DEPTH_BIT);
    Image ms_color = make_image(VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_4_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    Image ms_depth = make_image(VK_FORMAT_D32_SFLOAT_S8_UINT, VK_SAMPLE_COUNT_4_BIT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, depth_stencil);
    Image color_resolve = make_image(VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, color_usage, VK_IMAGE_ASPECT_COLOR_BIT);
    Image depth_resolve = make_image(VK_FORMAT_D32_SFLOAT_S8_UINT, VK_SAMPLE_COUNT_1_BIT, depth_usage, depth_stencil);

    const VkImageLayout color_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const VkImageLayout depth_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    const VkPipelineStageFlags attachment_stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags attachment_access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    const VkClearValue black = {.color = {.float32 = {0, 0, 0, 1}}}, far = {.depthStencil = {1.0f, 0}};
    const VkRect2D whole = {{0, 0}, {size, size}};

    // The secondary: yellow over the bottom-right 8x8, in the inherited formats.
    const VkFormat color_format = VK_FORMAT_R8G8B8A8_UNORM;
    VkCommandBufferInheritanceRenderingInfo inherited = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO,
        .colorAttachmentCount = 1, .pColorAttachmentFormats = &color_format, .depthAttachmentFormat = VK_FORMAT_D32_SFLOAT,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkCommandBufferInheritanceInfo inheritance = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, .pNext = &inherited};
    VkCommandBufferBeginInfo secondary_begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT, .pInheritanceInfo = &inheritance};
    CHECK(vkBeginCommandBuffer(secondary, &secondary_begin));
    vkCmdBindPipeline(secondary, VK_PIPELINE_BIND_POINT_GRAPHICS, single);
    quad(secondary, layout, 24, 24, 32, 32, 0.1f, 1, 1, 0);
    CHECK(vkEndCommandBuffer(secondary));

    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(commands[0], &begin));
    VkCommandBuffer c = commands[0];
    barrier(c, color.image, color.aspects, VK_IMAGE_LAYOUT_UNDEFINED, color_layout, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
        attachment_stages, attachment_access);
    barrier(c, depth.image, depth.aspects, VK_IMAGE_LAYOUT_UNDEFINED, depth_layout, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
        attachment_stages, attachment_access);
    barrier(c, ms_color.image, ms_color.aspects, VK_IMAGE_LAYOUT_UNDEFINED, color_layout, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
        attachment_stages, attachment_access);
    barrier(c, ms_depth.image, ms_depth.aspects, VK_IMAGE_LAYOUT_UNDEFINED, depth_layout, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
        attachment_stages, attachment_access);
    barrier(c, color_resolve.image, color_resolve.aspects, VK_IMAGE_LAYOUT_UNDEFINED, color_layout, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
        attachment_stages, attachment_access);
    barrier(c, depth_resolve.image, depth_resolve.aspects, VK_IMAGE_LAYOUT_UNDEFINED, depth_layout, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
        attachment_stages, attachment_access);

    // Multisampled color, depth and stencil, resolved by resolveImageView.
    VkRenderingAttachmentInfo ms_colors = attachment(ms_color.view, color_layout, VK_ATTACHMENT_LOAD_OP_CLEAR,
        VK_ATTACHMENT_STORE_OP_DONT_CARE, black);
    ms_colors.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
    ms_colors.resolveImageView = color_resolve.view;
    ms_colors.resolveImageLayout = color_layout;
    VkRenderingAttachmentInfo ms_depths = attachment(ms_depth.view, depth_layout, VK_ATTACHMENT_LOAD_OP_CLEAR,
        VK_ATTACHMENT_STORE_OP_DONT_CARE, far);
    ms_depths.resolveMode = VK_RESOLVE_MODE_MAX_BIT;
    ms_depths.resolveImageView = depth_resolve.view;
    ms_depths.resolveImageLayout = depth_layout;
    VkRenderingAttachmentInfo ms_stencils = ms_depths;
    ms_stencils.resolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
    VkRenderingInfo resolving = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = whole, .layerCount = 1,
        .colorAttachmentCount = 1, .pColorAttachments = &ms_colors, .pDepthAttachment = &ms_depths, .pStencilAttachment = &ms_stencils};
    begin_rendering(c, &resolving);
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, multi);
    quad(c, layout, 0, 0, 32, 32, 0.25f, 1, 1, 1);
    end_rendering(c);

    // Cleared: red over the left half, green behind it over all.
    VkRenderingAttachmentInfo colors = attachment(color.view, color_layout, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, black);
    VkRenderingAttachmentInfo depths = attachment(depth.view, depth_layout, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, far);
    VkRenderingInfo rendering = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = whole, .layerCount = 1,
        .colorAttachmentCount = 1, .pColorAttachments = &colors, .pDepthAttachment = &depths};
    begin_rendering(c, &rendering);
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, single);
    quad(c, layout, 0, 0, 16, 32, 0.5f, 1, 0, 0);
    quad(c, layout, 0, 0, 32, 32, 0.7f, 0, 1, 0);
    end_rendering(c);
    between(c);
    // Loaded: blue over rows 0-7 at 0.6.
    colors.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    depths.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    begin_rendering(c, &rendering);
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, single);
    quad(c, layout, 0, 0, 32, 8, 0.6f, 0, 0, 1);
    end_rendering(c);
    between(c);
    // The secondary's yellow.
    rendering.flags = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
    begin_rendering(c, &rendering);
    vkCmdExecuteCommands(c, 1, &secondary);
    end_rendering(c);
    between(c);
    // Suspended here with magenta, resumed in the next command buffer with cyan.
    rendering.flags = VK_RENDERING_SUSPENDING_BIT;
    begin_rendering(c, &rendering);
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, single);
    quad(c, layout, 0, 24, 8, 32, 0.1f, 1, 0, 1);
    end_rendering(c);
    CHECK(vkEndCommandBuffer(c));

    c = commands[1];
    CHECK(vkBeginCommandBuffer(c, &begin));
    rendering.flags = VK_RENDERING_RESUMING_BIT;
    begin_rendering(c, &rendering);
    vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, single);
    quad(c, layout, 8, 24, 12, 28, 0.05f, 0, 1, 1);
    end_rendering(c);
    const VkAccessFlags written = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    const VkPipelineStageFlags written_stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    barrier(c, color.image, color.aspects, color_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, written_stages, written,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    barrier(c, color_resolve.image, color_resolve.aspects, color_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, written_stages, written,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    barrier(c, depth_resolve.image, depth_resolve.aspects, depth_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, written_stages, written,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    VkBufferImageCopy copy = {.bufferOffset = color_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {size, size, 1}};
    vkCmdCopyImageToBuffer(c, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &copy);
    copy.bufferOffset = resolve_at;
    vkCmdCopyImageToBuffer(c, color_resolve.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &copy);
    copy.bufferOffset = depth_at;
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    vkCmdCopyImageToBuffer(c, depth_resolve.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &copy);
    copy.bufferOffset = stencil_at;
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
    vkCmdCopyImageToBuffer(c, depth_resolve.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &copy);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(c));
    memset(bytes, 0xee, 13 * size * size);
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 2, .pCommandBuffers = commands};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10ull * 1000 * 1000 * 1000));
    CHECK(vkResetFences(dev, 1, &fence));

    const uint8_t red[4] = {255, 0, 0, 255}, green[4] = {0, 255, 0, 255}, blue[4] = {0, 0, 255, 255}, yellow[4] = {255, 255, 0, 255},
        magenta[4] = {255, 0, 255, 255}, cyan[4] = {0, 255, 255, 255}, white[4] = {255, 255, 255, 255}, gray[4] = {128, 128, 128, 255};
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const uint8_t *want = x < 16 ? red : y < 8 ? blue : green;
            if (y >= 24 && x >= 24) want = yellow;
            if (y >= 24 && x < 8) want = magenta;
            if (y >= 24 && y < 28 && x >= 8 && x < 12) want = cyan;
            check_color("color", bytes + color_at, x, y, want);
            check_color("color resolve", bytes + resolve_at, x, y, white);
            float got;
            memcpy(&got, bytes + depth_at + 4 * (y * size + x), 4);
            if (got != 0.25f && failures++ < 12) fprintf(stderr, "depth resolve at (%d, %d): %g, expected 0.25\n", x, y, got);
            const uint8_t stencil = bytes[stencil_at + y * size + x];
            if (stencil != 7 && failures++ < 12) fprintf(stderr, "stencil resolve at (%d, %d): %u, expected 7\n", x, y, stencil);
        }

    // Another image's view in the color view's place: a clear through it (not the destroyed
    // view's implicit pass). Its own first view and then the color view are destroyed, so a
    // driver reusing handles last-freed-first gives the new view the color view's handle.
    Image previous = color;
    color = make_image(VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, color_usage, VK_IMAGE_ASPECT_COLOR_BIT);
    const VkImageView old_view = previous.view;
    vkDestroyImageView(dev, color.view, NULL);
    vkDestroyImageView(dev, previous.view, NULL);
    color.view = make_view(color.image, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);
    previous.view = make_view(previous.image, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);
    // The validation layer wraps handles, so the check holds without it only.
    if (getenv("TEZHIP_REUSED_HANDLE") && !validate && color.view != old_view) {
        fprintf(stderr, "the new view did not take the destroyed view's handle\n");
        ++failures;
    }
    c = commands[0];
    CHECK(vkResetCommandBuffer(c, 0));
    CHECK(vkBeginCommandBuffer(c, &begin));
    barrier(c, color.image, color.aspects, VK_IMAGE_LAYOUT_UNDEFINED, color_layout, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
        attachment_stages, attachment_access);
    const VkClearValue grey = {.color = {.float32 = {128.0f / 255, 128.0f / 255, 128.0f / 255, 1}}};
    colors = attachment(color.view, color_layout, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, grey);
    // The first instance's attachments and operations, the new view in the old one's place.
    rendering.flags = 0;
    depths.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    begin_rendering(c, &rendering);
    end_rendering(c);
    barrier(c, color.image, color.aspects, color_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, written_stages, written,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    copy.bufferOffset = color_at;
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vkCmdCopyImageToBuffer(c, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &copy);
    vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(c));
    submit.commandBufferCount = 1;
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10ull * 1000 * 1000 * 1000));
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) check_color("color through a new view", bytes + color_at, x, y, gray);

    vkDestroyPipeline(dev, single, NULL);
    vkDestroyPipeline(dev, multi, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    drop_image(color);
    drop_image(previous);
    drop_image(depth);
    drop_image(ms_color);
    drop_image(ms_depth);
    drop_image(color_resolve);
    drop_image(depth_resolve);
    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkUnmapMemory(dev, readback_memory);
    vkDestroyBuffer(dev, readback, NULL);
    vkFreeMemory(dev, readback_memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("dynamic rendering: cleared, loaded, secondary, suspended and resumed, resolved and remade-view instances match\n");
    return 0;
}
