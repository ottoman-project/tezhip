// Conditional rendering (VK_EXT_conditional_rendering) on a Vulkan driver, every texel and value checked. A 64x64 image
// of 8x8 cells takes one case a cell: a quad drawn green (quad.vert, quad.frag) or an attachment cleared blue inside a
// block whose 32-bit predicate holds or fails (normal and inverted; 0, 1 and 7), by direct, indexed, indirect, indexed
// indirect and count draws; blocks begun inside a pass, ended in it, and two in one pass; predicates written by the GPU
// before the block; blocks begun outside passes over two passes, and over secondary command buffers that inherit them;
// render-area load clears (gray) inside such a block, which it does not hold for; and pipelines taking the last provoking
// vertex where offered. Each drawn cell must be wholly its color and its 1-texel border black; each cell not drawn black.
// Compute (fill.comp) writes regions of a storage buffer by dispatch and indirect dispatch inside blocks, and inherited
// secondaries' dispatches; a fill inside a failing block must still run, as transfers are not conditional. Regions not
// dispatched must keep their fill.
//
// A device without the extension is skipped unless `require` is given.
//
// usage: vulkan_conditional QUAD.vert.spv QUAD.frag.spv FILL.comp.spv [require]
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
// VK_KHR_portability_subset is among Vulkan's provisional extensions.
#define VK_ENABLE_BETA_EXTENSIONS
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

// The image's side, a cell's, and the cells along each side.
enum { side = 64, cell = 8, across = side / cell, cells = across * across };
// What each cell holds: black (nothing drawn), green (drawn), blue (cleared), gray (a pass's load clear), and green drawn
// over gray.
enum { black, green, blue, gray, green_on_gray };
// Storage regions of 64 values a dispatch writes, `region_bytes` apart (at least the device's storage offset alignment).
enum { regions = 7, values = 64 };
static const uint32_t untouched = 0xdeadbeefu, filled = 0x12345678u;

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
typedef struct { VkBuffer buffer; VkDeviceMemory memory; void *mapped; } Buffer;
static Buffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    Buffer b;
    CHECK(vkCreateBuffer(dev, &info, NULL, &b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, b.buffer, &req);
    b.memory = bind(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, b.buffer, b.memory, 0));
    CHECK(vkMapMemory(dev, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped));
    return b;
}
static void drop_buffer(Buffer b) {
    vkDestroyBuffer(dev, b.buffer, NULL);
    vkFreeMemory(dev, b.memory, NULL);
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

// The push constants of tests/vulkan/quad.vert and quad.frag: a rectangle in clip space (x0, y0, x1, y1), color, depth.
typedef struct { float rect[4]; float color[4]; float depth; } Quad;

static PFN_vkCmdBeginConditionalRenderingEXT begin_conditional;
static PFN_vkCmdEndConditionalRenderingEXT end_conditional;
static PFN_vkCmdDrawIndirectCountKHR draw_indirect_count;
static VkPipelineLayout quad_layout;
static int expected[cells];

// The predicates' words: 0, 1 and 7 from the host, then one the GPU writes 1 over a 0 and one it writes 0 over a 1.
enum { holds_not = 0, holds = 4, holds_seven = 8, written_holds = 12, written_fails = 16, predicate_bytes = 20 };
static Buffer predicates;

static void begin_block(VkCommandBuffer command, VkDeviceSize offset, int inverted) {
    VkConditionalRenderingBeginInfoEXT info = {.sType = VK_STRUCTURE_TYPE_CONDITIONAL_RENDERING_BEGIN_INFO_EXT,
        .buffer = predicates.buffer, .offset = offset, .flags = inverted ? VK_CONDITIONAL_RENDERING_INVERTED_BIT_EXT : 0};
    begin_conditional(command, &info);
}
// Cell `k`'s quad, a texel inside its border.
static void push_cell(VkCommandBuffer command, int k) {
    const int x = (k % across) * cell, y = (k / across) * cell;
    Quad q = {{-1 + 2.0f * (x + 1) / side, -1 + 2.0f * (y + 1) / side, -1 + 2.0f * (x + cell - 1) / side,
        -1 + 2.0f * (y + cell - 1) / side}, {0, 1, 0, 1}, 0.5f};
    vkCmdPushConstants(command, quad_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof q, &q);
}
static void draw_cell(VkCommandBuffer command, int k, int drawn) {
    push_cell(command, k);
    vkCmdDraw(command, 6, 1, 0, 0);
    if (drawn) expected[k] = green;
}
static void clear_cell(VkCommandBuffer command, int k, int cleared) {
    VkClearAttachment clear = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = 0, .clearValue = {.color = {{0, 0, 1, 1}}}};
    VkClearRect rect = {{{(k % across) * cell + 1, (k / across) * cell + 1}, {cell - 2, cell - 2}}, 0, 1};
    vkCmdClearAttachments(command, 1, &clear, 1, &rect);
    if (cleared) expected[k] = blue;
}

static int failures;

int main(int argc, char **argv) {
    if (argc != 4 && argc != 5) return 2;
    const int require = argc == 5 && !strcmp(argv[4], "require");
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[4];
    uint32_t enabled_count = 0;
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    if (has_extension(available, count, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME))
        enabled[enabled_count++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip conditional",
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
    const char *filter = getenv("TEZHIP_ADAPTER_CONTAINS");
    VkPhysicalDeviceProperties props;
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
    const int conditional = has_extension(device_extensions, device_count, VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME);
    const int counts = has_extension(device_extensions, device_count, VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME);
    const int provoking = has_extension(device_extensions, device_count, VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME);
    const int needs_subset = has_extension(device_extensions, device_count, "VK_KHR_portability_subset");
    free(device_extensions);
    if (!conditional) {
        printf("conditional: %s offers no VK_EXT_conditional_rendering%s\n", props.deviceName, require ? "" : ", skipped");
        vkDestroyInstance(instance, NULL);
        return require ? 1 : 0;
    }
    VkPhysicalDeviceProvokingVertexFeaturesEXT provoking_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT};
    VkPhysicalDeviceConditionalRenderingFeaturesEXT conditional_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CONDITIONAL_RENDERING_FEATURES_EXT, .pNext = provoking ? &provoking_features : NULL};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &conditional_features};
    PFN_vkGetPhysicalDeviceFeatures2KHR get_features =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    if (!get_features) return 1;
    get_features(adapter, &features);
    if (!conditional_features.conditionalRendering || !conditional_features.inheritedConditionalRendering) {
        fprintf(stderr, "conditional rendering offered without its features (%u, %u)\n", conditional_features.conditionalRendering,
            conditional_features.inheritedConditionalRendering);
        return 1;
    }
    const int last = provoking && provoking_features.provokingVertexLast;
    provoking_features.transformFeedbackPreservesProvokingVertex = VK_FALSE;
    VkPhysicalDeviceFeatures2 enable = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &conditional_features};
    if (!last) conditional_features.pNext = NULL;
    const char *device_names[4];
    uint32_t device_name_count = 0;
    device_names[device_name_count++] = VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME;
    if (counts) device_names[device_name_count++] = VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME;
    if (last) device_names[device_name_count++] = VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME;
    if (needs_subset) device_names[device_name_count++] = "VK_KHR_portability_subset";
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &enable, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = device_name_count, .ppEnabledExtensionNames = device_names};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    begin_conditional = (PFN_vkCmdBeginConditionalRenderingEXT)vkGetDeviceProcAddr(dev, "vkCmdBeginConditionalRenderingEXT");
    end_conditional = (PFN_vkCmdEndConditionalRenderingEXT)vkGetDeviceProcAddr(dev, "vkCmdEndConditionalRenderingEXT");
    if (!begin_conditional || !end_conditional) { fprintf(stderr, "no conditional rendering commands\n"); return 1; }
    if (counts) draw_indirect_count = (PFN_vkCmdDrawIndirectCountKHR)vkGetDeviceProcAddr(dev, "vkCmdDrawIndirectCountKHR");

    // The image and its passes: cleared black, loaded, and cleared gray over a render area, the last two after work in it.
    const VkFormat rgba = VK_FORMAT_R8G8B8A8_UNORM;
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = rgba,
        .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements image_req;
    vkGetImageMemoryRequirements(dev, image, &image_req);
    VkDeviceMemory image_memory = bind(image_req, 0);
    CHECK(vkBindImageMemory(dev, image, image_memory, 0));
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = rgba, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &view));
    VkRenderPass passes[3];
    for (int k = 0; k < 3; ++k) {
        VkAttachmentDescription attachment = {0, rgba, VK_SAMPLE_COUNT_1_BIT, k == 1 ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
            VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
            k == 0 ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
            .pColorAttachments = &ref};
        VkSubpassDependency dependency = {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0};
        VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
            .pAttachments = &attachment, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &dependency};
        CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &passes[k]));
    }
    enum { pass_clear, pass_load, pass_area };
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = passes[0],
        .attachmentCount = 1, .pAttachments = &view, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));

    // Pipelines: the quad's, and where offered the same taking each primitive's last vertex as the provoking one.
    VkShaderModule vertex = shader(argv[1]), fragment = shader(argv[2]), kernel = shader(argv[3]);
    VkPushConstantRange push = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Quad)};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push};
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &quad_layout));
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vertex_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, side, side, 0, 1};
    VkRect2D whole = {{0, 0}, {side, side}};
    VkPipelineViewportStateCreateInfo viewport_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &whole};
    VkPipelineRasterizationProvokingVertexStateCreateInfoEXT provoking_state = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_PROVOKING_VERTEX_STATE_CREATE_INFO_EXT,
        .provokingVertexMode = VK_PROVOKING_VERTEX_MODE_LAST_VERTEX_EXT};
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo multisample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blend_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pColorBlendState = &blend_state, .layout = quad_layout,
        .renderPass = passes[pass_load]};
    VkPipeline pipeline, last_pipeline = VK_NULL_HANDLE;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));
    if (last) {
        raster.pNext = &provoking_state;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &last_pipeline));
    }

    // The compute fixture: each region's set names its 64 values and the block (scale 3, bias 5).
    VkDescriptorSetLayoutBinding bindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo set_layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2,
        .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_layout_info, NULL, &set_layout));
    VkPushConstantRange compute_push = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 8};
    VkPipelineLayoutCreateInfo compute_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &compute_push};
    VkPipelineLayout compute_layout;
    CHECK(vkCreatePipelineLayout(dev, &compute_layout_info, NULL, &compute_layout));
    VkComputePipelineCreateInfo compute_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = kernel,
            .pName = "main"}, .layout = compute_layout};
    VkPipeline compute;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &compute_info, NULL, &compute));
    VkDeviceSize region_bytes = 256;
    while (region_bytes < props.limits.minStorageBufferOffsetAlignment) region_bytes *= 2;
    Buffer storage = make_buffer(region_bytes * regions, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    for (VkDeviceSize k = 0; k < region_bytes * regions / 4; ++k) ((uint32_t *)storage.mapped)[k] = untouched;
    Buffer params = make_buffer(256, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    ((uint32_t *)params.mapped)[0] = 3;
    ((uint32_t *)params.mapped)[1] = 5;
    VkDescriptorPoolSize pool_sizes[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, regions}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, regions}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = regions, .poolSizeCount = 2,
        .pPoolSizes = pool_sizes};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSet sets[regions];
    for (int r = 0; r < regions; ++r) {
        VkDescriptorSetAllocateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
            .descriptorSetCount = 1, .pSetLayouts = &set_layout};
        CHECK(vkAllocateDescriptorSets(dev, &set_info, &sets[r]));
        VkDescriptorBufferInfo buffers[2] = {{storage.buffer, region_bytes * (VkDeviceSize)r, 4 * values}, {params.buffer, 0, 8}};
        VkWriteDescriptorSet writes[2] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[r], .dstBinding = 0, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &buffers[0]},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[r], .dstBinding = 1, .descriptorCount = 1,
             .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &buffers[1]}};
        vkUpdateDescriptorSets(dev, 2, writes, 0, NULL);
    }

    // Predicates, indices, and indirect arguments: a draw, an indexed draw, a count of 1, and a dispatch of one workgroup.
    predicates = make_buffer(predicate_bytes, VK_BUFFER_USAGE_CONDITIONAL_RENDERING_BIT_EXT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    const uint32_t words[5] = {0, 1, 7, 0, 1};
    memcpy(predicates.mapped, words, sizeof words);
    Buffer indices = make_buffer(16, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    const uint16_t index_values[6] = {0, 1, 2, 3, 4, 5};
    memcpy(indices.mapped, index_values, sizeof index_values);
    enum { draw_at = 0, indexed_at = 16, count_at = 36, dispatch_at = 48, argument_bytes = 64 };
    Buffer arguments = make_buffer(argument_bytes, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    const VkDrawIndirectCommand draw_args = {6, 1, 0, 0};
    const VkDrawIndexedIndirectCommand indexed_args = {6, 1, 0, 0, 0};
    const uint32_t one = 1;
    const VkDispatchIndirectCommand dispatch_args = {1, 1, 1};
    memcpy((uint8_t *)arguments.mapped + draw_at, &draw_args, sizeof draw_args);
    memcpy((uint8_t *)arguments.mapped + indexed_at, &indexed_args, sizeof indexed_args);
    memcpy((uint8_t *)arguments.mapped + count_at, &one, 4);
    memcpy((uint8_t *)arguments.mapped + dispatch_at, &dispatch_args, sizeof dispatch_args);
    Buffer readback = make_buffer(side * side * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    // Secondaries: three continuing pass_load (two inheriting conditional rendering, one not), two dispatching (inheriting).
    enum { secondary_count = 5 };
    VkCommandBuffer secondaries[secondary_count];
    command_info.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
    command_info.commandBufferCount = secondary_count;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, secondaries));
    for (int s = 0; s < secondary_count; ++s) {
        const int draws = s < 3;
        VkCommandBufferInheritanceConditionalRenderingInfoEXT inherits = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_CONDITIONAL_RENDERING_INFO_EXT, .conditionalRenderingEnable = VK_TRUE};
        VkCommandBufferInheritanceInfo inheritance = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO,
            .pNext = s == 2 ? NULL : &inherits, .renderPass = draws ? passes[pass_load] : VK_NULL_HANDLE, .subpass = 0,
            .framebuffer = draws ? framebuffer : VK_NULL_HANDLE};
        VkCommandBufferBeginInfo secondary_begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | (draws ? VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT : 0),
            .pInheritanceInfo = &inheritance};
        CHECK(vkBeginCommandBuffer(secondaries[s], &secondary_begin));
        if (draws) {
            vkCmdBindPipeline(secondaries[s], VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            push_cell(secondaries[s], 25 + s);
            vkCmdDraw(secondaries[s], 6, 1, 0, 0);
        } else {
            const int region = s == 3 ? 5 : 6;
            const uint32_t push_values[2] = {1000u * (uint32_t)region, 0};
            vkCmdBindPipeline(secondaries[s], VK_PIPELINE_BIND_POINT_COMPUTE, compute);
            vkCmdBindDescriptorSets(secondaries[s], VK_PIPELINE_BIND_POINT_COMPUTE, compute_layout, 0, 1, &sets[region], 0, NULL);
            vkCmdPushConstants(secondaries[s], compute_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 8, push_values);
            vkCmdDispatch(secondaries[s], 1, 1, 1);
        }
        CHECK(vkEndCommandBuffer(secondaries[s]));
    }

    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(command, &begin));
    // The GPU's predicates: 1 over word 3's 0, 0 over word 4's 1, read as the blocks begin.
    const uint32_t written[2] = {1, 0};
    vkCmdUpdateBuffer(command, predicates.buffer, written_holds, 8, written);
    VkMemoryBarrier to_predicates = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_CONDITIONAL_RENDERING_READ_BIT_EXT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_CONDITIONAL_RENDERING_BIT_EXT, 0, 1, &to_predicates,
        0, NULL, 0, NULL);

    // Blocks begun and ended inside a pass.
    VkClearValue black_clear = {.color = {{0, 0, 0, 1}}}, gray_clear = {.color = {{0.502f, 0.502f, 0.502f, 1}}};
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = passes[pass_clear],
        .framebuffer = framebuffer, .renderArea = whole, .clearValueCount = 1, .pClearValues = &black_clear};
    vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindIndexBuffer(command, indices.buffer, 0, VK_INDEX_TYPE_UINT16);
    begin_block(command, holds, 0); draw_cell(command, 0, 1); end_conditional(command);
    begin_block(command, holds_not, 0); draw_cell(command, 1, 0); end_conditional(command);
    begin_block(command, holds_not, 1); draw_cell(command, 2, 1); end_conditional(command);
    begin_block(command, holds_seven, 1); draw_cell(command, 3, 0); end_conditional(command);
    for (int k = 0; k < 2; ++k) {
        begin_block(command, k ? holds_not : holds, 0);
        push_cell(command, 4 + k);
        vkCmdDrawIndexed(command, 6, 1, 0, 0, 0);
        if (!k) expected[4] = green;
        push_cell(command, 6 + k);
        vkCmdDrawIndirect(command, arguments.buffer, draw_at, 1, 0);
        if (!k) expected[6] = green;
        end_conditional(command);
        begin_block(command, k ? holds_seven : holds_not, 1);
        push_cell(command, 8 + k);
        vkCmdDrawIndexedIndirect(command, arguments.buffer, indexed_at, 1, 0);
        if (!k) expected[8] = green;
        if (draw_indirect_count) {
            push_cell(command, 10 + k);
            draw_indirect_count(command, arguments.buffer, draw_at, arguments.buffer, count_at, 4, sizeof(VkDrawIndirectCommand));
            if (!k) expected[10] = green;
        }
        clear_cell(command, 12 + k, !k);
        end_conditional(command);
    }
    // A block ended, then a draw after it; two blocks in one pass; the GPU's predicates.
    begin_block(command, holds_not, 0); draw_cell(command, 14, 0); end_conditional(command);
    draw_cell(command, 15, 1);
    begin_block(command, holds_not, 0); draw_cell(command, 16, 0); end_conditional(command);
    begin_block(command, holds_seven, 0); draw_cell(command, 17, 1); end_conditional(command);
    begin_block(command, written_holds, 0); draw_cell(command, 18, 1); end_conditional(command);
    begin_block(command, written_fails, 0); draw_cell(command, 19, 0); end_conditional(command);
    vkCmdEndRenderPass(command);

    // Blocks begun outside passes: over two passes, draws and clears; then over secondaries that inherit them.
    pass_begin.renderPass = passes[pass_load];
    pass_begin.clearValueCount = 0;
    for (int k = 0; k < 2; ++k) {
        begin_block(command, k ? holds : holds_not, 0);
        vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        draw_cell(command, 20 + 3 * k, k);
        clear_cell(command, 21 + 3 * k, k);
        vkCmdEndRenderPass(command);
        vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        draw_cell(command, 22 + 3 * k, k);
        vkCmdEndRenderPass(command);
        end_conditional(command);
    }
    for (int s = 0; s < 3; ++s) {
        if (s < 2) begin_block(command, s ? holds_not : holds, 0);
        vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
        vkCmdExecuteCommands(command, 1, &secondaries[s]);
        vkCmdEndRenderPass(command);
        if (s < 2) end_conditional(command);
        if (s != 1) expected[25 + s] = green;
    }

    // Pipelines taking the last provoking vertex: in a block that holds, one that fails, and after it.
    if (last) {
        vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, last_pipeline);
        draw_cell(command, 28, 1);
        begin_block(command, holds, 0); draw_cell(command, 29, 1); end_conditional(command);
        begin_block(command, holds_not, 0); draw_cell(command, 30, 0); end_conditional(command);
        draw_cell(command, 31, 1);
        vkCmdEndRenderPass(command);
        begin_block(command, holds_not, 1);
        vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, last_pipeline);
        draw_cell(command, 32, 1);
        vkCmdEndRenderPass(command);
        end_conditional(command);
    }

    // Render areas over two cells of the last row, cleared gray by their passes' load operations, which blocks do not hold
    // for: one begun outside the pass that fails, one that holds, and one begun inside the pass that fails.
    pass_begin.renderPass = passes[pass_area];
    pass_begin.clearValueCount = 1;
    pass_begin.pClearValues = &gray_clear;
    for (int k = 0; k < 3; ++k) {
        const int first = cells - across + 2 * k;
        pass_begin.renderArea = (VkRect2D){{(first % across) * cell, (first / across) * cell}, {2 * cell, cell}};
        if (k < 2) begin_block(command, k ? holds : holds_not, 0);
        vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        if (k == 2) begin_block(command, holds_not, 0);
        expected[first] = expected[first + 1] = gray;
        draw_cell(command, first, k == 1);
        if (k == 1) expected[first] = green_on_gray;
        if (k == 2) end_conditional(command);
        vkCmdEndRenderPass(command);
        if (k < 2) end_conditional(command);
    }

    // Dispatches: region 0 in a block that holds, 1 one that fails, 2 and 3 indirectly likewise (inverted), 4 filled inside a
    // block that fails, 5 and 6 by secondaries that inherit blocks that fail and hold.
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, compute);
    for (int r = 0; r < 4; ++r) {
        const uint32_t push_values[2] = {1000u * (uint32_t)r, 0};
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, compute_layout, 0, 1, &sets[r], 0, NULL);
        vkCmdPushConstants(command, compute_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 8, push_values);
        if (r < 2) begin_block(command, r ? holds_not : holds, 0); else begin_block(command, r == 2 ? holds_not : holds_seven, 1);
        if (r < 2) vkCmdDispatch(command, 1, 1, 1); else vkCmdDispatchIndirect(command, arguments.buffer, dispatch_at);
        end_conditional(command);
    }
    begin_block(command, holds_not, 0);
    vkCmdFillBuffer(command, storage.buffer, region_bytes * 4, 4 * values, filled);
    end_conditional(command);
    for (int s = 3; s < 5; ++s) {
        begin_block(command, s == 3 ? holds_not : holds, 0);
        vkCmdExecuteCommands(command, 1, &secondaries[s]);
        end_conditional(command);
    }

    VkImageMemoryBarrier to_copy = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
        &to_copy);
    VkBufferImageCopy copy = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &copy);
    VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT |
        VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
        &host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    // Every texel: a drawn or cleared cell its color inside its border (a gray cell all of it), every other texel black.
    static const uint8_t colors[4][4] = {{0, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {128, 128, 128, 255}};
    const uint8_t *texels = readback.mapped;
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        const int k = (y / cell) * across + x / cell;
        const int border = x % cell == 0 || x % cell == cell - 1 || y % cell == 0 || y % cell == cell - 1;
        const int want = expected[k] == gray ? gray : expected[k] == green_on_gray ? (border ? gray : green) :
            border ? black : expected[k];
        const uint8_t *got = texels + 4 * (y * side + x);
        if (memcmp(got, colors[want], 4) && failures++ < 16)
            fprintf(stderr, "cell %d at (%d, %d): (%u, %u, %u, %u), expected (%u, %u, %u, %u)\n", k, x, y, got[0], got[1], got[2], got[3],
                colors[want][0], colors[want][1], colors[want][2], colors[want][3]);
    }
    // Every region's values: fill.comp's (i * 3 + 5 + 1000 * region) where dispatched, the fill at region 4, else untouched.
    static const int dispatched[regions] = {1, 0, 1, 0, 0, 0, 1};
    for (int r = 0; r < regions; ++r) for (uint32_t i = 0; i < values; ++i) {
        const uint32_t got = ((const uint32_t *)((const uint8_t *)storage.mapped + region_bytes * (VkDeviceSize)r))[i];
        const uint32_t want = r == 4 ? filled : dispatched[r] ? i * 3 + 5 + 1000u * (uint32_t)r : untouched;
        if (got != want && failures++ < 16) fprintf(stderr, "region %d value %u: 0x%x, expected 0x%x\n", r, i, got, want);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    Buffer all[6] = {storage, params, predicates, indices, arguments, readback};
    for (int k = 0; k < 6; ++k) drop_buffer(all[k]);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroyPipeline(dev, compute, NULL);
    vkDestroyPipelineLayout(dev, compute_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    if (last_pipeline) vkDestroyPipeline(dev, last_pipeline, NULL);
    vkDestroyPipelineLayout(dev, quad_layout, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyShaderModule(dev, kernel, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    for (int k = 0; k < 3; ++k) vkDestroyRenderPass(dev, passes[k], NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, image, NULL);
    vkFreeMemory(dev, image_memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("conditional: every texel and value matches%s%s\n", draw_indirect_count ? "" : " (no count draws)",
        last ? "" : " (no last provoking vertex)");
    return 0;
}
