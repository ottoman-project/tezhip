// Geometry stages (geometryShader) on a Vulkan driver, every texel checked, in one render pass into
// a three-layer 16x16 R32G32B32A32_UINT image (a 2D array view, a layered framebuffer):
//  - geometry.vert/.geom/.frag: an indexed draw of four points (indices 3, 2, 1, 0), one at each
//    quadrant's centre with tags 1-4 from a vertex attribute; push constants (read by the vertex
//    and geometry stages) scale them and size the quads. Two geometry invocations each emit a
//    four-vertex strip covering the point's quadrant into layer gl_InvocationID, with primitive id
//    2 * gl_PrimitiveIDIn + gl_InvocationID and a flat tag of 10 * tag + invocation. Back faces
//    are culled with clockwise front faces, so a quad is whole only when the strip's second
//    triangle keeps the first's winding (Vulkan's strip order);
//  - geometry_plain.vert/.frag, a pipeline without a geometry stage, then covers layer 0's top
//    left 4x4 texels (200);
//  - geometry_list.vert/.geom with geometry.frag: a non-indexed draw of one triangle covering the
//    target, positions from gl_VertexIndex, passed through unchanged into layer 2 (tag 100 plus
//    its input primitive 0, primitive id 5);
//  - geometry.vert/.frag without a geometry stage: two triangles with adjacency (which
//    geometryShader allows) covering layer 0's bottom right 4x4 texels (tag 300, primitive ids 0
//    and 1), their adjacent vertices (tag 999) at the target's top left, never drawn.
//
// TEZHIP_GEOMETRY_INDIRECT=1 records the draws as indirect draws (the adjacency as one
// vkCmdDrawIndirect of two draws, one a triangle each), and TEZHIP_GEOMETRY_SECONDARY=1 records
// them in a secondary command buffer continuing the pass. TEZHIP_GEOMETRY_COUNT=1 (with
// TEZHIP_GEOMETRY_INDIRECT; VK_KHR_draw_indirect_count) counts them by a buffer: each command its
// own draws, the adjacency's two of at most three (the third, past the count, would draw its
// first triangle again), then, after another push constant, a quads' command counted 0 that must
// draw nothing (its quads, twice as large, would cover their neighbours).
//
// usage: vulkan_geometry GEOMETRY.vert.spv GEOMETRY.geom.spv GEOMETRY.frag.spv PLAIN.vert.spv PLAIN.frag.spv
//            LIST.vert.spv LIST.geom.spv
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
static void drop_buffer(Buffer b) {
    vkDestroyBuffer(dev, b.buffer, NULL);
    vkFreeMemory(dev, b.memory, NULL);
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

static int failures;
static void fail(const char *what, int layer, int x, int y, int c, uint32_t got, uint32_t want) {
    if (failures++ < 16) fprintf(stderr, "%s layer %d (%d, %d) channel %d: %u, expected %u\n", what, layer, x, y, c, got, want);
}

enum { side = 16, layers = 3 };

static VkPipeline make_pipeline(VkPipelineShaderStageCreateInfo *stages, uint32_t stage_count,
        const VkPipelineVertexInputStateCreateInfo *vertex_input, VkPrimitiveTopology topology, VkCullModeFlags cull,
        VkPipelineLayout layout, VkRenderPass pass) {
    VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = topology};
    VkViewport viewport = {0, 0, side, side, 0, 1};
    VkRect2D whole = {{0, 0}, {side, side}};
    VkPipelineViewportStateCreateInfo viewport_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &whole};
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = cull, .frontFace = VK_FRONT_FACE_CLOCKWISE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo multisample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blend_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkGraphicsPipelineCreateInfo info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = stage_count,
        .pStages = stages, .pVertexInputState = vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pColorBlendState = &blend_state,
        .layout = layout, .renderPass = pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &info, NULL, &pipeline));
    return pipeline;
}

int main(int argc, char **argv) {
    if (argc != 8) return 2;
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[3];
    uint32_t enabled_count = 0;
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    // VK_KHR_portability_subset's prerequisite.
    enabled[enabled_count++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip geometry",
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
    VkPhysicalDeviceFeatures offered;
    vkGetPhysicalDeviceFeatures(adapter, &offered);
    if (!offered.geometryShader || !offered.multiDrawIndirect) { fprintf(stderr, "no geometryShader or multiDrawIndirect feature\n"); return 1; }
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *device_names[2];
    uint32_t name_count = 0;
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) device_names[name_count++] = "VK_KHR_portability_subset";
    const int counted = getenv("TEZHIP_GEOMETRY_COUNT") != NULL;
    if (counted && !has_extension(device_extensions, device_count, VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME)) {
        fprintf(stderr, "no %s\n", VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME);
        return 1;
    }
    if (counted) device_names[name_count++] = VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME;
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures features = {.geometryShader = VK_TRUE, .multiDrawIndirect = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = device_names,
        .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    const VkFormat format = VK_FORMAT_R32G32B32A32_UINT;
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = format, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = layers,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, image, &req);
    VkDeviceMemory image_memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, image, image_memory, 0));
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY, .format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &view));
    Buffer readback = make_buffer(side * side * 16 * layers, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    VkAttachmentDescription color = {0, format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR,
        VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref};
    VkSubpassDependency dependency = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
        .pAttachments = &color, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &dependency};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
        .attachmentCount = 1, .pAttachments = &view, .width = side, .height = side, .layers = layers};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));
    VkPushConstantRange push_range = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_GEOMETRY_BIT, 0, 8};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &pipeline_layout));

    VkShaderModule modules[7];
    for (int i = 0; i < 7; ++i) modules[i] = shader(argv[1 + i]);
    const VkShaderStageFlagBits kinds[7] = {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_GEOMETRY_BIT, VK_SHADER_STAGE_FRAGMENT_BIT,
        VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT, VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_GEOMETRY_BIT};
    VkPipelineShaderStageCreateInfo stage[7];
    for (int i = 0; i < 7; ++i)
        stage[i] = (VkPipelineShaderStageCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = kinds[i],
            .module = modules[i], .pName = "main"};
    // Points: a vec2 position and a uint tag, 12 bytes apart.
    VkVertexInputBindingDescription binding = {0, 12, VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attributes[2] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32_UINT, 8}};
    VkPipelineVertexInputStateCreateInfo points_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding, .vertexAttributeDescriptionCount = 2,
        .pVertexAttributeDescriptions = attributes};
    VkPipelineVertexInputStateCreateInfo no_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineShaderStageCreateInfo quads_stages[3] = {stage[0], stage[1], stage[2]};
    VkPipelineShaderStageCreateInfo plain_stages[2] = {stage[3], stage[4]};
    VkPipelineShaderStageCreateInfo list_stages[3] = {stage[5], stage[6], stage[2]};
    VkPipeline quads = make_pipeline(quads_stages, 3, &points_input, VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_CULL_MODE_BACK_BIT,
        pipeline_layout, pass);
    VkPipeline plain = make_pipeline(plain_stages, 2, &no_input, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, VK_CULL_MODE_NONE,
        pipeline_layout, pass);
    VkPipeline list = make_pipeline(list_stages, 3, &no_input, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_NONE,
        pipeline_layout, pass);
    VkPipelineShaderStageCreateInfo adjacent_stages[2] = {stage[0], stage[2]};
    VkPipeline adjacent = make_pipeline(adjacent_stages, 2, &points_input, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY,
        VK_CULL_MODE_NONE, pipeline_layout, pass);

    // The points at the quadrants' centres before scaling by 0.5: top left, top right, bottom
    // left, bottom right (Vulkan's y points down), tags 1 to 4; drawn by indices 3, 2, 1, 0.
    Buffer vertices = make_buffer(48, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    const float spots[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    for (int v = 0; v < 4; ++v) {
        memcpy(vertices.mapped + 12 * v, spots[v], 8);
        const uint32_t tag = (uint32_t)v + 1;
        memcpy(vertices.mapped + 12 * v + 8, &tag, 4);
    }
    // Two triangles with adjacency (vertex, adjacent, vertex, adjacent, vertex, adjacent) over the
    // square 1..2 before scaling: top left, top right, bottom left; top right, bottom right, bottom
    // left. Their adjacent vertices at -2, the target's top left corner.
    Buffer adjacency = make_buffer(12 * 12, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    const float corners[6][2] = {{1, 1}, {2, 1}, {1, 2}, {2, 1}, {2, 2}, {1, 2}};
    for (int v = 0; v < 12; ++v) {
        const float far_corner[2] = {-2, -2};
        const int own = v % 2 == 0;
        memcpy(adjacency.mapped + 12 * v, own ? corners[(v / 6) * 3 + (v % 6) / 2] : far_corner, 8);
        const uint32_t tag = own ? 300 : 999;
        memcpy(adjacency.mapped + 12 * v + 8, &tag, 4);
    }
    Buffer indices = make_buffer(8, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    const uint16_t order[4] = {3, 2, 1, 0};
    memcpy(indices.mapped, order, sizeof order);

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
    VkClearValue clear = {.color = {.uint32 = {0, 0, 0, 0}}};
    VkRect2D whole = {{0, 0}, {side, side}};
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
        .framebuffer = framebuffer, .renderArea = whole, .clearValueCount = 1, .pClearValues = &clear};
    const int indirect = getenv("TEZHIP_GEOMETRY_INDIRECT") != NULL, secondary = getenv("TEZHIP_GEOMETRY_SECONDARY") != NULL;
    // The indirect draws' parameters: the quads' indexed draw, then the plain strip, the list's
    // triangle and the two adjacency triangles (16 bytes each).
    // Counted, a third adjacency record (the first again) at 84, and the commands' counts at 0 of a
    // buffer of their own: 1, 1, 1, 2 and 0.
    Buffer arguments = make_buffer(100, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    const uint32_t words[25] = {4, 1, 0, 0, 0, 4, 1, 0, 0, 3, 1, 0, 0, 6, 1, 0, 0, 6, 1, 6, 0, 6, 1, 0, 0};
    memcpy(arguments.mapped, words, sizeof words);
    Buffer counts = make_buffer(20, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    const uint32_t count_words[5] = {1, 1, 1, 2, 0};
    memcpy(counts.mapped, count_words, sizeof count_words);
    PFN_vkCmdDrawIndirectCountKHR draw_count = counted ?
        (PFN_vkCmdDrawIndirectCountKHR)vkGetDeviceProcAddr(dev, "vkCmdDrawIndirectCountKHR") : NULL;
    PFN_vkCmdDrawIndexedIndirectCountKHR draw_indexed_count = counted ?
        (PFN_vkCmdDrawIndexedIndirectCountKHR)vkGetDeviceProcAddr(dev, "vkCmdDrawIndexedIndirectCountKHR") : NULL;
    if (counted && (!draw_count || !draw_indexed_count || !indirect)) {
        fprintf(stderr, "no vkCmdDraw*IndirectCountKHR, or no TEZHIP_GEOMETRY_INDIRECT\n");
        return 1;
    }
    VkCommandBuffer draws = command;
    if (secondary) {
        VkCommandBufferAllocateInfo second_alloc = command_alloc;
        second_alloc.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
        CHECK(vkAllocateCommandBuffers(dev, &second_alloc, &draws));
        VkCommandBufferInheritanceInfo inherit = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, .renderPass = pass,
            .framebuffer = framebuffer};
        VkCommandBufferBeginInfo second_begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT | VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
            .pInheritanceInfo = &inherit};
        CHECK(vkBeginCommandBuffer(draws, &second_begin));
    }
    vkCmdBeginRenderPass(command, &pass_begin, secondary ? VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS : VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(draws, VK_PIPELINE_BIND_POINT_GRAPHICS, quads);
    const float push[2] = {0.5f, 0.5f};
    vkCmdPushConstants(draws, pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_GEOMETRY_BIT, 0, 8, push);
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(draws, 0, 1, &vertices.buffer, &zero);
    vkCmdBindIndexBuffer(draws, indices.buffer, 0, VK_INDEX_TYPE_UINT16);
    if (counted) draw_indexed_count(draws, arguments.buffer, 0, counts.buffer, 0, 1, 20);
    else if (indirect) vkCmdDrawIndexedIndirect(draws, arguments.buffer, 0, 1, 20);
    else vkCmdDrawIndexed(draws, 4, 1, 0, 0, 0);
    vkCmdBindPipeline(draws, VK_PIPELINE_BIND_POINT_GRAPHICS, plain);
    if (counted) draw_count(draws, arguments.buffer, 20, counts.buffer, 4, 1, 16);
    else if (indirect) vkCmdDrawIndirect(draws, arguments.buffer, 20, 1, 16);
    else vkCmdDraw(draws, 4, 1, 0, 0);
    vkCmdBindPipeline(draws, VK_PIPELINE_BIND_POINT_GRAPHICS, list);
    if (counted) draw_count(draws, arguments.buffer, 36, counts.buffer, 8, 1, 16);
    else if (indirect) vkCmdDrawIndirect(draws, arguments.buffer, 36, 1, 16);
    else vkCmdDraw(draws, 3, 1, 0, 0);
    vkCmdBindPipeline(draws, VK_PIPELINE_BIND_POINT_GRAPHICS, adjacent);
    vkCmdBindVertexBuffers(draws, 0, 1, &adjacency.buffer, &zero);
    if (counted) draw_count(draws, arguments.buffer, 52, counts.buffer, 12, 3, 16);
    else if (indirect) vkCmdDrawIndirect(draws, arguments.buffer, 52, 2, 16);
    else vkCmdDraw(draws, 12, 1, 0, 0);
    if (counted) {
        // Quads twice as large (over their neighbours and the other draws), counted 0: nothing drawn.
        vkCmdBindPipeline(draws, VK_PIPELINE_BIND_POINT_GRAPHICS, quads);
        const float moved[2] = {0.5f, 1.0f};
        vkCmdPushConstants(draws, pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_GEOMETRY_BIT, 0, 8, moved);
        vkCmdBindVertexBuffers(draws, 0, 1, &vertices.buffer, &zero);
        draw_indexed_count(draws, arguments.buffer, 0, counts.buffer, 16, 1, 20);
    }
    if (secondary) {
        CHECK(vkEndCommandBuffer(draws));
        vkCmdExecuteCommands(command, 1, &draws);
    }
    vkCmdEndRenderPass(command);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, layers}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    for (int layer = 0; layer < layers; ++layer)
        for (int y = 0; y < side; ++y)
            for (int x = 0; x < side; ++x) {
                const uint32_t *t = (const uint32_t *)(readback.mapped + (((size_t)layer * side + (size_t)y) * side + (size_t)x) * 16);
                uint32_t want[4] = {0, 0, 0, 0};
                if (layer == 2) {
                    want[0] = 100; want[1] = 5; want[2] = 7; want[3] = 1;
                } else if (layer == 0 && x < 4 && y < 4) {
                    want[0] = 200; want[2] = 7; want[3] = 1;
                } else if (layer == 0 && x >= 12 && y >= 12) {
                    // The first triangle above the square's diagonal, the second below (texels on
                    // it may go either way); drawn indirect, each is its own draw's primitive 0.
                    want[0] = 300; want[2] = 7; want[3] = 1;
                    const int diagonal = (x - 12) + (y - 12) - 3;
                    want[1] = diagonal == 0 ? t[1] : (diagonal < 0 || indirect ? 0 : 1);
                } else {
                    // The quadrant's point (vertex v, drawn as input primitive 3 - v) by invocation `layer`.
                    const uint32_t v = (uint32_t)((y >= side / 2) * 2 + (x >= side / 2));
                    want[0] = 10 * (v + 1) + (uint32_t)layer;
                    want[1] = 2 * (3 - v) + (uint32_t)layer;
                    want[2] = 7; want[3] = 1;
                }
                for (int c = 0; c < 4; ++c) if (t[c] != want[c]) fail("texel", layer, x, y, c, t[c], want[c]);
            }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, quads, NULL);
    vkDestroyPipeline(dev, plain, NULL);
    vkDestroyPipeline(dev, list, NULL);
    vkDestroyPipeline(dev, adjacent, NULL);
    for (int i = 0; i < 7; ++i) vkDestroyShaderModule(dev, modules[i], NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, image, NULL);
    vkFreeMemory(dev, image_memory, NULL);
    drop_buffer(readback);
    drop_buffer(vertices);
    drop_buffer(indices);
    drop_buffer(adjacency);
    drop_buffer(arguments);
    drop_buffer(counts);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("geometry%s: expanded quads by layer and invocation, primitive ids, strip winding, pass-through triangles and adjacency match\n",
        counted ? " (counted by a buffer)" : "");
    return 0;
}
