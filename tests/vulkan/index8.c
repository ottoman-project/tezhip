// 8-bit index buffers (VK_KHR_index_type_uint8, indexTypeUint8) on a Vulkan driver, every texel
// checked: a 64x64 RGBA8 target of 8x8-pixel cells, each with four corners in the vertex buffer
// (index8.vert: cell c's at vertices 4c to 4c + 3, in a color of its own), cleared black, then
// drawn with 8-bit indices, which Metal draws do not take (Tezhip widens them to 16 bits before the
// pass). Cells filled:
//  - 2: a list's six indices of cell 0's corners at byte offset 3 of the buffer, after two others
//    (firstIndex 2), with vertexOffset 8;
//  - 3 and 5: one strip through 0xFF with primitive restart on (cell 4, between them, stays clear);
//  - 63: a strip with restart off through index 255 (0xFF), cell 63's last corner;
//  - 10: an indirect draw; 12: the first of two counted indirect draws, the count saying one (13
//    stays clear);
//  - 31: a draw after one whose scissor is empty (cell 30 stays clear), with indices of its own, so
//    a skipped draw's widened indices go to no other draw;
//  - 20: a draw recorded in a secondary command buffer, in a second pass.
// Every other cell keeps the clear.
//
// usage: vulkan_index8 INDEX8.vert.spv INDEX8.frag.spv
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

enum { side = 64, cells = 64, cell_side = 8 };

static void cell_color(int c, float out[4]) {
    out[0] = (float)(c % 8 + 1) / 8.0f;
    out[1] = (float)(c / 8 + 1) / 8.0f;
    out[2] = (float)((c * 5) % 7) / 6.0f;
    out[3] = 1.0f;
}

static VkBuffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage, VkDeviceMemory *memory, void **mapped) {
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    VkBuffer buffer;
    CHECK(vkCreateBuffer(dev, &info, NULL, &buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, buffer, &req);
    *memory = bind(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, buffer, *memory, 0));
    CHECK(vkMapMemory(dev, *memory, 0, VK_WHOLE_SIZE, 0, mapped));
    return buffer;
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    const int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[2];
    uint32_t enabled_count = 0;
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    // Vulkan 1.2, for its counted indirect draws.
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip index8",
        .apiVersion = VK_API_VERSION_1_2};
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
    const char *names[2] = {NULL, "VK_KHR_portability_subset"};
    if (has_extension(device_extensions, device_count, "VK_KHR_index_type_uint8")) names[0] = "VK_KHR_index_type_uint8";
    else if (has_extension(device_extensions, device_count, "VK_EXT_index_type_uint8")) names[0] = "VK_EXT_index_type_uint8";
    const int needs_subset = has_extension(device_extensions, device_count, names[1]);
    free(device_extensions);
    if (!names[0]) { fprintf(stderr, "no VK_KHR_index_type_uint8\n"); return 1; }
    VkPhysicalDeviceIndexTypeUint8Features index8 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES};
    VkPhysicalDeviceVulkan12Features v12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &index8};
    VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &v12};
    vkGetPhysicalDeviceFeatures2(adapter, &query);
    if (!index8.indexTypeUint8 || !v12.drawIndirectCount) { fprintf(stderr, "indexTypeUint8 or drawIndirectCount is not reported\n"); return 1; }
    VkPhysicalDeviceIndexTypeUint8Features enable_index8 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES,
        .indexTypeUint8 = VK_TRUE};
    VkPhysicalDeviceVulkan12Features enable12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .pNext = &enable_index8,
        .drawIndirectCount = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &enable12, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = needs_subset ? 2 : 1, .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // Each cell's corners: top left, top right, bottom left, bottom right, in its color.
    float vertex_data[cells * 4][6];
    for (int c = 0; c < cells; ++c)
        for (int k = 0; k < 4; ++k) {
            const int x = (c % 8) * cell_side + (k & 1) * cell_side, y = (c / 8) * cell_side + (k >> 1) * cell_side;
            vertex_data[4 * c + k][0] = (float)x / side * 2.0f - 1.0f;
            vertex_data[4 * c + k][1] = (float)y / side * 2.0f - 1.0f;
            cell_color(c, &vertex_data[4 * c + k][2]);
        }
    VkDeviceMemory vertex_memory, index_memory, indirect_memory;
    void *vertex_map, *index_map, *indirect_map;
    VkBuffer vertices = make_buffer(sizeof vertex_data, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vertex_memory, &vertex_map);
    memcpy(vertex_map, vertex_data, sizeof vertex_data);
    // The index buffer, by byte offset: 3 the list (two indices of padding first), 32 the restarted
    // strip, 48 the strip through vertex 255, 64 the indirect draws' (cell 0's quad), 80 and 96 the
    // scissored and following draws'.
    uint8_t indices[128];
    memset(indices, 0xEE, sizeof indices);
    const uint8_t quad[6] = {0, 1, 2, 2, 1, 3};
    memcpy(indices + 3 + 2, quad, 6);
    const uint8_t strip[9] = {12, 13, 14, 15, 0xFF, 20, 21, 22, 23};
    memcpy(indices + 32, strip, sizeof strip);
    const uint8_t last[4] = {252, 253, 254, 255};
    memcpy(indices + 48, last, sizeof last);
    memcpy(indices + 64, quad, 6);
    const uint8_t cell30[6] = {120, 121, 122, 122, 121, 123}, cell31[6] = {124, 125, 126, 126, 125, 127};
    memcpy(indices + 80, cell30, 6);
    memcpy(indices + 96, cell31, 6);
    VkBuffer index_buffer = make_buffer(sizeof indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, &index_memory, &index_map);
    memcpy(index_map, indices, sizeof indices);
    // Indirect commands (the binding at byte 64): cell 10's at 0, then cells 12's and 13's counted, and
    // the count (1) at 64.
    VkDrawIndexedIndirectCommand commands[3] = {{6, 1, 0, 40, 0}, {6, 1, 0, 48, 0}, {6, 1, 0, 52, 0}};
    VkBuffer indirect = make_buffer(128, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, &indirect_memory, &indirect_map);
    memcpy(indirect_map, commands, sizeof commands);
    ((uint32_t *)indirect_map)[16] = 1;

    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements image_req;
    vkGetImageMemoryRequirements(dev, image, &image_req);
    VkDeviceMemory image_memory = bind(image_req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    CHECK(vkBindImageMemory(dev, image, image_memory, 0));
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &view));
    // Two passes: the first clears, the second loads and leaves the image a transfer source.
    VkRenderPass passes[2];
    for (int k = 0; k < 2; ++k) {
        VkAttachmentDescription attachment = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = k == 0 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = k == 0 ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .finalLayout = k == 0 ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
        VkAttachmentReference reference = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
            .pColorAttachments = &reference};
        VkSubpassDependency dependencies[2] = {
            {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
             .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
             .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT},
            {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
             .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
             .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT}};
        VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
            .pAttachments = &attachment, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 2, .pDependencies = dependencies};
        CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &passes[k]));
    }
    VkFramebuffer framebuffer;
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = passes[0],
        .attachmentCount = 1, .pAttachments = &view, .width = side, .height = side, .layers = 1};
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));
    VkShaderModule vertex = shader(argv[1]), fragment = shader(argv[2]);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"}};
    VkVertexInputBindingDescription binding = {0, sizeof vertex_data[0], VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attributes[2] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 8}};
    VkPipelineVertexInputStateCreateInfo vertex_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding, .vertexAttributeDescriptionCount = 2,
        .pVertexAttributeDescriptions = attributes};
    VkViewport whole = {0, 0, side, side, 0, 1};
    VkPipelineViewportStateCreateInfo viewport = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
        .pViewports = &whole, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo multisample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blending = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkDynamicState dynamic_scissor = VK_DYNAMIC_STATE_SCISSOR;
    VkPipelineDynamicStateCreateInfo dynamic = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 1,
        .pDynamicStates = &dynamic_scissor};
    // Pipelines: a list, a strip restarting at 0xFF, a strip that does not.
    VkPipeline pipelines[3];
    for (int k = 0; k < 3; ++k) {
        VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology = k == 0 ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
            .primitiveRestartEnable = k == 1 ? VK_TRUE : VK_FALSE};
        VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
            .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport,
            .pRasterizationState = &raster, .pMultisampleState = &multisample, .pColorBlendState = &blending,
            .pDynamicState = &dynamic, .layout = layout, .renderPass = passes[0]};
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipelines[k]));
    }

    VkDeviceMemory readback_memory;
    void *readback_map;
    VkBuffer readback = make_buffer(side * side * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &readback_memory, &readback_map);
    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command, secondary;
    CHECK(vkAllocateCommandBuffers(dev, &command_alloc, &command));
    command_alloc.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
    CHECK(vkAllocateCommandBuffers(dev, &command_alloc, &secondary));
    const VkRect2D all = {{0, 0}, {side, side}}, none = {{0, 0}, {0, 0}};
    const VkDeviceSize zero = 0;
    // The secondary: cell 20 through the list's indices at byte 64, with vertexOffset 80.
    VkCommandBufferInheritanceInfo inheritance = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, .renderPass = passes[1],
        .framebuffer = framebuffer};
    VkCommandBufferBeginInfo secondary_begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT,
        .pInheritanceInfo = &inheritance};
    CHECK(vkBeginCommandBuffer(secondary, &secondary_begin));
    vkCmdBindPipeline(secondary, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[0]);
    vkCmdSetScissor(secondary, 0, 1, &all);
    vkCmdBindVertexBuffers(secondary, 0, 1, &vertices, &zero);
    vkCmdBindIndexBuffer(secondary, index_buffer, 64, VK_INDEX_TYPE_UINT8);
    vkCmdDrawIndexed(secondary, 6, 1, 0, 80, 0);
    CHECK(vkEndCommandBuffer(secondary));

    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(command, &begin));
    VkClearValue clear = {.color = {{0, 0, 0, 0}}};
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = passes[0],
        .framebuffer = framebuffer, .renderArea = all, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindVertexBuffers(command, 0, 1, &vertices, &zero);
    vkCmdSetScissor(command, 0, 1, &all);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[0]);
    // Cell 2: firstIndex 2 at byte offset 3, vertexOffset 8.
    vkCmdBindIndexBuffer(command, index_buffer, 3, VK_INDEX_TYPE_UINT8);
    vkCmdDrawIndexed(command, 6, 1, 2, 8, 0);
    // Cells 10 and 12 (13 counted out).
    vkCmdBindIndexBuffer(command, index_buffer, 64, VK_INDEX_TYPE_UINT8);
    vkCmdDrawIndexedIndirect(command, indirect, 0, 1, sizeof commands[0]);
    vkCmdDrawIndexedIndirectCount(command, indirect, sizeof commands[0], indirect, 64, 2, sizeof commands[0]);
    // Cell 30 scissored away, then cell 31.
    vkCmdBindIndexBuffer(command, index_buffer, 80, VK_INDEX_TYPE_UINT8);
    vkCmdSetScissor(command, 0, 1, &none);
    vkCmdDrawIndexed(command, 6, 1, 0, 0, 0);
    vkCmdSetScissor(command, 0, 1, &all);
    vkCmdBindIndexBuffer(command, index_buffer, 96, VK_INDEX_TYPE_UINT8);
    vkCmdDrawIndexed(command, 6, 1, 0, 0, 0);
    // Cells 3 and 5 restarted at 0xFF; cell 63 through vertex 255.
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[1]);
    vkCmdBindIndexBuffer(command, index_buffer, 32, VK_INDEX_TYPE_UINT8);
    vkCmdDrawIndexed(command, 9, 1, 0, 0, 0);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[2]);
    vkCmdBindIndexBuffer(command, index_buffer, 48, VK_INDEX_TYPE_UINT8);
    vkCmdDrawIndexed(command, 4, 1, 0, 0, 0);
    vkCmdEndRenderPass(command);
    // Cell 20 from the secondary, in a pass that loads.
    pass_begin.renderPass = passes[1];
    pass_begin.clearValueCount = 0;
    vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
    vkCmdExecuteCommands(command, 1, &secondary);
    vkCmdEndRenderPass(command);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &region);
    VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    const int filled[] = {2, 3, 5, 63, 10, 12, 31, 20};
    const uint8_t *texels = readback_map;
    for (int c = 0; c < cells; ++c) {
        int lit = 0;
        for (size_t k = 0; k < sizeof filled / sizeof *filled; ++k) lit |= filled[k] == c;
        float color[4];
        cell_color(c, color);
        int wrong = 0;
        for (int y = (c / 8) * cell_side; y < (c / 8 + 1) * cell_side; ++y)
            for (int x = (c % 8) * cell_side; x < (c % 8 + 1) * cell_side; ++x) {
                const uint8_t *t = texels + 4 * (y * side + x);
                for (int k = 0; k < 4; ++k) {
                    const int want = lit ? (int)(color[k] * 255.0f + 0.5f) : 0;
                    if (abs(t[k] - want) > 1) wrong = 1;
                }
            }
        if (wrong) {
            const uint8_t *t = texels + 4 * (((c / 8) * cell_side + 4) * side + (c % 8) * cell_side + 4);
            fprintf(stderr, "cell %d %s: center %u %u %u %u\n", c, lit ? "not drawn as its color" : "not clear", t[0], t[1], t[2], t[3]);
            failures++;
        }
    }
    vkDestroyCommandPool(dev, command_pool, NULL);
    for (int k = 0; k < 3; ++k) vkDestroyPipeline(dev, pipelines[k], NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    for (int k = 0; k < 2; ++k) vkDestroyRenderPass(dev, passes[k], NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, image, NULL);
    vkFreeMemory(dev, image_memory, NULL);
    VkBuffer buffers[4] = {vertices, index_buffer, indirect, readback};
    VkDeviceMemory memories[4] = {vertex_memory, index_memory, indirect_memory, readback_memory};
    for (int k = 0; k < 4; ++k) { vkDestroyBuffer(dev, buffers[k], NULL); vkFreeMemory(dev, memories[k], NULL); }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) return 1;
    printf("index8: 8-bit indices drew lists, restarted and unrestarted strips, indirect, counted, after a skipped draw and from a "
        "secondary, on %s\n", props.deviceName);
    return 0;
}
