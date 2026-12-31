// Several color attachments, and attachments at a level and layer of an image, on a Vulkan
// driver. One 32x32 render pass has four color slots and a depth attachment, named in a
// shuffled attachment order:
//  - slot 0: an RGBA8 image, cleared to blue, blending (source alpha, one minus source
//    alpha) the pushed color over its left half;
//  - slot 1: an RG32_UINT image, cleared to (1234, 5678), taking each fragment's pixel
//    coordinates as integers;
//  - slot 2: unused;
//  - slot 3: level 1, layer 2 of a 64x64 RGBA16F image of 2 levels and 3 layers, loaded
//    from vkCmdClearColorImage's (0.25, 0.5, 0.75, 1), taking half the color through a
//    red-and-green write mask;
//  - depth: layer 1 of a two-layer D32S8 image, cleared to 1, the quad writing 0.5.
// After the draw, vkCmdClearAttachments clears an 8x8 corner of slot 3 to white and of
// slot 1 to (42, 43). Every texel of every attachment is checked, and so are a level and
// a layer of each layered image that the pass must not touch.
//
// usage: vulkan_mrt QUAD.vert.spv MRT.frag.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 32, corner = 24 };
typedef struct { float rect[4]; float color[4]; float depth; } Push;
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
typedef struct { VkImage image; VkDeviceMemory memory; } Image;
static Image make_image(VkFormat format, uint32_t size, uint32_t levels, uint32_t layers, VkImageUsageFlags usage) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {size, size, 1}, .mipLevels = levels, .arrayLayers = layers, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    Image result;
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    result.memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    return result;
}
static VkImageView make_view(VkImage image, VkFormat format, VkImageAspectFlags aspect, uint32_t level, uint32_t layer) {
    VkImageViewCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format, .subresourceRange = {aspect, level, 1, layer, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &info, NULL, &view));
    return view;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip MRT",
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
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(adapter, &props);
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    if (props.limits.maxColorAttachments < 4 || !supported.independentBlend) {
        fprintf(stderr, "needs 4 color attachments and independent blending\n");
        return 1;
    }
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *subset = "VK_KHR_portability_subset";
    int needs_subset = has_extension(device_extensions, device_count, subset);
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures features = {.independentBlend = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    const VkImageUsageFlags color = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    Image blended = make_image(VK_FORMAT_R8G8B8A8_UNORM, side, 1, 1, color);
    Image pixels = make_image(VK_FORMAT_R32G32_UINT, side, 1, 1, color);
    Image layered = make_image(VK_FORMAT_R16G16B16A16_SFLOAT, side * 2, 2, 3, color | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    Image depth = make_image(VK_FORMAT_D32_SFLOAT_S8_UINT, side, 1, 2, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    VkImageView views[4] = {
        make_view(depth.image, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1),
        make_view(layered.image, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT, 1, 2),
        make_view(blended.image, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT, 0, 0),
        make_view(pixels.image, VK_FORMAT_R32G32_UINT, VK_IMAGE_ASPECT_COLOR_BIT, 0, 0)};

    // Attachments in the order depth, layered, blended, pixels; slots 0, 1 and 3 name the
    // last three.
    VkAttachmentDescription attachments[4] = {
        {.format = VK_FORMAT_D32_SFLOAT_S8_UINT, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
         .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        {.format = VK_FORMAT_R16G16B16A16_SFLOAT, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
         .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
         .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
         .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        {.format = VK_FORMAT_R32G32_UINT, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
         .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
         .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL}};
    VkAttachmentReference slots[4] = {{2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, {3, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        {VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED}, {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    VkAttachmentReference depth_ref = {0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 4,
        .pColorAttachments = slots, .pDepthStencilAttachment = &depth_ref};
    const VkPipelineStageFlags attachment_stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags attachment_access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkSubpassDependency dependencies[2] = {
        {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0, .srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | attachment_stages,
         .dstStageMask = attachment_stages, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = attachment_access},
        {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = attachment_stages,
         .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT, .srcAccessMask = attachment_access,
         .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT}};
    VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 4, .pAttachments = attachments,
        .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 2, .pDependencies = dependencies};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &rc, NULL, &pass));
    VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 4,
        .pAttachments = views, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &fc, NULL, &framebuffer));

    VkPushConstantRange range = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo plc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &range};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &plc, NULL, &layout));
    VkShaderModule vertex = shader(argv[1]), fragment = shader(argv[2]);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, side, side, 0, 1};
    VkRect2D scissor = {{0, 0}, {side, side}};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
        .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineDepthStencilStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS, .maxDepthBounds = 1};
    const VkColorComponentFlags all = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
        VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendAttachmentState blends[4] = {
        {.blendEnable = VK_TRUE, .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA, .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
         .colorBlendOp = VK_BLEND_OP_ADD, .srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
         .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, .alphaBlendOp = VK_BLEND_OP_ADD, .colorWriteMask = all},
        {.colorWriteMask = all}, {.colorWriteMask = all},
        {.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT}};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 4, .pAttachments = blends};
    VkGraphicsPipelineCreateInfo gc = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
        .pMultisampleState = &ms, .pDepthStencilState = &ds, .pColorBlendState = &cb, .layout = layout, .renderPass = pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gc, NULL, &pipeline));

    // The readback buffer: each attachment, then the layered images' untouched parts.
    enum {
        blended_at = 0, pixels_at = blended_at + side * side * 4, slot3_at = pixels_at + side * side * 8,
        layer1_at = slot3_at + side * side * 8, level0_at = layer1_at + side * side * 8,
        depth1_at = level0_at + 4 * side * side * 8, depth0_at = depth1_at + side * side * 4, total = depth0_at + side * side * 4
    };
    VkBufferCreateInfo bc = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = total, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer readback;
    CHECK(vkCreateBuffer(dev, &bc, NULL, &readback));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, readback, &req);
    VkDeviceMemory readback_memory = bind(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, readback, readback_memory, 0));
    uint8_t *mapped;
    CHECK(vkMapMemory(dev, readback_memory, 0, VK_WHOLE_SIZE, 0, (void **)&mapped));
    memset(mapped, 0xcd, total);

    VkCommandPoolCreateInfo cpc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &cpc, NULL, &command_pool));
    VkCommandBufferAllocateInfo cba = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &cba, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    // The layered images' subresources: the attached ones, and others the pass leaves.
    VkImageMemoryBarrier to_dst[2] = {
        {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
         .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = layered.image,
         .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 0, 3}},
        {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
         .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = depth.image,
         .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 2}}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 2, to_dst);
    VkClearColorValue loaded = {.float32 = {0.25f, 0.5f, 0.75f, 1}}, other_layer = {.float32 = {0.125f, 0.125f, 0.125f, 0.125f}},
        other_level = {.float32 = {0.375f, 0.375f, 0.375f, 0.375f}};
    VkImageSubresourceRange attached = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, 2, 1}, beside = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, 1, 1},
        above = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 2, 1};
    vkCmdClearColorImage(cmd, layered.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &loaded, 1, &attached);
    vkCmdClearColorImage(cmd, layered.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &other_layer, 1, &beside);
    vkCmdClearColorImage(cmd, layered.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &other_level, 1, &above);
    VkClearDepthStencilValue depth_layer0 = {0.25f, 5};
    VkImageSubresourceRange layer0 = {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1};
    vkCmdClearDepthStencilImage(cmd, depth.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &depth_layer0, 1, &layer0);

    VkClearValue clears[4];
    memset(clears, 0, sizeof clears);
    clears[0].depthStencil = (VkClearDepthStencilValue){1, 0};
    clears[2].color = (VkClearColorValue){.float32 = {0, 0, 1, 1}};
    clears[3].color = (VkClearColorValue){.uint32 = {1234, 5678, 0, 0}};
    VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {side, side}}, .clearValueCount = 4, .pClearValues = clears};
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    Push quad = {{-1, -1, 0, 1}, {1, 0.5f, 0.25f, 0.25f}, 0.5f};
    vkCmdPushConstants(cmd, layout, range.stageFlags, 0, sizeof quad, &quad);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    VkClearAttachment corner_clears[2] = {
        {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = 3, .clearValue = {.color = {.float32 = {1, 1, 1, 1}}}},
        {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = 1, .clearValue = {.color = {.uint32 = {42, 43, 0, 0}}}}};
    VkClearRect corner_rect = {{{corner, 0}, {side - corner, side - corner}}, 0, 1};
    vkCmdClearAttachments(cmd, 2, corner_clears, 1, &corner_rect);
    vkCmdEndRenderPass(cmd);

    // The subresources the pass did not use move to transfer sources too.
    VkImageMemoryBarrier rest[3];
    for (int i = 0; i < 3; ++i)
        rest[i] = (VkImageMemoryBarrier){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = layered.image};
    rest[0].subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 3};
    rest[1].subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, 0, 2};
    rest[2].image = depth.image;
    rest[2].subresourceRange = layer0;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 3, rest);
    VkBufferImageCopy copies[7] = {
        {.bufferOffset = blended_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}},
        {.bufferOffset = pixels_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}},
        {.bufferOffset = slot3_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 2, 1}, .imageExtent = {side, side, 1}},
        {.bufferOffset = layer1_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, 1}, .imageExtent = {side, side, 1}},
        {.bufferOffset = level0_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 1}, .imageExtent = {side * 2, side * 2, 1}},
        {.bufferOffset = depth1_at, .imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 1}, .imageExtent = {side, side, 1}},
        {.bufferOffset = depth0_at, .imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}}};
    vkCmdCopyImageToBuffer(cmd, blended.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &copies[0]);
    vkCmdCopyImageToBuffer(cmd, pixels.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &copies[1]);
    vkCmdCopyImageToBuffer(cmd, layered.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 3, &copies[2]);
    vkCmdCopyImageToBuffer(cmd, depth.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 2, &copies[5]);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fci, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10ull * 1000 * 1000 * 1000));

    // Left half (x < 16): the quad. The corner (x >= 24, y < 8): vkCmdClearAttachments.
    int wrong = 0;
#define EXPECT(cond, ...) do { if (!(cond) && wrong++ < 12) fprintf(stderr, __VA_ARGS__); } while (0)
    for (uint32_t y = 0; y < side; ++y) for (uint32_t x = 0; x < side; ++x) {
        const uint32_t t = y * side + x;
        const int left = x < side / 2, cornered = x >= corner && y < side - corner;
        // Blended: 0.25 of (1, 0.5, 0.25, 0.25) over 0.75 of blue (0, 0, 1, 1).
        const uint8_t want_blend[4] = {64, 32, 207, 207}, want_clear[4] = {0, 0, 255, 255};
        const uint8_t *b = mapped + blended_at + 4 * t, *want = left ? want_blend : want_clear;
        for (int c = 0; c < 4; ++c)
            EXPECT(abs(b[c] - want[c]) <= 1, "blended (%u,%u) channel %d: got %u, expected %u\n", x, y, c, b[c], want[c]);
        uint32_t p[2];
        memcpy(p, mapped + pixels_at + 8 * t, 8);
        const uint32_t px = left ? x : cornered ? 42 : 1234, py = left ? y : cornered ? 43 : 5678;
        EXPECT(p[0] == px && p[1] == py, "pixels (%u,%u): got (%u, %u), expected (%u, %u)\n", x, y, p[0], p[1], px, py);
        // Half floats: 0.125 0x3000, 0.25 0x3400, 0.375 0x3600, 0.5 0x3800, 0.75 0x3a00, 1 0x3c00.
        uint16_t h[4];
        memcpy(h, mapped + slot3_at + 8 * t, 8);
        uint16_t want_slot3[4] = {0x3400, 0x3800, 0x3a00, 0x3c00};
        if (left) want_slot3[0] = 0x3800, want_slot3[1] = 0x3400;
        if (cornered) want_slot3[0] = want_slot3[1] = want_slot3[2] = want_slot3[3] = 0x3c00;
        EXPECT(!memcmp(h, want_slot3, 8), "slot 3 (%u,%u): got %04x %04x %04x %04x, expected %04x %04x %04x %04x\n", x, y,
            h[0], h[1], h[2], h[3], want_slot3[0], want_slot3[1], want_slot3[2], want_slot3[3]);
        memcpy(h, mapped + layer1_at + 8 * t, 8);
        EXPECT(h[0] == 0x3000 && h[1] == 0x3000 && h[2] == 0x3000 && h[3] == 0x3000, "level 1 layer 1 (%u,%u) was changed\n", x, y);
        float d;
        memcpy(&d, mapped + depth1_at + 4 * t, 4);
        EXPECT(d == (left ? 0.5f : 1.0f), "depth layer 1 (%u,%u): got %g\n", x, y, d);
        memcpy(&d, mapped + depth0_at + 4 * t, 4);
        EXPECT(d == 0.25f, "depth layer 0 (%u,%u) was changed: %g\n", x, y, d);
    }
    for (uint32_t t = 0; t < 4 * side * side; ++t) {
        uint16_t h[4];
        memcpy(h, mapped + level0_at + 8 * t, 8);
        EXPECT(h[0] == 0x3600 && h[1] == 0x3600 && h[2] == 0x3600 && h[3] == 0x3600, "level 0 layer 2 texel %u was changed\n", t);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyBuffer(dev, readback, NULL);
    vkFreeMemory(dev, readback_memory, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    for (int i = 0; i < 4; ++i) vkDestroyImageView(dev, views[i], NULL);
    Image images[4] = {blended, pixels, layered, depth};
    for (int i = 0; i < 4; ++i) {
        vkDestroyImage(dev, images[i].image, NULL);
        vkFreeMemory(dev, images[i].memory, NULL);
    }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy) destroy(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (wrong || atomic_load(&validation_errors)) {
        fprintf(stderr, "%d checks wrong, %u validation errors\n", wrong, atomic_load(&validation_errors));
        return 1;
    }
    printf("mrt: four color slots, one at a level and layer, and depth at a layer, drawn, cleared and read back\n");
    return 0;
}
