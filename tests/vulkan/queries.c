// Occlusion queries on a Vulkan driver (tests/vulkan/quad.vert, quad.frag), every result
// checked. A 64x64 pass with a depth attachment draws, each in its own query of an 8-query
// pool: (0, precise) a 32x32 quad at depth 0.25, 1,024 samples; (1, precise) the same quad
// behind it, none; (2, precise) a 32x32 quad at depth 0.4 whose top-left quarter the first
// hides, 768; (3, not precise) a visible quad, any nonzero count. Query 4 is reset and never
// used. The results are copied into a buffer as 64-bit values with availability (query 4's
// result left as it was, its availability 0) and as 32-bit values, and read on the host with
// VK_QUERY_RESULT_WAIT_BIT, and without it, which reports query 4 not ready. A second
// submission resets queries 0 and 5 and runs two passes, one query each (Metal's visibility
// results of separate passes): query 0 counts a full-screen quad, 4,096, and an attachment
// clear inside it, which no query counts; query 5 the 32x32 quad, 1,024. Then queries 5 and 6
// are reset from the host when the device offers VK_EXT_host_query_reset (query 5 then reads
// not ready), else by the third command buffer, where query 6 begins outside passes and
// counts two passes: the 32x32 quad, then it and the quad at depth 0.4, 1,024 + 1,792.
//
// usage: vulkan_queries QUAD.vert.spv QUAD.frag.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 64 };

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
typedef struct { VkImage image; VkDeviceMemory memory; VkImageView view; } Image;
// A linear image lives in host-visible, coherent memory.
static Image make_tiled_image(VkFormat format, uint32_t width, uint32_t height, VkImageUsageFlags usage, VkImageTiling tiling) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {width, height, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = tiling, .usage = usage};
    Image result;
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    result.memory = bind(req, tiling == VK_IMAGE_TILING_LINEAR ?
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : 0);
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = result.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    CHECK(vkCreateImageView(dev, &view, NULL, &result.view));
    return result;
}
static Image make_image(VkFormat format, uint32_t width, uint32_t height, VkImageUsageFlags usage) {
    return make_tiled_image(format, width, height, usage, VK_IMAGE_TILING_OPTIMAL);
}
static void drop_image(Image image) {
    vkDestroyImageView(dev, image.view, NULL);
    vkDestroyImage(dev, image.image, NULL);
    vkFreeMemory(dev, image.memory, NULL);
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
static void memory_barrier(VkCommandBuffer command, VkAccessFlags src_access, VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
                           VkPipelineStageFlags dst_stage) {
    VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = src_access, .dstAccessMask = dst_access};
    vkCmdPipelineBarrier(command, src_stage, dst_stage, 0, 1, &barrier, 0, NULL, 0, NULL);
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip queries",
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
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *device_names[2];
    uint32_t device_enabled = 0;
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset"))
        device_names[device_enabled++] = "VK_KHR_portability_subset";
    int host_reset = has_extension(device_extensions, device_count, VK_EXT_HOST_QUERY_RESET_EXTENSION_NAME);
    if (host_reset)
        device_names[device_enabled++] = VK_EXT_HOST_QUERY_RESET_EXTENSION_NAME;
    free(device_extensions);
    VkPhysicalDeviceHostQueryResetFeatures reset_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES,
        .hostQueryReset = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    if (!supported.occlusionQueryPrecise) { fprintf(stderr, "needs occlusionQueryPrecise\n"); return 1; }
    VkPhysicalDeviceFeatures features = {.occlusionQueryPrecise = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = host_reset ? &reset_features : NULL,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues, .enabledExtensionCount = device_enabled,
        .ppEnabledExtensionNames = device_names, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    PFN_vkResetQueryPoolEXT reset_pool = host_reset ? (PFN_vkResetQueryPoolEXT)vkGetDeviceProcAddr(dev, "vkResetQueryPoolEXT") : NULL;
    if (host_reset && !reset_pool) { fprintf(stderr, "no vkResetQueryPoolEXT\n"); return 1; }
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);



    typedef struct { float rect[4]; float color[4]; float depth; } Push;
    Image target = make_image(VK_FORMAT_R8G8B8A8_UNORM, side, side, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    VkImageCreateInfo depth_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_D32_SFLOAT, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT};
    VkImage depth_image;
    CHECK(vkCreateImage(dev, &depth_info, NULL, &depth_image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, depth_image, &req);
    VkDeviceMemory depth_memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, depth_image, depth_memory, 0));
    VkImageViewCreateInfo depth_view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = depth_image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_D32_SFLOAT, .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
    VkImageView depth_view;
    CHECK(vkCreateImageView(dev, &depth_view_info, NULL, &depth_view));
    // Copies: five queries at 16 bytes (64-bit result and availability), then three 32-bit results.
    enum { wide_at = 0, narrow_at = 80, total = 96 };
    Buffer results = make_buffer(total, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    memset(results.mapped, 0xab, total);

    VkQueryPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_OCCLUSION,
        .queryCount = 8};
    VkQueryPool queries;
    CHECK(vkCreateQueryPool(dev, &pool_info, NULL, &queries));

    VkAttachmentDescription attachments[2] = {
        {0, VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
         VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        {0, VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
         VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
         VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_ref = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref, .pDepthStencilAttachment = &depth_ref};
    VkSubpassDependency dependency = {VK_SUBPASS_EXTERNAL, 0,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT, 0};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2,
        .pAttachments = attachments, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &dependency};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
    VkImageView views[2] = {target.view, depth_view};
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
        .attachmentCount = 2, .pAttachments = views, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));
    const VkShaderStageFlags pushed = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    VkPushConstantRange range = {pushed, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &range};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));
    VkShaderModule vertex = shader(argv[1]), fragment = shader(argv[2]);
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
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo multisample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineDepthStencilStateCreateInfo depth_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blend_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pDepthStencilState = &depth_state,
        .pColorBlendState = &blend_state, .layout = layout, .renderPass = pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 3};
    VkCommandBuffer commands[3];
    CHECK(vkAllocateCommandBuffers(dev, &command_info, commands));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VkClearValue clears[2] = {{.color = {{0, 0, 0, 1}}}, {.depthStencil = {1, 0}}};
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
        .framebuffer = framebuffer, .renderArea = whole, .clearValueCount = 2, .pClearValues = clears};
    const Push quads[4] = {{{-1, -1, 0, 0}, {1, 0, 0, 1}, 0.25f}, {{-1, -1, 0, 0}, {0, 1, 0, 1}, 0.5f},
        {{-0.5f, -0.5f, 0.5f, 0.5f}, {0, 0, 1, 1}, 0.4f}, {{0.5f, 0.5f, 1, 1}, {1, 1, 1, 1}, 0.25f}};
    VkCommandBuffer command = commands[0];
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdResetQueryPool(command, queries, 0, 8);
    vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    for (uint32_t q = 0; q < 4; ++q) {
        vkCmdBeginQuery(command, queries, q, q < 3 ? VK_QUERY_CONTROL_PRECISE_BIT : 0);
        vkCmdPushConstants(command, layout, pushed, 0, sizeof(Push), &quads[q]);
        vkCmdDraw(command, 6, 1, 0, 0);
        vkCmdEndQuery(command, queries, q);
    }
    vkCmdEndRenderPass(command);
    // The copy that waits comes first: the other, over query 4 that never ends, then finds the rest available.
    vkCmdCopyQueryPoolResults(command, queries, 0, 4, results.buffer, narrow_at, 4, VK_QUERY_RESULT_WAIT_BIT);
    vkCmdCopyQueryPoolResults(command, queries, 0, 5, results.buffer, wide_at, 16,
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    memory_barrier(command, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_HOST_BIT);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    // The copies.
    const uint64_t counts[3] = {1024, 0, 768};
    uint64_t wide[10];
    memcpy(wide, results.mapped + wide_at, sizeof wide);
    for (int q = 0; q < 3; ++q)
        if (wide[2 * q] != counts[q] || wide[2 * q + 1] == 0) {
            fprintf(stderr, "copied query %d: %llu (available %llu), expected %llu\n", q, (unsigned long long)wide[2 * q],
                (unsigned long long)wide[2 * q + 1], (unsigned long long)counts[q]);
            ++failures;
        }
    if (wide[6] == 0 || wide[7] == 0) { fprintf(stderr, "copied query 3: %llu (available %llu), expected nonzero\n",
        (unsigned long long)wide[6], (unsigned long long)wide[7]); ++failures; }
    if (wide[8] != 0xababababababababull || wide[9] != 0) { fprintf(stderr, "copied query 4: %llx (available %llu), expected untouched and 0\n",
        (unsigned long long)wide[8], (unsigned long long)wide[9]); ++failures; }
    uint32_t narrow[3];
    memcpy(narrow, results.mapped + narrow_at, sizeof narrow);
    for (int q = 0; q < 3; ++q)
        if (narrow[q] != (uint32_t)counts[q]) { fprintf(stderr, "copied 32-bit query %d: %u, expected %u\n", q, narrow[q], (uint32_t)counts[q]); ++failures; }
    // The host's reads: waiting, then without waiting over query 4.
    uint64_t read[4];
    VkResult status = vkGetQueryPoolResults(dev, queries, 0, 4, sizeof read, read, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    if (status != VK_SUCCESS || read[0] != 1024 || read[1] != 0 || read[2] != 768 || read[3] == 0) {
        fprintf(stderr, "read with wait: %d, %llu %llu %llu %llu\n", status, (unsigned long long)read[0], (unsigned long long)read[1],
            (unsigned long long)read[2], (unsigned long long)read[3]);
        ++failures;
    }
    uint32_t pairs[4] = {7, 7, 7, 7};
    status = vkGetQueryPoolResults(dev, queries, 2, 3 - 1, sizeof pairs, pairs, 8, VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (status != VK_SUCCESS || pairs[0] != 768 || pairs[1] == 0 || pairs[3] == 0) {
        fprintf(stderr, "read queries 2 and 3: %d, %u (%u), %u (%u)\n", status, pairs[0], pairs[1], pairs[2], pairs[3]);
        ++failures;
    }
    uint32_t unused[2] = {7, 7};
    status = vkGetQueryPoolResults(dev, queries, 4, 1, sizeof unused, unused, 8, VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (status != VK_NOT_READY || unused[1] != 0) {
        fprintf(stderr, "read query 4: %d, availability %u, expected not ready and 0\n", status, unused[1]);
        ++failures;
    }

    // Reuse: queries 0 and 5 reset, then a pass for each.
    command = commands[1];
    CHECK(vkResetFences(dev, 1, &fence));
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdResetQueryPool(command, queries, 0, 1);
    vkCmdResetQueryPool(command, queries, 5, 1);
    const Push full = {{-1, -1, 1, 1}, {1, 1, 1, 1}, 0.5f};
    const uint32_t reused[2] = {0, 5};
    const Push *drawn[2] = {&full, &quads[0]};
    for (int k = 0; k < 2; ++k) {
        vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBeginQuery(command, queries, reused[k], VK_QUERY_CONTROL_PRECISE_BIT);
        vkCmdPushConstants(command, layout, pushed, 0, sizeof(Push), drawn[k]);
        vkCmdDraw(command, 6, 1, 0, 0);
        if (k == 0) {
            VkClearAttachment clear = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = 0, .clearValue = {.color = {{0, 0, 0, 1}}}};
            VkClearRect rect = {{{0, 0}, {8, 8}}, 0, 1};
            vkCmdClearAttachments(command, 1, &clear, 1, &rect);
        }
        vkCmdEndQuery(command, queries, reused[k]);
        vkCmdEndRenderPass(command);
    }
    CHECK(vkEndCommandBuffer(command));
    submit.pCommandBuffers = &command;
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    // (A query's old result may still be read until its reset has run.)
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));
    uint64_t again[6] = {0};
    // One at a time: a wait over query 4, which nothing ends, never returns on NVIDIA's driver.
    for (uint32_t q = 0; q < 6 && status == VK_NOT_READY; q += 5) {
        const VkResult read_one = vkGetQueryPoolResults(dev, queries, q, 1, sizeof again[q], &again[q], 8, VK_QUERY_RESULT_64_BIT |
            VK_QUERY_RESULT_WAIT_BIT);
        if (read_one != VK_SUCCESS) status = read_one;
    }
    if (again[0] != 4096 || again[5] != 1024) {
        fprintf(stderr, "reused queries 0 and 5: %d, %llu and %llu, expected 4096 and 1024\n", status, (unsigned long long)again[0],
            (unsigned long long)again[5]);
        ++failures;
    }

    // Query 6 begun outside passes, counting two.
    command = commands[2];
    if (reset_pool) {
        reset_pool(dev, queries, 5, 2);
        uint64_t reset[2] = {7, 7};
        status = vkGetQueryPoolResults(dev, queries, 5, 1, sizeof reset, reset, 16, VK_QUERY_RESULT_64_BIT |
            VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (status != VK_NOT_READY || reset[1] != 0) {
            fprintf(stderr, "query 5 reset from the host: %d, availability %llu, expected not ready and 0\n", status,
                (unsigned long long)reset[1]);
            ++failures;
        }
    }
    CHECK(vkResetFences(dev, 1, &fence));
    CHECK(vkBeginCommandBuffer(command, &begin));
    if (!reset_pool)
        vkCmdResetQueryPool(command, queries, 6, 1);
    vkCmdBeginQuery(command, queries, 6, VK_QUERY_CONTROL_PRECISE_BIT);
    for (int k = 0; k < 2; ++k) {
        vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        for (int q = 0; q <= k; ++q) {
            vkCmdPushConstants(command, layout, pushed, 0, sizeof(Push), &quads[2 * q]);
            vkCmdDraw(command, 6, 1, 0, 0);
        }
        vkCmdEndRenderPass(command);
    }
    vkCmdEndQuery(command, queries, 6);
    CHECK(vkEndCommandBuffer(command));
    submit.pCommandBuffers = &command;
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    uint64_t spanning[2] = {0};
    status = vkGetQueryPoolResults(dev, queries, 6, 1, sizeof spanning, spanning, 16, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT |
        VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (status != VK_SUCCESS || spanning[0] != 2816 || spanning[1] != 1) {
        fprintf(stderr, "query 6 over two passes: %d, %llu (available %llu), expected 2816\n", status, (unsigned long long)spanning[0],
            (unsigned long long)spanning[1]);
        ++failures;
    }
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyQueryPool(dev, queries, NULL);
    vkDestroyImageView(dev, depth_view, NULL);
    vkDestroyImage(dev, depth_image, NULL);
    vkFreeMemory(dev, depth_memory, NULL);
    drop_image(target);
    vkDestroyBuffer(dev, results.buffer, NULL);
    vkFreeMemory(dev, results.memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("queries: every count, copy and read matches\n");
    return 0;
}
