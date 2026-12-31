// Tessellation stages (tessellationShader) on a Vulkan driver, every texel of a 16x16
// R32G32B32A32_UINT target checked, in one render pass:
//  - tessellation.vert/.tesc with tessellation_quads.tese and tessellation.frag: an indexed draw of one
//    quad patch (indices 0-3 from vertex offset 4, control point tags 1-4) over two instances,
//    the second a quadrant lower: the top and bottom right quadrants. The control stage's four
//    invocations copy their control points, then invocation 0 sums all four tags after a
//    barrier into the patch's tag (10 * sum + primitive id) and sets every level to push
//    constant 0 (3); the evaluation stage interpolates the corners, scales them by push constant
//    1 (2), and tags its vertices with the patch's tag plus 1000 times its last control point's;
//    the fragment stage writes the tag and the primitive id;
//  - the same stages with tessellation_triangles.tese (fractional odd spacing), scissored to the
//    bottom left quadrant: a draw of three triangle patches of three control points (an
//    invocation past the patch copies its last), the first covering the quadrant, the second its
//    left half (primitive id 1), the third the whole quadrant again with tags of 9, whose zero
//    outer levels cull it;
//  - geometry_plain.vert/.frag, a pipeline without tessellation, then covers the top left 4x4
//    texels (200); the rest of the top left quadrant stays clear.
//
// Primitive ids restart at each instance, as D3D's and desktop drivers' do. MoltenVK, the control,
// counts its quad patches on across instances (the second instance's is 1);
// TEZHIP_TESSELLATION_COUNTED_INSTANCES=1 expects that instead. Tezhip's indirect tessellated draws
// count on at the fragment stage alone; TEZHIP_TESSELLATION_COUNTED_FRAGMENTS=1 expects that.
//
// TEZHIP_TESSELLATION_INDIRECT=1 records the draws indirect: the quads' as one indexed command, the
// triangle patches' as one command of two draws (the first two patches, then the culled one),
// which needs multiDrawIndirect. TEZHIP_TESSELLATION_SECONDARY=1 records the draws in a secondary
// command buffer continuing the pass. TEZHIP_TESSELLATION_COUNT=1 (with TEZHIP_TESSELLATION_INDIRECT;
// VK_KHR_draw_indirect_count) counts the indirect draws by a buffer: each command its own draws, the
// triangle patches' two of at most three (the third, past the count, the points' record), then a quads'
// command counted 0 that must draw nothing (its record's instances, from 1, would change their tags).
//
// TEZHIP_TESSELLATION_GEOMETRY names a geometry stage (tessellation.geom) both tessellated
// pipelines take after their tessellation stages (geometryShader): two invocations draw each
// tessellated triangle, the first tagged 0xdead and the second with its evaluation stage's tags,
// and the fragment's primitive id is the geometry stage's input primitive id, its patch's index in
// its instance (as the evaluation stage's, D3D11's and the CTS's). The texels are as without it,
// but that the quads' second instance's primitive ids are 0 for indirect draws too.
//
// TEZHIP_TESSELLATION_POINTS and TEZHIP_TESSELLATION_ISOLINES name evaluation stages drawing
// points (tessellation_points.tese, point mode) and isolines (tessellation_isolines.tese), which
// the portability subset's tessellationPointMode and tessellationIsolines allow: a quad patch's
// 4 x 4 points (level 3) at the texel centres of the top left quadrant's bottom right 4 x 4 texels
// (tags 11-14: 14500), and a patch from vertex 4 whose three isolines (level 3: v = 0, 1/3, 2/3) of
// three segments each run across rows 0 to 2 from x = 4.5 to 7.5 (tags 21-24: 24900; the lines'
// end texels, columns 4 and 7, may be either), each primitive id 0; drawn indirect too in the
// indirect mode. Row 3 of those columns stays clear.
//
// TEZHIP_TESSELLATION_WIDE names a control stage and a quad evaluation stage
// (tessellation_wide.tesc, tessellation_wide_quads.tese, shaderInt64) the quads' pipeline takes in
// place of its own: they carry the tags as 64-bit integers too (a control point's three-component
// vector across two locations with a uint after it, a patch's vector), and the evaluation stage
// tags its quads 0xbad unless every bit reads back. The texels are as without it.
//
// usage: vulkan_tessellation TESS.vert.spv TESS.tesc.spv QUADS.tese.spv TRIANGLES.tese.spv FRAGMENT.frag.spv
//            PLAIN.vert.spv PLAIN.frag.spv
// VkPhysicalDevicePortabilitySubsetFeaturesKHR, for isolines and point mode.
#define VK_ENABLE_BETA_EXTENSIONS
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
static void fail(int x, int y, int c, uint32_t got, uint32_t want) {
    if (failures++ < 16) fprintf(stderr, "texel (%d, %d) channel %d: %u, expected %u\n", x, y, c, got, want);
}

enum { side = 16 };

static VkPipeline make_pipeline(VkPipelineShaderStageCreateInfo *stages, uint32_t stage_count,
        const VkPipelineVertexInputStateCreateInfo *vertex_input, uint32_t control_points, VkRect2D scissor,
        VkPipelineLayout layout, VkRenderPass pass) {
    VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = control_points ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP};
    VkPipelineTessellationStateCreateInfo tessellation = {.sType = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO,
        .patchControlPoints = control_points};
    VkViewport viewport = {0, 0, side, side, 0, 1};
    VkPipelineViewportStateCreateInfo viewport_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_CLOCKWISE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo multisample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blend_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkGraphicsPipelineCreateInfo info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = stage_count,
        .pStages = stages, .pVertexInputState = vertex_input, .pInputAssemblyState = &assembly,
        .pTessellationState = control_points ? &tessellation : NULL, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pColorBlendState = &blend_state,
        .layout = layout, .renderPass = pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &info, NULL, &pipeline));
    return pipeline;
}

// A control point: a vec2 position (before the evaluation stage's scale of 2) and a uint tag.
typedef struct { float x, y; uint32_t tag; } Point;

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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip tessellation",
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
    const int indirect = getenv("TEZHIP_TESSELLATION_INDIRECT") != NULL;
    const char *geometry_path = getenv("TEZHIP_TESSELLATION_GEOMETRY");
    // TEZHIP_TESSELLATION_WIDE: "CONTROL.spv,QUADS.spv".
    const char *wide_paths = getenv("TEZHIP_TESSELLATION_WIDE");
    char wide_control[512] = "", wide_quads[512] = "";
    if (wide_paths) {
        const char *comma = strchr(wide_paths, ',');
        if (!comma || (size_t)(comma - wide_paths) >= sizeof wide_control || strlen(comma + 1) >= sizeof wide_quads) return 2;
        memcpy(wide_control, wide_paths, (size_t)(comma - wide_paths));
        strcpy(wide_quads, comma + 1);
    }
    if (!offered.tessellationShader || (indirect && !offered.multiDrawIndirect) || (geometry_path && !offered.geometryShader) ||
        (wide_paths && !offered.shaderInt64)) {
        fprintf(stderr, "no tessellationShader, multiDrawIndirect, geometryShader or shaderInt64 feature\n");
        return 1;
    }
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *device_names[2];
    uint32_t name_count = 0;
    const int subset = has_extension(device_extensions, device_count, "VK_KHR_portability_subset");
    if (subset) device_names[name_count++] = "VK_KHR_portability_subset";
    const int by_buffer = getenv("TEZHIP_TESSELLATION_COUNT") != NULL;
    if (by_buffer && !has_extension(device_extensions, device_count, VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME)) {
        fprintf(stderr, "no %s\n", VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME);
        return 1;
    }
    if (by_buffer) device_names[name_count++] = VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME;
    free(device_extensions);
    // Isolines and point mode, which a portability subset names.
    const char *points_path = getenv("TEZHIP_TESSELLATION_POINTS"), *isolines_path = getenv("TEZHIP_TESSELLATION_ISOLINES");
    VkPhysicalDevicePortabilitySubsetFeaturesKHR subset_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR};
    if (subset) {
        PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
            (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
        VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &subset_features};
        if (!features2) return 1;
        features2(adapter, &query);
        subset_features.pNext = NULL;
        if ((points_path && !subset_features.tessellationPointMode) || (isolines_path && !subset_features.tessellationIsolines)) {
            fprintf(stderr, "no tessellationPointMode or tessellationIsolines\n");
            return 1;
        }
    }
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures features = {.tessellationShader = VK_TRUE, .multiDrawIndirect = indirect ? VK_TRUE : VK_FALSE,
        .geometryShader = geometry_path ? VK_TRUE : VK_FALSE, .shaderInt64 = wide_paths ? VK_TRUE : VK_FALSE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = subset ? &subset_features : NULL, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = device_names,
        .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    const VkFormat format = VK_FORMAT_R32G32B32A32_UINT;
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = format, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, image, &req);
    VkDeviceMemory image_memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, image, image_memory, 0));
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &view));
    Buffer readback = make_buffer(side * side * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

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
        .attachmentCount = 1, .pAttachments = &view, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));
    const VkShaderStageFlags pushed = VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
    VkPushConstantRange push_range = {pushed, 0, 8};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &pipeline_layout));

    VkShaderModule modules[7];
    for (int i = 0; i < 7; ++i) modules[i] = shader(argv[1 + i]);
    const VkShaderStageFlagBits kinds[7] = {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,
        VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, VK_SHADER_STAGE_FRAGMENT_BIT,
        VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT};
    VkPipelineShaderStageCreateInfo stage[7];
    for (int i = 0; i < 7; ++i)
        stage[i] = (VkPipelineShaderStageCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = kinds[i],
            .module = modules[i], .pName = "main"};
    VkVertexInputBindingDescription binding = {0, sizeof(Point), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attributes[2] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32_UINT, 8}};
    VkPipelineVertexInputStateCreateInfo points_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding, .vertexAttributeDescriptionCount = 2,
        .pVertexAttributeDescriptions = attributes};
    VkPipelineVertexInputStateCreateInfo no_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkShaderModule geometry_module = geometry_path ? shader(geometry_path) : VK_NULL_HANDLE;
    const VkPipelineShaderStageCreateInfo geometry_stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage = VK_SHADER_STAGE_GEOMETRY_BIT, .module = geometry_module, .pName = "main"};
    VkPipelineShaderStageCreateInfo quads_stages[5] = {stage[0], stage[1], stage[2], stage[4], geometry_stage};
    VkShaderModule wide_modules[2] = {wide_paths ? shader(wide_control) : VK_NULL_HANDLE, wide_paths ? shader(wide_quads) : VK_NULL_HANDLE};
    if (wide_paths) {
        quads_stages[1].module = wide_modules[0];
        quads_stages[2].module = wide_modules[1];
    }
    VkPipelineShaderStageCreateInfo triangles_stages[5] = {stage[0], stage[1], stage[3], stage[4], geometry_stage};
    VkPipelineShaderStageCreateInfo plain_stages[2] = {stage[5], stage[6]};
    const VkRect2D whole = {{0, 0}, {side, side}}, bottom_left = {{0, side / 2}, {side / 2, side / 2}};
    const uint32_t tessellated_stages = geometry_path ? 5 : 4;
    VkPipeline quads = make_pipeline(quads_stages, tessellated_stages, &points_input, 4, whole, pipeline_layout, pass);
    VkPipeline triangles = make_pipeline(triangles_stages, tessellated_stages, &points_input, 3, bottom_left, pipeline_layout, pass);
    VkPipeline plain = make_pipeline(plain_stages, 2, &no_input, 0, whole, pipeline_layout, pass);
    // The point mode and isoline pipelines (the control stage's four output points).
    VkShaderModule points_module = points_path ? shader(points_path) : VK_NULL_HANDLE;
    VkShaderModule isolines_module = isolines_path ? shader(isolines_path) : VK_NULL_HANDLE;
    VkPipelineShaderStageCreateInfo points_stages[4] = {stage[0], stage[1], stage[2], stage[4]};
    VkPipelineShaderStageCreateInfo isolines_stages[4] = {stage[0], stage[1], stage[2], stage[4]};
    points_stages[2].module = points_module;
    isolines_stages[2].module = isolines_module;
    VkPipeline points = points_path ? make_pipeline(points_stages, 4, &points_input, 4, whole, pipeline_layout, pass) : VK_NULL_HANDLE;
    VkPipeline isolines = isolines_path ? make_pipeline(isolines_stages, 4, &points_input, 4, whole, pipeline_layout, pass) : VK_NULL_HANDLE;
    // Their patches: the points' corners at the texel centres (4.5, 4.5) to (7.5, 7.5), the
    // isolines' at (4.5, 0.5) to (7.5, 3.5) (x / 8 - 1 in NDC).
    Buffer mode_points = make_buffer(8 * sizeof(Point), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    const Point modes[8] = {{-0.4375f, -0.4375f, 11}, {-0.0625f, -0.4375f, 12}, {-0.4375f, -0.0625f, 13}, {-0.0625f, -0.0625f, 14},
        {-0.4375f, -0.9375f, 21}, {-0.0625f, -0.9375f, 22}, {-0.4375f, -0.5625f, 23}, {-0.0625f, -0.5625f, 24}};
    memcpy(mode_points.mapped, modes, sizeof modes);

    // The quad's corners (top left, top right, bottom left, bottom right) after four control points
    // the draw's vertex offset skips: the top right quadrant once scaled.
    Buffer quad_points = make_buffer(8 * sizeof(Point), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    const Point quad[8] = {{-1, -1, 77}, {-1, -1, 77}, {-1, -1, 77}, {-1, -1, 77},
        {0, -0.5f, 1}, {0.5f, -0.5f, 2}, {0, 0, 3}, {0.5f, 0, 4}};
    memcpy(quad_points.mapped, quad, sizeof quad);
    // The triangle patches: the bottom left quadrant and beyond; its left half (to x = -0.5 once
    // scaled) and beyond; the quadrant again, culled.
    Buffer triangle_points = make_buffer(9 * sizeof(Point), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    const Point triangle[9] = {{-0.5f, 0, 1}, {1.5f, 0, 2}, {-0.5f, 2, 3},
        {-1.5f, 0, 4}, {-0.25f, 0, 5}, {-0.25f, 2.5f, 6},
        {-0.5f, 0, 9}, {1.5f, 0, 9}, {-0.5f, 2, 9}};
    memcpy(triangle_points.mapped, triangle, sizeof triangle);
    Buffer indices = make_buffer(8, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    const uint16_t order[4] = {0, 1, 2, 3};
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
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
        .framebuffer = framebuffer, .renderArea = whole, .clearValueCount = 1, .pClearValues = &clear};
    const int secondary = getenv("TEZHIP_TESSELLATION_SECONDARY") != NULL;
    const int counted = getenv("TEZHIP_TESSELLATION_COUNTED_INSTANCES") != NULL;
    // A geometry stage's input primitive ids (its patches') restart at each instance, indirect draws' included.
    const int counted_fragments = !geometry_path && (counted || getenv("TEZHIP_TESSELLATION_COUNTED_FRAGMENTS") != NULL);
    // The indirect draws' parameters: the quads' indexed draw (20 bytes), then the triangle
    // patches' two draws (16 bytes each), then the points' and the isolines' draws, and counted, the
    // quads' instances from 1.
    Buffer arguments = make_buffer(104, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    const uint32_t words[26] = {4, 2, 0, 4, 0, 6, 1, 0, 0, 3, 1, 6, 0, 4, 1, 0, 0, 4, 1, 4, 0, 4, 2, 0, 4, 1};
    memcpy(arguments.mapped, words, sizeof words);
    // Counted by a buffer: the quads' 1, the triangle patches' 2, the points' and isolines' 1, and the
    // last quads' 0.
    Buffer counts = make_buffer(20, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    const uint32_t count_words[5] = {1, 2, 1, 1, 0};
    memcpy(counts.mapped, count_words, sizeof count_words);
    PFN_vkCmdDrawIndirectCountKHR draw_count = by_buffer ?
        (PFN_vkCmdDrawIndirectCountKHR)vkGetDeviceProcAddr(dev, "vkCmdDrawIndirectCountKHR") : NULL;
    PFN_vkCmdDrawIndexedIndirectCountKHR draw_indexed_count = by_buffer ?
        (PFN_vkCmdDrawIndexedIndirectCountKHR)vkGetDeviceProcAddr(dev, "vkCmdDrawIndexedIndirectCountKHR") : NULL;
    if (by_buffer && (!draw_count || !draw_indexed_count || !indirect)) {
        fprintf(stderr, "no vkCmdDraw*IndirectCountKHR, or no TEZHIP_TESSELLATION_INDIRECT\n");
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
    const float push[2] = {3.0f, 2.0f};
    vkCmdPushConstants(draws, pipeline_layout, pushed, 0, 8, push);
    VkDeviceSize zero = 0;
    vkCmdBindPipeline(draws, VK_PIPELINE_BIND_POINT_GRAPHICS, quads);
    vkCmdBindVertexBuffers(draws, 0, 1, &quad_points.buffer, &zero);
    vkCmdBindIndexBuffer(draws, indices.buffer, 0, VK_INDEX_TYPE_UINT16);
    if (by_buffer) draw_indexed_count(draws, arguments.buffer, 0, counts.buffer, 0, 1, 20);
    else if (indirect) vkCmdDrawIndexedIndirect(draws, arguments.buffer, 0, 1, 20);
    else vkCmdDrawIndexed(draws, 4, 2, 0, 4, 0);
    vkCmdBindPipeline(draws, VK_PIPELINE_BIND_POINT_GRAPHICS, triangles);
    vkCmdBindVertexBuffers(draws, 0, 1, &triangle_points.buffer, &zero);
    if (by_buffer) draw_count(draws, arguments.buffer, 20, counts.buffer, 4, 3, 16);
    else if (indirect) vkCmdDrawIndirect(draws, arguments.buffer, 20, 2, 16);
    else vkCmdDraw(draws, 9, 1, 0, 0);
    if (points || isolines) vkCmdBindVertexBuffers(draws, 0, 1, &mode_points.buffer, &zero);
    if (points) {
        vkCmdBindPipeline(draws, VK_PIPELINE_BIND_POINT_GRAPHICS, points);
        if (by_buffer) draw_count(draws, arguments.buffer, 52, counts.buffer, 8, 1, 16);
        else if (indirect) vkCmdDrawIndirect(draws, arguments.buffer, 52, 1, 16);
        else vkCmdDraw(draws, 4, 1, 0, 0);
    }
    if (isolines) {
        vkCmdBindPipeline(draws, VK_PIPELINE_BIND_POINT_GRAPHICS, isolines);
        if (by_buffer) draw_count(draws, arguments.buffer, 68, counts.buffer, 12, 1, 16);
        else if (indirect) vkCmdDrawIndirect(draws, arguments.buffer, 68, 1, 16);
        else vkCmdDraw(draws, 4, 1, 4, 0);
    }
    if (by_buffer) {
        // The quads' instances from 1 (at 84), counted 0: nothing drawn.
        vkCmdBindPipeline(draws, VK_PIPELINE_BIND_POINT_GRAPHICS, quads);
        vkCmdBindVertexBuffers(draws, 0, 1, &quad_points.buffer, &zero);
        draw_indexed_count(draws, arguments.buffer, 84, counts.buffer, 16, 1, 20);
    }
    vkCmdBindPipeline(draws, VK_PIPELINE_BIND_POINT_GRAPHICS, plain);
    vkCmdDraw(draws, 4, 1, 0, 0);
    if (secondary) {
        CHECK(vkEndCommandBuffer(draws));
        vkCmdExecuteCommands(command, 1, &draws);
    }
    vkCmdEndRenderPass(command);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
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

    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            const uint32_t *t = (const uint32_t *)(readback.mapped + ((size_t)y * side + (size_t)x) * 16);
            uint32_t want[4] = {0, 0, 0, 0};
            if (x >= side / 2) {
                // The quad's instances: tags 1-4 (plus 100 an instance) summed, times 10 plus the
                // primitive id (0 in each instance), plus 1000 times the last.
                const uint32_t second = y >= side / 2;
                want[0] = (y < side / 2 ? 4100 : 108100) + (second && counted);
                want[1] = second && counted_fragments;
                want[2] = 7; want[3] = 1;
            } else if (y >= side / 2) {
                // The second triangle patch over the left half, the first over the rest: tags 4-6
                // summed with the last again (21), times 10 plus primitive id 1, plus 6000; tags
                // 1-3 likewise (90, primitive id 0) plus 3000.
                want[0] = x < 4 ? 6211 : 3090;
                want[1] = x < 4 ? 1 : 0;
                want[2] = 7; want[3] = 1;
            } else if (x < 4 && y < 4) {
                want[0] = 200; want[2] = 7; want[3] = 1;
            } else if (points && y >= 4 && x >= 4) {
                // A point at each texel centre from (4.5, 4.5): tags 11-14 summed (50), times 10
                // plus primitive id 0, plus 14000.
                want[0] = 14500; want[2] = 7; want[3] = 1;
            } else if (isolines && y < 3) {
                // Rows 0 to 2: tags 21-24 summed (90), times 10, plus 24000; the lines' ends either.
                want[0] = 24900; want[2] = 7; want[3] = 1;
                if ((x == 4 || x == side / 2 - 1) && t[0] == 0 && t[1] == 0 && t[2] == 0 && t[3] == 0) continue;
            }
            for (int c = 0; c < 4; ++c) if (t[c] != want[c]) fail(x, y, c, t[c], want[c]);
        }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, quads, NULL);
    vkDestroyPipeline(dev, triangles, NULL);
    vkDestroyPipeline(dev, plain, NULL);
    for (int i = 0; i < 7; ++i) vkDestroyShaderModule(dev, modules[i], NULL);
    if (geometry_module) vkDestroyShaderModule(dev, geometry_module, NULL);
    if (points) vkDestroyPipeline(dev, points, NULL);
    if (isolines) vkDestroyPipeline(dev, isolines, NULL);
    if (points_module) vkDestroyShaderModule(dev, points_module, NULL);
    for (int k = 0; k < 2; ++k) if (wide_modules[k]) vkDestroyShaderModule(dev, wide_modules[k], NULL);
    if (isolines_module) vkDestroyShaderModule(dev, isolines_module, NULL);
    drop_buffer(mode_points);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, image, NULL);
    vkFreeMemory(dev, image_memory, NULL);
    drop_buffer(readback);
    drop_buffer(quad_points);
    drop_buffer(triangle_points);
    drop_buffer(indices);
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
    printf("tessellation%s%s%s%s%s: instanced quad and triangle patches, control invocations' shared outputs, patch tags, culled patches and primitive ids match\n",
        geometry_path ? " with a geometry stage" : "", points ? ", points" : "", isolines ? ", isolines" : "", wide_paths ? ", 64-bit tags" : "",
        by_buffer ? ", counted by a buffer" : "");
    return 0;
}
