// Acceleration structures' life beside building them (VK_KHR_acceleration_structure), and what ray tracing pipelines take besides
// tests/vulkan/ray_trace.c's, every result checked:
//  - a quad's structure created over a buffer whose memory is bound afterwards, then compacted (its compacted size a query), that copy
//    cloned, and the clone serialized to memory and deserialized; four instance structures, one of each of the four;
//  - a set of eight structures, partially bound, four of them written, the last after the set was bound (updates after bind);
//  - a pipeline whose stack its commands set, from its stages' stack sizes;
//  - a storage image cleared, written by the launch and copied, all in one command buffer, twice, the second launch adding a push constant.
//
// usage: vulkan_ray_structures RAYGEN.spv MISS.spv CLOSEST_HIT.spv
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #x, r_); exit(1); } } while (0)

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties memory_properties;
static PFN_vkGetBufferDeviceAddressKHR buffer_address;
static int failures;

typedef struct { VkBuffer buffer; VkDeviceMemory memory; uint8_t *mapped; VkDeviceAddress address; } Buffer;

// A host-visible buffer of `size` bytes, its memory allocated with device addresses.
// A buffer with device addresses, its memory bound by bind_buffer (make_buffer does both).
static Buffer make_unbound(VkDeviceSize size, VkBufferUsageFlags usage) {
    Buffer b = {0};
    usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    CHECK(vkCreateBuffer(dev, &info, NULL, &b.buffer));
    return b;
}
static void bind_buffer(Buffer *out) {
    Buffer b = *out;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, b.buffer, &req);
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount && type == UINT32_MAX; ++i)
        if ((req.memoryTypeBits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & want) == want) type = i;
    if (type == UINT32_MAX) { fprintf(stderr, "no host-visible memory\n"); exit(1); }
    VkMemoryAllocateFlagsInfo flags = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    VkMemoryAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &flags, .allocationSize = req.size, .memoryTypeIndex = type};
    CHECK(vkAllocateMemory(dev, &alloc, NULL, &b.memory));
    CHECK(vkBindBufferMemory(dev, b.buffer, b.memory, 0));
    CHECK(vkMapMemory(dev, b.memory, 0, VK_WHOLE_SIZE, 0, (void **)&b.mapped));
    VkBufferDeviceAddressInfo where = {.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = b.buffer};
    b.address = buffer_address(dev, &where);
    *out = b;
}
static Buffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
    Buffer b = make_unbound(size, usage);
    bind_buffer(&b);
    return b;
}
static void drop_buffer(Buffer b) {
    vkDestroyBuffer(dev, b.buffer, NULL);
    vkFreeMemory(dev, b.memory, NULL);
}

static VkShaderModule shader(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(1); }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint32_t *code = malloc((size_t)size);
    if (fread(code, 1, (size_t)size, f) != (size_t)size) exit(1);
    fclose(f);
    VkShaderModuleCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = (size_t)size, .pCode = code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(dev, &info, NULL, &module));
    free(code);
    return module;
}

static atomic_uint validation_errors;
static VKAPI_ATTR VkBool32 VKAPI_CALL validation_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT types, const VkDebugUtilsMessengerCallbackDataEXT *data, void *user) {
    (void)severity; (void)types; (void)user;
    fprintf(stderr, "Vulkan validation: %s\n", data->pMessage);
    atomic_fetch_add(&validation_errors, 1);
    return VK_FALSE;
}

static int has_extension(const VkExtensionProperties *list, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; ++i) if (!strcmp(list[i].extensionName, name)) return 1;
    return 0;
}

static void expect(int ray, int word, float got, float want, float tolerance) {
    if (fabsf(got - want) <= tolerance) return;
    if (failures++ < 16) fprintf(stderr, "ray %d word %d: %g, expected %g\n", ray, word, got, want);
}

#define LOAD(name) PFN_##name name = (PFN_##name)vkGetDeviceProcAddr(dev, #name); if (!name) { fprintf(stderr, "no %s\n", #name); return 1; }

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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip ray trace", .apiVersion = VK_API_VERSION_1_1};
    VkInstanceCreateInfo create = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pNext = validate ? &debug : NULL,
        .flags = portable ? VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR : 0, .pApplicationInfo = &app,
        .enabledLayerCount = validate ? 1 : 0, .ppEnabledLayerNames = &layer_name, .enabledExtensionCount = enabled_count,
        .ppEnabledExtensionNames = enabled};
    VkInstance instance;
    CHECK(vkCreateInstance(&create, NULL, &instance));
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    if (validate) {
        PFN_vkCreateDebugUtilsMessengerEXT make = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT");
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
    // TEZHIP_RAYS_OPTIONAL: a device without the extension passes, saying so.
    if (getenv("TEZHIP_RAYS_OPTIONAL")) {
        uint32_t offered_count = 0;
        CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &offered_count, NULL));
        VkExtensionProperties *offered = calloc(offered_count ? offered_count : 1, sizeof *offered);
        CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &offered_count, offered));
        const int found = has_extension(offered, offered_count, VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
        free(offered);
        if (!found) { printf("%s not offered\n", VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME); return 0; }
    }
    VkPhysicalDeviceBufferDeviceAddressFeatures address_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR pipeline_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR,
        .pNext = &address_features};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR structure_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
        .pNext = &pipeline_features};
    VkPhysicalDeviceFeatures2 features2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &structure_features};
    vkGetPhysicalDeviceFeatures2(adapter, &features2);
    if (!structure_features.accelerationStructure || !pipeline_features.rayTracingPipeline || !address_features.bufferDeviceAddress) {
        fprintf(stderr, "no accelerationStructure, rayTracingPipeline or bufferDeviceAddress feature\n");
        return 1;
    }
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR rt = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR};
    VkPhysicalDeviceProperties2 properties2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &rt};
    vkGetPhysicalDeviceProperties2(adapter, &properties2);
    if (rt.shaderGroupHandleSize != 32 || rt.shaderGroupBaseAlignment > 64) { fprintf(stderr, "unexpected handle size or alignment\n"); return 1; }
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *device_names[9] = {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
        VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME, VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME, VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME,
        VK_KHR_SPIRV_1_4_EXTENSION_NAME, VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME};
    uint32_t name_count = 7;
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) device_names[name_count++] = "VK_KHR_portability_subset";
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceDescriptorIndexingFeatures enable_indexing = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES,
        .descriptorBindingPartiallyBound = VK_TRUE, .descriptorBindingStorageImageUpdateAfterBind = VK_TRUE};
    VkPhysicalDeviceBufferDeviceAddressFeatures enable_address = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES,
        .pNext = &enable_indexing, .bufferDeviceAddress = VK_TRUE};
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR enable_pipelines = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR,
        .pNext = &enable_address, .rayTracingPipeline = VK_TRUE};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR enable_structures = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
        .pNext = &enable_pipelines, .accelerationStructure = VK_TRUE, .descriptorBindingAccelerationStructureUpdateAfterBind = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &enable_structures, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = device_names};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    buffer_address = (PFN_vkGetBufferDeviceAddressKHR)vkGetDeviceProcAddr(dev, "vkGetBufferDeviceAddressKHR");
    if (!buffer_address) { fprintf(stderr, "no vkGetBufferDeviceAddressKHR\n"); return 1; }
    LOAD(vkCreateAccelerationStructureKHR)
    LOAD(vkDestroyAccelerationStructureKHR)
    LOAD(vkGetAccelerationStructureBuildSizesKHR)
    LOAD(vkGetAccelerationStructureDeviceAddressKHR)
    LOAD(vkCmdBuildAccelerationStructuresKHR)
    LOAD(vkCmdWriteAccelerationStructuresPropertiesKHR)
    LOAD(vkCmdCopyAccelerationStructureKHR)
    LOAD(vkCmdCopyAccelerationStructureToMemoryKHR)
    LOAD(vkCmdCopyMemoryToAccelerationStructureKHR)
    LOAD(vkGetDeviceAccelerationStructureCompatibilityKHR)
    LOAD(vkCreateRayTracingPipelinesKHR)
    LOAD(vkGetRayTracingShaderGroupHandlesKHR)
    LOAD(vkGetRayTracingShaderGroupStackSizeKHR)
    LOAD(vkCmdSetRayTracingPipelineStackSizeKHR)
    LOAD(vkCmdTraceRaysKHR)

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    VkMemoryBarrier built = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_TRANSFER_READ_BIT};
    const VkPipelineStageFlags building = VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_TRANSFER_BIT;
#define ORDER() vkCmdPipelineBarrier(command, building, building, 0, 1, &built, 0, NULL, 0, NULL)
#define RUN() do { CHECK(vkEndCommandBuffer(command)); CHECK(vkQueueSubmit(queue, 1, &submit, fence)); \
        CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull)); CHECK(vkResetFences(dev, 1, &fence)); } while (0)

    // A quad; its structure's buffer is bound once the structure exists.
    Buffer inputs = make_buffer(512, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
    const float quad[12] = {0, 0, 0, 0.5f, 0, 0, 0, 0.5f, 0, 0.5f, 0.5f, 0};
    const uint16_t indices[6] = {0, 1, 2, 1, 3, 2};
    memcpy(inputs.mapped, quad, sizeof quad);
    memcpy(inputs.mapped + 256, indices, sizeof indices);
    VkAccelerationStructureGeometryKHR triangles = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR, .geometry.triangles = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR,
            .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT, .vertexData.deviceAddress = inputs.address, .vertexStride = 12, .maxVertex = 3,
            .indexType = VK_INDEX_TYPE_UINT16, .indexData.deviceAddress = inputs.address + 256}, .flags = VK_GEOMETRY_OPAQUE_BIT_KHR};
    VkAccelerationStructureBuildGeometryInfoKHR bottom_build = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, .flags = VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR,
        .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, .geometryCount = 1, .pGeometries = &triangles};
    const uint32_t two = 2, one = 1;
    VkAccelerationStructureBuildSizesInfoKHR sizes = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bottom_build, &two, &sizes);
    // The four: built, compacted, cloned, deserialized.
    Buffer storage[4];
    VkAccelerationStructureKHR bottom[4];
    storage[0] = make_unbound(sizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
    Buffer scratch = make_buffer(sizes.buildScratchSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkAccelerationStructureCreateInfoKHR bottom_info = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
        .buffer = storage[0].buffer, .size = sizes.accelerationStructureSize, .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
    CHECK(vkCreateAccelerationStructureKHR(dev, &bottom_info, NULL, &bottom[0]));
    bind_buffer(&storage[0]);
    bottom_build.dstAccelerationStructure = bottom[0];
    bottom_build.scratchData.deviceAddress = scratch.address;
    VkQueryPoolCreateInfo query_info = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
        .queryCount = 1};
    VkQueryPool compacted, serialized;
    CHECK(vkCreateQueryPool(dev, &query_info, NULL, &compacted));
    query_info.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR;
    CHECK(vkCreateQueryPool(dev, &query_info, NULL, &serialized));
    const VkAccelerationStructureBuildRangeInfoKHR two_range = {2, 0, 0, 0}, one_range = {1, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR *two_ranges = &two_range;
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdResetQueryPool(command, compacted, 0, 1);
    vkCmdBuildAccelerationStructuresKHR(command, 1, &bottom_build, &two_ranges);
    ORDER();
    vkCmdWriteAccelerationStructuresPropertiesKHR(command, 1, &bottom[0], VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, compacted, 0);
    RUN();
    uint64_t small = 0;
    CHECK(vkGetQueryPoolResults(dev, compacted, 0, 1, sizeof small, &small, sizeof small, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
    if (small == 0 || small > sizes.accelerationStructureSize) {
        fprintf(stderr, "compacted size %llu of %llu\n", (unsigned long long)small, (unsigned long long)sizes.accelerationStructureSize);
        return 1;
    }
    for (int k = 1; k < 4; ++k) {
        storage[k] = make_buffer(small, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
        bottom_info.buffer = storage[k].buffer;
        bottom_info.size = small;
        CHECK(vkCreateAccelerationStructureKHR(dev, &bottom_info, NULL, &bottom[k]));
    }
    CHECK(vkBeginCommandBuffer(command, &begin));
    VkCopyAccelerationStructureInfoKHR copy = {.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR, .src = bottom[0], .dst = bottom[1],
        .mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR};
    vkCmdCopyAccelerationStructureKHR(command, &copy);
    ORDER();
    copy.src = bottom[1];
    copy.dst = bottom[2];
    copy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_CLONE_KHR;
    vkCmdCopyAccelerationStructureKHR(command, &copy);
    ORDER();
    vkCmdResetQueryPool(command, serialized, 0, 1);
    vkCmdWriteAccelerationStructuresPropertiesKHR(command, 1, &bottom[2], VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR, serialized, 0);
    RUN();
    uint64_t blob_size = 0;
    CHECK(vkGetQueryPoolResults(dev, serialized, 0, 1, sizeof blob_size, &blob_size, sizeof blob_size, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
    if (blob_size < 56) { fprintf(stderr, "serialized size %llu\n", (unsigned long long)blob_size); return 1; }
    Buffer blob = make_buffer(blob_size + 256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    const VkDeviceSize blob_at = (256 - blob.address % 256) % 256;
    CHECK(vkBeginCommandBuffer(command, &begin));
    VkCopyAccelerationStructureToMemoryInfoKHR out = {.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_TO_MEMORY_INFO_KHR, .src = bottom[2],
        .dst.deviceAddress = blob.address + blob_at, .mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_SERIALIZE_KHR};
    vkCmdCopyAccelerationStructureToMemoryKHR(command, &out);
    RUN();
    VkAccelerationStructureVersionInfoKHR version = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_VERSION_INFO_KHR, .pVersionData = blob.mapped + blob_at};
    VkAccelerationStructureCompatibilityKHR compatible = VK_ACCELERATION_STRUCTURE_COMPATIBILITY_INCOMPATIBLE_KHR;
    vkGetDeviceAccelerationStructureCompatibilityKHR(dev, &version, &compatible);
    if (compatible != VK_ACCELERATION_STRUCTURE_COMPATIBILITY_COMPATIBLE_KHR) { fprintf(stderr, "its own serialized structure is incompatible\n"); return 1; }

    // Its instance structures: the k-th of one instance of the k-th, one unit away, custom index 10 + k; built by one command.
    Buffer instances = make_buffer(4 * sizeof(VkAccelerationStructureInstanceKHR), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
    VkAccelerationStructureGeometryKHR instance_geometry[4];
    VkAccelerationStructureBuildGeometryInfoKHR top_build[4];
    const VkAccelerationStructureBuildRangeInfoKHR *top_ranges[4];
    VkAccelerationStructureKHR top[4];
    Buffer top_storage[4], top_scratch[4];
    for (int k = 0; k < 4; ++k) {
        VkAccelerationStructureDeviceAddressInfoKHR where = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, .accelerationStructure = bottom[k]};
        VkAccelerationStructureInstanceKHR placed = {.transform = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 1}}}, .instanceCustomIndex = 10 + (uint32_t)k,
            .mask = 0xff, .accelerationStructureReference = vkGetAccelerationStructureDeviceAddressKHR(dev, &where)};
        memcpy(instances.mapped + (size_t)k * sizeof placed, &placed, sizeof placed);
        instance_geometry[k] = (VkAccelerationStructureGeometryKHR){.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
            .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR, .geometry.instances = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
                .data.deviceAddress = instances.address + (VkDeviceSize)k * sizeof placed}};
        top_build[k] = (VkAccelerationStructureBuildGeometryInfoKHR){.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
            .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, .geometryCount = 1,
            .pGeometries = &instance_geometry[k]};
        VkAccelerationStructureBuildSizesInfoKHR top_sizes = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        vkGetAccelerationStructureBuildSizesKHR(dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &top_build[k], &one, &top_sizes);
        top_storage[k] = make_buffer(top_sizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
        top_scratch[k] = make_buffer(top_sizes.buildScratchSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        VkAccelerationStructureCreateInfoKHR top_info = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
            .buffer = top_storage[k].buffer, .size = top_sizes.accelerationStructureSize, .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
        CHECK(vkCreateAccelerationStructureKHR(dev, &top_info, NULL, &top[k]));
        top_build[k].dstAccelerationStructure = top[k];
        top_build[k].scratchData.deviceAddress = top_scratch[k].address;
        top_ranges[k] = &one_range;
    }
    CHECK(vkBeginCommandBuffer(command, &begin));
    VkCopyMemoryToAccelerationStructureInfoKHR in = {.sType = VK_STRUCTURE_TYPE_COPY_MEMORY_TO_ACCELERATION_STRUCTURE_INFO_KHR,
        .src.deviceAddress = blob.address + blob_at, .dst = bottom[3], .mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_DESERIALIZE_KHR};
    vkCmdCopyMemoryToAccelerationStructureKHR(command, &in);
    ORDER();
    vkCmdBuildAccelerationStructuresKHR(command, 4, top_build, top_ranges);
    RUN();

    // The image, 4 x 2, and the buffer it is copied to.
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R32G32B32A32_SFLOAT,
        .extent = {4, 2, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, image, &req);
    uint32_t type = 0;
    while (!(req.memoryTypeBits & (1u << type))) ++type;
    VkMemoryAllocateInfo image_alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = type};
    VkDeviceMemory image_memory;
    CHECK(vkAllocateMemory(dev, &image_alloc, NULL, &image_memory));
    CHECK(vkBindImageMemory(dev, image, image_memory, 0));
    const VkImageSubresourceRange whole = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = image_info.format, .subresourceRange = whole};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &view));
    Buffer results = make_buffer(2 * 128, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    // The set, its structures partially bound and updated after binding.
    const VkDescriptorBindingFlags binding_flags[2] = {VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT, 0};
    VkDescriptorSetLayoutBindingFlagsCreateInfo flags_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
        .bindingCount = 2, .pBindingFlags = binding_flags};
    VkDescriptorSetLayoutBinding bindings[2] = {{0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 8, VK_SHADER_STAGE_RAYGEN_BIT_KHR, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, NULL}};
    VkDescriptorSetLayoutCreateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .pNext = &flags_info,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT, .bindingCount = 2, .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_info, NULL, &set_layout));
    const VkPushConstantRange push = {VK_SHADER_STAGE_RAYGEN_BIT_KHR, 0, 4};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &set_layout,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &push};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &pipeline_layout));
    VkDescriptorPoolSize pool_sizes[2] = {{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 8}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT,
        .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = pool_sizes};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo alloc_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &alloc_info, &set));
    VkDescriptorImageInfo image_write = {.imageView = view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &image_write};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);
#define WRITE_STRUCTURE(k) do { VkWriteDescriptorSetAccelerationStructureKHR one_ = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, \
        .accelerationStructureCount = 1, .pAccelerationStructures = &top[k]}; \
        VkWriteDescriptorSet w_ = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = &one_, .dstSet = set, .dstBinding = 0, \
        .dstArrayElement = 2 * (uint32_t)(k), .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR}; \
        vkUpdateDescriptorSets(dev, 1, &w_, 0, NULL); } while (0)
    for (int k = 0; k < 3; ++k) WRITE_STRUCTURE(k);

    // The pipeline, its stack set by its commands.
    const VkShaderStageFlagBits kinds[3] = {VK_SHADER_STAGE_RAYGEN_BIT_KHR, VK_SHADER_STAGE_MISS_BIT_KHR, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR};
    VkPipelineShaderStageCreateInfo stages[3];
    VkRayTracingShaderGroupCreateInfoKHR groups[3];
    for (uint32_t k = 0; k < 3; ++k) {
        stages[k] = (VkPipelineShaderStageCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = kinds[k],
            .module = shader(argv[1 + k]), .pName = "main"};
        groups[k] = (VkRayTracingShaderGroupCreateInfoKHR){.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
            .type = k == 2 ? VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR : VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
            .generalShader = k == 2 ? VK_SHADER_UNUSED_KHR : k, .closestHitShader = k == 2 ? k : VK_SHADER_UNUSED_KHR,
            .anyHitShader = VK_SHADER_UNUSED_KHR, .intersectionShader = VK_SHADER_UNUSED_KHR};
    }
    const VkDynamicState stack_state = VK_DYNAMIC_STATE_RAY_TRACING_PIPELINE_STACK_SIZE_KHR;
    VkPipelineDynamicStateCreateInfo dynamic = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 1, .pDynamicStates = &stack_state};
    VkRayTracingPipelineCreateInfoKHR pipeline_info = {.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR, .stageCount = 3,
        .pStages = stages, .groupCount = 3, .pGroups = groups, .maxPipelineRayRecursionDepth = 1, .pDynamicState = &dynamic, .layout = pipeline_layout};
    VkPipeline pipeline;
    CHECK(vkCreateRayTracingPipelinesKHR(dev, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));
    const VkDeviceSize missing = vkGetRayTracingShaderGroupStackSizeKHR(dev, pipeline, 1, VK_SHADER_GROUP_SHADER_GENERAL_KHR),
        hitting = vkGetRayTracingShaderGroupStackSizeKHR(dev, pipeline, 2, VK_SHADER_GROUP_SHADER_CLOSEST_HIT_KHR);
    const VkDeviceSize stack = vkGetRayTracingShaderGroupStackSizeKHR(dev, pipeline, 0, VK_SHADER_GROUP_SHADER_GENERAL_KHR) + (missing > hitting ? missing : hitting);
    uint8_t handles[96];
    CHECK(vkGetRayTracingShaderGroupHandlesKHR(dev, pipeline, 0, 3, sizeof handles, handles));
    Buffer table = make_buffer(192, VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR);
    memset(table.mapped, 0, 192);
    for (int g = 0; g < 3; ++g) memcpy(table.mapped + 64 * g, handles + 32 * g, 32);

    const VkStridedDeviceAddressRegionKHR raygen = {table.address, 64, 64}, miss = {table.address + 64, 64, 64}, hit = {table.address + 128, 64, 64}, none = {0};
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline);
    vkCmdSetRayTracingPipelineStackSizeKHR(command, (uint32_t)stack);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline_layout, 0, 1, &set, 0, NULL);
    VkImageMemoryBarrier move = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image, .subresourceRange = whole,
        .srcAccessMask = 0, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &move);
    const VkClearColorValue grey = {.float32 = {-7, -7, -7, -7}};
    vkCmdClearColorImage(command, image, VK_IMAGE_LAYOUT_GENERAL, &grey, 1, &whole);
    move.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    for (int launch = 0; launch < 2; ++launch) {
        const float added = 100.0f * (float)launch;
        move.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
        move.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, 0, 0, NULL, 0, NULL, 1, &move);
        vkCmdPushConstants(command, pipeline_layout, VK_SHADER_STAGE_RAYGEN_BIT_KHR, 0, 4, &added);
        vkCmdTraceRaysKHR(command, &raygen, &miss, &hit, &none, 4, 2, 1);
        move.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        move.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &move);
        const VkBufferImageCopy region = {.bufferOffset = 128 * (VkDeviceSize)launch, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {4, 2, 1}};
        vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_GENERAL, results.buffer, 1, &region);
    }
    VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
    // The last structure, after the set was bound.
    WRITE_STRUCTURE(3);
    RUN();

    const float *r = (const float *)results.mapped;
    for (int launch = 0; launch < 2; ++launch)
        for (int ray = 0; ray < 8; ++ray) {
            const float added = 100.0f * (float)launch;
            const float hit_want[4] = {2, (float)(10 + ray % 4), 0.2f, 0.4f + added}, miss_want[4] = {0, 2.1f, 10, 77 + added};
            for (int k = 0; k < 4; ++k) expect(8 * launch + ray, k, r[32 * launch + 4 * ray + k], (ray < 4 ? hit_want : miss_want)[k], 1e-5f);
        }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    for (int k = 0; k < 3; ++k) vkDestroyShaderModule(dev, stages[k].module, NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyQueryPool(dev, compacted, NULL);
    vkDestroyQueryPool(dev, serialized, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, image, NULL);
    vkFreeMemory(dev, image_memory, NULL);
    for (int k = 0; k < 4; ++k) {
        vkDestroyAccelerationStructureKHR(dev, top[k], NULL);
        vkDestroyAccelerationStructureKHR(dev, bottom[k], NULL);
        drop_buffer(storage[k]);
        drop_buffer(top_storage[k]);
        drop_buffer(top_scratch[k]);
    }
    drop_buffer(table);
    drop_buffer(results);
    drop_buffer(instances);
    drop_buffer(blob);
    drop_buffer(scratch);
    drop_buffer(inputs);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("ray structures: late binding, compaction, cloning, serialization, sets updated after binding, stacks and images\n");
    return 0;
}
