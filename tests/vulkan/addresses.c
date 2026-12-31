// Buffer device addresses (VK_KHR_buffer_device_address) on a Vulkan driver
// (tests/vulkan/addresses.comp), every word checked. No descriptor sets: a compute stage reaches
// five buffers in two allocations only by the addresses its push constants and a buffer hold
// (on Metal, as resources the submission declares resident). Pointers are read from push
// constants and from memory, written to memory, passed to a function and chosen between;
// counts are atomic through a pointer.
//
// A driver without the extension (Tezhip over host Vulkan, which does not offer it yet) must not
// offer it; the test then checks only that. TEZHIP_INT64=1 enables shaderInt64, which the
// driver must offer, for addresses64.comp (pointers stepped by 64-bit address arithmetic).
// TEZHIP_INT8=1 enables 8-bit storage and shaderInt8 for addresses8.comp (the pairs read as bytes
// through a pointer to 8-bit values).
//
// usage: vulkan_addresses ADDRESSES.comp.spv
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

static VkDeviceMemory addressable_memory(VkDeviceSize size) {
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i) {
        const VkMemoryPropertyFlags wanted = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        if ((memory_properties.memoryTypes[i].propertyFlags & wanted) != wanted) continue;
        VkMemoryAllocateFlagsInfo flags = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
        VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &flags, .allocationSize = size,
            .memoryTypeIndex = i};
        VkDeviceMemory memory;
        CHECK(vkAllocateMemory(dev, &info, NULL, &memory));
        return memory;
    }
    fprintf(stderr, "no host-visible memory\n");
    exit(1);
}
typedef struct { VkBuffer buffer; uint8_t *mapped; VkDeviceAddress address; } Buffer;
static PFN_vkGetBufferDeviceAddressKHR address_of;
// A buffer at `offset` of `memory`, mapped at `base`.
static Buffer place_buffer(VkDeviceMemory memory, uint8_t *base, VkDeviceSize offset, VkDeviceSize size) {
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT};
    Buffer result;
    CHECK(vkCreateBuffer(dev, &info, NULL, &result.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, result.buffer, &req);
    if (offset % req.alignment) { fprintf(stderr, "offset %llu not aligned\n", (unsigned long long)offset); exit(1); }
    CHECK(vkBindBufferMemory(dev, result.buffer, memory, offset));
    result.mapped = base + offset;
    memset(result.mapped, 0, (size_t)size);
    VkBufferDeviceAddressInfo address = {.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = result.buffer};
    result.address = address_of(dev, &address);
    if (!result.address) { fprintf(stderr, "a buffer without an address\n"); exit(1); }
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


int main(int argc, char **argv) {
    if (argc != 2) return 2;
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    // Use the extension entry points and dependencies on Vulkan 1.0 hosts.
    const char *enabled[4] = {VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME, VK_KHR_DEVICE_GROUP_CREATION_EXTENSION_NAME};
    uint32_t enabled_count = 2;
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip addresses",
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
    int offered = has_extension(device_extensions, device_count, VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
    int needs_subset = has_extension(device_extensions, device_count, "VK_KHR_portability_subset");
    free(device_extensions);
    VkPhysicalDeviceBufferDeviceAddressFeaturesKHR address_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_KHR};
    VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &address_features};
    PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    if (!features2) { fprintf(stderr, "no vkGetPhysicalDeviceFeatures2KHR\n"); return 1; }
    features2(adapter, &query);
    if (!offered || !address_features.bufferDeviceAddress) {
        if (offered || address_features.bufferDeviceAddress) { fprintf(stderr, "the extension and the feature disagree\n"); return 1; }
        if (getenv("TEZHIP_EXPECT_ADDRESSES")) { fprintf(stderr, "no buffer device addresses\n"); return 1; }
        if (messenger) {
            PFN_vkDestroyDebugUtilsMessengerEXT drop =
                (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
            if (drop) drop(instance, messenger, NULL);
        }
        vkDestroyInstance(instance, NULL);
        printf("addresses: not offered, as expected\n");
        return 0;
    }
    const int int64 = getenv("TEZHIP_INT64") != NULL;
    const int int8 = getenv("TEZHIP_INT8") != NULL;
    if (int64 && !query.features.shaderInt64) { fprintf(stderr, "no shaderInt64\n"); return 1; }
    if (address_features.bufferDeviceAddressCaptureReplay || address_features.bufferDeviceAddressMultiDevice)
        printf("addresses: the driver offers capture/replay or several devices too\n");
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceShaderFloat16Int8FeaturesKHR int8_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES_KHR,
        .shaderInt8 = VK_TRUE};
    VkPhysicalDevice8BitStorageFeaturesKHR storage8 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES_KHR,
        .pNext = &int8_features, .storageBuffer8BitAccess = VK_TRUE};
    VkPhysicalDeviceBufferDeviceAddressFeaturesKHR enable = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_KHR,
        .pNext = int8 ? &storage8 : NULL, .bufferDeviceAddress = VK_TRUE};
    VkPhysicalDeviceFeatures device_features = {.shaderInt64 = int64 ? VK_TRUE : VK_FALSE};
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(adapter, &properties);
    const char *device_enabled[6];
    uint32_t device_enabled_count = 0;
    if (properties.apiVersion < VK_API_VERSION_1_1) device_enabled[device_enabled_count++] = VK_KHR_DEVICE_GROUP_EXTENSION_NAME;
    device_enabled[device_enabled_count++] = VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME;
    if (needs_subset) device_enabled[device_enabled_count++] = "VK_KHR_portability_subset";
    if (int8) {
        device_enabled[device_enabled_count++] = "VK_KHR_8bit_storage";
        device_enabled[device_enabled_count++] = "VK_KHR_shader_float16_int8";
        device_enabled[device_enabled_count++] = "VK_KHR_storage_buffer_storage_class";
    }
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &enable, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = device_enabled_count, .ppEnabledExtensionNames = device_enabled,
        .pEnabledFeatures = &device_features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    address_of = (PFN_vkGetBufferDeviceAddressKHR)vkGetDeviceProcAddr(dev, "vkGetBufferDeviceAddressKHR");
    if (!address_of) { fprintf(stderr, "no vkGetBufferDeviceAddressKHR\n"); return 1; }

    // Inputs in one allocation, outputs in another: values[4], link, pairs[3]; out and other.
    enum { inputs_bytes = 4096, outputs_bytes = 4096, out_bytes = 4 + 4 * 64 };
    VkDeviceMemory inputs = addressable_memory(inputs_bytes), outputs = addressable_memory(outputs_bytes);
    uint8_t *inputs_mapped, *outputs_mapped;
    CHECK(vkMapMemory(dev, inputs, 0, VK_WHOLE_SIZE, 0, (void **)&inputs_mapped));
    CHECK(vkMapMemory(dev, outputs, 0, VK_WHOLE_SIZE, 0, (void **)&outputs_mapped));
    Buffer values = place_buffer(inputs, inputs_mapped, 0, 64), link = place_buffer(inputs, inputs_mapped, 256, 24),
        pairs = place_buffer(inputs, inputs_mapped, 512, 24);
    Buffer out = place_buffer(outputs, outputs_mapped, 0, out_bytes), other = place_buffer(outputs, outputs_mapped, 1024, out_bytes);
    uint32_t *v = (uint32_t *)values.mapped;
    for (uint32_t k = 0; k < 4; ++k) { v[4 * k] = 1000 * (k + 1); v[4 * k + 1] = k + 2; }
    uint32_t *p = (uint32_t *)pairs.mapped;
    for (uint32_t n = 0; n < 3; ++n) { p[2 * n] = 10 * n; p[2 * n + 1] = 100 + n; }
    memcpy(link.mapped, &out.address, 8);
    const uint32_t scale = 7000000;
    memcpy(link.mapped + 16, &scale, 4);

    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 32};
    VkPipelineLayoutCreateInfo pipeline_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &range};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &pipeline_layout_info, NULL, &pipeline_layout));
    VkShaderModule kernel = shader(argv[1]);
    VkComputePipelineCreateInfo compute_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = kernel,
            .pName = "main"}, .layout = pipeline_layout};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &compute_info, NULL, &pipeline));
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
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    const VkDeviceAddress push[4] = {values.address, link.address, pairs.address, other.address};
    vkCmdPushConstants(command, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof push, push);
    vkCmdDispatch(command, 1, 1, 1);
    VkMemoryBarrier shader_writes = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &shader_writes, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    // Every fourth invocation writes through `other`; the count is out's alone.
    const uint32_t *out_words = (const uint32_t *)out.mapped, *other_words = (const uint32_t *)other.mapped;
    if (out_words[0] != 64) fail("count", 0, out_words[0], 64);
    if (other_words[0] != 0) fail("other count", 0, other_words[0], 0);
    for (uint32_t i = 0; i < 64; ++i) {
        const uint32_t k = i % 4, n = i % 3;
        const uint32_t want = 1000 * (k + 1) + (k + 2) * i + scale + 10 * n + 100 + n;
        const uint32_t got = (k == 3 ? other_words : out_words)[1 + i], untouched = (k == 3 ? out_words : other_words)[1 + i];
        if (got != want) fail("word", (int)i, got, want);
        if (untouched != 0) fail("untouched word", (int)i, untouched, 0);
    }
    VkDeviceAddress copied;
    memcpy(&copied, link.mapped + 8, 8);
    if (copied != out.address) fail("copied pointer", 0, (uint32_t)copied, (uint32_t)out.address);

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyShaderModule(dev, kernel, NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    Buffer buffers[5] = {values, link, pairs, out, other};
    for (int k = 0; k < 5; ++k) vkDestroyBuffer(dev, buffers[k].buffer, NULL);
    vkFreeMemory(dev, inputs, NULL);
    vkFreeMemory(dev, outputs, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("addresses: every word, count and pointer matches\n");
    return 0;
}
