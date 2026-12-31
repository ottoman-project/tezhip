// Acceleration structures and ray queries (VK_KHR_acceleration_structure, VK_KHR_ray_query) on a
// Vulkan driver. A 4 x 4 grid of rays along +z (ray_query.comp) through:
//  - primitive structure A (built with compaction allowed, then compacted through a compacted-size
//    query and a compacting copy): geometry 0, an indexed quad over [0, 0.5]^2 at z 0 (two opaque
//    triangles, 16-bit indices); geometry 1, a non-opaque triangle (0,0)-(0.5,0)-(0,0.5) moved
//    +0.5 in x by its geometry transform, unindexed;
//  - primitive structure B: two boxes 32 bytes apart (Tezhip copies boxes for its queries' box
//    tests), one over [0, 1] x [0.5, 1] x [-0.5, 0.5] and one over [0.9, 1] x [0, 0.05] x
//    [-0.5, 0.5] that no ray crosses;
//  - an instance structure of four instances: A (compacted) moved +1 in z, custom index 5, its
//    facing flipped (its triangles' area in ray space is positive, a back face by Vulkan's rule,
//    so front faces with the flip); B,
//    custom index 7; A with mask 0, which no ray hits, nearer; and an inactive instance (structure
//    0), nearer still. The instance structure is created before its buffer's memory is bound.
// Rays in the lower half hit A's triangles at t 2 (primitive and barycentrics by the diagonal; the
// non-opaque one confirmed by the shader), but the one past the moved triangle's diagonal misses;
// rays in the upper half hit B's box, the shader generating its intersection at t 2. Every ray's
// committed type, t, custom index, geometry and primitive, barycentrics and instance id checked.
//
// With ARRAY (`array`, and ray_query_array.comp), the instance structure is the middle of a
// descriptor array of three, between two empty instance structures, which the shader picks by a
// push constant: a ray reading another element misses. With `address` (and ray_query_address.comp),
// the shader takes the instance structure from its device address, a push constant
// (OpConvertUToAccelerationStructureKHR). With `positions` (and ray_query_positions.comp), A is built
// allowing data access (VK_KHR_ray_tracing_position_fetch), and each committed triangle's three
// vertex positions are checked: the quad's by its indices, the moved triangle's moved, through the
// compacting copy. With `serialize`, the instance structure and both primitive structures are
// serialized; the primitive ones deserialize into new structures, the instance structure's blob's
// handles are rewritten to them on the host, and it deserializes into the structure the rays then
// traverse: the same results.
//
// usage: vulkan_ray_query RAY_QUERY.comp.spv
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
    if (argc != 2 && argc != 3) return 2;
    const int array = argc == 3 && strcmp(argv[2], "array") == 0, by_address = argc == 3 && strcmp(argv[2], "address") == 0;
    const int positions = argc == 3 && strcmp(argv[2], "positions") == 0, serialize = argc == 3 && strcmp(argv[2], "serialize") == 0;
    if (argc == 3 && !array && !by_address && !positions && !serialize) return 2;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip ray query", .apiVersion = VK_API_VERSION_1_1};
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
    // TEZHIP_RAY_QUERY_OPTIONAL: a device without the extension passes, saying so.
    if (getenv("TEZHIP_RAY_QUERY_OPTIONAL")) {
        uint32_t offered_count = 0;
        CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &offered_count, NULL));
        VkExtensionProperties *offered = calloc(offered_count ? offered_count : 1, sizeof *offered);
        CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &offered_count, offered));
        const int found = has_extension(offered, offered_count, VK_KHR_RAY_QUERY_EXTENSION_NAME);
        free(offered);
        if (!found) { printf("%s not offered\n", VK_KHR_RAY_QUERY_EXTENSION_NAME); return 0; }
    }
    VkPhysicalDeviceBufferDeviceAddressFeatures address_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
    VkPhysicalDeviceRayQueryFeaturesKHR query_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, .pNext = &address_features};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR structure_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
        .pNext = &query_features};
    VkPhysicalDeviceFeatures2 features2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &structure_features};
    vkGetPhysicalDeviceFeatures2(adapter, &features2);
    if (!structure_features.accelerationStructure || !query_features.rayQuery || !address_features.bufferDeviceAddress) {
        fprintf(stderr, "no accelerationStructure, rayQuery or bufferDeviceAddress feature\n");
        return 1;
    }
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *device_names[10] = {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME,
        VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME, VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME, VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME,
        VK_KHR_SPIRV_1_4_EXTENSION_NAME, VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME};
    uint32_t name_count = 7;
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) device_names[name_count++] = "VK_KHR_portability_subset";
    if (positions) {
        if (!has_extension(device_extensions, device_count, VK_KHR_RAY_TRACING_POSITION_FETCH_EXTENSION_NAME)) {
            fprintf(stderr, "no VK_KHR_ray_tracing_position_fetch\n");
            return 1;
        }
        device_names[name_count++] = VK_KHR_RAY_TRACING_POSITION_FETCH_EXTENSION_NAME;
    }
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceRayTracingPositionFetchFeaturesKHR enable_positions = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_POSITION_FETCH_FEATURES_KHR,
        .rayTracingPositionFetch = VK_TRUE};
    VkPhysicalDeviceBufferDeviceAddressFeatures enable_address = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES,
        .pNext = positions ? &enable_positions : NULL, .bufferDeviceAddress = VK_TRUE};
    VkPhysicalDeviceRayQueryFeaturesKHR enable_query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR,
        .pNext = &enable_address, .rayQuery = VK_TRUE};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR enable_structures = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
        .pNext = &enable_query, .accelerationStructure = VK_TRUE};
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
    LOAD(vkCmdCopyAccelerationStructureKHR)
    LOAD(vkCmdWriteAccelerationStructuresPropertiesKHR)
    LOAD(vkCmdCopyAccelerationStructureToMemoryKHR)
    LOAD(vkCmdCopyMemoryToAccelerationStructureKHR)
    LOAD(vkGetDeviceAccelerationStructureCompatibilityKHR)

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_alloc, &command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    VkMemoryBarrier built = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
        .dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR};

    // The geometry: A's quad (4 vertices, 6 indices), A's moved triangle (3 vertices) and its
    // transform, and B's boxes, each at a 256-byte offset.
    Buffer inputs = make_buffer(2048, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
    const float quad[12] = {0, 0, 0, 0.5f, 0, 0, 0, 0.5f, 0, 0.5f, 0.5f, 0};
    const uint16_t indices[6] = {0, 1, 2, 1, 3, 2};
    const float triangle[9] = {0, 0, 0, 0.5f, 0, 0, 0, 0.5f, 0};
    const VkTransformMatrixKHR moved = {{{1, 0, 0, 0.5f}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    const VkAabbPositionsKHR box = {0, 0.5f, -0.5f, 1, 1, 0.5f}, corner = {0.9f, 0, -0.5f, 1, 0.05f, 0.5f};
    memcpy(inputs.mapped, quad, sizeof quad);
    memcpy(inputs.mapped + 256, indices, sizeof indices);
    memcpy(inputs.mapped + 512, triangle, sizeof triangle);
    memcpy(inputs.mapped + 768, &moved, sizeof moved);
    memcpy(inputs.mapped + 1024, &box, sizeof box);
    memcpy(inputs.mapped + 1056, &corner, sizeof corner);
    VkAccelerationStructureGeometryKHR a_geometries[2] = {
        {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
         .geometry.triangles = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR, .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
             .vertexData.deviceAddress = inputs.address, .vertexStride = 12, .maxVertex = 3, .indexType = VK_INDEX_TYPE_UINT16,
             .indexData.deviceAddress = inputs.address + 256}, .flags = VK_GEOMETRY_OPAQUE_BIT_KHR},
        {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, .geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR,
         .geometry.triangles = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR, .vertexFormat = VK_FORMAT_R32G32B32_SFLOAT,
             .vertexData.deviceAddress = inputs.address + 512, .vertexStride = 12, .maxVertex = 2, .indexType = VK_INDEX_TYPE_NONE_KHR,
             .transformData.deviceAddress = inputs.address + 768}, .flags = 0}};
    VkAccelerationStructureGeometryKHR b_geometry = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_AABBS_KHR, .geometry.aabbs = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR,
            .data.deviceAddress = inputs.address + 1024, .stride = 32}, .flags = 0};
    VkAccelerationStructureBuildGeometryInfoKHR builds[2] = {
        {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR, .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
         .flags = VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR | (positions ? VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DATA_ACCESS_BIT_KHR : 0),
         .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR,
         .geometryCount = 2, .pGeometries = a_geometries},
        {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR, .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR,
         .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, .geometryCount = 1, .pGeometries = &b_geometry}};
    const uint32_t a_counts[2] = {2, 1}, b_counts[1] = {2};
    VkAccelerationStructureBuildSizesInfoKHR a_sizes = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    VkAccelerationStructureBuildSizesInfoKHR b_sizes = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &builds[0], a_counts, &a_sizes);
    vkGetAccelerationStructureBuildSizesKHR(dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &builds[1], b_counts, &b_sizes);
    if (!a_sizes.accelerationStructureSize || !b_sizes.accelerationStructureSize) { fprintf(stderr, "no build sizes\n"); return 1; }
    // Both primitive structures in one buffer (B at a 256-byte offset past A), one scratch each.
    const VkDeviceSize b_offset = (a_sizes.accelerationStructureSize + 255) & ~(VkDeviceSize)255;
    Buffer storage = make_buffer(b_offset + b_sizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
    const VkDeviceSize b_scratch = (a_sizes.buildScratchSize + 255) & ~(VkDeviceSize)255;
    Buffer scratch = make_buffer(b_scratch + b_sizes.buildScratchSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkAccelerationStructureCreateInfoKHR a_info = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, .buffer = storage.buffer,
        .size = a_sizes.accelerationStructureSize, .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
    VkAccelerationStructureCreateInfoKHR b_info = a_info;
    b_info.offset = b_offset;
    b_info.size = b_sizes.accelerationStructureSize;
    VkAccelerationStructureKHR a, b;
    CHECK(vkCreateAccelerationStructureKHR(dev, &a_info, NULL, &a));
    CHECK(vkCreateAccelerationStructureKHR(dev, &b_info, NULL, &b));
    builds[0].dstAccelerationStructure = a;
    builds[0].scratchData.deviceAddress = scratch.address;
    builds[1].dstAccelerationStructure = b;
    builds[1].scratchData.deviceAddress = scratch.address + b_scratch;
    const VkAccelerationStructureBuildRangeInfoKHR a_ranges[2] = {{2, 0, 0, 0}, {1, 0, 0, 0}}, b_ranges[1] = {{2, 0, 0, 0}};
    const VkAccelerationStructureBuildRangeInfoKHR *ranges[2] = {a_ranges, b_ranges};
    VkQueryPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
        .queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, .queryCount = 1};
    VkQueryPool sizes_pool;
    CHECK(vkCreateQueryPool(dev, &pool_info, NULL, &sizes_pool));
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdBuildAccelerationStructuresKHR(command, 2, builds, ranges);
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        0, 1, &built, 0, NULL, 0, NULL);
    vkCmdResetQueryPool(command, sizes_pool, 0, 1);
    vkCmdWriteAccelerationStructuresPropertiesKHR(command, 1, &a, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, sizes_pool, 0);
    CHECK(vkEndCommandBuffer(command));
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));
    CHECK(vkResetFences(dev, 1, &fence));
    uint64_t compacted = 0;
    CHECK(vkGetQueryPoolResults(dev, sizes_pool, 0, 1, sizeof compacted, &compacted, sizeof compacted,
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
    if (compacted == 0 || compacted > a_sizes.accelerationStructureSize) {
        fprintf(stderr, "compacted size %llu of %llu\n", (unsigned long long)compacted, (unsigned long long)a_sizes.accelerationStructureSize);
        return 1;
    }

    // A compacted into a buffer of its own; then the instances and the instance structure.
    Buffer compact_storage = make_buffer(compacted, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
    VkAccelerationStructureCreateInfoKHR compact_info = a_info;
    compact_info.buffer = compact_storage.buffer;
    compact_info.size = compacted;
    VkAccelerationStructureKHR a_compact;
    CHECK(vkCreateAccelerationStructureKHR(dev, &compact_info, NULL, &a_compact));
    VkAccelerationStructureDeviceAddressInfoKHR address_info = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
        .accelerationStructure = a_compact};
    const VkDeviceAddress a_address = vkGetAccelerationStructureDeviceAddressKHR(dev, &address_info);
    address_info.accelerationStructure = b;
    const VkDeviceAddress b_address = vkGetAccelerationStructureDeviceAddressKHR(dev, &address_info);
    if (!a_address || !b_address || a_address % 256 || b_address % 256 || b_address != storage.address + b_offset) {
        fprintf(stderr, "addresses %llx %llx\n", (unsigned long long)a_address, (unsigned long long)b_address);
        return 1;
    }
    Buffer instances = make_buffer(4 * sizeof(VkAccelerationStructureInstanceKHR), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
    VkAccelerationStructureInstanceKHR placed[4] = {
        {.transform = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 1}}}, .instanceCustomIndex = 5, .mask = 0xff,
         .flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FLIP_FACING_BIT_KHR, .accelerationStructureReference = a_address},
        {.transform = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}}, .instanceCustomIndex = 7, .mask = 0xff, .accelerationStructureReference = b_address},
        {.transform = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0.5f}}}, .instanceCustomIndex = 9, .mask = 0, .accelerationStructureReference = a_address},
        {.transform = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0.25f}}}, .instanceCustomIndex = 11, .mask = 0xff, .accelerationStructureReference = 0}};
    memcpy(instances.mapped, placed, sizeof placed);
    VkAccelerationStructureGeometryKHR instance_geometry = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR, .geometry.instances = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
            .data.deviceAddress = instances.address}};
    VkAccelerationStructureBuildGeometryInfoKHR top_build = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, .geometryCount = 1,
        .pGeometries = &instance_geometry};
    const uint32_t top_counts[1] = {4};
    VkAccelerationStructureBuildSizesInfoKHR top_sizes = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &top_build, top_counts, &top_sizes);
    // The instance structure is created before its buffer is bound, as Vulkan allows.
    Buffer top_storage = make_unbound(top_sizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
    Buffer top_scratch = make_buffer(top_sizes.buildScratchSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkAccelerationStructureCreateInfoKHR top_info = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
        .buffer = top_storage.buffer, .size = top_sizes.accelerationStructureSize, .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
    VkAccelerationStructureKHR top;
    CHECK(vkCreateAccelerationStructureKHR(dev, &top_info, NULL, &top));
    bind_buffer(&top_storage);
    top_build.dstAccelerationStructure = top;
    top_build.scratchData.deviceAddress = top_scratch.address;
    const VkAccelerationStructureBuildRangeInfoKHR top_range = {4, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR *top_ranges = &top_range;
    // An empty instance structure (array's other elements).
    VkAccelerationStructureBuildGeometryInfoKHR empty_build = top_build;
    const uint32_t empty_counts[1] = {0};
    VkAccelerationStructureBuildSizesInfoKHR empty_sizes = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &empty_build, empty_counts, &empty_sizes);
    Buffer empty_storage = make_buffer(empty_sizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
    Buffer empty_scratch = make_buffer(empty_sizes.buildScratchSize ? empty_sizes.buildScratchSize : 256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkAccelerationStructureCreateInfoKHR empty_info = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
        .buffer = empty_storage.buffer, .size = empty_sizes.accelerationStructureSize, .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
    VkAccelerationStructureKHR empty;
    CHECK(vkCreateAccelerationStructureKHR(dev, &empty_info, NULL, &empty));
    empty_build.dstAccelerationStructure = empty;
    empty_build.scratchData.deviceAddress = empty_scratch.address;
    const VkAccelerationStructureBuildRangeInfoKHR empty_range = {0, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR *empty_ranges = &empty_range;

    // The query kernel: the instance structure at binding 0, the results at binding 1.
    Buffer results = make_buffer(48 * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memset(results.mapped, 0xff, 48 * 16);
    VkDescriptorSetLayoutBinding bindings[2] = {{0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, array ? 3 : 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_info, NULL, &set_layout));
    const VkPushConstantRange pick = {VK_SHADER_STAGE_COMPUTE_BIT, 0, by_address ? 8 : 4};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &set_layout,
        .pushConstantRangeCount = array || by_address ? 1 : 0, .pPushConstantRanges = &pick};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &pipeline_layout));
    VkDescriptorPoolSize pool_sizes[2] = {{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 3}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    VkDescriptorPoolCreateInfo descriptor_pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2,
        .pPoolSizes = pool_sizes};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &descriptor_pool_info, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo set_alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &set_alloc, &set));
    const VkAccelerationStructureKHR scenes[3] = {empty, top, empty};
    VkWriteDescriptorSetAccelerationStructureKHR structure_write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .accelerationStructureCount = array ? 3 : 1, .pAccelerationStructures = array ? scenes : &top};
    VkDescriptorBufferInfo results_info = {results.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = &structure_write, .dstSet = set, .dstBinding = 0, .descriptorCount = array ? 3 : 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &results_info}};
    vkUpdateDescriptorSets(dev, 2, writes, 0, NULL);
    VkShaderModule module = shader(argv[1]);
    VkComputePipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module, .pName = "main"},
        .layout = pipeline_layout};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));

    CHECK(vkResetCommandBuffer(command, 0));
    CHECK(vkBeginCommandBuffer(command, &begin));
    VkCopyAccelerationStructureInfoKHR compact = {.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR, .src = a, .dst = a_compact,
        .mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR};
    vkCmdCopyAccelerationStructureKHR(command, &compact);
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        0, 1, &built, 0, NULL, 0, NULL);
    vkCmdBuildAccelerationStructuresKHR(command, 1, &top_build, &top_ranges);
    if (array) vkCmdBuildAccelerationStructuresKHR(command, 1, &empty_build, &empty_ranges);
    // Serialization: the three structures into blobs, the primitive ones out into copies, the
    // instance structure's handles pointed at them, and it out into the structure traced.
    VkAccelerationStructureKHR copies[3] = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE};
    Buffer blobs[3], copy_storage[3];
    VkQueryPool serial_pool = VK_NULL_HANDLE;
    if (serialize) {
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
            0, 1, &built, 0, NULL, 0, NULL);
        const VkAccelerationStructureKHR originals[3] = {top, a_compact, b};
        VkQueryPoolCreateInfo serial_info = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR, .queryCount = 3};
        CHECK(vkCreateQueryPool(dev, &serial_info, NULL, &serial_pool));
        vkCmdResetQueryPool(command, serial_pool, 0, 3);
        vkCmdWriteAccelerationStructuresPropertiesKHR(command, 3, originals, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR, serial_pool, 0);
        CHECK(vkEndCommandBuffer(command));
        CHECK(vkQueueSubmit(queue, 1, &submit, fence));
        CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));
        CHECK(vkResetFences(dev, 1, &fence));
        uint64_t serial_sizes[3];
        CHECK(vkGetQueryPoolResults(dev, serial_pool, 0, 3, sizeof serial_sizes, serial_sizes, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
        CHECK(vkResetCommandBuffer(command, 0));
        CHECK(vkBeginCommandBuffer(command, &begin));
        for (int k = 0; k < 3; ++k) {
            blobs[k] = make_buffer(serial_sizes[k], VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            const VkCopyAccelerationStructureToMemoryInfoKHR out = {.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_TO_MEMORY_INFO_KHR,
                .src = originals[k], .dst.deviceAddress = blobs[k].address, .mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_SERIALIZE_KHR};
            vkCmdCopyAccelerationStructureToMemoryKHR(command, &out);
        }
        CHECK(vkEndCommandBuffer(command));
        CHECK(vkQueueSubmit(queue, 1, &submit, fence));
        CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));
        CHECK(vkResetFences(dev, 1, &fence));
        for (int k = 0; k < 3; ++k) {
            const VkAccelerationStructureVersionInfoKHR version = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_VERSION_INFO_KHR,
                .pVersionData = blobs[k].mapped};
            VkAccelerationStructureCompatibilityKHR compatible = VK_ACCELERATION_STRUCTURE_COMPATIBILITY_INCOMPATIBLE_KHR;
            vkGetDeviceAccelerationStructureCompatibilityKHR(dev, &version, &compatible);
            if (compatible != VK_ACCELERATION_STRUCTURE_COMPATIBILITY_COMPATIBLE_KHR) { fprintf(stderr, "blob %d incompatible\n", k); return 1; }
            uint64_t deserialized;
            memcpy(&deserialized, blobs[k].mapped + 40, 8);
            copy_storage[k] = make_buffer(deserialized, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
            const VkAccelerationStructureCreateInfoKHR copy_info = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
                .buffer = copy_storage[k].buffer, .size = deserialized,
                .type = k == 0 ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
            CHECK(vkCreateAccelerationStructureKHR(dev, &copy_info, NULL, &copies[k]));
        }
        // The instance blob's handles (one an instance, from byte 56, their count at 48): each original
        // primitive structure's address replaced by its copy's.
        address_info.accelerationStructure = copies[1];
        const VkDeviceAddress a_copy = vkGetAccelerationStructureDeviceAddressKHR(dev, &address_info);
        address_info.accelerationStructure = copies[2];
        const VkDeviceAddress b_copy = vkGetAccelerationStructureDeviceAddressKHR(dev, &address_info);
        uint64_t handle_count;
        memcpy(&handle_count, blobs[0].mapped + 48, 8);
        if (handle_count != 4) { fprintf(stderr, "instance blob holds %llu handles, not 4\n", (unsigned long long)handle_count); failures++; }
        for (uint64_t i = 0; i < handle_count && i < 4; ++i) {
            uint64_t handle;
            memcpy(&handle, blobs[0].mapped + 56 + 8 * i, 8);
            handle = handle == a_address ? a_copy : handle == b_address ? b_copy : handle;
            memcpy(blobs[0].mapped + 56 + 8 * i, &handle, 8);
        }
        CHECK(vkResetCommandBuffer(command, 0));
        CHECK(vkBeginCommandBuffer(command, &begin));
        for (int k = 2; k >= 0; --k) {
            const VkCopyMemoryToAccelerationStructureInfoKHR in = {.sType = VK_STRUCTURE_TYPE_COPY_MEMORY_TO_ACCELERATION_STRUCTURE_INFO_KHR,
                .src.deviceAddress = blobs[k].address, .dst = copies[k], .mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_DESERIALIZE_KHR};
            vkCmdCopyMemoryToAccelerationStructureKHR(command, &in);
            if (k == 1)
                vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                    0, 1, &built, 0, NULL, 0, NULL);
        }
        structure_write.pAccelerationStructures = &copies[0];
        vkUpdateDescriptorSets(dev, 2, writes, 0, NULL);
    }
    VkMemoryBarrier traced = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
        .dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &traced,
        0, NULL, 0, NULL);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &set, 0, NULL);
    const uint32_t which = 1;
    if (array) vkCmdPushConstants(command, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &which);
    if (by_address) {
        const VkAccelerationStructureDeviceAddressInfoKHR where = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
            .accelerationStructure = top};
        const VkDeviceAddress top_address = vkGetAccelerationStructureDeviceAddressKHR(dev, &where);
        vkCmdPushConstants(command, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 8, &top_address);
    }
    vkCmdDispatch(command, 1, 1, 1);
    VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    const float *r = (const float *)results.mapped;
    // TEZHIP_RAY_DUMP=1 prints every ray's words.
    if (getenv("TEZHIP_RAY_DUMP"))
        for (int ray = 0; ray < 16; ++ray) {
            printf("ray %2d:", ray);
            for (int k = 0; k < 8; ++k) printf(" %g", r[8 * ray + k]);
            printf("\n");
        }
    for (int ray = 0; positions && ray < 16; ++ray) {
        const int ix = ray % 4, iy = ray / 4;
        const float x = 0.1f + 0.25f * (float)ix, y = 0.1f + 0.25f * (float)iy;
        const float *w = r + 12 * ray;
        // The quad's primitive 0 (indices 0, 1, 2) or 1 (1, 3, 2), the moved triangle's corners moved
        // +0.5 in x, or zeros (boxes and misses).
        float want[12] = {0};
        const float quad0[9] = {0, 0, 0, 0.5f, 0, 0, 0, 0.5f, 0}, quad1[9] = {0.5f, 0, 0, 0.5f, 0.5f, 0, 0, 0.5f, 0};
        const float moved[9] = {0.5f, 0, 0, 1, 0, 0, 0.5f, 0.5f, 0};
        const float *corners = iy >= 2 ? NULL : ix < 2 ? (x + y < 0.5f ? quad0 : quad1) : ((x - 0.5f) + y < 0.5f ? moved : NULL);
        for (int k = 0; corners && k < 3; ++k) {
            for (int c = 0; c < 3; ++c) want[4 * k + c] = corners[3 * k + c];
            want[4 * k + 3] = 1;
        }
        for (int k = 0; k < 12; ++k) expect(ray, k, w[k], want[k], 1e-6f);
    }
    for (int ray = 0; !positions && ray < 16; ++ray) {
        const int ix = ray % 4, iy = ray / 4;
        const float x = 0.1f + 0.25f * (float)ix, y = 0.1f + 0.25f * (float)iy;
        const float *w = r + 8 * ray;
        if (iy >= 2) {
            // B's box: generated at t 2, custom index 7, instance 1.
            const float want[8] = {2, 2, 7, 0, 0, 0, 1, 0};
            for (int k = 0; k < 8; ++k) expect(ray, k, w[k], want[k], 1e-6f);
        } else if (ix < 2) {
            // A's quad, primitive 0 left of the diagonal x + y = 0.5; barycentrics against
            // primitive 0's vertices (0,0), (0.5,0), (0,0.5) or primitive 1's (0.5,0), (0.5,0.5), (0,0.5).
            const int p = x + y < 0.5f ? 0 : 1;
            const float u = p == 0 ? x / 0.5f : 2 * x + 2 * y - 1, v = p == 0 ? y / 0.5f : 1 - 2 * x;
            const float want[8] = {1, 2, 5, (float)p, u, v, 0, 1};
            for (int k = 0; k < 8; ++k) expect(ray, k, w[k], want[k], 1e-5f);
        } else if ((x - 0.5f) + y < 0.5f) {
            // A's moved triangle (geometry 1), confirmed by the shader.
            const float want[8] = {1, 2, 5, 16, (x - 0.5f) / 0.5f, y / 0.5f, 0, 1};
            for (int k = 0; k < 8; ++k) expect(ray, k, w[k], want[k], 1e-5f);
        } else {
            for (int k = 0; k < 8; ++k) expect(ray, k, w[k], 0, 0);
        }
    }

    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyShaderModule(dev, module, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyQueryPool(dev, sizes_pool, NULL);
    vkDestroyAccelerationStructureKHR(dev, top, NULL);
    vkDestroyAccelerationStructureKHR(dev, empty, NULL);
    for (int k = 0; serialize && k < 3; ++k) {
        vkDestroyAccelerationStructureKHR(dev, copies[k], NULL);
        drop_buffer(copy_storage[k]);
        drop_buffer(blobs[k]);
    }
    if (serial_pool) vkDestroyQueryPool(dev, serial_pool, NULL);
    vkDestroyAccelerationStructureKHR(dev, a_compact, NULL);
    vkDestroyAccelerationStructureKHR(dev, b, NULL);
    vkDestroyAccelerationStructureKHR(dev, a, NULL);
    drop_buffer(results);
    drop_buffer(top_scratch);
    drop_buffer(empty_scratch);
    drop_buffer(empty_storage);
    drop_buffer(top_storage);
    drop_buffer(instances);
    drop_buffer(compact_storage);
    drop_buffer(scratch);
    drop_buffer(storage);
    drop_buffer(inputs);
    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("ray query: compacted triangles and boxes, transforms, custom indices, masks, inactive instances match\n");
    return 0;
}
