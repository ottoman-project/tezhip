// Texel buffers on a Vulkan driver, every result checked:
//  - a dispatch (texels.comp) reads RGBA8 UNORM and R32 UINT uniform texel buffers viewing
//    parts of one buffer at offsets, writes an RGBA32F storage texel buffer, updates R32 UINT
//    counters atomically and stores the views' texel counts, and reads and rewrites an RGBA16
//    SINT storage texel buffer viewing a second range of the counters' buffer;
//  - a second dispatch (texels_read.comp) reads the RGBA32F results back through a uniform
//    texel buffer of the same memory, in reverse;
//  - an 8x8 pass (texels.frag) reads the RGBA8 texels in its fragment shader, and is copied out;
//  - a dispatch (texels_array.comp) reads an array of two R32 UINT uniform texel buffers (the
//    words at 1,024, and from 1,152) and writes an array of two R32 UINT storage texel buffers
//    (written element 1 first), each indexed by constants.
//
// usage: vulkan_texels TEXELS.comp.spv TEXELS_READ.comp.spv FULLSCREEN.vert.spv TEXELS.frag.spv TEXELS_ARRAY.comp.spv
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 8, texels = 64 };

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
static void fail(const char *what, int at, double got, double want) {
    if (failures++ < 16) fprintf(stderr, "%s %d: %g, expected %g\n", what, at, got, want);
}

int main(int argc, char **argv) {
    if (argc != 6) return 2;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip texels",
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
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    (void)supported;
    VkPhysicalDeviceFeatures features = {0};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // The format features the views need.
    const VkFormat formats[5] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R32_UINT, VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32_UINT,
        VK_FORMAT_R16G16B16A16_SINT};
    const VkFormatFeatureFlags needs[5] = {VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT, VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT,
        VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT | VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT,
        VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_ATOMIC_BIT, VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT};
    for (int k = 0; k < 5; ++k) {
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(adapter, formats[k], &properties);
        if ((properties.bufferFeatures & needs[k]) != needs[k]) { fprintf(stderr, "format %d lacks texel buffer features\n", formats[k]); return 1; }
    }
    VkPhysicalDeviceProperties device_properties;
    vkGetPhysicalDeviceProperties(adapter, &device_properties);
    const VkDeviceSize align = device_properties.limits.minTexelBufferOffsetAlignment;
    if (align == 0 || align > 256 || device_properties.limits.maxTexelBufferElements < 65536) {
        fprintf(stderr, "texel buffer limits: alignment %llu, %u elements\n", (unsigned long long)align,
            device_properties.limits.maxTexelBufferElements);
        return 1;
    }

    // Inputs: RGBA8 texels (i, 2i, 255 - i, 128) at 256 bytes, then R32 words 3i + 1 at 1,024.
    // Counters: 8 words; RGBA16 SINT texels (i, -i, 100 + i, -100) from 64 bytes.
    Buffer inputs = make_buffer(2048, VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT);
    for (int i = 0; i < texels; ++i) {
        uint8_t *c = inputs.mapped + 256 + 4 * i;
        c[0] = (uint8_t)i; c[1] = (uint8_t)(2 * i); c[2] = (uint8_t)(255 - i); c[3] = 128;
        ((uint32_t *)(inputs.mapped + 1024))[i] = 3u * (uint32_t)i + 1u;
    }
    Buffer results = make_buffer(texels * 16, VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT);
    Buffer counters = make_buffer(64 + texels * 8, VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT);
    for (int i = 0; i < texels; ++i) {
        int16_t *v = (int16_t *)(counters.mapped + 64) + 4 * i;
        v[0] = (int16_t)i; v[1] = (int16_t)-i; v[2] = (int16_t)(100 + i); v[3] = -100;
    }
    Buffer out = make_buffer(texels * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Buffer readback = make_buffer(side * side * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Buffer array_out = make_buffer(texels * 4, VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT);

    // Views, one of them over the whole remaining size.
    VkBufferView views[6];
    const struct { VkBuffer buffer; VkFormat format; VkDeviceSize offset, range; } view_infos[6] = {
        {inputs.buffer, VK_FORMAT_R8G8B8A8_UNORM, 256, texels * 4}, {inputs.buffer, VK_FORMAT_R32_UINT, 1024, texels * 4},
        {results.buffer, VK_FORMAT_R32G32B32A32_SFLOAT, 0, VK_WHOLE_SIZE}, {counters.buffer, VK_FORMAT_R32_UINT, 0, 32},
        {counters.buffer, VK_FORMAT_R16G16B16A16_SINT, 64, texels * 8}, {results.buffer, VK_FORMAT_R32G32B32A32_SFLOAT, 0, texels * 16}};
    for (int k = 0; k < 6; ++k) {
        VkBufferViewCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, .buffer = view_infos[k].buffer,
            .format = view_infos[k].format, .offset = view_infos[k].offset, .range = view_infos[k].range};
        CHECK(vkCreateBufferView(dev, &info, NULL, &views[k]));
    }

    // Layouts: the first dispatch's five texel buffers; the second's texel buffer and storage
    // buffer; the pass's texel buffer.
    VkDescriptorSetLayoutBinding first_bindings[5];
    for (uint32_t b = 0; b < 5; ++b)
        first_bindings[b] = (VkDescriptorSetLayoutBinding){b, b < 2 ? VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER :
            VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutBinding second_bindings[2] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutBinding pass_binding = {0, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo layout_infos[3] = {
        {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 5, .pBindings = first_bindings},
        {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = second_bindings},
        {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &pass_binding}};
    VkDescriptorSetLayout layouts[3];
    VkPipelineLayout pipeline_layouts[3];
    for (int k = 0; k < 3; ++k) {
        CHECK(vkCreateDescriptorSetLayout(dev, &layout_infos[k], NULL, &layouts[k]));
        VkPipelineLayoutCreateInfo info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
            .pSetLayouts = &layouts[k]};
        CHECK(vkCreatePipelineLayout(dev, &info, NULL, &pipeline_layouts[k]));
    }
    VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 4}, {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 3},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 3, .poolSizeCount = 3,
        .pPoolSizes = sizes};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSetAllocateInfo set_alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 3, .pSetLayouts = layouts};
    VkDescriptorSet sets[3];
    CHECK(vkAllocateDescriptorSets(dev, &set_alloc, sets));
    // The first set's five views in one write, as consecutive bindings.
    VkDescriptorBufferInfo out_info = {out.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[5] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[0], .dstBinding = 0, .descriptorCount = 2,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, .pTexelBufferView = &views[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[0], .dstBinding = 2, .descriptorCount = 3,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, .pTexelBufferView = &views[2]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[1], .dstBinding = 0, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, .pTexelBufferView = &views[5]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[1], .dstBinding = 1, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &out_info},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[2], .dstBinding = 0, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, .pTexelBufferView = &views[0]}};
    vkUpdateDescriptorSets(dev, 5, writes, 0, NULL);

    // Arrays of texel buffers: two uniform views of the words, two storage views of array_out.
    VkBufferView array_views[4];
    const struct { VkBuffer buffer; VkDeviceSize offset, range; } array_view_infos[4] = {
        {inputs.buffer, 1024, texels * 4}, {inputs.buffer, 1152, texels * 2}, {array_out.buffer, 0, texels * 2},
        {array_out.buffer, texels * 2, texels * 2}};
    for (int k = 0; k < 4; ++k) {
        VkBufferViewCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, .buffer = array_view_infos[k].buffer,
            .format = VK_FORMAT_R32_UINT, .offset = array_view_infos[k].offset, .range = array_view_infos[k].range};
        CHECK(vkCreateBufferView(dev, &info, NULL, &array_views[k]));
    }
    VkDescriptorSetLayoutBinding array_bindings[2] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 2, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 2, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo array_layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2,
        .pBindings = array_bindings};
    VkDescriptorSetLayout array_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &array_layout_info, NULL, &array_layout));
    VkPipelineLayoutCreateInfo array_pipeline_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &array_layout};
    VkPipelineLayout array_pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &array_pipeline_layout_info, NULL, &array_pipeline_layout));
    VkDescriptorPoolSize array_sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 2}, {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 2}};
    VkDescriptorPoolCreateInfo array_pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
        .poolSizeCount = 2, .pPoolSizes = array_sizes};
    VkDescriptorPool array_pool;
    CHECK(vkCreateDescriptorPool(dev, &array_pool_info, NULL, &array_pool));
    VkDescriptorSetAllocateInfo array_alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = array_pool,
        .descriptorSetCount = 1, .pSetLayouts = &array_layout};
    VkDescriptorSet array_set;
    CHECK(vkAllocateDescriptorSets(dev, &array_alloc, &array_set));
    VkWriteDescriptorSet array_writes[3] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = array_set, .dstBinding = 0, .descriptorCount = 2,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, .pTexelBufferView = &array_views[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = array_set, .dstBinding = 1, .dstArrayElement = 1,
            .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, .pTexelBufferView = &array_views[3]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = array_set, .dstBinding = 1, .dstArrayElement = 0,
            .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, .pTexelBufferView = &array_views[2]}};
    vkUpdateDescriptorSets(dev, 3, array_writes, 0, NULL);

    VkShaderModule first = shader(argv[1]), second = shader(argv[2]), fullscreen = shader(argv[3]), fragment = shader(argv[4]),
        array_kernel = shader(argv[5]);
    VkPipeline pipelines[3];
    VkComputePipelineCreateInfo compute_infos[2] = {
        {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = first, .pName = "main"}, .layout = pipeline_layouts[0]},
        {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = second, .pName = "main"}, .layout = pipeline_layouts[1]}};
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 2, compute_infos, NULL, pipelines));
    VkComputePipelineCreateInfo array_compute_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = array_kernel, .pName = "main"}, .layout = array_pipeline_layout};
    VkPipeline array_pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &array_compute_info, NULL, &array_pipeline));

    // The pass: one 8x8 RGBA8 attachment, then copied out.
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage target;
    CHECK(vkCreateImage(dev, &image_info, NULL, &target));
    VkMemoryRequirements target_req;
    vkGetImageMemoryRequirements(dev, target, &target_req);
    VkDeviceMemory target_memory = bind(target_req, 0);
    CHECK(vkBindImageMemory(dev, target, target_memory, 0));
    VkImageViewCreateInfo target_view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = target,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView target_view;
    CHECK(vkCreateImageView(dev, &target_view_info, NULL, &target_view));
    VkAttachmentDescription attachment = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref};
    VkSubpassDependency after = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
        .pAttachments = &attachment, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &after};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
        .attachmentCount = 1, .pAttachments = &target_view, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = fullscreen, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vertex_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, side, side, 0, 1};
    VkRect2D scissor = {{0, 0}, {side, side}};
    VkPipelineViewportStateCreateInfo viewport_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo multisample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend_attachment = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blend = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend_attachment};
    VkGraphicsPipelineCreateInfo graphics_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pColorBlendState = &blend,
        .layout = pipeline_layouts[2], .renderPass = pass};
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &graphics_info, NULL, &pipelines[2]));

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
    memory_barrier(command, VK_ACCESS_HOST_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[0]);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layouts[0], 0, 1, &sets[0], 0, NULL);
    vkCmdDispatch(command, 1, 1, 1);
    memory_barrier(command, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[1]);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layouts[1], 0, 1, &sets[1], 0, NULL);
    vkCmdDispatch(command, 1, 1, 1);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, array_pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, array_pipeline_layout, 0, 1, &array_set, 0, NULL);
    vkCmdDispatch(command, 1, 1, 1);
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
        .framebuffer = framebuffer, .renderArea = {{0, 0}, {side, side}}};
    vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[2]);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layouts[2], 0, 1, &sets[2], 0, NULL);
    vkCmdDraw(command, 3, 1, 0, 0);
    vkCmdEndRenderPass(command);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(command, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    memory_barrier(command, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    const float *written = (const float *)results.mapped;
    const float *reversed = (const float *)out.mapped;
    uint32_t sums[4] = {0};
    for (int i = 0; i < texels; ++i) {
        const uint8_t *c = inputs.mapped + 256 + 4 * i;
        const float word = (float)(3 * i + 1);
        sums[i % 4] += 3u * (uint32_t)i + 1u;
        for (int k = 0; k < 4; ++k) {
            const float want = (float)c[k] / 255.0f * 2.0f + word;
            if (fabsf(written[4 * i + k] - want) > 1e-4f) fail("result", 4 * i + k, written[4 * i + k], want);
            if (fabsf(reversed[4 * (63 - i) + k] - (want + texels)) > 1e-4f)
                fail("reversed", 4 * (63 - i) + k, reversed[4 * (63 - i) + k], want + texels);
        }
        const int16_t *v = (const int16_t *)(counters.mapped + 64) + 4 * i;
        const int want[4] = {-2 * i + i, 2 * i + i, -2 * (100 + i) + i, 200 + i};
        for (int k = 0; k < 4; ++k) if (v[k] != want[k]) fail("int", 4 * i + k, v[k], want[k]);
        // The pass's texel (x, y) = (i % 8, i / 8) is input texel i.
        if (memcmp(readback.mapped + 4 * i, c, 4)) fail("fragment", i, readback.mapped[4 * i], c[0]);
    }
    const uint32_t *tally = (const uint32_t *)counters.mapped;
    for (int k = 0; k < 4; ++k) if (tally[k] != sums[k]) fail("counter", k, tally[k], sums[k]);
    if (tally[4] != texels * 1000 + texels) fail("sizes", 4, tally[4], texels * 1000 + texels);
    for (int k = 5; k < 8; ++k) if (tally[k] != 0) fail("untouched counter", k, tally[k], 0);
    // outputs[1] (words 32-63) from inputs[0] (64 texels of 3j + 1); outputs[0] (words 0-31)
    // from inputs[1] (32 texels from word 32).
    const uint32_t *array_words = (const uint32_t *)array_out.mapped;
    for (int j = 0; j < texels / 2; ++j) {
        const uint32_t from_first = 3u * (uint32_t)j + 1u + texels * 1000u;
        const uint32_t from_second = 3u * (uint32_t)(j + 32) + 1u + (texels / 2) * 1000u;
        if (array_words[32 + j] != from_first) fail("array", 32 + j, array_words[32 + j], from_first);
        if (array_words[j] != from_second) fail("array", j, array_words[j], from_second);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    for (int k = 0; k < 3; ++k) {
        vkDestroyPipeline(dev, pipelines[k], NULL);
        vkDestroyPipelineLayout(dev, pipeline_layouts[k], NULL);
        vkDestroyDescriptorSetLayout(dev, layouts[k], NULL);
    }
    vkDestroyDescriptorPool(dev, pool, NULL);
    for (int k = 0; k < 6; ++k) vkDestroyBufferView(dev, views[k], NULL);
    vkDestroyPipeline(dev, array_pipeline, NULL);
    vkDestroyPipelineLayout(dev, array_pipeline_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, array_layout, NULL);
    vkDestroyDescriptorPool(dev, array_pool, NULL);
    for (int k = 0; k < 4; ++k) vkDestroyBufferView(dev, array_views[k], NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, target_view, NULL);
    vkDestroyImage(dev, target, NULL);
    vkFreeMemory(dev, target_memory, NULL);
    VkShaderModule modules[5] = {first, second, fullscreen, fragment, array_kernel};
    for (int k = 0; k < 5; ++k) vkDestroyShaderModule(dev, modules[k], NULL);
    Buffer buffers[6] = {inputs, results, counters, out, readback, array_out};
    for (int k = 0; k < 6; ++k) {
        vkDestroyBuffer(dev, buffers[k].buffer, NULL);
        vkFreeMemory(dev, buffers[k].memory, NULL);
    }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("texels: every texel, counter and word matches\n");
    return 0;
}
