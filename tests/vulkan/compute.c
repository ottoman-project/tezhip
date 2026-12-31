// Compute on a Vulkan driver: one command buffer fills and updates buffers with transfers,
// dispatches fill.comp twice and then copies its storage buffer, and the test checks every
// value afterwards.
//  - vkCmdFillBuffer sets the storage buffer to a sentinel, and vkCmdUpdateBuffer writes
//    the uniform block, before the dispatches read them. A second update writes 6,000
//    bytes, more than one inline chunk, into a buffer of its own.
//  - The first dispatch fills the buffer from the uniform block and push constants.
//  - The second changes only a push constant and transforms what the first wrote, so it
//    depends on it.
//  - The copy reads what the second wrote.
// The storage descriptor starts 64 bytes into its buffer and covers 1,000 values, fewer
// than the 1,024 invocations, so length() must come from the descriptor's range: the
// words before and after it must keep their sentinels.
// When the device offers VK_EXT_pipeline_creation_cache_control, the test enables it and
// creates an externally synchronized pipeline cache, a pipeline that may not compile (made,
// or VK_PIPELINE_COMPILE_REQUIRED with a null handle) and, behind it in one call with early
// return, another, which stays null when the first was not made.
//
// usage: vulkan_compute FILL.comp.spv
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { values = 1000, invocations = 64, groups = (values + invocations - 1) / invocations, front = 64, buffer_bytes = 4096 };
enum { scale = 3, bias = 7, offset = 100, sentinel = 0xdeadbeef, update_words = 1500 };

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties memory_properties;

typedef struct { VkBuffer buffer; VkDeviceMemory memory; uint32_t *mapped; } Buffer;

static Buffer buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
    Buffer b = {0};
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    CHECK(vkCreateBuffer(dev, &info, NULL, &b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, b.buffer, &req);
    const VkMemoryPropertyFlags flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = 0;
    while (type < memory_properties.memoryTypeCount && !((req.memoryTypeBits & (1u << type)) &&
           (memory_properties.memoryTypes[type].propertyFlags & flags) == flags)) ++type;
    if (type == memory_properties.memoryTypeCount) { fprintf(stderr, "no host-visible memory type\n"); exit(1); }
    VkMemoryAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
        .memoryTypeIndex = type};
    CHECK(vkAllocateMemory(dev, &allocate, NULL, &b.memory));
    CHECK(vkBindBufferMemory(dev, b.buffer, b.memory, 0));
    void *mapped;
    CHECK(vkMapMemory(dev, b.memory, 0, VK_WHOLE_SIZE, 0, &mapped));
    b.mapped = mapped;
    return b;
}

static void *read_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *data = malloc(*size);
    if (!data || fread(data, 1, *size, f) != *size) { fprintf(stderr, "cannot read %s\n", path); exit(1); }
    fclose(f);
    return data;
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

static uint32_t expected(uint32_t i) { return (i * scale + bias + offset) * 2u + 1u; }

int main(int argc, char **argv) {
    if (argc != 2) return 2;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip compute",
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
    // A queue family with compute, which every device with graphics must have.
    uint32_t families = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(adapter, &families, NULL);
    VkQueueFamilyProperties *family = calloc(families ? families : 1, sizeof *family);
    vkGetPhysicalDeviceQueueFamilyProperties(adapter, &families, family);
    uint32_t queue_family = 0;
    while (queue_family < families && !(family[queue_family].queueFlags & VK_QUEUE_COMPUTE_BIT)) ++queue_family;
    free(family);
    if (queue_family == families) { fprintf(stderr, "no compute queue\n"); return 1; }
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *subset = "VK_KHR_portability_subset";
    int needs_subset = has_extension(device_extensions, device_count, subset);
    const char *device_names[2];
    uint32_t device_enabled = 0;
    if (needs_subset) device_names[device_enabled++] = subset;
    const int cache_control = has_extension(device_extensions, device_count, VK_EXT_PIPELINE_CREATION_CACHE_CONTROL_EXTENSION_NAME);
    if (cache_control) device_names[device_enabled++] = VK_EXT_PIPELINE_CREATION_CACHE_CONTROL_EXTENSION_NAME;
    free(device_extensions);
    VkPhysicalDevicePipelineCreationCacheControlFeatures control_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES, .pipelineCreationCacheControl = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = queue_family,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = cache_control ? &control_features : NULL,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues, .enabledExtensionCount = device_enabled,
        .ppEnabledExtensionNames = device_names};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, queue_family, 0, &queue);

    const VkBufferUsageFlags into = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    Buffer storage = buffer(buffer_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | into);
    Buffer copy = buffer(buffer_bytes, into);
    Buffer params = buffer(256, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | into);
    Buffer updated = buffer(4 * (update_words + 1), into);
    // The device writes all of these; the host leaves different values to be overwritten.
    for (uint32_t i = 0; i < buffer_bytes / 4; ++i) storage.mapped[i] = copy.mapped[i] = 0;
    params.mapped[0] = params.mapped[1] = 0;
    for (uint32_t i = 0; i <= update_words; ++i) updated.mapped[i] = sentinel;
    uint32_t *pattern = malloc(4 * update_words);
    for (uint32_t i = 0; i < update_words; ++i) pattern[i] = i * 2654435761u;

    VkDescriptorSetLayoutBinding bindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2,
        .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &lc, NULL, &set_layout));
    VkPushConstantRange push = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 8};
    VkPipelineLayoutCreateInfo plc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &push};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &plc, NULL, &pipeline_layout));
    size_t code_size;
    void *code = read_file(argv[1], &code_size);
    VkShaderModuleCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = code_size, .pCode = code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(dev, &sc, NULL, &module));
    free(code);
    VkComputePipelineCreateInfo cc = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = module, .pName = "main"},
        .layout = pipeline_layout};
    int failures = 0;
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cc, NULL, &pipeline));
    if (cache_control) {
        VkPipelineCacheCreateInfo cache_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
            .flags = VK_PIPELINE_CACHE_CREATE_EXTERNALLY_SYNCHRONIZED_BIT};
        VkPipelineCache cache;
        CHECK(vkCreatePipelineCache(dev, &cache_info, NULL, &cache));
        VkComputePipelineCreateInfo pair[2] = {cc, cc};
        pair[0].flags = VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT | VK_PIPELINE_CREATE_EARLY_RETURN_ON_FAILURE_BIT;
        VkPipeline made[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        const VkResult status = vkCreateComputePipelines(dev, cache, 2, pair, NULL, made);
        if (status == VK_SUCCESS ? !made[0] || !made[1] : status != VK_PIPELINE_COMPILE_REQUIRED || made[0] || made[1]) {
            fprintf(stderr, "pipelines that may not compile: %d, %p, %p\n", status, (void *)made[0], (void *)made[1]);
            ++failures;
        }
        for (int k = 0; k < 2; ++k) if (made[k]) vkDestroyPipeline(dev, made[k], NULL);
        vkDestroyPipelineCache(dev, cache, NULL);
    }

    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}};
    VkDescriptorPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2,
        .pPoolSizes = sizes};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pc, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &ai, &set));
    VkDescriptorBufferInfo storage_info = {storage.buffer, front, values * 4};
    VkDescriptorBufferInfo params_info = {params.buffer, 0, 8};
    VkWriteDescriptorSet writes[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &storage_info},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &params_info}};
    vkUpdateDescriptorSets(dev, 2, writes, 0, NULL);

    VkCommandPoolCreateInfo cpc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = queue_family};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &cpc, NULL, &command_pool));
    VkCommandBufferAllocateInfo cba = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &cba, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    vkCmdFillBuffer(cmd, storage.buffer, 0, VK_WHOLE_SIZE, sentinel);
    const uint32_t block[2] = {scale, bias};
    vkCmdUpdateBuffer(cmd, params.buffer, 0, sizeof block, block);
    vkCmdUpdateBuffer(cmd, updated.buffer, 0, 4 * update_words, pattern);
    VkMemoryBarrier to_compute = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_UNIFORM_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &to_compute,
        0, NULL, 0, NULL);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &set, 0, NULL);
    uint32_t words[2] = {offset, 0};
    vkCmdPushConstants(cmd, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof words, words);
    vkCmdDispatch(cmd, groups, 1, 1);
    VkMemoryBarrier between = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &between,
        0, NULL, 0, NULL);
    words[1] = 1;
    vkCmdPushConstants(cmd, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 4, 4, &words[1]);
    vkCmdDispatch(cmd, groups, 1, 1);
    VkMemoryBarrier to_copy = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &to_copy,
        0, NULL, 0, NULL);
    VkBufferCopy region = {0, 0, buffer_bytes};
    vkCmdCopyBuffer(cmd, storage.buffer, copy.buffer, 1, &region);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkFenceCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fc, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10ull * 1000 * 1000 * 1000));

    for (uint32_t i = 0; i <= update_words; ++i) {
        uint32_t want = i < update_words ? pattern[i] : sentinel;
        if (updated.mapped[i] != want && failures++ < 8)
            fprintf(stderr, "updated word %u: %#x, expected %#x\n", i, updated.mapped[i], want);
    }
    free(pattern);
    for (uint32_t w = 0; w < buffer_bytes / 4; ++w) {
        int inside = w >= front / 4 && w < front / 4 + values;
        uint32_t want = inside ? expected(w - front / 4) : sentinel;
        if (storage.mapped[w] != want || copy.mapped[w] != want) {
            if (failures++ < 8) fprintf(stderr, "word %u: storage %#x, copy %#x, expected %#x\n", w, storage.mapped[w],
                copy.mapped[w], want);
        }
    }
    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyShaderModule(dev, module, NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    Buffer owned[4] = {storage, copy, params, updated};
    for (int i = 0; i < 4; ++i) {
        vkDestroyBuffer(dev, owned[i].buffer, NULL);
        vkFreeMemory(dev, owned[i].memory, NULL);
    }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy) destroy(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (failures || atomic_load(&validation_errors)) {
        fprintf(stderr, "%d words wrong, %u validation errors\n", failures, atomic_load(&validation_errors));
        return 1;
    }
    printf("compute: %u values checked\n", values);
    return 0;
}
