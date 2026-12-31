// Ray tracing pipelines' recursion (VK_KHR_ray_tracing_pipeline) on a Vulkan driver. A primitive
// structure of one quad over [0, 0.5]^2 at z 0, and three instances of it: moved +1 in z (custom
// index 5), moved +0.5 in x and +1 in z (custom index 9), and scaled 2x over [0, 1]^2 at z 2
// (custom index 7). A raygen stage (ray_depth.rgen) traces a 4 x 4 grid of rays along +z from
// z = -1; every hit's closest-hit stage (ray_depth.rchit) records its distance and custom index,
// and on the near quads traces a second ray from its hit along +z, whose closest hit (on the far
// quad, a level deeper) it records too. With maxPipelineRayRecursionDepth 2 (DEPTH): the lower
// rays read (2, 5 or 9, 1, 7), the upper (3, 7, 0, 0). With 1 the second rays trace nothing,
// which Vulkan leaves undefined and Tezhip does: (2, 5 or 9, -1, -1).
//
// Tezhip offers ray tracing
// pipelines on Metal unless TEZHIP_RAY_PIPELINES=0.
//
// With LAUNCH `indirect` (else `direct`), an indirect launch (vkCmdTraceRaysIndirectKHR) whose size the command
// buffer writes first (vkCmdUpdateBuffer, over a buffer the host zeroed): 4 x 3, the top row of rays
// not traced and its results left as filled (all bits set).
//
// With LAUNCH `indirect2`, the same through vkCmdTraceRaysIndirect2KHR (VK_KHR_ray_tracing_maintenance1):
// the binding table's regions in the command the command buffer writes too.
//
// With LAUNCH `culled`, a direct launch of a pipeline that skips triangles
// (VK_PIPELINE_CREATE_RAY_TRACING_SKIP_TRIANGLES_BIT_KHR, rayTraversalPrimitiveCulling): every ray
// misses (0, 0, 0, 77).
//
// With LAUNCH `library`, a direct launch of a pipeline whose miss and hit groups come from a library
// it links (VK_KHR_pipeline_library; the library destroyed once the pipeline is made), its own
// group the raygen's: the groups in the same order, the same results. The library's group handles
// (VK_EXT_pipeline_library_group_handles) must equal the linked pipeline's, and its binding table
// takes the library's.
//
// The rays' start (z = -1) is a uniform buffer alone in set 1, at binding 1 after an empty binding 0
// (a set Tezhip on Metal binds directly, as the buffer itself): read from anywhere else, every ray's
// distances are wrong.
//
// usage: vulkan_ray_depth RAYGEN.spv MISS.spv CLOSEST_HIT.spv DEPTH direct|indirect|indirect2|culled|library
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
    if (argc != 6) return 2;
    const uint32_t depth = (uint32_t)atoi(argv[4]);
    const int indirect2 = strcmp(argv[5], "indirect2") == 0;
    const int indirect = strcmp(argv[5], "indirect") == 0 || indirect2, culled = strcmp(argv[5], "culled") == 0, library = strcmp(argv[5], "library") == 0;
    if (!indirect && !culled && !library && strcmp(argv[5], "direct") != 0) return 2;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip ray depth", .apiVersion = VK_API_VERSION_1_1};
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
    if (!structure_features.accelerationStructure || !pipeline_features.rayTracingPipeline || !address_features.bufferDeviceAddress ||
        (indirect && !pipeline_features.rayTracingPipelineTraceRaysIndirect) || (culled && !pipeline_features.rayTraversalPrimitiveCulling)) {
        fprintf(stderr, "no accelerationStructure, rayTracingPipeline, rayTracingPipelineTraceRaysIndirect, rayTraversalPrimitiveCulling or bufferDeviceAddress feature\n");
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
    const char *device_names[12] = {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
        VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME, VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME, VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME,
        VK_KHR_SPIRV_1_4_EXTENSION_NAME, VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME};
    uint32_t name_count = 7;
    int library_groups = 0;
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) device_names[name_count++] = "VK_KHR_portability_subset";
    if (indirect2) {
        if (!has_extension(device_extensions, device_count, VK_KHR_RAY_TRACING_MAINTENANCE_1_EXTENSION_NAME)) { fprintf(stderr, "no VK_KHR_ray_tracing_maintenance1\n"); return 1; }
        device_names[name_count++] = VK_KHR_RAY_TRACING_MAINTENANCE_1_EXTENSION_NAME;
    }
    if (library) {
        if (!has_extension(device_extensions, device_count, VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME)) { fprintf(stderr, "no VK_KHR_pipeline_library\n"); return 1; }
        device_names[name_count++] = VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME;
        // Without it (host Vulkan's), the linked pipeline's handles alone.
        library_groups = has_extension(device_extensions, device_count, VK_EXT_PIPELINE_LIBRARY_GROUP_HANDLES_EXTENSION_NAME);
        if (library_groups) device_names[name_count++] = VK_EXT_PIPELINE_LIBRARY_GROUP_HANDLES_EXTENSION_NAME;
    }
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDevicePipelineLibraryGroupHandlesFeaturesEXT enable_handles = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_LIBRARY_GROUP_HANDLES_FEATURES_EXT, .pipelineLibraryGroupHandles = VK_TRUE};
    VkPhysicalDeviceRayTracingMaintenance1FeaturesKHR enable_maintenance = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_MAINTENANCE_1_FEATURES_KHR, .rayTracingMaintenance1 = VK_TRUE,
        .rayTracingPipelineTraceRaysIndirect2 = VK_TRUE};
    VkPhysicalDeviceBufferDeviceAddressFeatures enable_address = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES,
        .pNext = library_groups ? (void *)&enable_handles : indirect2 ? (void *)&enable_maintenance : NULL, .bufferDeviceAddress = VK_TRUE};
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR enable_pipelines = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR,
        .pNext = &enable_address, .rayTracingPipeline = VK_TRUE, .rayTracingPipelineTraceRaysIndirect = indirect ? VK_TRUE : VK_FALSE,
        .rayTraversalPrimitiveCulling = culled ? VK_TRUE : VK_FALSE};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR enable_structures = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
        .pNext = &enable_pipelines, .accelerationStructure = VK_TRUE};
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
    LOAD(vkCreateRayTracingPipelinesKHR)
    LOAD(vkGetRayTracingShaderGroupHandlesKHR)
    LOAD(vkCmdTraceRaysKHR)
    LOAD(vkCmdTraceRaysIndirectKHR)
    PFN_vkCmdTraceRaysIndirect2KHR vkCmdTraceRaysIndirect2KHR = (PFN_vkCmdTraceRaysIndirect2KHR)vkGetDeviceProcAddr(dev, "vkCmdTraceRaysIndirect2KHR");
    if (indirect2 && !vkCmdTraceRaysIndirect2KHR) { fprintf(stderr, "no vkCmdTraceRaysIndirect2KHR\n"); return 1; }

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
    VkMemoryBarrier built = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
        .dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR};

    // The quad (4 vertices, 6 indices) and its primitive structure.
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
        .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, .geometryCount = 1,
        .pGeometries = &triangles};
    const uint32_t bottom_counts[1] = {2};
    VkAccelerationStructureBuildSizesInfoKHR bottom_sizes = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bottom_build, bottom_counts, &bottom_sizes);
    Buffer bottom_storage = make_buffer(bottom_sizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
    Buffer bottom_scratch = make_buffer(bottom_sizes.buildScratchSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkAccelerationStructureCreateInfoKHR bottom_info = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
        .buffer = bottom_storage.buffer, .size = bottom_sizes.accelerationStructureSize, .type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR};
    VkAccelerationStructureKHR bottom;
    CHECK(vkCreateAccelerationStructureKHR(dev, &bottom_info, NULL, &bottom));
    bottom_build.dstAccelerationStructure = bottom;
    bottom_build.scratchData.deviceAddress = bottom_scratch.address;
    VkAccelerationStructureDeviceAddressInfoKHR address_info = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR,
        .accelerationStructure = bottom};
    const VkDeviceAddress bottom_address = vkGetAccelerationStructureDeviceAddressKHR(dev, &address_info);

    // Two instances of it, at binding table offsets 0 and 1, and the instance structure.
    Buffer instances = make_buffer(3 * sizeof(VkAccelerationStructureInstanceKHR), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
    VkAccelerationStructureInstanceKHR placed[3] = {
        {.transform = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 1}}}, .instanceCustomIndex = 5, .mask = 0xff, .accelerationStructureReference = bottom_address},
        {.transform = {{{1, 0, 0, 0.5f}, {0, 1, 0, 0}, {0, 0, 1, 1}}}, .instanceCustomIndex = 9, .mask = 0xff, .accelerationStructureReference = bottom_address},
        {.transform = {{{2, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, 1, 2}}}, .instanceCustomIndex = 7, .mask = 0xff, .accelerationStructureReference = bottom_address}};
    memcpy(instances.mapped, placed, sizeof placed);
    VkAccelerationStructureGeometryKHR instance_geometry = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR, .geometry.instances = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
            .data.deviceAddress = instances.address}};
    VkAccelerationStructureBuildGeometryInfoKHR top_build = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, .geometryCount = 1,
        .pGeometries = &instance_geometry};
    const uint32_t top_counts[1] = {3};
    VkAccelerationStructureBuildSizesInfoKHR top_sizes = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    vkGetAccelerationStructureBuildSizesKHR(dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &top_build, top_counts, &top_sizes);
    Buffer top_storage = make_buffer(top_sizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
    Buffer top_scratch = make_buffer(top_sizes.buildScratchSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkAccelerationStructureCreateInfoKHR top_info = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR,
        .buffer = top_storage.buffer, .size = top_sizes.accelerationStructureSize, .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR};
    VkAccelerationStructureKHR top;
    CHECK(vkCreateAccelerationStructureKHR(dev, &top_info, NULL, &top));
    top_build.dstAccelerationStructure = top;
    top_build.scratchData.deviceAddress = top_scratch.address;
    const VkAccelerationStructureBuildRangeInfoKHR bottom_range = {2, 0, 0, 0}, top_range = {3, 0, 0, 0};
    const VkAccelerationStructureBuildRangeInfoKHR *bottom_ranges = &bottom_range, *top_ranges = &top_range;
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdBuildAccelerationStructuresKHR(command, 1, &bottom_build, &bottom_ranges);
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        0, 1, &built, 0, NULL, 0, NULL);
    vkCmdBuildAccelerationStructuresKHR(command, 1, &top_build, &top_ranges);
    CHECK(vkEndCommandBuffer(command));
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));
    CHECK(vkResetFences(dev, 1, &fence));

    // The pipeline: raygen, miss and one triangle hit group, DEPTH levels of rays.
    VkDescriptorSetLayoutBinding bindings[2] = {{0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, NULL}};
    VkDescriptorSetLayoutCreateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = bindings};
    VkDescriptorSetLayout set_layouts[2];
    CHECK(vkCreateDescriptorSetLayout(dev, &set_info, NULL, &set_layouts[0]));
    VkDescriptorSetLayoutBinding start_bindings[2] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 0, VK_SHADER_STAGE_RAYGEN_BIT_KHR, NULL},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, NULL}};
    VkDescriptorSetLayoutCreateInfo start_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = start_bindings};
    CHECK(vkCreateDescriptorSetLayout(dev, &start_info, NULL, &set_layouts[1]));
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 2, .pSetLayouts = set_layouts};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &pipeline_layout));
    if (depth < 1 || depth > rt.maxRayRecursionDepth) { fprintf(stderr, "depth %u past maxRayRecursionDepth %u\n", depth, rt.maxRayRecursionDepth); return 1; }
    VkShaderModule modules[3] = {shader(argv[1]), shader(argv[2]), shader(argv[3])};
    const VkShaderStageFlagBits kinds[3] = {VK_SHADER_STAGE_RAYGEN_BIT_KHR, VK_SHADER_STAGE_MISS_BIT_KHR, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR};
    VkPipelineShaderStageCreateInfo stages[3];
    for (int k = 0; k < 3; ++k)
        stages[k] = (VkPipelineShaderStageCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = kinds[k],
            .module = modules[k], .pName = "main"};
    VkRayTracingShaderGroupCreateInfoKHR groups[3];
    for (uint32_t g = 0; g < 3; ++g) {
        const int hit = g == 2;
        groups[g] = (VkRayTracingShaderGroupCreateInfoKHR){.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
            .type = hit ? VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR : VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
            .generalShader = hit ? VK_SHADER_UNUSED_KHR : g, .closestHitShader = hit ? g : VK_SHADER_UNUSED_KHR,
            .anyHitShader = VK_SHADER_UNUSED_KHR, .intersectionShader = VK_SHADER_UNUSED_KHR};
    }
    VkRayTracingPipelineCreateInfoKHR pipeline_info = {.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR,
        .flags = culled ? VK_PIPELINE_CREATE_RAY_TRACING_SKIP_TRIANGLES_BIT_KHR : 0, .stageCount = 3,
        .pStages = stages, .groupCount = 3, .pGroups = groups, .maxPipelineRayRecursionDepth = depth, .layout = pipeline_layout};
    VkPipeline pipeline;
    VkPipeline parts = VK_NULL_HANDLE;
    uint8_t library_handles[64];
    if (library) {
        // The library: the miss and hit stages and their groups (indices into its own stages).
        VkRayTracingShaderGroupCreateInfoKHR held[2] = {groups[1], groups[2]};
        held[0].generalShader = 0;
        held[1].closestHitShader = 1;
        const VkRayTracingPipelineInterfaceCreateInfoKHR interface = {.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_INTERFACE_CREATE_INFO_KHR,
            .maxPipelineRayPayloadSize = 16, .maxPipelineRayHitAttributeSize = 8};
        VkRayTracingPipelineCreateInfoKHR library_info = pipeline_info;
        library_info.flags = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR;
        library_info.stageCount = 2;
        library_info.pStages = stages + 1;
        library_info.groupCount = 2;
        library_info.pGroups = held;
        library_info.pLibraryInterface = &interface;
        CHECK(vkCreateRayTracingPipelinesKHR(dev, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &library_info, NULL, &parts));
        if (library_groups) CHECK(vkGetRayTracingShaderGroupHandlesKHR(dev, parts, 0, 2, sizeof library_handles, library_handles));
        const VkPipelineLibraryCreateInfoKHR linked = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR, .libraryCount = 1, .pLibraries = &parts};
        VkRayTracingPipelineCreateInfoKHR linking = pipeline_info;
        linking.stageCount = 1;
        linking.groupCount = 1;
        linking.pLibraryInfo = &linked;
        linking.pLibraryInterface = &interface;
        CHECK(vkCreateRayTracingPipelinesKHR(dev, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &linking, NULL, &pipeline));
    } else {
        CHECK(vkCreateRayTracingPipelinesKHR(dev, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));
    }

    // The binding table: raygen at 0, miss at 64, the hit record at 128.
    uint8_t handles[96];
    CHECK(vkGetRayTracingShaderGroupHandlesKHR(dev, pipeline, 0, 3, sizeof handles, handles));
    if (parts) vkDestroyPipeline(dev, parts, NULL);
    if (library_groups) {
        if (memcmp(handles + 32, library_handles, 64) != 0) { fprintf(stderr, "the library's group handles differ from the linked pipeline's\n"); failures++; }
        memcpy(handles + 32, library_handles, 64);
    }
    Buffer table = make_buffer(192, VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR);
    memset(table.mapped, 0, 192);
    for (int g = 0; g < 3; ++g) memcpy(table.mapped + 64 * g, handles + 32 * g, 32);
    Buffer results = make_buffer(16 * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memset(results.mapped, 0xff, 16 * 16);

    Buffer start = make_buffer(16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    const float start_z[4] = {-1.0f, 0, 0, 0};
    memcpy(start.mapped, start_z, sizeof start_z);

    VkDescriptorPoolSize pool_sizes[3] = {{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2, .poolSizeCount = 3, .pPoolSizes = pool_sizes};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo alloc_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 2, .pSetLayouts = set_layouts};
    VkDescriptorSet sets[2];
    CHECK(vkAllocateDescriptorSets(dev, &alloc_info, sets));
    const VkDescriptorSet set = sets[0];
    VkWriteDescriptorSetAccelerationStructureKHR structure_write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .accelerationStructureCount = 1, .pAccelerationStructures = &top};
    VkDescriptorBufferInfo results_info = {.buffer = results.buffer, .range = VK_WHOLE_SIZE};
    VkDescriptorBufferInfo start_info_buffer = {.buffer = start.buffer, .range = 16};
    VkWriteDescriptorSet writes[3] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = &structure_write, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &results_info},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[1], .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &start_info_buffer}};
    vkUpdateDescriptorSets(dev, 3, writes, 0, NULL);

    CHECK(vkBeginCommandBuffer(command, &begin));
    const VkStridedDeviceAddressRegionKHR raygen = {.deviceAddress = table.address, .stride = 64, .size = 64};
    const VkStridedDeviceAddressRegionKHR miss = {.deviceAddress = table.address + 64, .stride = 64, .size = 64};
    const VkStridedDeviceAddressRegionKHR hit = {.deviceAddress = table.address + 128, .stride = 64, .size = 64};
    const VkStridedDeviceAddressRegionKHR none = {0};
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline_layout, 0, 2, sets, 0, NULL);
    Buffer size = make_buffer(sizeof(VkTraceRaysIndirectCommand2KHR), VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    memset(size.mapped, 0, sizeof(VkTraceRaysIndirectCommand2KHR));
    if (indirect2) {
        const VkTraceRaysIndirectCommand2KHR launch = {.raygenShaderRecordAddress = raygen.deviceAddress, .raygenShaderRecordSize = raygen.size,
            .missShaderBindingTableAddress = miss.deviceAddress, .missShaderBindingTableSize = miss.size, .missShaderBindingTableStride = miss.stride,
            .hitShaderBindingTableAddress = hit.deviceAddress, .hitShaderBindingTableSize = hit.size, .hitShaderBindingTableStride = hit.stride,
            .width = 4, .height = 3, .depth = 1};
        vkCmdUpdateBuffer(command, size.buffer, 0, sizeof launch, &launch);
        VkMemoryBarrier written = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &written, 0, NULL, 0, NULL);
        vkCmdTraceRaysIndirect2KHR(command, size.address);
    } else if (indirect) {
        const VkTraceRaysIndirectCommandKHR launch = {4, 3, 1};
        vkCmdUpdateBuffer(command, size.buffer, 0, sizeof launch, &launch);
        VkMemoryBarrier written = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &written, 0, NULL, 0, NULL);
        vkCmdTraceRaysIndirectKHR(command, &raygen, &miss, &hit, &none, size.address);
    } else {
        vkCmdTraceRaysKHR(command, &raygen, &miss, &hit, &none, 4, 4, 1);
    }
    VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    const float *r = (const float *)results.mapped;
    if (getenv("TEZHIP_RAY_DUMP"))
        for (int ray = 0; ray < 16; ++ray) printf("ray %2d: %g %g %g %g\n", ray, r[4 * ray], r[4 * ray + 1], r[4 * ray + 2], r[4 * ray + 3]);
    for (int ray = 0; ray < 16; ++ray) {
        const int ix = ray % 4, iy = ray / 4;
        const float *w = r + 4 * ray;
        if (indirect && iy == 3) {
            const uint8_t *bytes = (const uint8_t *)w;
            for (int k = 0; k < 16; ++k)
                if (bytes[k] != 0xff) { fprintf(stderr, "ray %d past the indirect launch written\n", ray); failures++; break; }
            continue;
        }
        float want[4] = {3, 7, 0, 0};
        if (culled) {
            want[0] = 0; want[1] = 0; want[2] = 0; want[3] = 77;
        } else if (iy < 2) {
            want[0] = 2; want[1] = ix < 2 ? 5 : 9;
            want[2] = depth > 1 ? 1 : -1; want[3] = depth > 1 ? 7 : -1;
        }
        for (int k = 0; k < 4; ++k) expect(ray, k, w[k], want[k], 1e-5f);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    for (int k = 0; k < 3; ++k) vkDestroyShaderModule(dev, modules[k], NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layouts[0], NULL);
    vkDestroyDescriptorSetLayout(dev, set_layouts[1], NULL);
    vkDestroyAccelerationStructureKHR(dev, top, NULL);
    vkDestroyAccelerationStructureKHR(dev, bottom, NULL);
    drop_buffer(size);
    drop_buffer(start);
    drop_buffer(table);
    drop_buffer(results);
    drop_buffer(top_scratch);
    drop_buffer(top_storage);
    drop_buffer(instances);
    drop_buffer(bottom_scratch);
    drop_buffer(bottom_storage);
    drop_buffer(inputs);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("ray depth: %u levels of rays, a closest hit tracing a second ray\n", depth);
    return 0;
}
