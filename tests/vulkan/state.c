// Pipeline state on a Vulkan driver: depth bias, wireframe, depth clamping, dynamic blend
// constants and stencil references, and vertex formats. One 64x64 pass with an RGBA8 color
// attachment and a D32S8 depth attachment, cleared to black, depth 1 and stencil 0, draws
// a quad into each 16x16 cell, from push constants (quad.vert, quad.frag) unless noted:
//  - (0,0) at depth 0.25 without bias, and (1,0) with a static constant bias of 1024;
//  - (2,0) with a dynamic constant bias of 10^6 clamped to 0.01;
//  - (3,1) cleared to green by vkCmdClearAttachments, then (3,0) drawn again by the dynamic
//    bias pipeline without setting the bias again, which must still apply;
//  - (0,1) as lines (fillModeNonSolid), inset two texels: pixels away from the edges stay
//    black;
//  - (1,1) at depth 1.5 with depth clamping, drawn at depth 1 rather than clipped;
//  - (2,1) white, blended by dynamic constants (0.25, 0.75, 1, 1) as source factors;
//  - (0,2) replacing stencil with a dynamic reference of 0x5a;
//  - (2,2) replacing stencil with a static reference of 0xff through a dynamic write mask of
//    0x3c;
//  - (3,2) first as (0,2), then in yellow where stencil equals a static reference of 0x3a
//    through a dynamic compare mask of 0x0f, which only the mask lets pass;
//  - (0,3) and (1,3) by a pipeline with a dynamic viewport set flipped (VK_KHR_maintenance1's
//    negative height): cell (0,0)'s red quad lands in (0,3), and a blue quad over the top half
//    of (1,0) in the bottom half of (1,3); and (2,3) by a pipeline culling both faces, and by
//    one with rasterizer discard, a vertex stage alone and no viewport, multisample,
//    depth-stencil or blend state, which leave it black at depth 1;
//  - (1,2) from a vertex buffer (vformat.vert, vformat.frag): half-float positions,
//    RGBA8_UNORM colors, and a value that becomes alpha: an R32G32_SINT pair (from 30 and 40
//    alternating, so either stride sums 70) plus an R32_SINT base from a binding of stride 0,
//    whose buffer holds 7 and then other values, so every vertex must read the first. With
//    TEZHIP_BEYOND_STRIDE=1 the pair's binding has a 4-byte stride, so each vertex reads past
//    its element into the next (portability's vertexAttributeAccessBeyondStride); else 8.
//    MoltenVK 1.4.1 reports that feature but reads zero past the stride, so only Tezhip
//    Metal's suite sets it. With TEZHIP_UNALIGNED the colors lie at byte 2 of each vertex and
//    the positions at byte 6 (offsets of no whole word); with TEZHIP_ROBUST the device enables
//    robustBufferAccess (Tezhip Metal then pulls the attributes, the unaligned ones byte by
//    byte).
// Color, depth and stencil are read back and every texel of every cell is checked.
//
// usage: vulkan_state QUAD.vert.spv QUAD.frag.spv VFORMAT.vert.spv VFORMAT.frag.spv
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
// VkPhysicalDevicePortabilitySubsetFeaturesKHR, for attributes past their stride.
#define VK_ENABLE_BETA_EXTENSIONS
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { size = 64, cell = 16 };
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
// A cell's rectangle in clip space.
static Push cell_quad(int x, int y, float r, float g, float b, float a, float depth) {
    const float x0 = -1 + 0.5f * (float)x, y0 = -1 + 0.5f * (float)y;
    Push p = {{x0, y0, x0 + 0.5f, y0 + 0.5f}, {r, g, b, a}, depth};
    return p;
}

// A pipeline's state, beyond what every pipeline here shares.
typedef struct {
    VkShaderModule vertex, fragment;
    const VkPipelineVertexInputStateCreateInfo *vertex_input;
    VkPolygonMode polygon;
    VkBool32 clamp, bias;
    float bias_constant, bias_clamp;
    // Stencil: 0 off, 1 always replacing, 2 always replacing with reference 0xff, 3 equal to
    // 0x3a, keeping.
    VkBool32 constant_blend;
    int stencil;
    const VkDynamicState *dynamic;
    uint32_t dynamic_count;
    VkCullModeFlags cull;
    VkBool32 discard;
} State;
static VkPipeline make_pipeline(VkRenderPass pass, VkPipelineLayout layout, State s) {
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = s.vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = s.fragment, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo none = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, size, size, 0, 1};
    VkRect2D scissor = {{0, 0}, {size, size}};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
        .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .depthClampEnable = s.clamp, .rasterizerDiscardEnable = s.discard, .polygonMode = s.polygon, .cullMode = s.cull, .depthBiasEnable = s.bias, .depthBiasConstantFactor = s.bias_constant,
        .depthBiasClamp = s.bias_clamp, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkStencilOpState replace = {VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE, VK_COMPARE_OP_ALWAYS, 0xff, 0xff, 0};
    if (s.stencil == 2) replace.reference = 0xff;
    if (s.stencil == 3) {
        replace = (VkStencilOpState){VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_EQUAL, 0xff, 0xff, 0x3a};
    }
    VkPipelineDepthStencilStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_ALWAYS, .stencilTestEnable = s.stencil != 0,
        .front = replace, .back = replace, .maxDepthBounds = 1};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 15};
    if (s.constant_blend) {
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_CONSTANT_COLOR;
        blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    }
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkPipelineDynamicStateCreateInfo dyn = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = s.dynamic_count, .pDynamicStates = s.dynamic};
    VkGraphicsPipelineCreateInfo gc = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = s.discard ? 1 : 2, .pStages = stages,
        .pVertexInputState = s.vertex_input ? s.vertex_input : &none, .pInputAssemblyState = &ia, .pViewportState = &vp,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds, .pColorBlendState = &cb,
        .pDynamicState = s.dynamic_count ? &dyn : NULL, .layout = layout, .renderPass = pass};
    if (s.discard) gc.pViewportState = NULL, gc.pMultisampleState = NULL, gc.pDepthStencilState = NULL, gc.pColorBlendState = NULL;
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gc, NULL, &pipeline));
    return pipeline;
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
// IEEE half-precision bits of a float that is a small integer multiple of 0.5.
static uint16_t half_of(float value) {
    if (value == 0) return 0;
    uint32_t bits;
    memcpy(&bits, &value, 4);
    return (uint16_t)(((bits >> 31) << 15) | ((((bits >> 23) & 0xff) - 127 + 15) << 10) | ((bits & 0x7fffff) >> 13));
}

int main(int argc, char **argv) {
    if (argc != 5) return 2;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip state",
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
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    if (!supported.fillModeNonSolid || !supported.depthClamp || !supported.depthBiasClamp) {
        fprintf(stderr, "needs fillModeNonSolid, depthClamp and depthBiasClamp\n");
        return 1;
    }
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *subset = "VK_KHR_portability_subset";
    int needs_subset = has_extension(device_extensions, device_count, subset);
    // Negative viewport heights.
    if (!has_extension(device_extensions, device_count, "VK_KHR_maintenance1")) { fprintf(stderr, "needs VK_KHR_maintenance1\n"); return 1; }
    const char *device_extension_names[2] = {"VK_KHR_maintenance1", subset};
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures features = {.fillModeNonSolid = VK_TRUE, .depthClamp = VK_TRUE, .depthBiasClamp = VK_TRUE,
        .robustBufferAccess = getenv("TEZHIP_ROBUST") ? VK_TRUE : VK_FALSE};
    const int unaligned = getenv("TEZHIP_UNALIGNED") != NULL;
    // A portability-subset device reads attributes past their stride, and takes stride 0,
    // only with vertexAttributeAccessBeyondStride enabled.
    VkPhysicalDevicePortabilitySubsetFeaturesKHR portability = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR};
    if (needs_subset) {
        VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &portability};
        vkGetPhysicalDeviceFeatures2(adapter, &query);
        if (!portability.vertexAttributeAccessBeyondStride) {
            fprintf(stderr, "needs vertexAttributeAccessBeyondStride\n");
            return 1;
        }
        portability = (VkPhysicalDevicePortabilitySubsetFeaturesKHR){.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR,
            .vertexAttributeAccessBeyondStride = VK_TRUE};
    }
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = needs_subset ? &portability : NULL,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 2 : 1, .ppEnabledExtensionNames = device_extension_names, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // The attachments.
    VkImage images[2];
    VkDeviceMemory image_memory[2];
    VkImageView views[2];
    const VkFormat formats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT_S8_UINT};
    for (int i = 0; i < 2; ++i) {
        VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = formats[i],
            .extent = {size, size, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | (i ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)};
        CHECK(vkCreateImage(dev, &ic, NULL, &images[i]));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(dev, images[i], &req);
        image_memory[i] = bind(req, 0);
        CHECK(vkBindImageMemory(dev, images[i], image_memory[i], 0));
        VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = images[i], .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = formats[i], .subresourceRange = {i ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_COLOR_BIT,
            0, 1, 0, 1}};
        CHECK(vkCreateImageView(dev, &vc, NULL, &views[i]));
    }
    VkAttachmentDescription attachments[2] = {
        {.format = formats[0], .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
         .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
         .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        {.format = formats[1], .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
         .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE,
         .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL}};
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, depth_ref = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref, .pDepthStencilAttachment = &depth_ref};
    const VkPipelineStageFlags attachment_stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags attachment_access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkSubpassDependency dependencies[2] = {
        {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0, .srcStageMask = attachment_stages, .dstStageMask = attachment_stages,
         .dstAccessMask = attachment_access},
        {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = attachment_stages,
         .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT, .srcAccessMask = attachment_access, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT}};
    VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = attachments,
        .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 2, .pDependencies = dependencies};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &rc, NULL, &pass));
    VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 2,
        .pAttachments = views, .width = size, .height = size, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &fc, NULL, &framebuffer));

    VkPushConstantRange range = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo plc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &range};
    VkPipelineLayout layout, empty_layout;
    CHECK(vkCreatePipelineLayout(dev, &plc, NULL, &layout));
    VkPipelineLayoutCreateInfo elc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    CHECK(vkCreatePipelineLayout(dev, &elc, NULL, &empty_layout));
    VkShaderModule quad_vert = shader(argv[1]), quad_frag = shader(argv[2]), vformat_vert = shader(argv[3]), vformat_frag = shader(argv[4]);
    const VkDynamicState bias_dynamic[] = {VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_LINE_WIDTH};
    const VkDynamicState blend_dynamic[] = {VK_DYNAMIC_STATE_BLEND_CONSTANTS};
    const VkDynamicState stencil_dynamic[] = {VK_DYNAMIC_STATE_STENCIL_REFERENCE};
    const VkDynamicState write_dynamic[] = {VK_DYNAMIC_STATE_STENCIL_WRITE_MASK};
    const VkDynamicState compare_dynamic[] = {VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK};
    const VkDynamicState viewport_dynamic[] = {VK_DYNAMIC_STATE_VIEWPORT};
    const uint32_t pair_stride = getenv("TEZHIP_BEYOND_STRIDE") && atoi(getenv("TEZHIP_BEYOND_STRIDE")) == 1 ? 4 : 8;
    VkVertexInputBindingDescription vertex_bindings[3] = {{0, 16, VK_VERTEX_INPUT_RATE_VERTEX},
        {1, pair_stride, VK_VERTEX_INPUT_RATE_VERTEX}, {2, 0, VK_VERTEX_INPUT_RATE_VERTEX}};
    VkVertexInputAttributeDescription vertex_attributes[4] = {{0, 0, VK_FORMAT_R16G16_SFLOAT, unaligned ? 6 : 0},
        {1, 0, VK_FORMAT_R8G8B8A8_UNORM, unaligned ? 2 : 4}, {2, 1, VK_FORMAT_R32G32_SINT, 0}, {3, 2, VK_FORMAT_R32_SINT, 0}};
    VkPipelineVertexInputStateCreateInfo vertex_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 3, .pVertexBindingDescriptions = vertex_bindings, .vertexAttributeDescriptionCount = 4,
        .pVertexAttributeDescriptions = vertex_attributes};
    enum { plain, static_bias, dynamic_bias, lines, clamped, blended, stenciled, vertex_formats, write_masked, compare_masked,
        flipped, culled, discarded, pipeline_count };
    VkPipeline pipelines[pipeline_count] = {
        make_pipeline(pass, layout, (State){quad_vert, quad_frag, NULL, VK_POLYGON_MODE_FILL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0}),
        make_pipeline(pass, layout, (State){quad_vert, quad_frag, NULL, VK_POLYGON_MODE_FILL, 0, 1, 1024, 0, 0, 0, NULL, 0, 0, 0}),
        make_pipeline(pass, layout, (State){quad_vert, quad_frag, NULL, VK_POLYGON_MODE_FILL, 0, 1, 0, 0, 0, 0, bias_dynamic, 2, 0, 0}),
        make_pipeline(pass, layout, (State){quad_vert, quad_frag, NULL, VK_POLYGON_MODE_LINE, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0}),
        make_pipeline(pass, layout, (State){quad_vert, quad_frag, NULL, VK_POLYGON_MODE_FILL, 1, 0, 0, 0, 0, 0, NULL, 0, 0, 0}),
        make_pipeline(pass, layout, (State){quad_vert, quad_frag, NULL, VK_POLYGON_MODE_FILL, 0, 0, 0, 0, 1, 0, blend_dynamic, 1, 0, 0}),
        make_pipeline(pass, layout, (State){quad_vert, quad_frag, NULL, VK_POLYGON_MODE_FILL, 0, 0, 0, 0, 0, 1, stencil_dynamic, 1, 0, 0}),
        make_pipeline(pass, empty_layout, (State){vformat_vert, vformat_frag, &vertex_input, VK_POLYGON_MODE_FILL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, 0}),
        make_pipeline(pass, layout, (State){quad_vert, quad_frag, NULL, VK_POLYGON_MODE_FILL, 0, 0, 0, 0, 0, 2, write_dynamic, 1, 0, 0}),
        make_pipeline(pass, layout, (State){quad_vert, quad_frag, NULL, VK_POLYGON_MODE_FILL, 0, 0, 0, 0, 0, 3, compare_dynamic, 1, 0, 0}),
        make_pipeline(pass, layout, (State){quad_vert, quad_frag, NULL, VK_POLYGON_MODE_FILL, 0, 0, 0, 0, 0, 0, viewport_dynamic, 1, 0, 0}),
        make_pipeline(pass, layout, (State){quad_vert, quad_frag, NULL, VK_POLYGON_MODE_FILL, 0, 0, 0, 0, 0, 0, NULL, 0,
            VK_CULL_MODE_FRONT_AND_BACK, 0}),
        make_pipeline(pass, layout, (State){quad_vert, quad_frag, NULL, VK_POLYGON_MODE_FILL, 0, 0, 0, 0, 0, 0, NULL, 0, 0, VK_TRUE})};

    // The vertex buffer: cell (1,2)'s two triangles, 16 bytes a vertex, then the pairs'
    // binding (30 and 40 alternating: each vertex's pair sums to 70) and the stride-0 one's.
    typedef struct { uint16_t position[2]; uint8_t color[4]; int32_t value; int32_t pad; } Vertex;
    const float corners[6][2] = {{-0.5f, 0}, {0, 0}, {-0.5f, 0.5f}, {0, 0}, {0, 0.5f}, {-0.5f, 0.5f}};
    VkBufferCreateInfo vbc = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sizeof(Vertex) * 6 + 96, .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT};
    VkBuffer vertices;
    CHECK(vkCreateBuffer(dev, &vbc, NULL, &vertices));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, vertices, &req);
    VkDeviceMemory vertex_memory = bind(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, vertices, vertex_memory, 0));
    Vertex *vertex_data;
    CHECK(vkMapMemory(dev, vertex_memory, 0, VK_WHOLE_SIZE, 0, (void **)&vertex_data));
    for (int v = 0; v < 6; ++v) {
        Vertex x = {{half_of(corners[v][0]), half_of(corners[v][1])}, {10, 200, 30, 255}, 11, 0};
        vertex_data[v] = x;
        if (unaligned) {
            uint8_t *bytes = (uint8_t *)&vertex_data[v];
            memset(bytes, 0xee, sizeof x);
            memcpy(bytes + 2, x.color, sizeof x.color);
            memcpy(bytes + 6, x.position, sizeof x.position);
        }
    }
    int32_t *pairs = (int32_t *)(vertex_data + 6);
    for (int k = 0; k < 16; ++k) pairs[k] = k % 2 ? 40 : 30;
    int32_t *constant_values = pairs + 16;
    for (int k = 0; k < 8; ++k) constant_values[k] = k == 0 ? 7 : 100 + k;

    enum { color_at = 0, depth_at = size * size * 4, stencil_at = depth_at + size * size * 4, total = stencil_at + size * size };
    VkBufferCreateInfo bc = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = total, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer readback;
    CHECK(vkCreateBuffer(dev, &bc, NULL, &readback));
    vkGetBufferMemoryRequirements(dev, readback, &req);
    VkDeviceMemory readback_memory = bind(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, readback, readback_memory, 0));
    uint8_t *mapped;
    CHECK(vkMapMemory(dev, readback_memory, 0, VK_WHOLE_SIZE, 0, (void **)&mapped));

    VkCommandPoolCreateInfo cpc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &cpc, NULL, &command_pool));
    VkCommandBufferAllocateInfo cba = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &cba, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkClearValue clears[2];
    memset(clears, 0, sizeof clears);
    clears[1].depthStencil = (VkClearDepthStencilValue){1, 0};
    VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {size, size}}, .clearValueCount = 2, .pClearValues = clears};
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    const VkShaderStageFlags pushed = range.stageFlags;
#define DRAW(pipeline, quad) do { Push p_ = (quad); vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[pipeline]); \
    vkCmdPushConstants(cmd, layout, pushed, 0, sizeof p_, &p_); vkCmdDraw(cmd, 6, 1, 0, 0); } while (0)
    DRAW(plain, cell_quad(0, 0, 1, 0, 0, 1, 0.25f));
    DRAW(static_bias, cell_quad(1, 0, 1, 0, 0, 1, 0.25f));
    vkCmdSetDepthBias(cmd, 1e6f, 0.01f, 0);
    vkCmdSetLineWidth(cmd, 1);
    DRAW(dynamic_bias, cell_quad(2, 0, 1, 0, 0, 1, 0.25f));
    VkClearAttachment green = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = 0, .clearValue = {.color = {{0, 1, 0, 1}}}};
    VkClearRect green_rect = {{{3 * cell, 1 * cell}, {cell, cell}}, 0, 1};
    vkCmdClearAttachments(cmd, 1, &green, 1, &green_rect);
    {
        Push p = cell_quad(3, 0, 1, 0, 0, 1, 0.25f);
        vkCmdPushConstants(cmd, layout, pushed, 0, sizeof p, &p);
        vkCmdDraw(cmd, 6, 1, 0, 0);
    }
    {
        // Two texels inside the cell, so no line lies on its border.
        Push inset = cell_quad(0, 1, 1, 1, 1, 1, 0.25f);
        inset.rect[0] += 0.0625f, inset.rect[1] += 0.0625f, inset.rect[2] -= 0.0625f, inset.rect[3] -= 0.0625f;
        DRAW(lines, inset);
    }
    DRAW(clamped, cell_quad(1, 1, 0, 0, 1, 1, 1.5f));
    const float constants[4] = {0.25f, 0.75f, 1, 1};
    vkCmdSetBlendConstants(cmd, constants);
    DRAW(blended, cell_quad(2, 1, 1, 1, 1, 1, 0.25f));
    vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 0x5a);
    DRAW(stenciled, cell_quad(0, 2, 1, 1, 0, 1, 0.25f));
    DRAW(stenciled, cell_quad(3, 2, 0, 0, 0, 1, 0.25f));
    vkCmdSetStencilWriteMask(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 0x3c);
    DRAW(write_masked, cell_quad(2, 2, 0, 1, 1, 1, 0.25f));
    vkCmdSetStencilCompareMask(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 0x0f);
    DRAW(compare_masked, cell_quad(3, 2, 1, 1, 0, 1, 0.25f));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[vertex_formats]);
    VkDeviceSize zero = 0;
    VkBuffer vertex_buffers[3] = {vertices, vertices, vertices};
    VkDeviceSize vertex_offsets[3] = {zero, sizeof(Vertex) * 6, sizeof(Vertex) * 6 + 64};
    vkCmdBindVertexBuffers(cmd, 0, 3, vertex_buffers, vertex_offsets);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    // A flipped viewport: cell row 0 lands in row 3.
    VkViewport flip = {0, size, size, -(float)size, 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &flip);
    DRAW(flipped, cell_quad(0, 0, 1, 0, 0, 1, 0.25f));
    {
        Push top_half = cell_quad(1, 0, 0, 0, 1, 1, 0.25f);
        top_half.rect[3] = top_half.rect[1] + 0.25f;
        DRAW(flipped, top_half);
    }
    DRAW(culled, cell_quad(2, 3, 1, 1, 1, 1, 0.25f));
    DRAW(discarded, cell_quad(2, 3, 1, 0, 1, 1, 0.25f));
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy copies[3] = {
        {.bufferOffset = color_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {size, size, 1}},
        {.bufferOffset = depth_at, .imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, .imageExtent = {size, size, 1}},
        {.bufferOffset = stencil_at, .imageSubresource = {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1}, .imageExtent = {size, size, 1}}};
    vkCmdCopyImageToBuffer(cmd, images[0], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &copies[0]);
    vkCmdCopyImageToBuffer(cmd, images[1], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 2, &copies[1]);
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

    int wrong = 0;
#define EXPECT(cond, ...) do { if (!(cond) && wrong++ < 16) fprintf(stderr, __VA_ARGS__); } while (0)
    // A constant bias of 1024 at depth 0.25 is 1024 * 2^-25 on a float depth format, within
    // a factor of two for an implementation's minimum resolvable difference.
    const float bias = 1024.0f / 33554432.0f;
    int line_texels = 0;
    for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
        const int t = y * size + x, cx = x / cell, cy = y / cell, ix = x % cell, iy = y % cell;
        const uint8_t *c = mapped + color_at + 4 * t;
        float d;
        memcpy(&d, mapped + depth_at + 4 * t, 4);
        const uint8_t s = mapped[stencil_at + t];
        uint8_t want[4] = {0, 0, 0, 0};
        float want_depth = 1;
        uint8_t want_stencil = 0;
        if (cy == 0) {
            want[0] = 255, want[3] = 255;
            if (cx == 1) EXPECT(d >= 0.25f + 0.5f * bias && d <= 0.25f + 2 * bias, "static bias (%d,%d): depth %.9g\n", x, y, d);
            else if (cx >= 2) EXPECT(fabsf(d - 0.26f) < 1e-6f, "dynamic bias (%d,%d): depth %.9g, expected 0.26\n", x, y, d);
            else EXPECT(d == 0.25f, "no bias (%d,%d): depth %.9g\n", x, y, d);
            want_depth = -1;
        } else if (cx == 3 && cy == 1) {
            want[1] = 255, want[3] = 255;
        } else if (cx == 0 && cy == 3) {
            // The flipped viewport's red quad.
            want[0] = 255, want[3] = 255;
            want_depth = 0.25f;
        } else if (cx == 1 && cy == 3 && iy >= cell / 2) {
            // The top half of cell (1,0), flipped into the bottom half of (1,3).
            want[2] = 255, want[3] = 255;
            want_depth = 0.25f;
        } else if (cx == 0 && cy == 1) {
            // Lines: count the texels drawn; texels well inside the quad stay black.
            if (c[0] == 255) ++line_texels;
            const int inside = ix >= 3 && ix <= 12 && iy >= 3 && iy <= 12 && abs(ix + iy - 15) > 2;
            if (inside) EXPECT(c[0] == 0 && c[3] == 0, "lines (%d,%d): inside texel drawn\n", x, y);
            continue;
        } else if (cx == 1 && cy == 1) {
            want[2] = 255, want[3] = 255;
        } else if (cx == 2 && cy == 1) {
            want[0] = 64, want[1] = 191, want[2] = 255, want[3] = 255;
            want_depth = 0.25f;
        } else if (cx == 0 && cy == 2) {
            want[0] = 255, want[1] = 255, want[3] = 255;
            want_depth = 0.25f;
            want_stencil = 0x5a;
        } else if (cx == 1 && cy == 2) {
            want[0] = 10, want[1] = 200, want[2] = 30, want[3] = 77;
            want_depth = 0.25f;
        } else if (cx == 2 && cy == 2) {
            want[1] = 255, want[2] = 255, want[3] = 255;
            want_depth = 0.25f;
            want_stencil = 0x3c;
        } else if (cx == 3 && cy == 2) {
            want[0] = 255, want[1] = 255, want[3] = 255;
            want_depth = 0.25f;
            want_stencil = 0x5a;
        }
        for (int k = 0; k < 4; ++k)
            EXPECT(abs(c[k] - want[k]) <= 1, "color (%d,%d) channel %d: got %u, expected %u\n", x, y, k, c[k], want[k]);
        if (want_depth >= 0) EXPECT(d == want_depth, "depth (%d,%d): got %.9g, expected %g\n", x, y, d, want_depth);
        EXPECT(s == want_stencil, "stencil (%d,%d): got %u, expected %u\n", x, y, s, want_stencil);
    }
    EXPECT(line_texels > 16 && line_texels < cell * cell / 2, "lines: %d texels drawn\n", line_texels);

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyBuffer(dev, readback, NULL);
    vkFreeMemory(dev, readback_memory, NULL);
    vkDestroyBuffer(dev, vertices, NULL);
    vkFreeMemory(dev, vertex_memory, NULL);
    for (int p = 0; p < pipeline_count; ++p) vkDestroyPipeline(dev, pipelines[p], NULL);
    VkShaderModule modules[4] = {quad_vert, quad_frag, vformat_vert, vformat_frag};
    for (int m = 0; m < 4; ++m) vkDestroyShaderModule(dev, modules[m], NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyPipelineLayout(dev, empty_layout, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    for (int i = 0; i < 2; ++i) {
        vkDestroyImageView(dev, views[i], NULL);
        vkDestroyImage(dev, images[i], NULL);
        vkFreeMemory(dev, image_memory[i], NULL);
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
    printf("state: depth bias, lines, depth clamp, dynamic blend constants and stencil reference, and vertex formats drawn\n");
    return 0;
}
