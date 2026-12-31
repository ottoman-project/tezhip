// Secondary command buffers on a Vulkan driver, every result checked:
//  - outside passes, a secondary updates 16 bytes of a buffer and fills the next 16;
//  - inside a pass begun for secondary command buffers, one secondary (inheriting only the
//    render pass) draws a red quad over the left half at depth 0.5, and another (inheriting
//    the framebuffer too) draws green over everything at depth 0.75, which the depth test
//    keeps to the right half, then clears a blue square in its corner;
//  - a second primary executes the first secondary again, in a pass cleared to white.
// The primaries go in one submission; both images and the buffer are read back.
//
// usage: vulkan_secondary MSAA.vert.spv MSAA.frag.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 32, square = 8 };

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
static Image make_image(VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    Image result;
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    result.memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = result.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {aspect, 0, 1, 0, 1}};
    CHECK(vkCreateImageView(dev, &view, NULL, &result.view));
    return result;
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

// The push constants of tests/vulkan/msaa.vert: color, three corners in clip space, depth.
typedef struct { float color[4]; float corners[6]; float depth; } Triangle;

static int failures;
static void expect(const char *what, int x, int y, const uint8_t *got, const uint8_t want[4]) {
    if (!memcmp(got, want, 4)) return;
    if (failures++ < 12)
        fprintf(stderr, "%s at (%d, %d): (%u, %u, %u, %u), expected (%u, %u, %u, %u)\n", what, x, y, got[0], got[1], got[2], got[3],
            want[0], want[1], want[2], want[3]);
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip secondary",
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

    const VkFormat rgba = VK_FORMAT_R8G8B8A8_UNORM, depth_format = VK_FORMAT_D32_SFLOAT;
    Image colors[2], depths[2];
    for (int k = 0; k < 2; ++k) {
        colors[k] = make_image(rgba, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        depths[k] = make_image(depth_format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    }
    VkAttachmentDescription attachments[2] = {
        {0, rgba, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        {0, depth_format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
         VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
         VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_ref = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref, .pDepthStencilAttachment = &depth_ref};
    VkSubpassDependency after = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2,
        .pAttachments = attachments, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &after};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
    VkFramebuffer framebuffers[2];
    for (int k = 0; k < 2; ++k) {
        VkImageView views[2] = {colors[k].view, depths[k].view};
        VkFramebufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 2,
            .pAttachments = views, .width = side, .height = side, .layers = 1};
        CHECK(vkCreateFramebuffer(dev, &info, NULL, &framebuffers[k]));
    }

    VkShaderModule vertex = shader(argv[1]), fragment = shader(argv[2]);
    VkPushConstantRange push = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Triangle)};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex,
         .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment,
         .pName = "main"}};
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
    VkDynamicState dynamic[1] = {VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 1, .pDynamicStates = dynamic};
    VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pDepthStencilState = &depth_state,
        .pColorBlendState = &blend_state, .pDynamicState = &dynamic_state, .layout = layout, .renderPass = pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));

    // Readbacks: each image, then the buffer's 32 bytes.
    enum { image_bytes = side * side * 4, words_at = 2 * image_bytes, total = words_at + 32 };
    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = total,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer buffer;
    CHECK(vkCreateBuffer(dev, &buffer_info, NULL, &buffer));
    VkMemoryRequirements buffer_req;
    vkGetBufferMemoryRequirements(dev, buffer, &buffer_req);
    VkDeviceMemory buffer_memory = bind(buffer_req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, buffer, buffer_memory, 0));
    uint8_t *mapped;
    CHECK(vkMapMemory(dev, buffer_memory, 0, VK_WHOLE_SIZE, 0, (void **)&mapped));
    memset(mapped, 0, total);

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo secondary_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_SECONDARY, .commandBufferCount = 3};
    VkCommandBuffer secondaries[3];
    CHECK(vkAllocateCommandBuffers(dev, &secondary_info, secondaries));
    VkCommandBufferAllocateInfo primary_info = secondary_info;
    primary_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    primary_info.commandBufferCount = 2;
    VkCommandBuffer primaries[2];
    CHECK(vkAllocateCommandBuffers(dev, &primary_info, primaries));
    const VkShaderStageFlags pushed = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    // Secondary 0, inheriting the render pass alone: red over the left half, at depth 0.5.
    VkCommandBufferInheritanceInfo inherit = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, .renderPass = pass,
        .subpass = 0};
    VkCommandBufferBeginInfo continue_begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT | VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT,
        .pInheritanceInfo = &inherit};
    CHECK(vkBeginCommandBuffer(secondaries[0], &continue_begin));
    vkCmdBindPipeline(secondaries[0], VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdSetScissor(secondaries[0], 0, 1, &whole);
    Triangle left[2] = {{{1, 0, 0, 1}, {-1, -1, 0, -1, -1, 1}, 0.5f}, {{1, 0, 0, 1}, {0, -1, 0, 1, -1, 1}, 0.5f}};
    for (int k = 0; k < 2; ++k) {
        vkCmdPushConstants(secondaries[0], layout, pushed, 0, sizeof left[k], &left[k]);
        vkCmdDraw(secondaries[0], 3, 1, 0, 0);
    }
    CHECK(vkEndCommandBuffer(secondaries[0]));
    // Secondary 1, inheriting the first framebuffer too: green everywhere behind, then a
    // blue square cleared in the bottom right corner.
    inherit.framebuffer = framebuffers[0];
    CHECK(vkBeginCommandBuffer(secondaries[1], &continue_begin));
    vkCmdBindPipeline(secondaries[1], VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdSetScissor(secondaries[1], 0, 1, &whole);
    Triangle green = {{0, 1, 0, 1}, {-1, -1, 3, -1, -1, 3}, 0.75f};
    vkCmdPushConstants(secondaries[1], layout, pushed, 0, sizeof green, &green);
    vkCmdDraw(secondaries[1], 3, 1, 0, 0);
    VkClearAttachment blue = {VK_IMAGE_ASPECT_COLOR_BIT, 0, {.color = {{0, 0, 1, 1}}}};
    VkClearRect corner = {{{side - square, side - square}, {square, square}}, 0, 1};
    vkCmdClearAttachments(secondaries[1], 1, &blue, 1, &corner);
    CHECK(vkEndCommandBuffer(secondaries[1]));
    // Secondary 2, outside passes: 16 bytes updated, then 16 filled.
    VkCommandBufferBeginInfo plain_begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .pInheritanceInfo = &inherit};
    CHECK(vkBeginCommandBuffer(secondaries[2], &plain_begin));
    const uint32_t updated[4] = {0x11223344u, 0x55667788u, 0x99aabbccu, 0xddeeff00u};
    vkCmdUpdateBuffer(secondaries[2], buffer, words_at, sizeof updated, updated);
    vkCmdFillBuffer(secondaries[2], buffer, words_at + 16, 16, 0xdeadbeefu);
    CHECK(vkEndCommandBuffer(secondaries[2]));

    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VkClearValue clears[2][2] = {{{.color = {{0, 0, 0, 1}}}, {.depthStencil = {1, 0}}}, {{.color = {{1, 1, 1, 1}}}, {.depthStencil = {1, 0}}}};
    for (int k = 0; k < 2; ++k) {
        CHECK(vkBeginCommandBuffer(primaries[k], &begin));
        if (k == 0) vkCmdExecuteCommands(primaries[k], 1, &secondaries[2]);
        VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
            .framebuffer = framebuffers[k], .renderArea = whole, .clearValueCount = 2, .pClearValues = clears[k]};
        vkCmdBeginRenderPass(primaries[k], &pass_begin, VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS);
        vkCmdExecuteCommands(primaries[k], k == 0 ? 2 : 1, secondaries);
        vkCmdEndRenderPass(primaries[k]);
        VkBufferImageCopy copy = {.bufferOffset = (VkDeviceSize)k * image_bytes, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageExtent = {side, side, 1}};
        vkCmdCopyImageToBuffer(primaries[k], colors[k].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
        VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(primaries[k], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
        CHECK(vkEndCommandBuffer(primaries[k]));
    }
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 2, .pCommandBuffers = primaries};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    const uint8_t red[4] = {255, 0, 0, 255}, green_texel[4] = {0, 255, 0, 255}, blue_texel[4] = {0, 0, 255, 255},
        white[4] = {255, 255, 255, 255};
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        const int in_square = x >= side - square && y >= side - square;
        expect("first image", x, y, mapped + 4 * (y * side + x), in_square ? blue_texel : x < side / 2 ? red : green_texel);
        expect("second image", x, y, mapped + image_bytes + 4 * (y * side + x), x < side / 2 ? red : white);
    }
    uint32_t words[8];
    memcpy(words, mapped + words_at, sizeof words);
    for (int k = 0; k < 8; ++k) {
        const uint32_t want = k < 4 ? updated[k] : 0xdeadbeefu;
        if (words[k] != want) { fprintf(stderr, "buffer word %d: 0x%08x, expected 0x%08x\n", k, words[k], want); failures++; }
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyBuffer(dev, buffer, NULL);
    vkFreeMemory(dev, buffer_memory, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    for (int k = 0; k < 2; ++k) {
        vkDestroyFramebuffer(dev, framebuffers[k], NULL);
        Image both[2] = {colors[k], depths[k]};
        for (int j = 0; j < 2; ++j) {
            vkDestroyImageView(dev, both[j].view, NULL);
            vkDestroyImage(dev, both[j].image, NULL);
            vkFreeMemory(dev, both[j].memory, NULL);
        }
    }
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("secondary: every texel and word matches\n");
    return 0;
}
