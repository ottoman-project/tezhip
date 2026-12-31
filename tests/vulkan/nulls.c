// Null descriptors and vertex buffers (robustness2's nullDescriptor) on a Vulkan driver, every
// result checked against the extension's rules:
//
// - nulls.comp reads a null uniform buffer, storage buffer, storage image, combined image sampler,
//   uniform and storage texel buffer and dynamic uniform buffer (bound at offset 0, as its range is
//   the whole size), and element
//   1 of a three-image array: every read, size, level count and gather is 0, and stores and
//   atomics change nothing (atomics return 0). The storage image, combined image sampler, uniform
//   buffer, storage texel buffer and array element first hold real resources, which the null
//   writes replace. Array elements 0 and 2 read their images' values.
// - Two draws into an 8x8 RGBA8 image read vertex attributes R32_SFLOAT (`single`) and R8G8_UINT
//   (`pair`): the left half with `single` from a buffer of 1.0, the right half after its binding
//   was bound again as null; `pair`'s binding is null throughout. A null binding reads zeros
//   converted by the format, (0, 0, 0, 1): left texels (255, 255, 0, 255), right (0, 255, 0, 255).
// - With VK_KHR_maintenance6 (required where the driver reports it), a null index buffer's
//   indices read 0: a point-list draw of three indices from base vertex 12 on one draws vertex 12,
//   a point at texel (2, 6), which turns (0, 255, 0, 255) as `single`'s binding is null by then.
//
// Without the feature (TEZHIP_NULLS_ABSENT=1: Tezhip over host Vulkan) the test checks it is not
// reported.
//
// usage: vulkan_nulls nulls.comp.spv nulls.vert.spv nulls.frag.spv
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
static atomic_uint validation_errors;

static VKAPI_ATTR VkBool32 VKAPI_CALL validation_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT type, const VkDebugUtilsMessengerCallbackDataEXT *data, void *user) {
    (void)type; (void)user;
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        atomic_fetch_add(&validation_errors, 1);
        fprintf(stderr, "Vulkan validation: %s\n", data->pMessage);
    }
    return VK_FALSE;
}

static int has_extension(const VkExtensionProperties *list, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; ++i) if (!strcmp(list[i].extensionName, name)) return 1;
    return 0;
}

static VkDeviceMemory allocate(VkDeviceSize size, uint32_t types, VkMemoryPropertyFlags flags) {
    for (uint32_t k = 0; k < memory_properties.memoryTypeCount; ++k) {
        if (!(types & (1u << k)) || (memory_properties.memoryTypes[k].propertyFlags & flags) != flags) continue;
        VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = size, .memoryTypeIndex = k};
        VkDeviceMemory memory;
        CHECK(vkAllocateMemory(dev, &info, NULL, &memory));
        return memory;
    }
    fprintf(stderr, "no memory type\n");
    exit(1);
}

typedef struct { VkBuffer buffer; VkDeviceMemory memory; uint32_t *words; } Buffer;
static Buffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    Buffer result;
    CHECK(vkCreateBuffer(dev, &info, NULL, &result.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, result.buffer, &req);
    result.memory = allocate(req.size, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, result.buffer, result.memory, 0));
    CHECK(vkMapMemory(dev, result.memory, 0, VK_WHOLE_SIZE, 0, (void **)&result.words));
    memset(result.words, 0, (size_t)size);
    return result;
}

typedef struct { VkImage image; VkDeviceMemory memory; VkImageView view; } Image;
static Image make_image(VkFormat format, uint32_t side, VkImageUsageFlags usage) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    Image result;
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    result.memory = allocate(req.size, req.memoryTypeBits, 0);
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = result.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    CHECK(vkCreateImageView(dev, &view_info, NULL, &result.view));
    return result;
}

static void image_barrier(VkCommandBuffer command, VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags source,
    VkAccessFlags destination, VkPipelineStageFlags after, VkPipelineStageFlags before) {
    VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = source, .dstAccessMask = destination,
        .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(command, after, before, 0, 0, NULL, 0, NULL, 1, &barrier);
}

static VkShaderModule load_module(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) { fprintf(stderr, "cannot open %s\n", path); exit(1); }
    fseek(file, 0, SEEK_END);
    const size_t length = (size_t)ftell(file);
    fseek(file, 0, SEEK_SET);
    void *code = malloc(length);
    if (fread(code, 1, length, file) != length) exit(1);
    fclose(file);
    VkShaderModuleCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = length, .pCode = code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(dev, &info, NULL, &module));
    free(code);
    return module;
}

static VkWriteDescriptorSet image_write(VkDescriptorSet set, uint32_t binding, uint32_t element, VkDescriptorType type,
    const VkDescriptorImageInfo *info) {
    return (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = binding,
        .dstArrayElement = element, .descriptorCount = 1, .descriptorType = type, .pImageInfo = info};
}
static VkWriteDescriptorSet buffer_write(VkDescriptorSet set, uint32_t binding, VkDescriptorType type, const VkDescriptorBufferInfo *info) {
    return (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = binding,
        .descriptorCount = 1, .descriptorType = type, .pBufferInfo = info};
}
static VkWriteDescriptorSet texel_write(VkDescriptorSet set, uint32_t binding, VkDescriptorType type, const VkBufferView *view) {
    return (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = binding,
        .descriptorCount = 1, .descriptorType = type, .pTexelBufferView = view};
}

int main(int argc, char **argv) {
    if (argc != 4) { fprintf(stderr, "usage: vulkan_nulls nulls.comp.spv nulls.vert.spv nulls.frag.spv\n"); return 2; }
    const int validate = getenv("TEZHIP_VALIDATE") != NULL;
    const int absent = getenv("TEZHIP_NULLS_ABSENT") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[3];
    uint32_t enabled_count = 0;
    const int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    enabled[enabled_count++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip null descriptors",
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

    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const int extension = has_extension(device_extensions, device_count, "VK_EXT_robustness2");
    const int subset = has_extension(device_extensions, device_count, "VK_KHR_portability_subset");
    const int maintenance6 = has_extension(device_extensions, device_count, "VK_KHR_maintenance6");
    free(device_extensions);
    // The extension's query, as a portability-subset device may be Vulkan 1.0.
    VkPhysicalDeviceRobustness2FeaturesEXT offered = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
    PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    if (!features2) { fprintf(stderr, "no vkGetPhysicalDeviceFeatures2KHR\n"); return 1; }
    VkPhysicalDeviceFeatures2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = extension ? &offered : NULL};
    features2(adapter, &all);
    if (absent) {
        if (extension && offered.nullDescriptor) { fprintf(stderr, "nullDescriptor is reported\n"); return 1; }
        vkDestroyInstance(instance, NULL);
        printf("null descriptors: not reported on %s\n", props.deviceName);
        return 0;
    }
    if (!extension || !offered.nullDescriptor) { fprintf(stderr, "nullDescriptor is not reported\n"); return 1; }
    VkPhysicalDeviceRobustness2PropertiesEXT robust_properties = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 properties2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &robust_properties};
    PFN_vkGetPhysicalDeviceProperties2KHR get_properties2 =
        (PFN_vkGetPhysicalDeviceProperties2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2KHR");
    get_properties2(adapter, &properties2);
    if (robust_properties.robustStorageBufferAccessSizeAlignment != 1 && robust_properties.robustStorageBufferAccessSizeAlignment != 4) {
        fprintf(stderr, "robustStorageBufferAccessSizeAlignment %llu\n", (unsigned long long)robust_properties.robustStorageBufferAccessSizeAlignment);
        return 1;
    }
    VkPhysicalDeviceMaintenance6FeaturesKHR maintenance6_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_6_FEATURES_KHR,
        .maintenance6 = VK_TRUE};
    VkPhysicalDeviceRobustness2FeaturesEXT nulls = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT,
        .pNext = maintenance6 ? &maintenance6_features : NULL, .nullDescriptor = VK_TRUE};
    const char *names[3] = {"VK_EXT_robustness2", "VK_KHR_maintenance6", "VK_KHR_portability_subset"};
    if (!maintenance6) names[1] = names[2];
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &nulls, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = 1 + (uint32_t)maintenance6 + (uint32_t)subset,
        .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // Real resources the null writes replace, and the array's images: `first` (R32 UINT, 111,
    // storage and sampled), `second` (R32 UINT, 333), `color` (RGBA8, sampled), `target` (8x8).
    const VkImageUsageFlags upload = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    Image first = make_image(VK_FORMAT_R32_UINT, 1, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | upload);
    Image second = make_image(VK_FORMAT_R32_UINT, 1, VK_IMAGE_USAGE_SAMPLED_BIT | upload);
    Image color = make_image(VK_FORMAT_R8G8B8A8_UNORM, 1, VK_IMAGE_USAGE_SAMPLED_BIT | upload);
    Image target = make_image(VK_FORMAT_R8G8B8A8_UNORM, 8, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    Buffer staging = make_buffer(16, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    staging.words[0] = 111u;
    staging.words[1] = 333u;
    staging.words[2] = 0xff336699u;
    Buffer uniform = make_buffer(256, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    for (int k = 0; k < 64; ++k) uniform.words[k] = 0x5555u;
    Buffer texel_storage = make_buffer(64, VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT);
    Buffer out = make_buffer(4 * 32, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    for (int k = 0; k < 32; ++k) out.words[k] = 0xdeadbeef;
    Buffer back = make_buffer(4 * 64, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    // Vertices: a left quad (x -1..0) and a right quad (x 0..1), then texel (2, 6)'s centre; `single`
    // 1.0 for the quads.
    Buffer positions = make_buffer(4 * 26, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    const float quad[12] = {0, -1, 1, -1, 0, 1, 0, 1, 1, -1, 1, 1};
    float *xy = (float *)positions.words;
    for (int k = 0; k < 6; ++k) {
        xy[2 * k] = quad[2 * k] - 1.0f;
        xy[2 * k + 1] = quad[2 * k + 1];
        xy[12 + 2 * k] = quad[2 * k];
        xy[12 + 2 * k + 1] = quad[2 * k + 1];
    }
    xy[24] = 2.5f / 4.0f - 1.0f;
    xy[25] = 6.5f / 4.0f - 1.0f;
    Buffer ones = make_buffer(4 * 12, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    for (int k = 0; k < 12; ++k) ((float *)ones.words)[k] = 1.0f;
    VkBufferViewCreateInfo texel_view_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, .buffer = texel_storage.buffer,
        .format = VK_FORMAT_R32_UINT, .offset = 0, .range = VK_WHOLE_SIZE};
    VkBufferView texel_view;
    CHECK(vkCreateBufferView(dev, &texel_view_info, NULL, &texel_view));
    VkSamplerCreateInfo sampler_info = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST};
    VkSampler sampler;
    CHECK(vkCreateSampler(dev, &sampler_info, NULL, &sampler));

    // The compute pipeline and its set.
    VkShaderModule compute_module = load_module(argv[1]);
    const VkShaderStageFlags compute = VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutBinding bindings[10] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, compute, NULL},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, compute, NULL},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, compute, NULL},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, compute, NULL},
        {4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, compute, NULL},
        {5, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1, compute, NULL},
        {6, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1, compute, NULL},
        {7, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 3, compute, NULL},
        {8, VK_DESCRIPTOR_TYPE_SAMPLER, 1, compute, NULL},
        {9, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, compute, NULL}};
    VkDescriptorSetLayoutCreateInfo set_layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 10,
        .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_layout_info, NULL, &set_layout));
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout};
    VkPipelineLayout compute_layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &compute_layout));
    VkComputePipelineCreateInfo compute_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = compute_module, .pName = "main"}, .layout = compute_layout};
    VkPipeline compute_pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &compute_info, NULL, &compute_pipeline));
    VkDescriptorPoolSize sizes[8] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}, {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1},
        {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 3}, {VK_DESCRIPTOR_TYPE_SAMPLER, 1}};
    VkDescriptorPoolSize all_sizes[9];
    memcpy(all_sizes, sizes, sizeof sizes);
    all_sizes[8] = (VkDescriptorPoolSize){VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 9,
        .pPoolSizes = all_sizes};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo allocate_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &allocate_info, &set));
    // Real descriptors first, where a null write then replaces them.
    VkDescriptorBufferInfo out_info = {out.buffer, 0, VK_WHOLE_SIZE}, uniform_info = {uniform.buffer, 0, VK_WHOLE_SIZE};
    VkDescriptorBufferInfo null_buffer = {VK_NULL_HANDLE, 0, VK_WHOLE_SIZE};
    VkDescriptorImageInfo storage_info = {VK_NULL_HANDLE, first.view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo combined_info = {sampler, color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo array_info[3] = {{VK_NULL_HANDLE, first.view, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, second.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, {VK_NULL_HANDLE, second.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkDescriptorImageInfo point_info = {sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    VkWriteDescriptorSet real[8] = {
        buffer_write(set, 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &out_info),
        buffer_write(set, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &uniform_info),
        image_write(set, 3, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &storage_info),
        image_write(set, 4, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &combined_info),
        texel_write(set, 6, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, &texel_view),
        image_write(set, 7, 0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &array_info[0]),
        image_write(set, 8, 0, VK_DESCRIPTOR_TYPE_SAMPLER, &point_info),
        buffer_write(set, 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &null_buffer)};
    real[5].descriptorCount = 3;
    vkUpdateDescriptorSets(dev, 8, real, 0, NULL);
    const VkBufferView null_view = VK_NULL_HANDLE;
    VkDescriptorImageInfo null_storage = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo null_combined = {sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo null_sampled = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet null_writes[7] = {
        buffer_write(set, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &null_buffer),
        image_write(set, 3, 0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &null_storage),
        image_write(set, 4, 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &null_combined),
        texel_write(set, 5, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, &null_view),
        texel_write(set, 6, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, &null_view),
        image_write(set, 7, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &null_sampled),
        buffer_write(set, 9, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, &null_buffer)};
    vkUpdateDescriptorSets(dev, 7, null_writes, 0, NULL);

    // The graphics pipeline: position from binding 0, `single` from 1, `pair` from 2.
    VkAttachmentDescription attachment = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkAttachmentReference reference = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &reference};
    VkSubpassDependency dependency = {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
        .pAttachments = &attachment, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &dependency};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
        .attachmentCount = 1, .pAttachments = &target.view, .width = 8, .height = 8, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));
    VkShaderModule vertex_module = load_module(argv[2]), fragment_module = load_module(argv[3]);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex_module, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment_module, .pName = "main"}};
    VkVertexInputBindingDescription vertex_bindings[3] = {{0, 8, VK_VERTEX_INPUT_RATE_VERTEX}, {1, 4, VK_VERTEX_INPUT_RATE_VERTEX},
        {2, 4, VK_VERTEX_INPUT_RATE_VERTEX}};
    VkVertexInputAttributeDescription attributes[3] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}, {1, 1, VK_FORMAT_R32_SFLOAT, 0},
        {2, 2, VK_FORMAT_R8G8_UINT, 0}};
    VkPipelineVertexInputStateCreateInfo vertex_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 3, .pVertexBindingDescriptions = vertex_bindings, .vertexAttributeDescriptionCount = 3,
        .pVertexAttributeDescriptions = attributes};
    VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, 8, 8, 0, 1};
    VkRect2D scissor = {{0, 0}, {8, 8}};
    VkPipelineViewportStateCreateInfo viewport_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f};
    VkPipelineMultisampleStateCreateInfo multisample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend_attachment = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blend = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend_attachment};
    VkPipelineLayoutCreateInfo empty_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout draw_layout;
    CHECK(vkCreatePipelineLayout(dev, &empty_layout_info, NULL, &draw_layout));
    VkGraphicsPipelineCreateInfo graphics_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pColorBlendState = &blend, .layout = draw_layout,
        .renderPass = pass};
    VkPipeline graphics_pipeline, point_pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &graphics_info, NULL, &graphics_pipeline));
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &graphics_info, NULL, &point_pipeline));

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    // Uploads: first, second and color from the staging words.
    const Image *uploads[3] = {&first, &second, &color};
    for (int k = 0; k < 3; ++k) {
        image_barrier(command, uploads[k]->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy copy = {.bufferOffset = 4 * (VkDeviceSize)k, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageExtent = {1, 1, 1}};
        vkCmdCopyBufferToImage(command, staging.buffer, uploads[k]->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    }
    image_barrier(command, first.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    for (int k = 1; k < 3; ++k)
        image_barrier(command, uploads[k]->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    // The dispatch.
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, compute_pipeline);
    const uint32_t dynamic_offset = 0;
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, compute_layout, 0, 1, &set, 1, &dynamic_offset);
    vkCmdDispatch(command, 1, 1, 1);
    // The draws: the left quad with `single` from `ones`, the right after binding 1 is null.
    VkClearValue clear = {.color = {.float32 = {0.0f, 0.0f, 1.0f, 0.0f}}};
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
        .framebuffer = framebuffer, .renderArea = {{0, 0}, {8, 8}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, graphics_pipeline);
    const VkBuffer vertex_buffers[3] = {positions.buffer, ones.buffer, VK_NULL_HANDLE};
    const VkDeviceSize vertex_offsets[3] = {0, 0, 0};
    vkCmdBindVertexBuffers(command, 0, 3, vertex_buffers, vertex_offsets);
    vkCmdDraw(command, 6, 1, 0, 0);
    const VkBuffer null_vertex = VK_NULL_HANDLE;
    vkCmdBindVertexBuffers(command, 1, 1, &null_vertex, vertex_offsets);
    vkCmdDraw(command, 6, 1, 6, 0);
    if (maintenance6) {
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, point_pipeline);
        vkCmdBindIndexBuffer(command, VK_NULL_HANDLE, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(command, 3, 1, 0, 12, 0);
    }
    vkCmdEndRenderPass(command);
    VkBufferImageCopy readback = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {8, 8, 1}};
    vkCmdCopyImageToBuffer(command, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.buffer, 1, &readback);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
        &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    int failures = 0;
    static const char *const what[26] = {"uniform v[1]", "uniform v[3]", "storage w[0]", "storage w[100]", "storage after a store",
        "storage atomic", "storage length", "image load", "image after a store", "image atomic", "image size", "combined sample",
        "combined fetch", "combined gather", "combined size", "combined levels", "uniform texel fetch", "uniform texel size",
        "storage texel load", "storage texel after a store", "storage texel atomic", "storage texel size", "array element 0",
        "array element 1", "array element 2", "dynamic uniform"};
    for (int k = 0; k < 26; ++k) {
        const uint32_t expected = k == 22 ? 111u : k == 24 ? 333u : 0u;
        if (out.words[k] != expected && failures++ < 32) fprintf(stderr, "%s: 0x%x, expected 0x%x\n", what[k], out.words[k], expected);
    }
    if (out.words[26] != 0x600du && failures++ < 32) fprintf(stderr, "dispatch did not run: 0x%x\n", out.words[26]);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            const uint32_t expected = x < 4 && !(maintenance6 && x == 2 && y == 6) ? 0xff00ffffu : 0xff00ff00u;
            const uint32_t texel = back.words[8 * y + x];
            if (texel != expected && failures++ < 32) fprintf(stderr, "texel (%d, %d): 0x%08x, expected 0x%08x\n", x, y, texel, expected);
        }
    }
    // The real buffers the null descriptors replaced are untouched.
    for (int k = 0; k < 16; ++k) {
        if (texel_storage.words[k] != 0 && failures++ < 32) fprintf(stderr, "storage texel buffer word %d: 0x%x\n", k, texel_storage.words[k]);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, graphics_pipeline, NULL);
    vkDestroyPipeline(dev, point_pipeline, NULL);
    vkDestroyPipelineLayout(dev, draw_layout, NULL);
    vkDestroyShaderModule(dev, vertex_module, NULL);
    vkDestroyShaderModule(dev, fragment_module, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipeline(dev, compute_pipeline, NULL);
    vkDestroyPipelineLayout(dev, compute_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyShaderModule(dev, compute_module, NULL);
    vkDestroySampler(dev, sampler, NULL);
    vkDestroyBufferView(dev, texel_view, NULL);
    Image *images[4] = {&first, &second, &color, &target};
    for (int k = 0; k < 4; ++k) {
        vkDestroyImageView(dev, images[k]->view, NULL);
        vkDestroyImage(dev, images[k]->image, NULL);
        vkFreeMemory(dev, images[k]->memory, NULL);
    }
    Buffer buffers[7] = {staging, uniform, texel_storage, out, back, positions, ones};
    for (int k = 0; k < 7; ++k) { vkDestroyBuffer(dev, buffers[k].buffer, NULL); vkFreeMemory(dev, buffers[k].memory, NULL); }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (failures) { fprintf(stderr, "%d results wrong\n", failures); return 1; }
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    printf("null descriptors: buffers, images, texel buffers, array elements, vertex buffers%s read zeros on %s\n",
        maintenance6 ? " and index buffers" : "", props.deviceName);
    return 0;
}
