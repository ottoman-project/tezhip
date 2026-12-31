// Shader objects (VK_EXT_shader_object) on a Vulkan driver, every texel of a 16x16 RGBA8_UNORM target
// cleared to 64s checked, rendering dynamically. A vertex and a fragment shader (raster_dynamic.vert,
// .frag: positions from vkCmdSetVertexInputEXT's layout, the push constant's color), every state set
// by command, draw:
//  - columns 0-7: a triangle list, red;
//  - columns 8-15 of rows 0-7: a triangle strip (another topology of the class, the same link), green;
//  - columns 8-15 of rows 8-15: a list blended additively (ONE, ONE, ADD) of (0, 0, 128, 128) over the
//    clear: (64, 64, 192, 192);
// then shaders made again from both shaders' binaries (vkGetShaderBinaryDataEXT, which first returns
// VK_INCOMPLETE for too small a size, writes nothing and sets the size to 0) draw columns 0-7 of rows 8-15 blue. A binary
// with its first word changed makes no shader (VK_INCOMPATIBLE_SHADER_BINARY_EXT, its handle null).
// Then both shaders made again as a linked set (VK_SHADER_CREATE_LINK_STAGE_BIT_EXT), while the
// command buffer records (after the draws above linked for its rendering, so Tezhip prelinks the set
// for that rendering's formats), draw rows 4-7 of columns 0-7 cyan.
// A compute shader (shader_object.comp) writes 100 + i to word i of a buffer for i in 0-3.
//
// Given patch_points.c's four shaders too (tessellationShader enabled, the first draws binding null
// tessellation shaders), tessellation shader objects draw that test's patches into a 16x8 target
// cleared to 64s: two of 4 control points (columns 0-3, 4-7) and two of 6 (8-11, 12-15) whose sizes
// vkCmdSetPatchControlPointsEXT sets, each red by its gl_PatchVerticesIn (128 and 192), every texel
// checked.
//
// usage: vulkan_shader_object VERT.spv FRAG.spv COMP.spv [PATCH.vert.spv PATCH.tesc.spv PATCH.tese.spv PATCH.frag.spv]
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 16, pixels = side * side };
static const VkFormat color_format = VK_FORMAT_R8G8B8A8_UNORM;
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

static void *code_of(const char *path, size_t *bytes) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END);
    *bytes = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *code = malloc(*bytes);
    if (!code || fread(code, 1, *bytes, f) != *bytes) exit(1);
    fclose(f);
    return code;
}

#define LOAD(name) PFN_##name name = (PFN_##name)vkGetDeviceProcAddr(dev, #name); \
    if (!name) { fprintf(stderr, "no %s\n", #name); return 1; }

typedef struct { float x, y, z; } Vertex;
static Vertex at(float x, float y) { return (Vertex){x / 8.0f - 1.0f, y / 8.0f - 1.0f, 0.5f}; }

int main(int argc, char **argv) {
    if (argc != 4 && argc != 8) { fprintf(stderr, "usage: %s VERT.spv FRAG.spv COMP.spv [PATCH VERT TESC TESE FRAG .spv]\n", argv[0]); return 2; }
    const int tessellated = argc == 8;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip shader objects",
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

    // Shader objects, with dynamic rendering.
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *names[4] = {VK_EXT_SHADER_OBJECT_EXTENSION_NAME, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME};
    uint32_t name_count = 2;
    for (uint32_t i = 0; i < name_count; ++i)
        if (!has_extension(device_extensions, device_count, names[i])) { fprintf(stderr, "no %s\n", names[i]); return 1; }
    if (has_extension(device_extensions, device_count, VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME)) {
        names[name_count++] = VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME;
        names[name_count++] = VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME;
    }
    const int subset = has_extension(device_extensions, device_count, "VK_KHR_portability_subset");
    free(device_extensions);
    const char *all_names[5];
    for (uint32_t i = 0; i < name_count; ++i) all_names[i] = names[i];
    if (subset) all_names[name_count++] = "VK_KHR_portability_subset";
    VkPhysicalDeviceShaderObjectPropertiesEXT object_props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_OBJECT_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 props2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &object_props};
    PFN_vkGetPhysicalDeviceProperties2KHR properties2 =
        (PFN_vkGetPhysicalDeviceProperties2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2KHR");
    if (!properties2) return 1;
    properties2(adapter, &props2);
    VkPhysicalDeviceDynamicRenderingFeaturesKHR rendering_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR,
        .dynamicRendering = VK_TRUE};
    VkPhysicalDeviceShaderObjectFeaturesEXT object_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_OBJECT_FEATURES_EXT,
        .pNext = &rendering_features, .shaderObject = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    const VkPhysicalDeviceFeatures core_features = {.tessellationShader = tessellated ? VK_TRUE : VK_FALSE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &object_features, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = all_names,
        .pEnabledFeatures = &core_features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    LOAD(vkCreateShadersEXT) LOAD(vkDestroyShaderEXT) LOAD(vkGetShaderBinaryDataEXT) LOAD(vkCmdBindShadersEXT)
    LOAD(vkCmdBeginRenderingKHR) LOAD(vkCmdEndRenderingKHR)
    LOAD(vkCmdSetViewportWithCountEXT) LOAD(vkCmdSetScissorWithCountEXT) LOAD(vkCmdSetCullModeEXT) LOAD(vkCmdSetFrontFaceEXT)
    LOAD(vkCmdSetPrimitiveTopologyEXT) LOAD(vkCmdSetDepthTestEnableEXT) LOAD(vkCmdSetDepthWriteEnableEXT) LOAD(vkCmdSetDepthBoundsTestEnableEXT)
    LOAD(vkCmdSetStencilTestEnableEXT) LOAD(vkCmdSetRasterizerDiscardEnableEXT) LOAD(vkCmdSetDepthBiasEnableEXT)
    LOAD(vkCmdSetPrimitiveRestartEnableEXT) LOAD(vkCmdSetVertexInputEXT) LOAD(vkCmdSetPolygonModeEXT) LOAD(vkCmdSetRasterizationSamplesEXT)
    LOAD(vkCmdSetSampleMaskEXT) LOAD(vkCmdSetAlphaToCoverageEnableEXT) LOAD(vkCmdSetColorBlendEnableEXT) LOAD(vkCmdSetColorBlendEquationEXT)
    LOAD(vkCmdSetColorWriteMaskEXT) LOAD(vkCmdSetPatchControlPointsEXT) LOAD(vkCmdSetTessellationDomainOriginEXT)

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
    Buffer readback = make_buffer(pixels * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    // The tessellated draws' 16x8 target.
    image_info.extent.height = side / 2;
    VkImage tess_target;
    CHECK(vkCreateImage(dev, &image_info, NULL, &tess_target));
    vkGetImageMemoryRequirements(dev, tess_target, &req);
    VkDeviceMemory tess_memory = bind(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    CHECK(vkBindImageMemory(dev, tess_target, tess_memory, 0));
    view_info.image = tess_target;
    VkImageView tess_view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &tess_view));
    Buffer tess_readback = make_buffer(pixels * 2, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Buffer words = make_buffer(16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

    // The vertices: 0-5 the left half, 6-9 the top right quarter as a strip, 10-15 the bottom right,
    // 16-21 the bottom left, 22-27 rows 4-7 of the left half.
    Vertex vertex_data[28] = {at(0, 0), at(8, 0), at(0, 16), at(8, 0), at(8, 16), at(0, 16),
        at(8, 0), at(16, 0), at(8, 8), at(16, 8),
        at(8, 8), at(16, 8), at(8, 16), at(16, 8), at(16, 16), at(8, 16),
        at(0, 8), at(8, 8), at(0, 16), at(8, 8), at(8, 16), at(0, 16),
        at(0, 4), at(8, 4), at(0, 8), at(8, 4), at(8, 8), at(0, 8)};
    Buffer vertices = make_buffer(sizeof vertex_data, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    memcpy(vertices.mapped, vertex_data, sizeof vertex_data);
    Buffer patches = make_buffer(20 * 8, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);

    // The shaders: the graphics ones with a push constant range for the fragment's color, the compute
    // one with a storage buffer and its base.
    VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo set_layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
        .pBindings = &binding};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_layout_info, NULL, &set_layout));
    VkPushConstantRange graphics_range = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16}, compute_range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
    size_t sizes[3];
    void *codes[3] = {code_of(argv[1], &sizes[0]), code_of(argv[2], &sizes[1]), code_of(argv[3], &sizes[2])};
    VkShaderCreateInfoEXT infos[3] = {
        {.sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT, .stage = VK_SHADER_STAGE_VERTEX_BIT, .nextStage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .codeType = VK_SHADER_CODE_TYPE_SPIRV_EXT, .codeSize = sizes[0], .pCode = codes[0], .pName = "main",
         .pushConstantRangeCount = 1, .pPushConstantRanges = &graphics_range},
        {.sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .codeType = VK_SHADER_CODE_TYPE_SPIRV_EXT, .codeSize = sizes[1], .pCode = codes[1], .pName = "main",
         .pushConstantRangeCount = 1, .pPushConstantRanges = &graphics_range},
        {.sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
         .codeType = VK_SHADER_CODE_TYPE_SPIRV_EXT, .codeSize = sizes[2], .pCode = codes[2], .pName = "main",
         .setLayoutCount = 1, .pSetLayouts = &set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &compute_range}};
    VkShaderEXT shaders[3];
    CHECK(vkCreateShadersEXT(dev, 3, infos, NULL, shaders));
    // The tessellation ones: vertex, control, evaluation, fragment.
    VkShaderEXT patch_shaders[4] = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE};
    void *patch_codes[4] = {NULL, NULL, NULL, NULL};
    const VkShaderStageFlagBits patch_stages[4] = {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,
        VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, VK_SHADER_STAGE_FRAGMENT_BIT};
    if (tessellated) {
        const VkShaderStageFlags next[4] = {VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT,
            VK_SHADER_STAGE_FRAGMENT_BIT, 0};
        VkShaderCreateInfoEXT patch_infos[4];
        for (int k = 0; k < 4; ++k) {
            size_t size = 0;
            patch_codes[k] = code_of(argv[4 + k], &size);
            patch_infos[k] = (VkShaderCreateInfoEXT){.sType = VK_STRUCTURE_TYPE_SHADER_CREATE_INFO_EXT, .stage = patch_stages[k],
                .nextStage = next[k], .codeType = VK_SHADER_CODE_TYPE_SPIRV_EXT, .codeSize = size, .pCode = patch_codes[k], .pName = "main"};
        }
        CHECK(vkCreateShadersEXT(dev, 4, patch_infos, NULL, patch_shaders));
    }
    // The graphics shaders again, from their binaries.
    int failures = 0;
    VkShaderEXT loaded[2];
    void *binaries[2];
    for (int k = 0; k < 2; ++k) {
        size_t size = 0;
        CHECK(vkGetShaderBinaryDataEXT(dev, shaders[k], &size, NULL));
        binaries[k] = malloc(size);
        memset(binaries[k], 0xab, size);
        size_t small = size - 1;
        if (vkGetShaderBinaryDataEXT(dev, shaders[k], &small, binaries[k]) != VK_INCOMPLETE || ((uint8_t *)binaries[k])[0] != 0xab || small != 0) {
            fprintf(stderr, "shader %d: a binary too small for its size is not VK_INCOMPLETE with a size of 0, or was written\n", k);
            ++failures;
        }
        CHECK(vkGetShaderBinaryDataEXT(dev, shaders[k], &size, binaries[k]));
        VkShaderCreateInfoEXT again = infos[k];
        again.codeType = VK_SHADER_CODE_TYPE_BINARY_EXT;
        again.codeSize = size;
        again.pCode = binaries[k];
        CHECK(vkCreateShadersEXT(dev, 1, &again, NULL, &loaded[k]));
        // Another format: none made.
        ((uint32_t *)binaries[k])[0] ^= 1;
        VkShaderEXT refused = (VkShaderEXT)(uintptr_t)1;
        if (vkCreateShadersEXT(dev, 1, &again, NULL, &refused) != VK_INCOMPATIBLE_SHADER_BINARY_EXT || refused != VK_NULL_HANDLE) {
            fprintf(stderr, "shader %d: a binary of another format is not VK_INCOMPATIBLE_SHADER_BINARY_EXT with a null shader\n", k);
            ++failures;
        }
    }

    VkPipelineLayoutCreateInfo graphics_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &graphics_range};
    VkPipelineLayout graphics_layout, compute_layout;
    CHECK(vkCreatePipelineLayout(dev, &graphics_layout_info, NULL, &graphics_layout));
    VkPipelineLayoutCreateInfo compute_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &compute_range};
    CHECK(vkCreatePipelineLayout(dev, &compute_layout_info, NULL, &compute_layout));
    VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
        .pPoolSizes = &pool_size};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo allocate_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &allocate_info, &set));
    VkDescriptorBufferInfo words_info = {words.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &words_info};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    const VkShaderStageFlagBits compute_stage = VK_SHADER_STAGE_COMPUTE_BIT;
    vkCmdBindShadersEXT(cmd, 1, &compute_stage, &shaders[2]);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compute_layout, 0, 1, &set, 0, NULL);
    const uint32_t base = 100;
    vkCmdPushConstants(cmd, compute_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &base);
    vkCmdDispatch(cmd, 1, 1, 1);
    VkImageMemoryBarrier to_color = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = target, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 1, &to_color);
    VkRenderingAttachmentInfoKHR color_attachment = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR, .imageView = view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = {.color = {.float32 = {64.0f / 255.0f, 64.0f / 255.0f, 64.0f / 255.0f, 64.0f / 255.0f}}}};
    VkRenderingInfoKHR rendering = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO_KHR, .renderArea = {{0, 0}, {side, side}}, .layerCount = 1,
        .colorAttachmentCount = 1, .pColorAttachments = &color_attachment};
    vkCmdBeginRenderingKHR(cmd, &rendering);
    const VkShaderStageFlagBits graphics_stages[2] = {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT};
    vkCmdBindShadersEXT(cmd, 2, graphics_stages, shaders);
    const VkShaderEXT no_shaders[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    if (tessellated) vkCmdBindShadersEXT(cmd, 2, &patch_stages[1], no_shaders);
    // Every state the draws read.
    VkViewport viewport = {0, 0, side, side, 0, 1};
    VkRect2D scissor = {{0, 0}, {side, side}};
    vkCmdSetViewportWithCountEXT(cmd, 1, &viewport);
    vkCmdSetScissorWithCountEXT(cmd, 1, &scissor);
    vkCmdSetCullModeEXT(cmd, VK_CULL_MODE_NONE);
    vkCmdSetFrontFaceEXT(cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    vkCmdSetPrimitiveTopologyEXT(cmd, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    vkCmdSetDepthTestEnableEXT(cmd, VK_FALSE);
    vkCmdSetDepthWriteEnableEXT(cmd, VK_FALSE);
    vkCmdSetDepthBoundsTestEnableEXT(cmd, VK_FALSE);
    vkCmdSetStencilTestEnableEXT(cmd, VK_FALSE);
    vkCmdSetRasterizerDiscardEnableEXT(cmd, VK_FALSE);
    vkCmdSetDepthBiasEnableEXT(cmd, VK_FALSE);
    vkCmdSetPrimitiveRestartEnableEXT(cmd, VK_FALSE);
    VkVertexInputBindingDescription2EXT vertex_binding = {.sType = VK_STRUCTURE_TYPE_VERTEX_INPUT_BINDING_DESCRIPTION_2_EXT, .binding = 0,
        .stride = sizeof(Vertex), .inputRate = VK_VERTEX_INPUT_RATE_VERTEX, .divisor = 1};
    VkVertexInputAttributeDescription2EXT attribute = {.sType = VK_STRUCTURE_TYPE_VERTEX_INPUT_ATTRIBUTE_DESCRIPTION_2_EXT, .location = 0,
        .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0};
    vkCmdSetVertexInputEXT(cmd, 1, &vertex_binding, 1, &attribute);
    vkCmdSetPolygonModeEXT(cmd, VK_POLYGON_MODE_FILL);
    vkCmdSetRasterizationSamplesEXT(cmd, VK_SAMPLE_COUNT_1_BIT);
    const VkSampleMask all_samples = 0xffffffff;
    vkCmdSetSampleMaskEXT(cmd, VK_SAMPLE_COUNT_1_BIT, &all_samples);
    vkCmdSetAlphaToCoverageEnableEXT(cmd, VK_FALSE);
    const VkBool32 off = VK_FALSE, on = VK_TRUE;
    vkCmdSetColorBlendEnableEXT(cmd, 0, 1, &off);
    const VkColorBlendEquationEXT add = {VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_ADD};
    vkCmdSetColorBlendEquationEXT(cmd, 0, 1, &add);
    const VkColorComponentFlags all = 0xf;
    vkCmdSetColorWriteMaskEXT(cmd, 0, 1, &all);
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vertices.buffer, &zero);
    const float red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1}, blue[4] = {0, 0, 1, 1}, dim[4] = {0, 0, 128.0f / 255.0f, 128.0f / 255.0f};
    vkCmdPushConstants(cmd, graphics_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, red);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdSetPrimitiveTopologyEXT(cmd, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP);
    vkCmdPushConstants(cmd, graphics_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, green);
    vkCmdDraw(cmd, 4, 1, 6, 0);
    vkCmdSetPrimitiveTopologyEXT(cmd, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    vkCmdSetColorBlendEnableEXT(cmd, 0, 1, &on);
    vkCmdPushConstants(cmd, graphics_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, dim);
    vkCmdDraw(cmd, 6, 1, 10, 0);
    vkCmdSetColorBlendEnableEXT(cmd, 0, 1, &off);
    vkCmdBindShadersEXT(cmd, 2, graphics_stages, loaded);
    vkCmdPushConstants(cmd, graphics_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, blue);
    vkCmdDraw(cmd, 6, 1, 16, 0);
    // The linked set, made now.
    VkShaderCreateInfoEXT linked_infos[2] = {infos[0], infos[1]};
    for (int k = 0; k < 2; ++k) linked_infos[k].flags = VK_SHADER_CREATE_LINK_STAGE_BIT_EXT;
    VkShaderEXT linked[2];
    CHECK(vkCreateShadersEXT(dev, 2, linked_infos, NULL, linked));
    vkCmdBindShadersEXT(cmd, 2, graphics_stages, linked);
    const float cyan[4] = {0, 1, 1, 1};
    vkCmdPushConstants(cmd, graphics_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, cyan);
    vkCmdDraw(cmd, 6, 1, 22, 0);
    vkCmdEndRenderingKHR(cmd);
    if (tessellated) {
        // The patches, in texels of the 16x8 target (as patch_points.c's).
        float points[20][2];
        int n = 0;
        for (int q = 0; q < 4; ++q) {
            const float x0 = (float)(4 * q), x1 = x0 + 4;
            const float corners[4][2] = {{x0, 0}, {x1, 0}, {x1, 8}, {x0, 8}};
            for (int k = 0; k < 4; ++k) { points[n][0] = corners[k][0] / 8.0f - 1.0f; points[n][1] = corners[k][1] / 4.0f - 1.0f; ++n; }
            if (q >= 2) for (int k = 0; k < 2; ++k) { points[n][0] = 50.0f; points[n][1] = 50.0f; ++n; }
        }
        memcpy(patches.mapped, points, sizeof points);
        VkImageMemoryBarrier tess_color = to_color;
        tess_color.image = tess_target;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 1, &tess_color);
        color_attachment.imageView = tess_view;
        rendering.renderArea.extent.height = side / 2;
        vkCmdBeginRenderingKHR(cmd, &rendering);
        vkCmdBindShadersEXT(cmd, 4, patch_stages, patch_shaders);
        viewport.height = side / 2;
        scissor.extent.height = side / 2;
        vkCmdSetViewportWithCountEXT(cmd, 1, &viewport);
        vkCmdSetScissorWithCountEXT(cmd, 1, &scissor);
        vkCmdSetPrimitiveTopologyEXT(cmd, VK_PRIMITIVE_TOPOLOGY_PATCH_LIST);
        vkCmdSetTessellationDomainOriginEXT(cmd, VK_TESSELLATION_DOMAIN_ORIGIN_UPPER_LEFT);
        VkVertexInputBindingDescription2EXT point_binding = vertex_binding;
        point_binding.stride = 8;
        VkVertexInputAttributeDescription2EXT point_attribute = attribute;
        point_attribute.format = VK_FORMAT_R32G32_SFLOAT;
        vkCmdSetVertexInputEXT(cmd, 1, &point_binding, 1, &point_attribute);
        vkCmdBindVertexBuffers(cmd, 0, 1, &patches.buffer, &zero);
        vkCmdSetPatchControlPointsEXT(cmd, 4);
        vkCmdDraw(cmd, 8, 1, 0, 0);
        vkCmdSetPatchControlPointsEXT(cmd, 6);
        vkCmdDraw(cmd, 12, 1, 8, 0);
        vkCmdEndRenderingKHR(cmd);
        VkImageMemoryBarrier tess_copy = tess_color;
        tess_copy.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        tess_copy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        tess_copy.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        tess_copy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &tess_copy);
        VkBufferImageCopy tess_back = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side / 2, 1}};
        vkCmdCopyImageToBuffer(cmd, tess_target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tess_readback.buffer, 1, &tess_back);
    }
    VkImageMemoryBarrier to_copy = to_color;
    to_copy.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    to_copy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    to_copy.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    to_copy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_copy);
    VkBufferImageCopy back = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &back);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host,
        0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    const uint8_t r8[4] = {255, 0, 0, 255}, g8[4] = {0, 255, 0, 255}, b8[4] = {0, 0, 255, 255}, sum8[4] = {64, 64, 192, 192},
        c8[4] = {0, 255, 255, 255};
    for (int p = 0; p < pixels; ++p) {
        const int x = p % side, y = p / side;
        const uint8_t *got = readback.mapped + 4 * p, *w = x < 8 ? (y < 4 ? r8 : y < 8 ? c8 : b8) : (y < 8 ? g8 : sum8);
        if (memcmp(got, w, 4) && failures++ < 6)
            fprintf(stderr, "texel (%d, %d): got %u %u %u %u, expected %u %u %u %u\n", x, y, got[0], got[1], got[2], got[3], w[0], w[1], w[2], w[3]);
    }
    if (tessellated) {
        const uint8_t four[4] = {128, 0, 0, 255}, six[4] = {192, 0, 0, 255};
        for (int p = 0; p < pixels / 2; ++p) {
            const int x = p % side;
            const uint8_t *got = tess_readback.mapped + 4 * p, *w = x < 8 ? four : six;
            if (memcmp(got, w, 4) && failures++ < 6)
                fprintf(stderr, "patch texel (%d, %d): got %u %u %u %u, expected %u %u %u %u\n", x, p / side, got[0], got[1], got[2], got[3],
                    w[0], w[1], w[2], w[3]);
        }
    }
    const uint32_t *written = (const uint32_t *)words.mapped;
    for (uint32_t i = 0; i < 4; ++i)
        if (written[i] != 100 + i && failures++ < 12) fprintf(stderr, "word %u: got %u, expected %u\n", i, written[i], 100 + i);

    vkDestroyCommandPool(dev, command_pool, NULL);
    for (int k = 0; k < 3; ++k) vkDestroyShaderEXT(dev, shaders[k], NULL);
    for (int k = 0; k < 2; ++k) { vkDestroyShaderEXT(dev, loaded[k], NULL); free(binaries[k]); }
    for (int k = 0; k < 3; ++k) free(codes[k]);
    for (int k = 0; k < 2; ++k) vkDestroyShaderEXT(dev, linked[k], NULL);
    for (int k = 0; k < 4; ++k) { if (patch_shaders[k]) vkDestroyShaderEXT(dev, patch_shaders[k], NULL); free(patch_codes[k]); }
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipelineLayout(dev, graphics_layout, NULL);
    vkDestroyPipelineLayout(dev, compute_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    drop_buffer(vertices);
    drop_buffer(words);
    drop_buffer(readback);
    drop_buffer(patches);
    drop_buffer(tess_readback);
    vkDestroyImageView(dev, tess_view, NULL);
    vkDestroyImage(dev, tess_target, NULL);
    vkFreeMemory(dev, tess_memory, NULL);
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
    if (failures) { fprintf(stderr, "%d checks failed\n", failures); return 1; }
    printf("shader objects: vertex, fragment and compute shaders, from SPIR-V, from binaries and linked%s, on %s\n",
        tessellated ? ", and tessellation shaders with patch sizes from commands" : "", props.deviceName);
    return 0;
}
