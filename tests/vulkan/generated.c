// Primitives-generated queries (VK_EXT_primitives_generated_query) on a Vulkan driver, with pipelines declaring no
// Xfb (counted alone, outside transform feedback) and one that does (inside a session). In a first pass, each query's
// draws: a triangle list of 2 triangles of 2 instances drawn three times in a row (12; the recorder keeps the three as
// one run); an indexed triangle strip restarting once among 8 indices, of 2 instances (6); a line strip of 5 vertices
// (4); a triangle list with rasterizer discard (3); a geometry stage (generated.geom, on two streams: 2 + n triangles
// on stream 0, n by its triangle, and 4 on stream 1) over 3 triangles of 2 instances, with queries of streams 0, 1 and
// 2 open together (18, 24 and 0); the line strip under a query of stream 1 (0: a vertex stage emits to stream 0
// alone); a tessellation pipeline Metal's tessellator draws (xfb.tesc, generated.tese: 3 triangles a patch) over 2
// patches of 2 instances (12); a geometry stage after that tessellation, its streams 0 and 1 (30 and 48); a draw
// between two others outside its query (1); a transform feedback session whose buffers hold 2 of the 4 triangles drawn
// (4, and its stream query 2 written and 4 generated); indirect draws of the list and geometry pipelines (4 + 18) and of
// the tessellation pipeline (12). Then a query begun outside passes over a second pass and a third (5: the geometry
// stage's stream 0 among them), and in a fourth pass a secondary command buffer's query of stream 1 (4). Every query is read back (64-bit, with availability) and copied by the GPU (32-bit, with availability), and the
// first pass's pixels checked (the geometry stages' stream 0 drawing the left half, nothing else drawn: the other
// draws' primitives have no area).
//
// usage: vulkan_generated DIR, DIR holding xfb.vert.spv, xfb.frag.spv, xfb.geom.vert.spv, xfb.tesc.spv,
// generated.geom.spv and generated.tese.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 4, pixels = side * side, query_count = 18 };
static const VkFormat color_format = VK_FORMAT_R8G8B8A8_UNORM;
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
static VkShaderModule shader(const char *dir, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", dir, name);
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
    if (argc != 2) { fprintf(stderr, "usage: %s DIR\n", argv[0]); return 2; }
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip primitives generated",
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
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *names[3] = {VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME, VK_EXT_PRIMITIVES_GENERATED_QUERY_EXTENSION_NAME};
    uint32_t name_count = 2;
    const int offered = has_extension(device_extensions, device_count, names[0]) && has_extension(device_extensions, device_count, names[1]);
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) names[name_count++] = "VK_KHR_portability_subset";
    free(device_extensions);
    VkPhysicalDevicePrimitivesGeneratedQueryFeaturesEXT generated_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIMITIVES_GENERATED_QUERY_FEATURES_EXT};
    VkPhysicalDeviceTransformFeedbackFeaturesEXT feedback = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT,
        .pNext = &generated_features};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &feedback};
    PFN_vkGetPhysicalDeviceFeatures2KHR get_features =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    if (!get_features) { fprintf(stderr, "no vkGetPhysicalDeviceFeatures2KHR\n"); return 1; }
    get_features(adapter, &features);
    if (!offered || !feedback.transformFeedback || !feedback.geometryStreams || !generated_features.primitivesGeneratedQuery ||
        !generated_features.primitivesGeneratedQueryWithRasterizerDiscard || !generated_features.primitivesGeneratedQueryWithNonZeroStreams) {
        fprintf(stderr, "%s: VK_EXT_primitives_generated_query with rasterizer discard and streams not offered\n", props.deviceName);
        return 1;
    }
    if (!features.features.geometryShader || !features.features.tessellationShader) {
        fprintf(stderr, "%s: no geometry or tessellation stages\n", props.deviceName);
        return 1;
    }
    const VkPhysicalDeviceFeatures wanted = {.geometryShader = VK_TRUE, .tessellationShader = VK_TRUE};
    VkPhysicalDevicePrimitivesGeneratedQueryFeaturesEXT generated_enable = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIMITIVES_GENERATED_QUERY_FEATURES_EXT, .primitivesGeneratedQuery = VK_TRUE,
        .primitivesGeneratedQueryWithRasterizerDiscard = VK_TRUE, .primitivesGeneratedQueryWithNonZeroStreams = VK_TRUE};
    VkPhysicalDeviceTransformFeedbackFeaturesEXT feedback_enable = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT,
        .pNext = &generated_enable, .transformFeedback = VK_TRUE, .geometryStreams = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &feedback_enable, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names, .pEnabledFeatures = &wanted};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    PFN_vkCmdBindTransformFeedbackBuffersEXT bind_feedback =
        (PFN_vkCmdBindTransformFeedbackBuffersEXT)vkGetDeviceProcAddr(dev, "vkCmdBindTransformFeedbackBuffersEXT");
    PFN_vkCmdBeginTransformFeedbackEXT begin_feedback = (PFN_vkCmdBeginTransformFeedbackEXT)vkGetDeviceProcAddr(dev, "vkCmdBeginTransformFeedbackEXT");
    PFN_vkCmdEndTransformFeedbackEXT end_feedback = (PFN_vkCmdEndTransformFeedbackEXT)vkGetDeviceProcAddr(dev, "vkCmdEndTransformFeedbackEXT");
    PFN_vkCmdBeginQueryIndexedEXT begin_indexed = (PFN_vkCmdBeginQueryIndexedEXT)vkGetDeviceProcAddr(dev, "vkCmdBeginQueryIndexedEXT");
    PFN_vkCmdEndQueryIndexedEXT end_indexed = (PFN_vkCmdEndQueryIndexedEXT)vkGetDeviceProcAddr(dev, "vkCmdEndQueryIndexedEXT");
    if (!bind_feedback || !begin_feedback || !end_feedback || !begin_indexed || !end_indexed) {
        fprintf(stderr, "no transform feedback commands\n");
        return 1;
    }

    // The vertex buffer: 16 vertices, vertex k at (k, 2k, 0, 1) (xfb.geom.vert and xfb.vert scale them onto one line).
    float vertex_data[16][4];
    for (int k = 0; k < 16; ++k) { vertex_data[k][0] = (float)k; vertex_data[k][1] = 2.0f * k; vertex_data[k][2] = 0; vertex_data[k][3] = 1; }
    Buffer vertices = make_buffer(sizeof vertex_data, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    memcpy(vertices.mapped, vertex_data, sizeof vertex_data);
    // A restarting strip's indices: (0, 1, 2, 3), restart, (4, 5, 6): 2 triangles, then 1.
    const uint16_t restarted[8] = {0, 1, 2, 3, 0xffff, 4, 5, 6};
    Buffer indices = make_buffer(sizeof restarted, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    memcpy(indices.mapped, restarted, sizeof restarted);
    // Indirect draws: the list's (6 vertices of 2 instances), the geometry stage's (9 of 2), the tessellation pipeline's (6 of 2).
    const VkDrawIndirectCommand indirect[3] = {{6, 2, 0, 0}, {9, 2, 0, 0}, {6, 2, 0, 0}};
    Buffer args = make_buffer(sizeof indirect, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    memcpy(args.mapped, indirect, sizeof indirect);
    // The session's buffers: room for 2 triangles' records (xfb.vert's 32 and 8 bytes a vertex).
    Buffer captured0 = make_buffer(6 * 32, VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT);
    Buffer captured1 = make_buffer(6 * 8, VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT);
    VkQueryPoolCreateInfo query_info = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_PRIMITIVES_GENERATED_EXT,
        .queryCount = query_count};
    VkQueryPool queries, stream_queries;
    CHECK(vkCreateQueryPool(dev, &query_info, NULL, &queries));
    query_info.queryType = VK_QUERY_TYPE_TRANSFORM_FEEDBACK_STREAM_EXT;
    query_info.queryCount = 1;
    CHECK(vkCreateQueryPool(dev, &query_info, NULL, &stream_queries));
    Buffer copied = make_buffer(query_count * 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Buffer drawn = make_buffer(pixels * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = color_format,
        .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, image, &req);
    VkDeviceMemory image_memory = bind(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    CHECK(vkBindImageMemory(dev, image, image_memory, 0));
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = color_format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &view));
    VkAttachmentDescription attachment = {.format = color_format, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &color_ref};
    // The same image is cleared again after the readback and between generated draws.
    VkSubpassDependency dependencies[] = {
        {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0,
         .srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT},
        {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT}};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &attachment,
        .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 2, .pDependencies = dependencies};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
    VkFramebufferCreateInfo fb_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 1,
        .pAttachments = &view, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &fb_info, NULL, &framebuffer));
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));
    VkShaderModule plain_vert = shader(argv[1], "xfb.geom.vert.spv"), capturing_vert = shader(argv[1], "xfb.vert.spv"),
                   frag = shader(argv[1], "xfb.frag.spv"), tesc = shader(argv[1], "xfb.tesc.spv"), tese = shader(argv[1], "generated.tese.spv"),
                   geom = shader(argv[1], "generated.geom.spv");
    VkPipelineShaderStageCreateInfo stages[5];
    const VkPipelineShaderStageCreateInfo stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .pName = "main"};
    for (int k = 0; k < 5; ++k) stages[k] = stage;
    VkVertexInputBindingDescription binding = {0, 16, VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attribute = {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &binding, .vertexAttributeDescriptionCount = 1, .pVertexAttributeDescriptions = &attribute};
    VkViewport viewport = {0, 0, side, side, 0.0f, 1.0f};
    VkRect2D scissor = {{0, 0}, {side, side}};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
        .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineRasterizationStateCreateInfo discard_rs = rs;
    discard_rs.rasterizerDiscardEnable = VK_TRUE;
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend_state = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1,
        .pAttachments = &blend_state};
    VkPipelineTessellationStateCreateInfo tess_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO, .patchControlPoints = 3};
    // The pipelines: a triangle list, a restarting triangle strip, a line strip, a triangle list with rasterizer discard
    // (xfb.geom.vert), the geometry stage over triangle lists, the tessellation pipeline, the geometry stage after it,
    // and a triangle list capturing (xfb.vert).
    enum { list, strip, lines, discarding, geometry, tessellation, tess_geometry, capturing, pipeline_count };
    const VkPrimitiveTopology topologies[pipeline_count] = {VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_PATCH_LIST,
        VK_PRIMITIVE_TOPOLOGY_PATCH_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipeline pipelines[pipeline_count];
    for (int k = 0; k < pipeline_count; ++k) {
        uint32_t n = 0;
        stages[n].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[n++].module = k == capturing ? capturing_vert : plain_vert;
        if (k == tessellation || k == tess_geometry) {
            stages[n].stage = VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT;
            stages[n++].module = tesc;
            stages[n].stage = VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
            stages[n++].module = tese;
        }
        if (k == geometry || k == tess_geometry) {
            stages[n].stage = VK_SHADER_STAGE_GEOMETRY_BIT;
            stages[n++].module = geom;
        }
        // A pipeline with rasterizer discard has no fragment stage.
        if (k != discarding) {
            stages[n].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[n++].module = frag;
        }
        VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = topologies[k],
            .primitiveRestartEnable = k == strip};
        VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = n, .pStages = stages,
            .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pTessellationState = topologies[k] == VK_PRIMITIVE_TOPOLOGY_PATCH_LIST ? &tess_state : NULL,
            .pViewportState = &vp, .pRasterizationState = k == discarding ? &discard_rs : &rs, .pMultisampleState = &ms, .pColorBlendState = &cb,
            .layout = layout, .renderPass = pass};
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipelines[k]));
    }

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd, secondary;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &cmd));
    command_info.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &secondary));
    const VkDeviceSize zero = 0;
    // The secondary, continuing the fourth pass: a triangle of the list outside its query, then the geometry stage over
    // a triangle under query 14 of stream 1 (4). (No query may be active in the primary as it executes a secondary.)
    VkCommandBufferInheritanceInfo inheritance = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, .renderPass = pass,
        .framebuffer = framebuffer};
    VkCommandBufferBeginInfo secondary_begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT, .pInheritanceInfo = &inheritance};
    CHECK(vkBeginCommandBuffer(secondary, &secondary_begin));
    vkCmdBindPipeline(secondary, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[list]);
    vkCmdBindVertexBuffers(secondary, 0, 1, &vertices.buffer, &zero);
    vkCmdDraw(secondary, 3, 1, 0, 0);
    vkCmdBindPipeline(secondary, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[geometry]);
    begin_indexed(secondary, queries, 14, 0, 1);
    vkCmdDraw(secondary, 3, 1, 0, 0);
    end_indexed(secondary, queries, 14, 1);
    CHECK(vkEndCommandBuffer(secondary));

    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    vkCmdResetQueryPool(cmd, queries, 0, query_count);
    vkCmdResetQueryPool(cmd, stream_queries, 0, 1);
    vkCmdBindVertexBuffers(cmd, 0, 1, &vertices.buffer, &zero);
    vkCmdBindIndexBuffer(cmd, indices.buffer, 0, VK_INDEX_TYPE_UINT16);
    VkClearValue clear = {.color = {.float32 = {0, 0, 0, 1}}};
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {side, side}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    // Query 10: a triangle between two outside it.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[list]);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdBeginQuery(cmd, queries, 10, 0);
    vkCmdDraw(cmd, 3, 1, 3, 0);
    vkCmdEndQuery(cmd, queries, 10);
    vkCmdDraw(cmd, 9, 1, 0, 0);
    // Query 0: the list's 2 triangles of 2 instances, three times in a row.
    vkCmdBeginQuery(cmd, queries, 0, 0);
    for (int k = 0; k < 3; ++k) vkCmdDraw(cmd, 6, 2, 0, 0);
    vkCmdEndQuery(cmd, queries, 0);
    // Query 1: the restarting strip's 3 triangles of 2 instances.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[strip]);
    vkCmdBeginQuery(cmd, queries, 1, 0);
    vkCmdDrawIndexed(cmd, 8, 2, 0, 0, 0);
    vkCmdEndQuery(cmd, queries, 1);
    // Query 2: the line strip's 4 lines; query 15, of stream 1: none.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[lines]);
    vkCmdBeginQuery(cmd, queries, 2, 0);
    vkCmdDraw(cmd, 5, 1, 0, 0);
    vkCmdEndQuery(cmd, queries, 2);
    begin_indexed(cmd, queries, 15, 0, 1);
    vkCmdDraw(cmd, 5, 1, 0, 0);
    end_indexed(cmd, queries, 15, 1);
    // Query 3: 3 triangles discarded.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[discarding]);
    vkCmdBeginQuery(cmd, queries, 3, 0);
    vkCmdDraw(cmd, 9, 1, 0, 0);
    vkCmdEndQuery(cmd, queries, 3);
    // Queries 4, 5 and 6: the geometry stage's streams 0, 1 and 2 over 3 triangles of 2 instances.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[geometry]);
    for (uint32_t s = 0; s < 3; ++s) begin_indexed(cmd, queries, 4 + s, 0, s);
    vkCmdDraw(cmd, 9, 2, 0, 0);
    for (uint32_t s = 0; s < 3; ++s) end_indexed(cmd, queries, 4 + s, s);
    // Query 12: indirect draws of the geometry stage (stream 0) and then the list.
    vkCmdBeginQuery(cmd, queries, 12, 0);
    vkCmdDrawIndirect(cmd, args.buffer, sizeof indirect[0], 1, sizeof indirect[0]);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[list]);
    vkCmdDrawIndirect(cmd, args.buffer, 0, 1, sizeof indirect[0]);
    vkCmdEndQuery(cmd, queries, 12);
    // Query 7: the tessellation pipeline's 2 patches of 2 instances; query 13 the same indirectly.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[tessellation]);
    vkCmdBeginQuery(cmd, queries, 7, 0);
    vkCmdDraw(cmd, 6, 2, 0, 0);
    vkCmdEndQuery(cmd, queries, 7);
    vkCmdBeginQuery(cmd, queries, 13, 0);
    vkCmdDrawIndirect(cmd, args.buffer, 2 * sizeof indirect[0], 1, sizeof indirect[0]);
    vkCmdEndQuery(cmd, queries, 13);
    // Queries 8 and 16: the geometry stage after tessellation's streams 0 and 1.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[tess_geometry]);
    begin_indexed(cmd, queries, 8, 0, 0);
    begin_indexed(cmd, queries, 16, 0, 1);
    vkCmdDraw(cmd, 6, 2, 0, 0);
    end_indexed(cmd, queries, 16, 1);
    end_indexed(cmd, queries, 8, 0);
    // Query 11 and the stream query: a session capturing 4 triangles into room for 2.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[capturing]);
    VkBuffer bound[2] = {captured0.buffer, captured1.buffer};
    const VkDeviceSize offsets[2] = {0, 0};
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    vkCmdBeginQuery(cmd, queries, 11, 0);
    vkCmdBeginQuery(cmd, stream_queries, 0, 0);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDraw(cmd, 12, 1, 0, 0);
    end_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdEndQuery(cmd, stream_queries, 0);
    vkCmdEndQuery(cmd, queries, 11);
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, drawn.buffer, 1, &region);
    // Query 9, begun outside passes: a second pass's 2 triangles, and a third's triangle of the list and the geometry
    // stage's stream 0 over a triangle (2). Then a fourth pass whose draws the secondary records.
    vkCmdBeginQuery(cmd, queries, 9, 0);
    vkCmdBeginRenderPass(cmd, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[list]);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    vkCmdBeginRenderPass(cmd, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[geometry]);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    vkCmdEndQuery(cmd, queries, 9);
    vkCmdBeginRenderPass(cmd, &pass_begin, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
    vkCmdExecuteCommands(cmd, 1, &secondary);
    vkCmdEndRenderPass(cmd);
    vkCmdCopyQueryPoolResults(cmd, queries, 0, query_count, copied.buffer, 0, 8, VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    int wrong = 0;
    // Each query's primitives: the geometry stage's stream 0 over triangles n = 0, 1, 2 of each instance (2 + n), its
    // stream 1 (4 a triangle); after tessellation, each patch's 3 triangles of n = 0 and 1 (its first vertex 0 or 3).
    const uint64_t want[query_count] = {12, 6, 4, 3, 2 * (2 + 3 + 4), 2 * 3 * 4, 0, 12, 2 * 3 * (2 + 3), 5, 1, 4, 4 + 18, 12, 4, 0,
        2 * 3 * 2 * 4, 0};
    // Query 17 never began: its result unavailable, so the read answers VK_NOT_READY.
    uint64_t results[query_count][2];
    const VkResult read = vkGetQueryPoolResults(dev, queries, 0, query_count, sizeof results, results, sizeof results[0],
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (read != VK_NOT_READY && wrong++ < 12) fprintf(stderr, "reading the queries: %d, expected VK_NOT_READY\n", read);
    const uint32_t *copy_words = (const uint32_t *)copied.mapped;
    for (int q = 0; q < query_count; ++q) {
        // Query 17 never began: unavailable.
        const uint64_t available = q != 17;
        if ((results[q][0] != want[q] && available) || results[q][1] != available)
            if (wrong++ < 12) fprintf(stderr, "query %d: %llu (available %llu), expected %llu\n", q, (unsigned long long)results[q][0],
                (unsigned long long)results[q][1], (unsigned long long)want[q]);
        if ((copy_words[2 * q] != (uint32_t)want[q] && available) || copy_words[2 * q + 1] != available)
            if (wrong++ < 12) fprintf(stderr, "copied query %d: %u (available %u), expected %u\n", q, copy_words[2 * q], copy_words[2 * q + 1],
                (uint32_t)want[q]);
    }
    uint64_t stream_result[2];
    CHECK(vkGetQueryPoolResults(dev, stream_queries, 0, 1, sizeof stream_result, stream_result, sizeof stream_result, VK_QUERY_RESULT_64_BIT));
    if ((stream_result[0] != 2 || stream_result[1] != 4) && wrong++ < 12)
        fprintf(stderr, "stream query: %llu written, %llu generated; expected 2 and 4\n", (unsigned long long)stream_result[0],
            (unsigned long long)stream_result[1]);
    const uint32_t *texels = (const uint32_t *)drawn.mapped;
    for (uint32_t y = 0; y < side; ++y)
        for (uint32_t x = 0; x < side; ++x) {
            const uint32_t expected = x < side / 2 ? 0xffffffffu : 0xff000000u;
            if (texels[y * side + x] != expected && wrong++ < 12)
                fprintf(stderr, "pixel (%u, %u): %08x, expected %08x (stream 0's left half)\n", x, y, texels[y * side + x], expected);
        }

    vkDestroyCommandPool(dev, command_pool, NULL);
    for (int k = 0; k < pipeline_count; ++k) vkDestroyPipeline(dev, pipelines[k], NULL);
    VkShaderModule modules[6] = {plain_vert, capturing_vert, frag, tesc, tese, geom};
    for (int k = 0; k < 6; ++k) vkDestroyShaderModule(dev, modules[k], NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, image, NULL);
    vkFreeMemory(dev, image_memory, NULL);
    Buffer all[7] = {vertices, indices, args, captured0, captured1, copied, drawn};
    for (int k = 0; k < 7; ++k) drop_buffer(all[k]);
    vkDestroyQueryPool(dev, queries, NULL);
    vkDestroyQueryPool(dev, stream_queries, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy) destroy(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (wrong) { fprintf(stderr, "%d wrong\n", wrong); return 1; }
    printf("primitives generated: 17 queries of vertex, geometry (streams 0 to 2) and tessellation stages, with and without "
        "transform feedback, rasterizer discard, indirect draws, four passes and a secondary, and the pixels drawn, on %s\n",
        props.deviceName);
    return 0;
}
