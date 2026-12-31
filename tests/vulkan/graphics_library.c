// Graphics pipeline libraries (VK_EXT_graphics_pipeline_library) on a Vulkan driver, every texel of
// a 16x16 RGBA32_SFLOAT target checked, in three modes:
//  - pass: four libraries, one a part (the vertex input interface; pre-rasterization with
//    graphics_library.vert; the fragment shader with graphics_library.frag; the fragment output
//    interface), made with a render pass and linked. The shader modules, the two stages' layouts
//    (independent sets: set 0 alone and set 1 alone, the other set VK_NULL_HANDLE; each set's layout
//    names its own stage) and the render pass are destroyed before linking, and drawing uses a
//    compatible render pass made after them (the libraries live as long as the pipeline, as Vulkan
//    asks); the pipeline links with a layout of both sets;
//  - rendering: the same under dynamic rendering (VkPipelineRenderingCreateInfo);
//  - nested: as pass, but the vertex input and pre-rasterization libraries are first linked into a
//    library of their own, which the pipeline then links with the other two.
// The quad covers x in [-1, 0], moved right by 0.5 by set 0: columns 4-11 of every row hold set 1's
// base color plus set 0's tint, (0.75, 0.75, 0.125, 1), the others the clear color, zeros.
//
// TEZHIP_ROBUST=1 enables robustBufferAccess, as DXVK does (Tezhip Metal's vertex stages then pull
// their attributes: a fast link takes its library's stage, which fetches as the pipeline's layout says
// at run time). TEZHIP_LINK_OPTIMIZED=1 links with VK_PIPELINE_CREATE_LINK_TIME_OPTIMIZATION_BIT_EXT
// (the libraries made with _RETAIN_LINK_TIME_OPTIMIZATION_INFO_BIT_EXT), which on a robust device
// translates the vertex stage for the vertex input's formats instead.
//
// TEZHIP_GPL_TIMES=1 prints how long making the libraries and linking them took, in microseconds,
// linking a second after making them (as an application making libraries ahead links later).
//
// usage: vulkan_graphics_library VERT.spv FRAG.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 16, pixels = side * side };
static const VkFormat color_format = VK_FORMAT_R32G32B32A32_SFLOAT;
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

static VkRenderPass make_pass(void) {
    VkAttachmentDescription attachment = {.format = color_format, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkAttachmentReference reference = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &reference};
    VkSubpassDependency dependencies[2] = {
        {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT},
        {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT}};
    VkRenderPassCreateInfo info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &attachment,
        .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 2, .pDependencies = dependencies};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &info, NULL, &pass));
    return pass;
}

// A library of `parts` from `info` (its flags and pNext kept).
static VkPipeline library(VkGraphicsPipelineLibraryFlagsEXT parts, VkGraphicsPipelineCreateInfo info) {
    VkGraphicsPipelineLibraryCreateInfoEXT gpl = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT,
        .pNext = info.pNext, .flags = parts};
    info.pNext = &gpl;
    info.flags |= VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
    if (getenv("TEZHIP_LINK_OPTIMIZED")) info.flags |= VK_PIPELINE_CREATE_RETAIN_LINK_TIME_OPTIMIZATION_INFO_BIT_EXT;
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &info, NULL, &pipeline));
    return pipeline;
}

// A pipeline (or, with VK_PIPELINE_CREATE_LIBRARY_BIT_KHR in `flags`, a library) linking `count` libraries.
static VkPipeline link_libraries(const VkPipeline *libraries, uint32_t count, VkPipelineLayout layout, VkPipelineCreateFlags flags) {
    VkPipelineLibraryCreateInfoKHR linked = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR, .libraryCount = count,
        .pLibraries = libraries};
    // No VkGraphicsPipelineLibraryCreateInfoEXT: a library (or pipeline) linking libraries then has no
    // parts of its own.
    VkGraphicsPipelineCreateInfo info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &linked, .flags = flags,
        .layout = layout};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &info, NULL, &pipeline));
    return pipeline;
}

static double now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e6 + (double)t.tv_nsec / 1e3;
}

enum { mode_pass, mode_rendering, mode_nested };
static const char *mode_names[3] = {"render pass", "dynamic rendering", "a library of libraries"};

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr, "usage: %s VERT.spv FRAG.spv\n", argv[0]); return 2; }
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip graphics pipeline libraries",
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

    // Graphics pipeline libraries, and dynamic rendering (with the extensions it needs on Vulkan 1.1).
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *wanted[5] = {VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME, VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME,
        VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME, VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME};
    const char *names[8];
    uint32_t name_count = 0;
    for (int i = 0; i < 5; ++i) {
        if (!has_extension(device_extensions, device_count, wanted[i])) { fprintf(stderr, "no %s\n", wanted[i]); return 1; }
        names[name_count++] = wanted[i];
    }
    // Those create_renderpass2 needs, where a device of Vulkan 1.0 lists them.
    const char *optional[3] = {"VK_KHR_portability_subset", VK_KHR_MULTIVIEW_EXTENSION_NAME, VK_KHR_MAINTENANCE2_EXTENSION_NAME};
    for (int i = 0; i < 3; ++i) if (has_extension(device_extensions, device_count, optional[i])) names[name_count++] = optional[i];
    free(device_extensions);
    VkPhysicalDeviceDynamicRenderingFeaturesKHR rendering_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR,
        .dynamicRendering = VK_TRUE};
    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT library_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT, .pNext = &rendering_features,
        .graphicsPipelineLibrary = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    const VkPhysicalDeviceFeatures core_features = {.robustBufferAccess = getenv("TEZHIP_ROBUST") ? VK_TRUE : VK_FALSE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &library_features, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names,
        .pEnabledFeatures = &core_features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    PFN_vkCmdBeginRenderingKHR begin_rendering = (PFN_vkCmdBeginRenderingKHR)vkGetDeviceProcAddr(dev, "vkCmdBeginRenderingKHR");
    PFN_vkCmdEndRenderingKHR end_rendering = (PFN_vkCmdEndRenderingKHR)vkGetDeviceProcAddr(dev, "vkCmdEndRenderingKHR");
    if (!begin_rendering || !end_rendering) { fprintf(stderr, "no vkCmdBeginRenderingKHR\n"); return 1; }

    // The target, its readback, the quad, and the two sets (one uniform buffer each).
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = color_format,
        .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage target;
    CHECK(vkCreateImage(dev, &image_info, NULL, &target));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, target, &req);
    VkDeviceMemory target_memory = bind(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    CHECK(vkBindImageMemory(dev, target, target_memory, 0));
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = target, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = color_format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &view));
    Buffer readback = make_buffer(pixels * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Buffer vertices = make_buffer(6 * 8, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    const float quad[12] = {-1, -1, 0, -1, -1, 1, 0, -1, 0, 1, -1, 1};
    memcpy(vertices.mapped, quad, sizeof quad);
    Buffer uniforms[2] = {make_buffer(256, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT), make_buffer(256, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)};
    const float shift_block[8] = {0.5f, 0.25f, 0.125f, 0.0f, 0.5f, 0.0f, 0.0f, 0.0f};
    const float base_block[4] = {0.25f, 0.5f, 0.0f, 1.0f};
    memcpy(uniforms[0].mapped, shift_block, sizeof shift_block);
    memcpy(uniforms[1].mapped, base_block, sizeof base_block);
    // Set 0 the vertex stage's, set 1 the fragment stage's.
    VkDescriptorSetLayout both[2];
    for (int k = 0; k < 2; ++k) {
        VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, k == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
        VkDescriptorSetLayoutCreateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &binding};
        CHECK(vkCreateDescriptorSetLayout(dev, &set_info, NULL, &both[k]));
    }
    VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2, .poolSizeCount = 1,
        .pPoolSizes = &pool_size};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 2, .pSetLayouts = both};
    VkDescriptorSet sets[2];
    CHECK(vkAllocateDescriptorSets(dev, &allocate, sets));
    for (int k = 0; k < 2; ++k) {
        VkDescriptorBufferInfo buffer_info = {uniforms[k].buffer, 0, 32};
        VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[k], .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &buffer_info};
        vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);
    }
    // The pipeline's layout of both sets, and each stage's of its own set alone (independent sets).
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .flags = VK_PIPELINE_LAYOUT_CREATE_INDEPENDENT_SETS_BIT_EXT, .setLayoutCount = 2, .pSetLayouts = both};
    VkPipelineLayout full_layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &full_layout));
    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &cmd));

    int failures = 0;
    for (int mode = mode_pass; mode <= mode_nested; ++mode) {
        const int dynamic = mode == mode_rendering;
        VkRenderPass made_pass = dynamic ? VK_NULL_HANDLE : make_pass();
        VkShaderModule vert = shader(argv[1]), frag = shader(argv[2]);
        VkDescriptorSetLayout pre_sets[2] = {both[0], VK_NULL_HANDLE}, frag_sets[2] = {VK_NULL_HANDLE, both[1]};
        VkPipelineLayout pre_layout, frag_layout;
        layout_info.pSetLayouts = pre_sets;
        CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &pre_layout));
        layout_info.pSetLayouts = frag_sets;
        CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &frag_layout));
        layout_info.pSetLayouts = both;

        VkPipelineRenderingCreateInfoKHR rendering = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR,
            .colorAttachmentCount = 1, .pColorAttachmentFormats = &color_format};
        const VkGraphicsPipelineCreateInfo common = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
            .pNext = dynamic ? &rendering : NULL, .renderPass = made_pass};
        VkVertexInputBindingDescription vertex_binding = {0, 8, VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attribute = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
        VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vertex_binding, .vertexAttributeDescriptionCount = 1,
            .pVertexAttributeDescriptions = &attribute};
        VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        VkViewport viewport = {0, 0, side, side, 0, 1};
        VkRect2D scissor = {{0, 0}, {side, side}};
        VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
            .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
        VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
        VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
        VkPipelineDepthStencilStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
        VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &blend};
        VkPipelineShaderStageCreateInfo vert_stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vert, .pName = "main"};
        VkPipelineShaderStageCreateInfo frag_stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag, .pName = "main"};

        const double made_at = now_us();
        VkGraphicsPipelineCreateInfo info = common;
        info.pVertexInputState = &vi;
        info.pInputAssemblyState = &ia;
        VkPipeline vertex_input = library(VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT, info);
        info = common;
        info.stageCount = 1;
        info.pStages = &vert_stage;
        info.layout = pre_layout;
        info.pViewportState = &vp;
        info.pRasterizationState = &rs;
        VkPipeline pre = library(VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT, info);
        info = common;
        info.stageCount = 1;
        info.pStages = &frag_stage;
        info.layout = frag_layout;
        info.pMultisampleState = &ms;
        info.pDepthStencilState = &ds;
        VkPipeline fragment = library(VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT, info);
        info = common;
        info.pMultisampleState = &ms;
        info.pColorBlendState = &cb;
        VkPipeline output = library(VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT, info);
        const double libraries_us = now_us() - made_at;
        // What the libraries were made from goes before they are linked.
        vkDestroyShaderModule(dev, vert, NULL);
        vkDestroyShaderModule(dev, frag, NULL);
        vkDestroyPipelineLayout(dev, pre_layout, NULL);
        vkDestroyPipelineLayout(dev, frag_layout, NULL);
        if (made_pass) vkDestroyRenderPass(dev, made_pass, NULL);
        VkPipeline libraries[4] = {vertex_input, pre, fragment, output};
        uint32_t library_count = 4;
        VkPipeline nested = VK_NULL_HANDLE;
        if (mode == mode_nested) {
            VkPipeline first[2] = {vertex_input, pre};
            nested = link_libraries(first, 2, full_layout, VK_PIPELINE_CREATE_LIBRARY_BIT_KHR |
                (getenv("TEZHIP_LINK_OPTIMIZED") ? VK_PIPELINE_CREATE_RETAIN_LINK_TIME_OPTIMIZATION_INFO_BIT_EXT : 0));
            libraries[0] = nested;
            libraries[1] = fragment;
            libraries[2] = output;
            library_count = 3;
        }
        if (getenv("TEZHIP_GPL_TIMES")) sleep(1);
        const double link_at = now_us();
        VkPipeline pipeline = link_libraries(libraries, library_count, full_layout,
            getenv("TEZHIP_LINK_OPTIMIZED") ? VK_PIPELINE_CREATE_LINK_TIME_OPTIMIZATION_BIT_EXT : 0);
        if (getenv("TEZHIP_GPL_TIMES"))
            printf("%s: libraries %.0f us, link %.0f us\n", mode_names[mode], libraries_us, now_us() - link_at);

        // Draw with a compatible render pass made now, or under dynamic rendering.
        VkRenderPass pass = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        if (!dynamic) {
            pass = make_pass();
            VkFramebufferCreateInfo fb_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 1,
                .pAttachments = &view, .width = side, .height = side, .layers = 1};
            CHECK(vkCreateFramebuffer(dev, &fb_info, NULL, &framebuffer));
        }
        VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        CHECK(vkBeginCommandBuffer(cmd, &begin));
        VkClearValue clear = {.color = {.float32 = {0, 0, 0, 0}}};
        if (dynamic) {
            VkImageMemoryBarrier to_color = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = target,
                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL,
                1, &to_color);
            VkRenderingAttachmentInfoKHR attachment = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR, .imageView = view,
                .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue = clear};
            VkRenderingInfoKHR rendering_info = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO_KHR, .renderArea = {{0, 0}, {side, side}},
                .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &attachment};
            begin_rendering(cmd, &rendering_info);
        } else {
            VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
                .framebuffer = framebuffer, .renderArea = {{0, 0}, {side, side}}, .clearValueCount = 1, .pClearValues = &clear};
            vkCmdBeginRenderPass(cmd, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
        }
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, full_layout, 0, 2, sets, 0, NULL);
        VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &vertices.buffer, &zero);
        vkCmdDraw(cmd, 6, 1, 0, 0);
        if (dynamic) {
            end_rendering(cmd);
            VkImageMemoryBarrier to_transfer = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = target, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
                1, &to_transfer);
        } else {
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

        const float *got = (const float *)readback.mapped;
        int wrong = 0;
        for (int p = 0; p < pixels; ++p) {
            const int x = p % side, inside = x >= 4 && x < 12;
            const float want[4] = {inside ? 0.75f : 0, inside ? 0.75f : 0, inside ? 0.125f : 0, inside ? 1.0f : 0};
            if (memcmp(got + 4 * p, want, sizeof want) && wrong++ < 4)
                fprintf(stderr, "%s: texel (%d, %d): got %g %g %g %g\n", mode_names[mode], x, p / side, got[4 * p], got[4 * p + 1],
                    got[4 * p + 2], got[4 * p + 3]);
        }
        if (wrong) { fprintf(stderr, "%s: %d texels wrong\n", mode_names[mode], wrong); ++failures; }
        memset(readback.mapped, 0xff, pixels * 16);
        vkDestroyPipeline(dev, pipeline, NULL);
        if (nested) vkDestroyPipeline(dev, nested, NULL);
        vkDestroyPipeline(dev, vertex_input, NULL);
        vkDestroyPipeline(dev, pre, NULL);
        vkDestroyPipeline(dev, fragment, NULL);
        vkDestroyPipeline(dev, output, NULL);
        if (framebuffer) vkDestroyFramebuffer(dev, framebuffer, NULL);
        if (pass) vkDestroyRenderPass(dev, pass, NULL);
    }

    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipelineLayout(dev, full_layout, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyDescriptorSetLayout(dev, both[0], NULL);
    vkDestroyDescriptorSetLayout(dev, both[1], NULL);
    drop_buffer(uniforms[0]);
    drop_buffer(uniforms[1]);
    drop_buffer(vertices);
    drop_buffer(readback);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, target, NULL);
    vkFreeMemory(dev, target_memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy) destroy(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) return 1;
    printf("graphics pipeline libraries: four parts linked under a render pass, dynamic rendering and a library of libraries, "
        "their modules, layouts and render pass gone first, on %s\n", props.deviceName);
    return 0;
}
