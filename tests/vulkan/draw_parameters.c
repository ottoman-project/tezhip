// Shader draw parameters (VK_KHR_shader_draw_parameters, shaderDrawParameters) on a Vulkan
// driver, every result checked. draw_parameters.vert draws each vertex as a point at a pixel
// of a 16x16 RGBA32_UINT target picked by its call, DrawIndex, instance and vertex, and
// writes its BaseVertex, BaseInstance, DrawIndex and its vertex and instance indices there:
//  - call 0, vkCmdDraw: 3 vertices from 5, 2 instances from 7;
//  - call 1, vkCmdDrawIndexed: indices 0-2, vertex offset 9, 2 instances from 3;
//  - call 2, vkCmdDrawIndirect of 3 draws (multiDrawIndirect): draw d takes 3 vertices from
//    2 + d and 1 instance from 10 + d, so DrawIndex is d;
//  - call 3, vkCmdDrawIndexedIndirect of 2 draws: indices 0-2, vertex offset 20 + d, 2
//    instances from 4 + d;
//  - where the device offers VK_EXT_multi_draw (required with a third argument, `multi`), before
//    call 4: call 5, vkCmdDrawMultiEXT of 4 draws 12 bytes apart (padded), draw d's DrawIndex d:
//    3 vertices from 1, none from 9 (drawing nothing), 2 from 6, 3 from 12, 2 instances from 3;
//    call 6, vkCmdDrawMultiIndexedEXT of 3 draws, their vertex offset 11 from pVertexOffset (their
//    own, junk, unread): indices 0-2, 4-6 and 1-3, 1 instance from 5;
//  - call 4, vkCmdDrawIndexed after them: indices 4-6, vertex offset -4 (vertex indices 0-2),
//    1 instance from 1; its DrawIndex is 0 again;
//  - with VK_EXT_multi_draw, in a second pass that loads the first's pixels, from a secondary
//    command buffer: call 7, vkCmdDrawMultiIndexedEXT of 3 draws 16 bytes apart: indices 4-6, 0-2
//    and 2-4, vertex offsets -2, 5 and 1, 2 instances from 0.
// Every pixel no point lands on keeps the clear. With TEZHIP_EXPECT_ABSENT the driver must not
// offer VK_KHR_shader_draw_parameters (Tezhip over MoltenVK 1.4.1, which cannot convert DrawIndex).
//
// usage: vulkan_draw_parameters DRAW_PARAMETERS.vert.spv DRAW_PARAMETERS.frag.spv [multi]
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 16, pixels = side * side };
static const uint32_t cleared = 0xffffffffu;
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

// What each pixel should hold: four words, or the clear.
static uint32_t expected[pixels][4];
static void expect_draw(uint32_t call, uint32_t draw, uint32_t vertices, const uint32_t *indices, int32_t base_vertex,
                        uint32_t instances, uint32_t first_instance) {
    for (uint32_t i = 0; i < instances; ++i)
        for (uint32_t v = 0; v < vertices; ++v) {
            const int32_t index = (int32_t)(indices ? indices[v] : v) + base_vertex;
            const uint32_t vertex = (uint32_t)(index - base_vertex) & 3u;
            const uint32_t slot = call * 32 + draw * 8 + i * 4 + vertex;
            expected[slot][0] = (uint32_t)base_vertex;
            expected[slot][1] = first_instance;
            expected[slot][2] = draw;
            expected[slot][3] = ((uint32_t)index & 0xffffu) | ((first_instance + i) << 16);
        }
}

int main(int argc, char **argv) {
    if (argc != 3 && !(argc == 4 && !strcmp(argv[3], "multi"))) { fprintf(stderr, "usage: %s VERT.spv FRAG.spv [multi]\n", argv[0]); return 2; }
    const int multi_required = argc == 4;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip draw parameters",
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

    // The feature, reported where the device is of Vulkan 1.1 (through the 1.1 structure) and
    // the extension, enabled on every device (a 1.0 device takes the capability by it).
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *names[3] = {"VK_KHR_shader_draw_parameters"};
    uint32_t name_count = 1;
    // TEZHIP_EXPECT_ABSENT: the driver must not offer it (Tezhip over a host whose shader
    // conversion refuses DrawIndex, such as MoltenVK 1.4.1).
    const int offered = has_extension(device_extensions, device_count, names[0]);
    if (getenv("TEZHIP_EXPECT_ABSENT")) {
        if (offered) { fprintf(stderr, "%s is offered\n", names[0]); return 1; }
        printf("draw parameters: %s does not offer %s, as expected\n", props.deviceName, names[0]);
        return 0;
    }
    if (!offered) { fprintf(stderr, "%s is not offered\n", names[0]); return 1; }
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) names[name_count++] = "VK_KHR_portability_subset";
    // Multi-draws, their feature and their limit (Vulkan's least, 1,024), where offered.
    const int multi = has_extension(device_extensions, device_count, VK_EXT_MULTI_DRAW_EXTENSION_NAME);
    free(device_extensions);
    if (multi_required && !multi) { fprintf(stderr, "%s is not offered\n", VK_EXT_MULTI_DRAW_EXTENSION_NAME); return 1; }
    VkPhysicalDeviceMultiDrawFeaturesEXT multi_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTI_DRAW_FEATURES_EXT};
    if (multi) {
        names[name_count++] = VK_EXT_MULTI_DRAW_EXTENSION_NAME;
        VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &multi_features};
        vkGetPhysicalDeviceFeatures2(adapter, &query);
        VkPhysicalDeviceMultiDrawPropertiesEXT limits = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTI_DRAW_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 props2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &limits};
        vkGetPhysicalDeviceProperties2(adapter, &props2);
        if (!multi_features.multiDraw || limits.maxMultiDrawCount < 1024) {
            fprintf(stderr, "multiDraw %u, maxMultiDrawCount %u\n", multi_features.multiDraw, limits.maxMultiDrawCount);
            return 1;
        }
    }
    const int core11 = VK_API_VERSION_MINOR(props.apiVersion) >= 1;
    VkPhysicalDeviceShaderDrawParametersFeatures draw_parameters = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES, .pNext = multi ? &multi_features : NULL};
    if (core11) {
        VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &draw_parameters};
        vkGetPhysicalDeviceFeatures2(adapter, &query);
        if (!draw_parameters.shaderDrawParameters) { fprintf(stderr, "shaderDrawParameters is not reported\n"); return 1; }
    }
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures features = {.multiDrawIndirect = VK_TRUE, .drawIndirectFirstInstance = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = core11 ? (void *)&draw_parameters : multi ? (void *)&multi_features : NULL,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names,
        .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    PFN_vkCmdDrawMultiEXT draw_multi = NULL;
    PFN_vkCmdDrawMultiIndexedEXT draw_multi_indexed = NULL;
    if (multi) {
        draw_multi = (PFN_vkCmdDrawMultiEXT)vkGetDeviceProcAddr(dev, "vkCmdDrawMultiEXT");
        draw_multi_indexed = (PFN_vkCmdDrawMultiIndexedEXT)vkGetDeviceProcAddr(dev, "vkCmdDrawMultiIndexedEXT");
        if (!draw_multi || !draw_multi_indexed) { fprintf(stderr, "no multi-draw commands\n"); return 1; }
    }
    // Multi-draws' entries: call 5's padded to 12 bytes, call 6's with junk vertex offsets (pVertexOffset's
    // taken), call 7's padded to 16.
    const uint32_t plain_entries[4][3] = {{1, 3, 0xdead}, {9, 0, 0xdead}, {6, 2, 0xdead}, {12, 3, 0xdead}};
    const VkMultiDrawIndexedInfoEXT offset_entries[3] = {{0, 3, 1000}, {4, 3, -1000}, {1, 3, 77}};
    const int32_t secondary_entries[3][4] = {{4, 3, -2, 0xdead}, {0, 3, 5, 0xdead}, {2, 3, 1, 0xdead}};
    const int32_t vertex_offset = 11;

    // Indirect commands: three plain draws from 0, two indexed draws from 64.
    enum { plain_at = 0, indexed_at = 64 };
    Buffer commands = make_buffer(128, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    for (uint32_t d = 0; d < 3; ++d) {
        const VkDrawIndirectCommand c = {3, 1, 2 + d, 10 + d};
        memcpy(commands.mapped + plain_at + d * sizeof c, &c, sizeof c);
    }
    for (uint32_t d = 0; d < 2; ++d) {
        const VkDrawIndexedIndirectCommand c = {3, 2, 0, (int32_t)(20 + d), 4 + d};
        memcpy(commands.mapped + indexed_at + d * sizeof c, &c, sizeof c);
    }
    Buffer indices = make_buffer(64, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    const uint32_t index_values[7] = {0, 1, 2, 3, 4, 5, 6};
    memcpy(indices.mapped, index_values, sizeof index_values);
    Buffer readback = make_buffer(pixels * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R32G32B32A32_UINT, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage target;
    CHECK(vkCreateImage(dev, &ic, NULL, &target));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, target, &req);
    VkDeviceMemory target_memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, target, target_memory, 0));
    VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = target, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R32G32B32A32_UINT, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &vc, NULL, &view));
    VkAttachmentDescription color = {.format = VK_FORMAT_R32G32B32A32_UINT, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &ref};
    VkSubpassDependency dependencies[2] = {
        {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT},
        {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT}};
    VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &color,
        .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 2, .pDependencies = dependencies};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &rc, NULL, &pass));
    // The second pass, keeping the first's pixels.
    VkAttachmentDescription kept = color;
    kept.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    kept.initialLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    rc.pAttachments = &kept;
    VkRenderPass load_pass;
    CHECK(vkCreateRenderPass(dev, &rc, NULL, &load_pass));
    VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 1,
        .pAttachments = &view, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &fc, NULL, &framebuffer));

    // Points, no vertex input, the call number pushed to the vertex stage.
    VkPushConstantRange push_range = {VK_SHADER_STAGE_VERTEX_BIT, 0, 4};
    VkPipelineLayoutCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &lc, NULL, &layout));
    VkShaderModule vertex = shader(argv[1]), fragment = shader(argv[2]);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment,
         .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST};
    VkViewport viewport = {0, 0, side, side, 0, 1};
    VkRect2D scissor = {{0, 0}, {side, side}};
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

    VkCommandPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(dev, &pc, NULL, &pool));
    VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &ca, &cmd));
    // Call 7, from a secondary continuing the second pass.
    VkCommandBuffer secondary = VK_NULL_HANDLE;
    if (multi) {
        VkCommandBufferAllocateInfo sa = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
            .level = VK_COMMAND_BUFFER_LEVEL_SECONDARY, .commandBufferCount = 1};
        CHECK(vkAllocateCommandBuffers(dev, &sa, &secondary));
        VkCommandBufferInheritanceInfo inherit = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, .renderPass = load_pass,
            .framebuffer = framebuffer};
        VkCommandBufferBeginInfo sb = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT,
            .pInheritanceInfo = &inherit};
        CHECK(vkBeginCommandBuffer(secondary, &sb));
        vkCmdBindPipeline(secondary, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindIndexBuffer(secondary, indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        const uint32_t call = 7;
        vkCmdPushConstants(secondary, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 4, &call);
        draw_multi_indexed(secondary, 3, (const VkMultiDrawIndexedInfoEXT *)secondary_entries, 2, 0, sizeof secondary_entries[0], NULL);
        CHECK(vkEndCommandBuffer(secondary));
    }
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkClearValue clear = {.color.uint32 = {cleared, cleared, cleared, cleared}};
    VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {side, side}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindIndexBuffer(cmd, indices.buffer, 0, VK_INDEX_TYPE_UINT32);
    // Calls in order 0-3, the multi-draws 5 and 6, then 4.
    const uint32_t order[7] = {0, 1, 2, 3, 5, 6, 4};
    for (uint32_t k = 0; k < 7; ++k) {
        const uint32_t call = order[k];
        if (call >= 5 && !multi) continue;
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 4, &call);
        switch (call) {
        case 0: vkCmdDraw(cmd, 3, 2, 5, 7); break;
        case 1: vkCmdDrawIndexed(cmd, 3, 2, 0, 9, 3); break;
        case 2: vkCmdDrawIndirect(cmd, commands.buffer, plain_at, 3, sizeof(VkDrawIndirectCommand)); break;
        case 3: vkCmdDrawIndexedIndirect(cmd, commands.buffer, indexed_at, 2, sizeof(VkDrawIndexedIndirectCommand)); break;
        case 4: vkCmdDrawIndexed(cmd, 3, 1, 4, -4, 1); break;
        case 5: draw_multi(cmd, 4, (const VkMultiDrawInfoEXT *)plain_entries, 2, 3, sizeof plain_entries[0]); break;
        case 6: draw_multi_indexed(cmd, 3, offset_entries, 1, 5, sizeof offset_entries[0], &vertex_offset); break;
        }
    }
    vkCmdEndRenderPass(cmd);
    if (multi) {
        rb.renderPass = load_pass;
        rb.clearValueCount = 0;
        vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
        vkCmdExecuteCommands(cmd, 1, &secondary);
        vkCmdEndRenderPass(cmd);
    }
    VkBufferImageCopy back = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &back);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    for (int p = 0; p < pixels; ++p)
        for (int k = 0; k < 4; ++k) expected[p][k] = cleared;
    const uint32_t first_three[3] = {0, 1, 2}, last_three[3] = {4, 5, 6};
    expect_draw(0, 0, 3, NULL, 5, 2, 7);
    expect_draw(1, 0, 3, first_three, 9, 2, 3);
    for (uint32_t d = 0; d < 3; ++d) expect_draw(2, d, 3, NULL, (int32_t)(2 + d), 1, 10 + d);
    for (uint32_t d = 0; d < 2; ++d) expect_draw(3, d, 3, first_three, (int32_t)(20 + d), 2, 4 + d);
    expect_draw(4, 0, 3, last_three, -4, 1, 1);
    if (multi) {
        for (uint32_t d = 0; d < 4; ++d)
            if (plain_entries[d][1]) expect_draw(5, d, plain_entries[d][1], NULL, (int32_t)plain_entries[d][0], 2, 3);
        for (uint32_t d = 0; d < 3; ++d) expect_draw(6, d, 3, &index_values[offset_entries[d].firstIndex], vertex_offset, 1, 5);
        for (uint32_t d = 0; d < 3; ++d)
            expect_draw(7, d, 3, &index_values[secondary_entries[d][0]], secondary_entries[d][2], 2, 0);
    }
    int wrong = 0;
    const uint32_t *got = (const uint32_t *)readback.mapped;
    for (int p = 0; p < pixels; ++p)
        if (memcmp(got + 4 * p, expected[p], 16)) {
            if (wrong++ < 12)
                fprintf(stderr, "pixel %d: got %d %u %u %08x, expected %d %u %u %08x\n", p, (int)got[4 * p], got[4 * p + 1],
                    got[4 * p + 2], got[4 * p + 3], (int)expected[p][0], expected[p][1], expected[p][2], expected[p][3]);
        }

    vkDestroyCommandPool(dev, pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyRenderPass(dev, load_pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, target, NULL);
    vkFreeMemory(dev, target_memory, NULL);
    Buffer buffers[3] = {commands, indices, readback};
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
    if (wrong) { fprintf(stderr, "%d pixels wrong\n", wrong); return 1; }
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    printf("draw parameters: base vertex, base instance and draw index of direct, indexed and indirect draws%s check out on %s\n",
        multi ? " and multi-draws (a secondary's too)" : "", props.deviceName);
    return 0;
}
