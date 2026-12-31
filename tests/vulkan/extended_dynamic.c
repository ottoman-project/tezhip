// Extended dynamic state (VK_EXT_extended_dynamic_state and VK_EXT_extended_dynamic_state2)
// on a Vulkan driver, every result checked. One pipeline leaves every state the extensions
// name to commands (but logic ops and patch control points); it draws pushed colors into 20
// cells of 8x8 texels of a 160x8 RGBA8 target with a D32S8 attachment, each cell testing one
// state (quads wound counter-clockwise on screen, front faces counter-clockwise
// unless set otherwise):
//   0 culled front faces: nothing        1 culled back faces: drawn
//   2 clockwise front faces, culled front: drawn
//   3 both faces culled: nothing          4 no culling after that: drawn
//   5 four vertices as a strip: the whole quad
//   6 the same four as a list: its first triangle only
//   7 a quad at depth 0.5 written, then one at 0.7 tested LESS: the first stays
//   8 the same tested GREATER: the second covers it
//   9 a quad at 0.3 with depth writes off, then one at 0.9 tested LESS: the second
//  10 stencil written 1 (REPLACE), then a quad tested EQUAL 1: drawn
//  11 the same tested NOT_EQUAL: not drawn
//  12 the stencil test off with a NEVER compare: drawn
//  13 vertices from a buffer of 16-byte strides, given by the bind: the quad
//  14 vertices from a packed buffer, at 8-byte strides: the quad
//  15 a scissor (with its count) over the cell's left half: that half only
//  16 rasterizer discard on: nothing     17 rasterizer discard off again: drawn
//  18 a quad at depth 0.5 written, then one at 0.5 with depth bias on (the pipeline's
//     constant factor, pulling it nearer) tested LESS: the second covers it
//  19 the same with depth bias off: the first stays
// Viewports and scissors are set with their counts; depth bounds tests and primitive restart
// are set off. The pipeline's own discard and depth bias are on.
//
// usage: vulkan_extended_dynamic EXTENDED_DYNAMIC.vert.spv EXTENDED_DYNAMIC.frag.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)
#define LOAD(name) PFN_##name name = (PFN_##name)vkGetDeviceProcAddr(dev, #name); \
    if (!name) { fprintf(stderr, "%s is missing\n", #name); return 1; }

enum { width = 160, height = 8, cells = 20, list_vertices = 6, strip_vertices = 4 };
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
typedef struct { VkImage image; VkDeviceMemory memory; VkImageView view; } Image;
static Image make_image(VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspects) {
    VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {width, height, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    Image result;
    CHECK(vkCreateImage(dev, &ic, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    result.memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = result.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {aspects, 0, 1, 0, 1}};
    CHECK(vkCreateImageView(dev, &vc, NULL, &result.view));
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

// A cell's quad, inset a texel: its corners in clip space.
static void corners(int cell, float *x0, float *y0, float *x1, float *y1) {
    *x0 = -1.0f + 2.0f * (float)(cell * 8 + 1) / width;
    *x1 = -1.0f + 2.0f * (float)(cell * 8 + 7) / width;
    *y0 = -1.0f + 2.0f * 1.0f / height;
    *y1 = -1.0f + 2.0f * 7.0f / height;
}

typedef struct { float color[4]; float depth; } Push;
static const float black[4] = {0, 0, 0, 0}, red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1}, blue[4] = {0, 0, 1, 1},
    white[4] = {1, 1, 1, 1};

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: %s VERT.spv FRAG.spv\n", argv[0]); return 2; }
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip extended dynamic state",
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
    const char *names[3] = {"VK_EXT_extended_dynamic_state", "VK_EXT_extended_dynamic_state2"};
    uint32_t name_count = 2;
    for (int k = 0; k < 2; ++k)
        if (!has_extension(device_extensions, device_count, names[k])) { fprintf(stderr, "%s is not offered\n", names[k]); return 1; }
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) names[name_count++] = "VK_KHR_portability_subset";
    free(device_extensions);
    PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    VkPhysicalDeviceExtendedDynamicState2FeaturesEXT extended2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_2_FEATURES_EXT};
    VkPhysicalDeviceExtendedDynamicStateFeaturesEXT extended = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT,
        .pNext = &extended2};
    VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &extended};
    features2(adapter, &query);
    if (!extended.extendedDynamicState || !extended2.extendedDynamicState2) {
        fprintf(stderr, "extendedDynamicState or extendedDynamicState2 is not reported\n");
        return 1;
    }
    // Only the states this test uses.
    extended2.extendedDynamicState2LogicOp = VK_FALSE;
    extended2.extendedDynamicState2PatchControlPoints = VK_FALSE;
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &extended, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    LOAD(vkCmdSetCullModeEXT) LOAD(vkCmdSetFrontFaceEXT) LOAD(vkCmdSetPrimitiveTopologyEXT) LOAD(vkCmdSetViewportWithCountEXT)
    LOAD(vkCmdSetScissorWithCountEXT) LOAD(vkCmdBindVertexBuffers2EXT) LOAD(vkCmdSetDepthTestEnableEXT)
    LOAD(vkCmdSetDepthWriteEnableEXT) LOAD(vkCmdSetDepthCompareOpEXT) LOAD(vkCmdSetDepthBoundsTestEnableEXT)
    LOAD(vkCmdSetStencilTestEnableEXT) LOAD(vkCmdSetStencilOpEXT) LOAD(vkCmdSetRasterizerDiscardEnableEXT)
    LOAD(vkCmdSetDepthBiasEnableEXT) LOAD(vkCmdSetPrimitiveRestartEnableEXT)

    // Vertices: each cell's quad as a list (from 6 * cell), then as a strip (from
    // 6 * cells + 4 * cell), packed vec2s; and the list again at 16-byte strides, its other
    // words junk.
    Buffer packed = make_buffer(sizeof(float) * 2 * cells * (list_vertices + strip_vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    Buffer padded = make_buffer(sizeof(float) * 4 * cells * list_vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    float *p = (float *)packed.mapped, *q = (float *)padded.mapped;
    for (int c = 0; c < cells; ++c) {
        float x0, y0, x1, y1;
        corners(c, &x0, &y0, &x1, &y1);
        // Top left, bottom left, top right; bottom left, bottom right, top right: counter-clockwise
        // on screen (y down).
        const float list[12] = {x0, y0, x0, y1, x1, y0, x0, y1, x1, y1, x1, y0};
        const float strip[8] = {x0, y0, x0, y1, x1, y0, x1, y1};
        memcpy(p + 12 * c, list, sizeof list);
        memcpy(p + 12 * cells + 8 * c, strip, sizeof strip);
        for (int v = 0; v < list_vertices; ++v) {
            q[4 * (list_vertices * c + v)] = list[2 * v];
            q[4 * (list_vertices * c + v) + 1] = list[2 * v + 1];
            q[4 * (list_vertices * c + v) + 2] = 99.0f;
            q[4 * (list_vertices * c + v) + 3] = -99.0f;
        }
    }
    Buffer readback = make_buffer(width * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    Image color = make_image(VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT);
    Image depth = make_image(VK_FORMAT_D32_SFLOAT_S8_UINT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);
    VkAttachmentDescription attachments[2] = {
        {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
         .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
         .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        {.format = VK_FORMAT_D32_SFLOAT_S8_UINT, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
         .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
         .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
         .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_ref = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref, .pDepthStencilAttachment = &depth_ref};
    VkSubpassDependency dependencies[2] = {
        {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0,
         .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
         .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT},
        {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT}};
    VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = attachments,
        .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 2, .pDependencies = dependencies};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &rc, NULL, &pass));
    VkImageView views[2] = {color.view, depth.view};
    VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 2,
        .pAttachments = views, .width = width, .height = height, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &fc, NULL, &framebuffer));

    // The pipeline: every extended dynamic state, its own values the opposite of what the
    // commands set first, so a state the commands do not reach shows.
    VkPushConstantRange push_range = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &lc, NULL, &layout));
    VkShaderModule vertex = shader(argv[1]), fragment = shader(argv[2]);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment,
         .pName = "main"}};
    // The binds give the strides (VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE_EXT), so the
    // binding's own is ignored: 99, which no draw could use.
    VkVertexInputBindingDescription vertex_binding = {0, 99, VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription vertex_attribute = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vertex_binding, .vertexAttributeDescriptionCount = 1,
        .pVertexAttributeDescriptions = &vertex_attribute};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .rasterizerDiscardEnable = VK_TRUE, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_FRONT_AND_BACK,
        .frontFace = VK_FRONT_FACE_CLOCKWISE, .depthBiasEnable = VK_TRUE, .depthBiasConstantFactor = -100000.0f, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkStencilOpState never = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_NEVER, 0xff, 0xff, 1};
    VkPipelineDepthStencilStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_NEVER, .stencilTestEnable = VK_TRUE,
        .front = never, .back = never, .maxDepthBounds = 1};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    const VkDynamicState dynamic_states[16] = {VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE_EXT, VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE_EXT,
        VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE_EXT, VK_DYNAMIC_STATE_CULL_MODE_EXT, VK_DYNAMIC_STATE_FRONT_FACE_EXT,
        VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY_EXT, VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT_EXT, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT_EXT,
        VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE_EXT, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE_EXT, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE_EXT,
        VK_DYNAMIC_STATE_DEPTH_COMPARE_OP_EXT, VK_DYNAMIC_STATE_DEPTH_BOUNDS_TEST_ENABLE_EXT, VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE_EXT,
        VK_DYNAMIC_STATE_STENCIL_OP_EXT, VK_DYNAMIC_STATE_STENCIL_REFERENCE};
    VkPipelineDynamicStateCreateInfo dyn = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 16,
        .pDynamicStates = dynamic_states};
    VkGraphicsPipelineCreateInfo gpc = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
        .pMultisampleState = &ms, .pDepthStencilState = &ds, .pColorBlendState = &cb, .pDynamicState = &dyn, .layout = layout,
        .renderPass = pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpc, NULL, &pipeline));

    VkCommandPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(dev, &pc, NULL, &pool));
    VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &ca, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkClearValue clears[2] = {{.color.float32 = {0, 0, 0, 0}}, {.depthStencil = {1.0f, 0}}};
    VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {width, height}}, .clearValueCount = 2, .pClearValues = clears};
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    VkViewport viewport = {0, 0, width, height, 0, 1};
    VkRect2D whole = {{0, 0}, {width, height}};
    vkCmdSetViewportWithCountEXT(cmd, 1, &viewport);
    vkCmdSetScissorWithCountEXT(cmd, 1, &whole);
    vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 1);
    vkCmdSetDepthBoundsTestEnableEXT(cmd, VK_FALSE);
    const VkDeviceSize zero = 0, strip_at = sizeof(float) * 2 * cells * list_vertices;
    const VkDeviceSize packed_stride = 8, padded_stride = 16;
    vkCmdBindVertexBuffers2EXT(cmd, 0, 1, &packed.buffer, &zero, NULL, &packed_stride);
    // Every cell starts with no tests, no culling, counter-clockwise front faces and lists.
    vkCmdSetDepthTestEnableEXT(cmd, VK_FALSE);
    vkCmdSetDepthWriteEnableEXT(cmd, VK_FALSE);
    vkCmdSetDepthCompareOpEXT(cmd, VK_COMPARE_OP_ALWAYS);
    vkCmdSetStencilTestEnableEXT(cmd, VK_FALSE);
    vkCmdSetStencilOpEXT(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
        VK_COMPARE_OP_ALWAYS);
    vkCmdSetCullModeEXT(cmd, VK_CULL_MODE_NONE);
    vkCmdSetFrontFaceEXT(cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    vkCmdSetPrimitiveTopologyEXT(cmd, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    vkCmdSetRasterizerDiscardEnableEXT(cmd, VK_FALSE);
    vkCmdSetDepthBiasEnableEXT(cmd, VK_FALSE);
    vkCmdSetPrimitiveRestartEnableEXT(cmd, VK_FALSE);
#define DRAW(cell, rgba, z) do { Push push_ = {.depth = (z)}; memcpy(push_.color, (rgba), sizeof push_.color); \
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push_, &push_); \
    vkCmdDraw(cmd, list_vertices, 1, list_vertices * (cell), 0); } while (0)
    // Culling.
    vkCmdSetCullModeEXT(cmd, VK_CULL_MODE_FRONT_BIT);
    DRAW(0, red, 0.5f);
    vkCmdSetCullModeEXT(cmd, VK_CULL_MODE_BACK_BIT);
    DRAW(1, red, 0.5f);
    vkCmdSetFrontFaceEXT(cmd, VK_FRONT_FACE_CLOCKWISE);
    vkCmdSetCullModeEXT(cmd, VK_CULL_MODE_FRONT_BIT);
    DRAW(2, green, 0.5f);
    vkCmdSetFrontFaceEXT(cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    vkCmdSetCullModeEXT(cmd, VK_CULL_MODE_FRONT_AND_BACK);
    DRAW(3, red, 0.5f);
    vkCmdSetCullModeEXT(cmd, VK_CULL_MODE_NONE);
    DRAW(4, green, 0.5f);
    // Topology: the strip's four vertices, then the same four as a list.
    {
        Push push = {.depth = 0.5f};
        memcpy(push.color, blue, sizeof push.color);
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
        const VkDeviceSize strips = strip_at;
        vkCmdBindVertexBuffers2EXT(cmd, 0, 1, &packed.buffer, &strips, NULL, &packed_stride);
        vkCmdSetPrimitiveTopologyEXT(cmd, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
        vkCmdDraw(cmd, strip_vertices, 1, strip_vertices * 5, 0);
        vkCmdSetPrimitiveTopologyEXT(cmd, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
        vkCmdDraw(cmd, strip_vertices, 1, strip_vertices * 6, 0);
        vkCmdBindVertexBuffers2EXT(cmd, 0, 1, &packed.buffer, &zero, NULL, &packed_stride);
    }
    vkCmdSetDepthTestEnableEXT(cmd, VK_TRUE);
    vkCmdSetDepthWriteEnableEXT(cmd, VK_TRUE);
    for (int c = 7; c <= 8; ++c) {
        vkCmdSetDepthCompareOpEXT(cmd, VK_COMPARE_OP_ALWAYS);
        DRAW(c, blue, 0.5f);
        vkCmdSetDepthCompareOpEXT(cmd, c == 7 ? VK_COMPARE_OP_LESS : VK_COMPARE_OP_GREATER);
        DRAW(c, white, 0.7f);
    }
    vkCmdSetDepthCompareOpEXT(cmd, VK_COMPARE_OP_ALWAYS);
    vkCmdSetDepthWriteEnableEXT(cmd, VK_FALSE);
    DRAW(9, blue, 0.3f);
    vkCmdSetDepthWriteEnableEXT(cmd, VK_TRUE);
    vkCmdSetDepthCompareOpEXT(cmd, VK_COMPARE_OP_LESS);
    DRAW(9, white, 0.9f);
    vkCmdSetDepthTestEnableEXT(cmd, VK_FALSE);
    // Stencil: written 1, then tested.
    vkCmdSetStencilTestEnableEXT(cmd, VK_TRUE);
    for (int c = 10; c <= 11; ++c) {
        vkCmdSetStencilOpEXT(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_KEEP,
            VK_COMPARE_OP_ALWAYS);
        DRAW(c, blue, 0.5f);
        vkCmdSetStencilOpEXT(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
            c == 10 ? VK_COMPARE_OP_EQUAL : VK_COMPARE_OP_NOT_EQUAL);
        DRAW(c, white, 0.5f);
    }
    vkCmdSetStencilOpEXT(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
        VK_COMPARE_OP_NEVER);
    vkCmdSetStencilTestEnableEXT(cmd, VK_FALSE);
    DRAW(12, white, 0.5f);
    // Strides: the padded buffer at 16 bytes, then the packed one at 8.
    vkCmdBindVertexBuffers2EXT(cmd, 0, 1, &padded.buffer, &zero, NULL, &padded_stride);
    DRAW(13, green, 0.5f);
    vkCmdBindVertexBuffers2EXT(cmd, 0, 1, &packed.buffer, &zero, NULL, &packed_stride);
    DRAW(14, green, 0.5f);
    // A scissor over cell 15's left half.
    VkRect2D half = {{15 * 8, 0}, {4, height}};
    vkCmdSetScissorWithCountEXT(cmd, 1, &half);
    DRAW(15, red, 0.5f);
    vkCmdSetScissorWithCountEXT(cmd, 1, &whole);
    // Rasterizer discard, then depth bias.
    vkCmdSetRasterizerDiscardEnableEXT(cmd, VK_TRUE);
    DRAW(16, red, 0.5f);
    vkCmdSetRasterizerDiscardEnableEXT(cmd, VK_FALSE);
    DRAW(17, green, 0.5f);
    vkCmdSetDepthTestEnableEXT(cmd, VK_TRUE);
    vkCmdSetDepthWriteEnableEXT(cmd, VK_TRUE);
    for (int c = 18; c <= 19; ++c) {
        vkCmdSetDepthCompareOpEXT(cmd, VK_COMPARE_OP_ALWAYS);
        DRAW(c, blue, 0.5f);
        vkCmdSetDepthCompareOpEXT(cmd, VK_COMPARE_OP_LESS);
        vkCmdSetDepthBiasEnableEXT(cmd, c == 18 ? VK_TRUE : VK_FALSE);
        DRAW(c, white, 0.5f);
        vkCmdSetDepthBiasEnableEXT(cmd, VK_FALSE);
    }
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy back = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {width, height, 1}};
    vkCmdCopyImageToBuffer(cmd, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &back);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    // Each cell's centre (and for cells 6 and 15 a texel each side of what they split).
    typedef struct { int x, y; const float *color; const char *what; } Probe;
    const Probe probes[] = {
        {4, 4, black, "front faces culled"}, {12, 4, red, "back faces culled"}, {20, 4, green, "clockwise front faces"},
        {28, 4, black, "both faces culled"}, {36, 4, green, "no culling after both"}, {44, 4, blue, "strip"},
        {50, 2, blue, "list's first triangle"}, {54, 6, black, "list's missing triangle"}, {60, 4, blue, "depth LESS fails"},
        {68, 4, white, "depth GREATER passes"}, {76, 4, white, "depth writes off"}, {84, 4, white, "stencil EQUAL passes"},
        {92, 4, blue, "stencil NOT_EQUAL fails"}, {100, 4, white, "stencil test off"}, {108, 4, green, "16-byte strides"},
        {116, 4, green, "8-byte strides"}, {122, 4, red, "scissored half"}, {126, 4, black, "scissored out half"},
        {132, 4, black, "rasterizer discard"}, {140, 4, green, "no rasterizer discard"}, {148, 4, white, "depth bias on"},
        {156, 4, blue, "depth bias off"}};
    int wrong = 0;
    for (size_t k = 0; k < sizeof probes / sizeof probes[0]; ++k) {
        const uint8_t *got = readback.mapped + 4 * (probes[k].y * width + probes[k].x);
        uint8_t want[4];
        for (int c = 0; c < 4; ++c) want[c] = (uint8_t)(probes[k].color[c] * 255.0f + 0.5f);
        if (memcmp(got, want, 4)) {
            fprintf(stderr, "%s (%d, %d): got %u %u %u %u, expected %u %u %u %u\n", probes[k].what, probes[k].x, probes[k].y, got[0],
                got[1], got[2], got[3], want[0], want[1], want[2], want[3]);
            ++wrong;
        }
    }

    vkDestroyCommandPool(dev, pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    Image images[2] = {color, depth};
    for (int i = 0; i < 2; ++i) {
        vkDestroyImageView(dev, images[i].view, NULL);
        vkDestroyImage(dev, images[i].image, NULL);
        vkFreeMemory(dev, images[i].memory, NULL);
    }
    Buffer buffers[3] = {packed, padded, readback};
    for (int i = 0; i < 3; ++i) {
        vkDestroyBuffer(dev, buffers[i].buffer, NULL);
        vkFreeMemory(dev, buffers[i].memory, NULL);
    }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (wrong) { fprintf(stderr, "%d probes wrong\n", wrong); return 1; }
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    printf("extended dynamic state: culling, front faces, topology, depth, stencil, strides, scissors with counts, discard and depth "
        "bias check out on %s\n",
        props.deviceName);
    return 0;
}
