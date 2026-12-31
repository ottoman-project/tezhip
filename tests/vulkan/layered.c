// Layered framebuffers on a Vulkan driver (maxFramebufferLayers), every result checked:
//  - a framebuffer of three layers over layers 1-3 of a four-layer RGBA8 image and layers
//    0-2 of a three-layer D32 image, both filled beforehand (yellow, 0.75): a pass over a
//    render area inside the framebuffer clears every layer within it (red, 1.0), draws a
//    depth-tested green square (layered.vert, layered.frag) into its layer 0, clears a
//    color rectangle of layers 1-2 blue and a depth rectangle of layer 2 to 0.25;
//  - a framebuffer of two layers over two-layer 4-sample RGBA8 UNORM and RGBA8 UINT images,
//    each resolving into a two-layer image (Metal resolves the integer one by drawing, a
//    layer at a time): the pass clears both layers and draws the square into layer 0
//    (layered_ms.frag).
// Every texel of every layer is checked, the color image's layer 0 untouched.
//
// usage: vulkan_layered LAYERED.vert.spv LAYERED.frag.spv LAYERED_MS.frag.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
// VkPhysicalDevicePortabilitySubsetFeaturesKHR, for multisampled arrays.
#define VK_ENABLE_BETA_EXTENSIONS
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
static void fail(const char *what, int at, uint32_t got, uint32_t want) {
    if (failures++ < 16) fprintf(stderr, "%s %d: %u, expected %u\n", what, at, got, want);
}

enum { side = 16 };

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[3];
    uint32_t enabled_count = 0;
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    enabled[enabled_count++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip layered framebuffers",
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
    VkPhysicalDeviceFeatures features = {0};
    // A portability device must offer, and the device enable, multisampled arrays.
    VkPhysicalDevicePortabilitySubsetFeaturesKHR portability = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR};
    if (needs_subset) {
        PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
            (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
        VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &portability};
        features2(adapter, &query);
        if (!portability.multisampleArrayImage) { fprintf(stderr, "no multisampled arrays\n"); return 1; }
        portability = (VkPhysicalDevicePortabilitySubsetFeaturesKHR){.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR,
            .multisampleArrayImage = VK_TRUE};
    }
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = needs_subset ? &portability : NULL, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset,
        .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(adapter, &properties);
    if (properties.limits.maxFramebufferLayers < 3) { fprintf(stderr, "no layered framebuffers\n"); return 1; }
    // Images: the color and depth images, the multisampled float and integer images and their
    // resolves.
    enum { color, depth, ms_float, ms_int, res_float, res_int, image_count };
    const VkFormat formats[image_count] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT, VK_FORMAT_R8G8B8A8_UNORM,
        VK_FORMAT_R8G8B8A8_UINT, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_UINT};
    const uint32_t layer_counts[image_count] = {4, 3, 2, 2, 2, 2};
    VkImage images[image_count];
    VkDeviceMemory image_memory[image_count];
    for (int k = 0; k < image_count; ++k) {
        const int multisampled = k == ms_float || k == ms_int;
        VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = formats[k],
            .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = layer_counts[k],
            .samples = multisampled ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = (k == depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) |
                (multisampled ? 0 : VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)};
        CHECK(vkCreateImage(dev, &info, NULL, &images[k]));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(dev, images[k], &req);
        image_memory[k] = bind(req, 0);
        CHECK(vkBindImageMemory(dev, images[k], image_memory[k], 0));
    }
    // Views: layers 1-3 of the color image, 0-2 of the depth image, both layers of the others.
    VkImageView views[image_count];
    for (int k = 0; k < image_count; ++k) {
        VkImageViewCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = images[k],
            .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY, .format = formats[k],
            .subresourceRange = {k == depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, k == color ? 1 : 0,
                k == color ? 3 : layer_counts[k]}};
        CHECK(vkCreateImageView(dev, &info, NULL, &views[k]));
    }
    const VkDeviceSize layer_bytes = side * side * 4;
    // Read back: the color image's 4 layers, the depth image's 3, each resolve's 2.
    const VkDeviceSize color_at = 0, depth_at = 4 * layer_bytes, float_at = 7 * layer_bytes, int_at = 9 * layer_bytes;
    Buffer readback = make_buffer(11 * layer_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    // Pass 1: color and depth, cleared within the render area after their fills.
    VkAttachmentDescription attachments1[2] = {
        {0, formats[color], VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        {0, formats[depth], VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL}};
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
                          depth_ref = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass1 = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref, .pDepthStencilAttachment = &depth_ref};
    const VkPipelineStageFlags attachment_stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags attachment_access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkSubpassDependency dependencies[2] = {
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, attachment_stages, VK_ACCESS_TRANSFER_WRITE_BIT, attachment_access, 0},
        {0, VK_SUBPASS_EXTERNAL, attachment_stages, VK_PIPELINE_STAGE_TRANSFER_BIT, attachment_access, VK_ACCESS_TRANSFER_READ_BIT, 0}};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2,
        .pAttachments = attachments1, .subpassCount = 1, .pSubpasses = &subpass1, .dependencyCount = 2, .pDependencies = dependencies};
    VkRenderPass pass1;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass1));
    VkImageView views1[2] = {views[color], views[depth]};
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass1,
        .attachmentCount = 2, .pAttachments = views1, .width = side, .height = side, .layers = 3};
    VkFramebuffer framebuffer1;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer1));
    // Pass 2: the multisampled float and integer slots and their resolves, both layers.
    VkAttachmentDescription attachments2[4];
    for (int k = 0; k < 4; ++k) {
        const int resolve = k >= 2;
        attachments2[k] = (VkAttachmentDescription){0, formats[ms_float + k], resolve ? VK_SAMPLE_COUNT_1_BIT : VK_SAMPLE_COUNT_4_BIT,
            resolve ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_CLEAR,
            resolve ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
            resolve ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    }
    VkAttachmentReference ms_refs[2] = {{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}},
                          resolve_refs[2] = {{2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, {3, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    VkSubpassDescription subpass2 = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 2,
        .pColorAttachments = ms_refs, .pResolveAttachments = resolve_refs};
    pass_info.attachmentCount = 4;
    pass_info.pAttachments = attachments2;
    pass_info.pSubpasses = &subpass2;
    VkRenderPass pass2;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass2));
    VkImageView views2[4] = {views[ms_float], views[ms_int], views[res_float], views[res_int]};
    framebuffer_info.renderPass = pass2;
    framebuffer_info.attachmentCount = 4;
    framebuffer_info.pAttachments = views2;
    framebuffer_info.layers = 2;
    VkFramebuffer framebuffer2;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer2));

    // Pipelines: pass 1's depth-tested one, pass 2's multisampled one of two slots.
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));
    VkShaderModule vertex = shader(argv[1]), fragment1 = shader(argv[2]), fragment2 = shader(argv[3]);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment1,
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
    VkPipelineColorBlendAttachmentState blends[2] = {{.colorWriteMask = 0xf}, {.colorWriteMask = 0xf}};
    VkPipelineColorBlendStateCreateInfo blend_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = blends};
    VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pDepthStencilState = &depth_state,
        .pColorBlendState = &blend_state, .layout = layout, .renderPass = pass1};
    VkPipeline pipeline1, pipeline2;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline1));
    stages[1].module = fragment2;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_4_BIT;
    blend_state.attachmentCount = 2;
    pipeline_info.pDepthStencilState = NULL;
    pipeline_info.renderPass = pass2;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline2));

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
    // Fills: every color layer yellow, every depth layer 0.75.
    VkImageMemoryBarrier fills[2] = {
        {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
         .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = images[color],
         .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 4}},
        {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
         .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
         .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = images[depth],
         .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 3}}};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 2, fills);
    VkClearColorValue yellow = {.float32 = {1, 1, 0, 1}};
    vkCmdClearColorImage(command, images[color], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &yellow, 1, &fills[0].subresourceRange);
    VkClearDepthStencilValue fill_depth = {0.75f, 0};
    vkCmdClearDepthStencilImage(command, images[depth], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &fill_depth, 1, &fills[1].subresourceRange);
    // Pass 1 over the area (2, 2) to (14, 14).
    VkClearValue clears1[2] = {{.color = {.float32 = {1, 0, 0, 1}}}, {.depthStencil = {1.0f, 0}}};
    VkRenderPassBeginInfo begin1 = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass1, .framebuffer = framebuffer1,
        .renderArea = {{2, 2}, {12, 12}}, .clearValueCount = 2, .pClearValues = clears1};
    vkCmdBeginRenderPass(command, &begin1, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline1);
    vkCmdDraw(command, 6, 1, 0, 0);
    VkClearAttachment blue = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = 0, .clearValue = {.color = {.float32 = {0, 0, 1, 1}}}};
    VkClearRect blue_rect = {{{8, 8}, {4, 4}}, 1, 2};
    vkCmdClearAttachments(command, 1, &blue, 1, &blue_rect);
    VkClearAttachment quarter = {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .clearValue = {.depthStencil = {0.25f, 0}}};
    VkClearRect quarter_rect = {{{3, 3}, {2, 2}}, 2, 1};
    vkCmdClearAttachments(command, 1, &quarter, 1, &quarter_rect);
    vkCmdEndRenderPass(command);
    // Pass 2: both layers cleared, the square in layer 0, everything resolved.
    VkClearValue clears2[2] = {{.color = {.float32 = {1, 0, 1, 1}}}, {.color = {.uint32 = {1, 2, 3, 4}}}};
    VkRenderPassBeginInfo begin2 = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass2, .framebuffer = framebuffer2,
        .renderArea = whole, .clearValueCount = 2, .pClearValues = clears2};
    vkCmdBeginRenderPass(command, &begin2, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline2);
    vkCmdDraw(command, 6, 1, 0, 0);
    vkCmdEndRenderPass(command);
    // Read back every layer: the color image's layer 0, outside the framebuffer, read after
    // its fill.
    VkImageMemoryBarrier layer0 = fills[0];
    layer0.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    layer0.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    layer0.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    layer0.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    layer0.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &layer0);
    VkBufferImageCopy region = {.bufferOffset = color_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 4},
        .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(command, images[color], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    region.bufferOffset = depth_at;
    region.imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 3};
    vkCmdCopyImageToBuffer(command, images[depth], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    region.imageSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 2};
    region.bufferOffset = float_at;
    vkCmdCopyImageToBuffer(command, images[res_float], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    region.bufferOffset = int_at;
    vkCmdCopyImageToBuffer(command, images[res_int], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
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

    #define IN(x_, y_, lo_, hi_) ((x_) >= (lo_) && (x_) < (hi_) && (y_) >= (lo_) && (y_) < (hi_))
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            const int at = y * side + x, area = IN(x, y, 2, 14), square = IN(x, y, 4, 12);
            // The color image: layer 0 its fill; layers 1-3 (framebuffer layers 0-2) the fill
            // outside the area, the pass's clear inside, the square in the first, the blue
            // rectangle in the others.
            for (int layer = 0; layer < 4; ++layer) {
                const uint8_t *t = readback.mapped + color_at + layer * layer_bytes + at * 4;
                uint8_t want[4] = {255, 255, 0, 255};
                if (layer > 0 && area) {
                    want[0] = 255, want[1] = 0, want[2] = 0;
                    if (layer == 1 && square) want[0] = 0, want[1] = 255, want[2] = 0;
                    if (layer > 1 && IN(x, y, 8, 12)) want[0] = 0, want[1] = 0, want[2] = 255;
                }
                for (int c = 0; c < 4; ++c)
                    if (t[c] != want[c]) fail("color", (layer * side * side + at) * 4 + c, t[c], want[c]);
            }
            // The depth image (framebuffer layers 0-2): the fill outside the area, 1 inside,
            // the square's 0.5 in layer 0, the rectangle's 0.25 in layer 2.
            for (int layer = 0; layer < 3; ++layer) {
                float d;
                memcpy(&d, readback.mapped + depth_at + layer * layer_bytes + at * 4, sizeof d);
                float want = !area ? 0.75f : (layer == 0 && square) ? 0.5f : (layer == 2 && IN(x, y, 3, 5)) ? 0.25f : 1.0f;
                if (d != want) fail("depth", layer * side * side + at, (uint32_t)(d * 1000), (uint32_t)(want * 1000));
            }
            // The resolves: the square in layer 0 over the clear, the clear in layer 1.
            for (int layer = 0; layer < 2; ++layer) {
                const int drawn = layer == 0 && square;
                const uint8_t *f = readback.mapped + float_at + layer * layer_bytes + at * 4;
                const uint8_t want_float[4] = {255, (uint8_t)(drawn ? 255 : 0), 255, 255};
                const uint8_t *i = readback.mapped + int_at + layer * layer_bytes + at * 4;
                const uint8_t want_int[4] = {(uint8_t)(drawn ? 7 : 1), (uint8_t)(drawn ? 8 : 2), (uint8_t)(drawn ? 9 : 3), (uint8_t)(drawn ? 10 : 4)};
                for (int c = 0; c < 4; ++c) {
                    if (f[c] != want_float[c]) fail("float resolve", (layer * side * side + at) * 4 + c, f[c], want_float[c]);
                    if (i[c] != want_int[c]) fail("integer resolve", (layer * side * side + at) * 4 + c, i[c], want_int[c]);
                }
            }
        }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, pipeline1, NULL);
    vkDestroyPipeline(dev, pipeline2, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment1, NULL);
    vkDestroyShaderModule(dev, fragment2, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyFramebuffer(dev, framebuffer1, NULL);
    vkDestroyFramebuffer(dev, framebuffer2, NULL);
    vkDestroyRenderPass(dev, pass1, NULL);
    vkDestroyRenderPass(dev, pass2, NULL);
    for (int k = 0; k < image_count; ++k) {
        vkDestroyImageView(dev, views[k], NULL);
        vkDestroyImage(dev, images[k], NULL);
        vkFreeMemory(dev, image_memory[k], NULL);
    }
    vkDestroyBuffer(dev, readback.buffer, NULL);
    vkFreeMemory(dev, readback.memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("layered framebuffers: every layer cleared, drawn, cleared again in part and resolved\n");
    return 0;
}
