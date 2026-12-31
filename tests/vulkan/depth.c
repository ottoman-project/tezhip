// Depth, stencil and blending on a Vulkan driver. One render pass with an RGBA8 color
// attachment and a depth attachment (d16, d32 or d32s8, the first argument), both cleared,
// draws quads from push constants (quad.vert, quad.frag) and checks the readback:
//  - a red quad at depth 0.5, then a green one at 0.25 in front of it, then a blue one at
//    0.75 over the left half behind both: depth testing (LESS, writing) leaves green;
//  - between the red and green quads, with no pipeline bound again, vkCmdClearAttachments
//    clears a 16x16 rectangle in the left half to yellow, depth 0.1 and (d32s8) stencil 2,
//    so the rectangle keeps yellow under the glass, depth 0.1 and stencil 2, and the green
//    quad still covers the rest of the target;
//  - with d32s8, a quad writing stencil 1 over the right half with color writes off, then
//    a white quad passing only where stencil equals 1: the right half turns white;
//  - a blue quad at half alpha blended (source alpha, one minus source alpha) over the
//    whole target, without depth testing: each color channel lands within one step of
//    the exact blend;
//  - the depth aspect, copied to a buffer, holds the green quad's 0.25 everywhere (D16
//    within one step), and with d32s8 the stencil aspect holds 1 in the right half and 0
//    in the left;
//  - the color image, also copied into a linear image in host-visible memory and read
//    through vkGetImageSubresourceLayout, matches the buffer readback row for row.
// With "prepass", a depth-only pass first (no color attachment, a vertex-only pipeline)
// writes depth 0.2 over the left half, and the main pass loads it: there the quads all
// fail the depth test, leaving the glass over the clear color, and depth reads 0.2. With d32s8
// it also draws the stencil-writing quad without a fragment stage (its color writes are off, so
// the color attachment is unchanged).
//
// usage: vulkan_depth d16|d32|d32s8 QUAD.vert.spv QUAD.frag.spv [prepass]
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { size = 64, clear_x = 8, clear_y = 40, clear_side = 16 };
// Whether (x, y) lies in the rectangle vkCmdClearAttachments clears.
static int in_clear(unsigned x, unsigned y) {
    return x >= clear_x && x < clear_x + clear_side && y >= clear_y && y < clear_y + clear_side;
}
static VkDevice dev;
static VkPhysicalDeviceMemoryProperties memory_properties;
typedef struct { float rect[4]; float color[4]; float depth; } Push;

static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
    fprintf(stderr, "no memory type\n");
    exit(1);
}
static VkDeviceMemory bind(VkMemoryRequirements req, VkMemoryPropertyFlags flags) {
    VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
        .memoryTypeIndex = memory_type(req.memoryTypeBits, flags)};
    VkDeviceMemory memory;
    CHECK(vkAllocateMemory(dev, &info, NULL, &memory));
    return memory;
}
typedef struct { VkImage image; VkDeviceMemory memory; VkImageView view; } Image;
static Image image(VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    Image img = {0};
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {size, size, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    CHECK(vkCreateImage(dev, &info, NULL, &img.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, img.image, &req);
    img.memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, img.image, img.memory, 0));
    VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {aspect, 0, 1, 0, 1}};
    CHECK(vkCreateImageView(dev, &view, NULL, &img.view));
    return img;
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
    if (argc != 4 && !(argc == 5 && !strcmp(argv[4], "prepass"))) return 2;
    const int prepass = argc == 5;
    VkFormat depth_format = !strcmp(argv[1], "d16") ? VK_FORMAT_D16_UNORM : !strcmp(argv[1], "d32") ? VK_FORMAT_D32_SFLOAT :
        !strcmp(argv[1], "d32s8") ? VK_FORMAT_D32_SFLOAT_S8_UINT : VK_FORMAT_UNDEFINED;
    if (depth_format == VK_FORMAT_UNDEFINED) return 2;
    int stencil = depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT;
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
    if (validate) {
        if (!has_extension(available, count, VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) return 1;
        enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    }
    free(available);
    const char *layer = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip depth",
        .apiVersion = VK_API_VERSION_1_0};
    VkInstanceCreateInfo create = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pNext = validate ? &debug : NULL,
        .flags = portable ? VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR : 0, .pApplicationInfo = &app,
        .enabledLayerCount = validate ? 1 : 0, .ppEnabledLayerNames = &layer,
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
    VkFormatProperties format_properties;
    vkGetPhysicalDeviceFormatProperties(adapter, depth_format, &format_properties);
    if (!(format_properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
        fprintf(stderr, "%s is not a depth attachment format here\n", argv[1]);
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
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    const VkImageAspectFlags depth_aspect = VK_IMAGE_ASPECT_DEPTH_BIT | (stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    Image color = image(VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT);
    Image depth = image(depth_format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, depth_aspect);
    // The readback holds the color texels, then the depth ones, then the stencil ones.
    const VkDeviceSize depth_at = size * size * 4, stencil_at = size * size * 8;
    VkBufferCreateInfo bc = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size * size * 9,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer readback;
    CHECK(vkCreateBuffer(dev, &bc, NULL, &readback));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, readback, &req);
    VkDeviceMemory readback_memory = bind(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, readback, readback_memory, 0));
    uint8_t *pixels;
    CHECK(vkMapMemory(dev, readback_memory, 0, VK_WHOLE_SIZE, 0, (void **)&pixels));
    // A linear copy of the color image, read as its subresource layout says.
    VkImageCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {size, size, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_LINEAR, .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VkImage linear;
    CHECK(vkCreateImage(dev, &lc, NULL, &linear));
    vkGetImageMemoryRequirements(dev, linear, &req);
    VkDeviceMemory linear_memory = bind(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindImageMemory(dev, linear, linear_memory, 0));
    VkImageSubresource linear_sub = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
    VkSubresourceLayout linear_layout;
    vkGetImageSubresourceLayout(dev, linear, &linear_sub, &linear_layout);
    if (linear_layout.rowPitch < size * 4 || linear_layout.offset + linear_layout.rowPitch * (size - 1) + size * 4 > req.size) {
        fprintf(stderr, "linear layout: offset %llu, row pitch %llu, %llu bytes\n", (unsigned long long)linear_layout.offset,
            (unsigned long long)linear_layout.rowPitch, (unsigned long long)req.size);
        return 1;
    }
    uint8_t *linear_pixels;
    CHECK(vkMapMemory(dev, linear_memory, 0, VK_WHOLE_SIZE, 0, (void **)&linear_pixels));

    // The depth attachment comes first, to check attachments in either order.
    VkAttachmentDescription attachments[2] = {
        {.format = depth_format, .samples = VK_SAMPLE_COUNT_1_BIT,
         .loadOp = prepass ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
         .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
         .stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE,
         .initialLayout = prepass ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
         .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
         .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
         .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL}};
    VkAttachmentReference color_ref = {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_ref = {0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref, .pDepthStencilAttachment = &depth_ref};
    // The attachments' final layout transitions happen before the copies read them.
    VkSubpassDependency to_copies = {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2,
        .pAttachments = attachments, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1,
        .pDependencies = &to_copies};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &rc, NULL, &pass));
    VkImageView views[2] = {depth.view, color.view};
    VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 2,
        .pAttachments = views, .width = size, .height = size, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &fc, NULL, &framebuffer));
    // The prepass: the depth attachment alone.
    VkAttachmentDescription depth_only = {.format = depth_format, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkAttachmentReference prepass_ref = {0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription prepass_subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .pDepthStencilAttachment = &prepass_ref};
    VkRenderPassCreateInfo prc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
        .pAttachments = &depth_only, .subpassCount = 1, .pSubpasses = &prepass_subpass};
    VkRenderPass prepass_pass;
    CHECK(vkCreateRenderPass(dev, &prc, NULL, &prepass_pass));
    VkFramebufferCreateInfo pfc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = prepass_pass,
        .attachmentCount = 1, .pAttachments = &depth.view, .width = size, .height = size, .layers = 1};
    VkFramebuffer prepass_framebuffer;
    CHECK(vkCreateFramebuffer(dev, &pfc, NULL, &prepass_framebuffer));

    VkPushConstantRange range = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo plc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &range};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &plc, NULL, &layout));
    VkShaderModule vertex = shader(argv[2]), fragment = shader(argv[3]);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, size, size, 0, 1};
    VkRect2D scissor = {{0, 0}, {size, size}};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
        .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    // Pipelines: 0 depth-tested, 1 stencil-writing, 2 stencil-tested, 3 blending, and 4 the
    // prepass's: depth-tested, vertex-only, without color blend state.
    VkPipeline pipelines[5] = {0};
    for (int p = 0; p < 5; ++p) {
        if ((p == 1 || p == 2) && !stencil) continue;
        if (p == 4 && !prepass) continue;
        VkPipelineDepthStencilStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .depthTestEnable = p == 0 || p == 4, .depthWriteEnable = p == 0 || p == 4, .depthCompareOp = VK_COMPARE_OP_LESS,
            .maxDepthBounds = 1};
        if (p == 1 || p == 2) {
            VkStencilOpState face = {.failOp = VK_STENCIL_OP_KEEP, .passOp = p == 1 ? VK_STENCIL_OP_REPLACE : VK_STENCIL_OP_KEEP,
                .depthFailOp = VK_STENCIL_OP_KEEP, .compareOp = p == 1 ? VK_COMPARE_OP_ALWAYS : VK_COMPARE_OP_EQUAL,
                .compareMask = 0xff, .writeMask = 0xff, .reference = 1};
            ds.stencilTestEnable = VK_TRUE;
            ds.front = ds.back = face;
        }
        VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = p == 1 ? 0 : 15};
        if (p == 3) {
            blend.blendEnable = VK_TRUE;
            blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blend.colorBlendOp = VK_BLEND_OP_ADD;
            blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            blend.alphaBlendOp = VK_BLEND_OP_ADD;
        }
        VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &blend};
        const int vertex_only = p == 4 || (p == 1 && prepass);
        VkGraphicsPipelineCreateInfo gc = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = vertex_only ? 1 : 2,
            .pStages = stages, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp,
            .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds,
            .pColorBlendState = p == 4 ? NULL : &cb, .layout = layout, .renderPass = p == 4 ? prepass_pass : pass};
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gc, NULL, &pipelines[p]));
    }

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
    const VkShaderStageFlags pushed = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    VkClearValue clears[2] = {{.depthStencil = {1.0f, 0}}, {.color = {{0, 0, 0, 1}}}};
    if (prepass) {
        VkRenderPassBeginInfo pb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = prepass_pass,
            .framebuffer = prepass_framebuffer, .renderArea = {{0, 0}, {size, size}}, .clearValueCount = 1, .pClearValues = clears};
        vkCmdBeginRenderPass(cmd, &pb, VK_SUBPASS_CONTENTS_INLINE);
        Push left = {{-1, -1, 0, 1}, {1, 1, 0, 1}, 0.2f};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[4]);
        vkCmdPushConstants(cmd, layout, pushed, 0, sizeof(Push), &left);
        vkCmdDraw(cmd, 6, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
        VkMemoryBarrier written = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, 0, 1, &written, 0, NULL, 0, NULL);
    }
    VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {size, size}}, .clearValueCount = 2, .pClearValues = clears};
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    Push quads[] = {
        {{-1, -1, 1, 1}, {1, 0, 0, 1}, 0.5f},   // red, everywhere
        {{-1, -1, 1, 1}, {0, 1, 0, 1}, 0.25f},  // green, in front
        {{-1, -1, 0, 1}, {0, 0, 1, 1}, 0.75f}}; // blue, left half, behind
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[0]);
    for (int q = 0; q < 3; ++q) {
        vkCmdPushConstants(cmd, layout, pushed, 0, sizeof(Push), &quads[q]);
        vkCmdDraw(cmd, 6, 1, 0, 0);
        if (q == 0) {
            VkClearAttachment cleared[2] = {
                {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = 0, .clearValue = {.color = {{1, 1, 0, 1}}}},
                {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | (stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0),
                 .clearValue = {.depthStencil = {0.1f, 2}}}};
            VkClearRect within = {{{clear_x, clear_y}, {clear_side, clear_side}}, 0, 1};
            vkCmdClearAttachments(cmd, 2, cleared, 1, &within);
        }
    }
    if (stencil) {
        Push mark = {{0, -1, 1, 1}, {1, 0, 1, 1}, 0.9f}, white = {{-1, -1, 1, 1}, {1, 1, 1, 1}, 0.1f};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[1]);
        vkCmdPushConstants(cmd, layout, pushed, 0, sizeof(Push), &mark);
        vkCmdDraw(cmd, 6, 1, 0, 0);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[2]);
        vkCmdPushConstants(cmd, layout, pushed, 0, sizeof(Push), &white);
        vkCmdDraw(cmd, 6, 1, 0, 0);
    }
    Push glass = {{-1, -1, 1, 1}, {0, 0, 1, 0.5f}, 0.0f};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[3]);
    vkCmdPushConstants(cmd, layout, pushed, 0, sizeof(Push), &glass);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {size, size, 1}};
    vkCmdCopyImageToBuffer(cmd, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &region);
    VkBufferImageCopy depth_region = {.bufferOffset = depth_at, .imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1},
        .imageExtent = {size, size, 1}};
    vkCmdCopyImageToBuffer(cmd, depth.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &depth_region);
    if (stencil) {
        VkBufferImageCopy stencil_region = {.bufferOffset = stencil_at, .imageSubresource = {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1},
            .imageExtent = {size, size, 1}};
        vkCmdCopyImageToBuffer(cmd, depth.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &stencil_region);
    }
    VkImageMemoryBarrier to_copy = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = linear,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_copy);
    VkImageCopy whole = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .extent = {size, size, 1}};
    vkCmdCopyImage(cmd, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, linear, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &whole);
    // The host reads the linear image in the general layout.
    VkImageMemoryBarrier to_read = to_copy;
    to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_read.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_read.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 1, &to_read);
    CHECK(vkEndCommandBuffer(cmd));
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fci, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10ull * 1000 * 1000 * 1000));

    // Under the glass: green everywhere, or white where the stencil mark is, or the clear
    // color where the prepass's depth hides every quad.
    int failures = 0;
    for (unsigned y = 0; y < size; ++y) for (unsigned x = 0; x < size; ++x) {
        int marked = stencil && x >= size / 2, hidden = prepass && x < size / 2, yellow = in_clear(x, y);
        float under[3] = {marked ? 1.0f : 0.0f, hidden ? 0.0f : 1.0f, marked ? 1.0f : 0.0f};
        if (yellow) under[0] = 1, under[1] = 1, under[2] = 0;
        const float over[4] = {0, 0, 1, 0.5f};
        const uint8_t *got = pixels + 4 * (y * size + x);
        for (int c = 0; c < 4; ++c) {
            float want = c < 3 ? over[c] * 0.5f + under[c] * 0.5f : 0.5f;
            int expected = (int)lroundf(want * 255);
            if (abs(got[c] - expected) > 1 && failures++ < 8)
                fprintf(stderr, "pixel (%u,%u) channel %d: got %u, expected %d\n", x, y, c, got[c], expected);
        }
    }
    for (unsigned y = 0; y < size; ++y)
        if (memcmp(linear_pixels + linear_layout.offset + y * linear_layout.rowPitch, pixels + y * size * 4, size * 4) &&
            failures++ < 8) fprintf(stderr, "linear copy: row %u differs from the buffer readback\n", y);
    for (unsigned i = 0; i < size * size; ++i) {
        unsigned x = i % size, y = i / size;
        const float want = in_clear(x, y) ? 0.1f : prepass && x < size / 2 ? 0.2f : 0.25f;
        if (depth_format == VK_FORMAT_D16_UNORM) {
            uint16_t value;
            memcpy(&value, pixels + depth_at + 2 * i, 2);
            const int expected = (int)lroundf(want * 65535);
            if (abs((int)value - expected) > 1 && failures++ < 8)
                fprintf(stderr, "depth (%u,%u): got %u, expected %d\n", x, y, value, expected);
        } else {
            float value;
            memcpy(&value, pixels + depth_at + 4 * i, 4);
            if (fabsf(value - want) > 1e-6f && failures++ < 8) fprintf(stderr, "depth (%u,%u): got %g, expected %g\n", x, y, value, want);
        }
        if (stencil) {
            uint8_t value = pixels[stencil_at + i], want = in_clear(x, y) ? 2 : x >= size / 2 ? 1 : 0;
            if (value != want && failures++ < 8) fprintf(stderr, "stencil (%u,%u): got %u, expected %u\n", x, y, value, want);
        }
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    for (int p = 0; p < 5; ++p) if (pipelines[p]) vkDestroyPipeline(dev, pipelines[p], NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyFramebuffer(dev, prepass_framebuffer, NULL);
    vkDestroyRenderPass(dev, prepass_pass, NULL);
    Image images[2] = {color, depth};
    for (int i = 0; i < 2; ++i) {
        vkDestroyImageView(dev, images[i].view, NULL);
        vkDestroyImage(dev, images[i].image, NULL);
        vkFreeMemory(dev, images[i].memory, NULL);
    }
    vkDestroyBuffer(dev, readback, NULL);
    vkDestroyImage(dev, linear, NULL);
    vkFreeMemory(dev, linear_memory, NULL);
    vkFreeMemory(dev, readback_memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy) destroy(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (failures || atomic_load(&validation_errors)) {
        fprintf(stderr, "%d channels wrong, %u validation errors\n", failures, atomic_load(&validation_errors));
        return 1;
    }
    printf("depth %s%s: %u pixels checked\n", argv[1], prepass ? " prepass" : "", size * size);
    return 0;
}
