// Ray tracing pipeline traces (VK_KHR_ray_tracing_pipeline: raygen, miss and closest-hit stages)
// on a Vulkan driver. A primitive structure of one indexed quad over [0, 0.5]^2 at z 0 (two
// triangles, 16-bit indices), and an instance structure of two instances of it: one moved +1 in
// z, custom index 5, its binding table offset 0; one moved +0.5 in x and +1 in z, custom index 9,
// offset 1. The pipeline: a raygen group (ray_trace.rgen) tracing a 4 x 4 grid of rays along +z
// from z = -1, a miss group (ray_trace.rmiss), and two triangle hit groups, their closest-hit
// stages ray_trace_a.rchit and ray_trace_b.rchit, at hit records 0 and 1. Rays over the first
// instance reach the first hit group (distance, custom index, barycentrics), over the second the
// second (distance, custom index, primitive + 10 instance + 100 geometry, hit kind: back-facing,
// 0xff, the quad's area in ray space being positive), and the upper half misses (its origin's x,
// its maximum, 77). Every ray's payload is checked.
//
// Tezhip offers ray tracing
// pipelines on Metal unless TEZHIP_RAY_PIPELINES=0.
//
// usage: vulkan_ray_trace RAYGEN.spv MISS.spv CLOSEST_HIT_A.spv CLOSEST_HIT_B.spv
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
    if (argc != 5) return 2;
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
    VkPhysicalDeviceBufferDeviceAddressFeatures enable_address = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES,
        .bufferDeviceAddress = VK_TRUE};
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR enable_pipelines = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR,
        .pNext = &enable_address, .rayTracingPipeline = VK_TRUE};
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
    Buffer instances = make_buffer(2 * sizeof(VkAccelerationStructureInstanceKHR), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
    VkAccelerationStructureInstanceKHR placed[2] = {
        {.transform = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 1}}}, .instanceCustomIndex = 5, .mask = 0xff,
         .instanceShaderBindingTableRecordOffset = 0, .accelerationStructureReference = bottom_address},
        {.transform = {{{1, 0, 0, 0.5f}, {0, 1, 0, 0}, {0, 0, 1, 1}}}, .instanceCustomIndex = 9, .mask = 0xff,
         .instanceShaderBindingTableRecordOffset = 1, .accelerationStructureReference = bottom_address}};
    memcpy(instances.mapped, placed, sizeof placed);
    VkAccelerationStructureGeometryKHR instance_geometry = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR,
        .geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR, .geometry.instances = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR,
            .data.deviceAddress = instances.address}};
    VkAccelerationStructureBuildGeometryInfoKHR top_build = {.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR,
        .type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, .mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, .geometryCount = 1,
        .pGeometries = &instance_geometry};
    const uint32_t top_counts[1] = {2};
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
    const VkAccelerationStructureBuildRangeInfoKHR bottom_range = {2, 0, 0, 0}, top_range = {2, 0, 0, 0};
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

    // The pipeline: raygen, miss, and two triangle hit groups.
    VkDescriptorSetLayoutBinding bindings[2] = {{0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, NULL}};
    VkDescriptorSetLayoutCreateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_info, NULL, &set_layout));
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &set_layout};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &pipeline_layout));
    VkShaderModule modules[4] = {shader(argv[1]), shader(argv[2]), shader(argv[3]), shader(argv[4])};
    const VkShaderStageFlagBits kinds[4] = {VK_SHADER_STAGE_RAYGEN_BIT_KHR, VK_SHADER_STAGE_MISS_BIT_KHR, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
        VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR};
    VkPipelineShaderStageCreateInfo stages[4];
    for (int k = 0; k < 4; ++k)
        stages[k] = (VkPipelineShaderStageCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = kinds[k],
            .module = modules[k], .pName = "main"};
    VkRayTracingShaderGroupCreateInfoKHR groups[4];
    for (uint32_t g = 0; g < 4; ++g) {
        const int hit = g >= 2;
        groups[g] = (VkRayTracingShaderGroupCreateInfoKHR){.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
            .type = hit ? VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR : VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR,
            .generalShader = hit ? VK_SHADER_UNUSED_KHR : g, .closestHitShader = hit ? g : VK_SHADER_UNUSED_KHR,
            .anyHitShader = VK_SHADER_UNUSED_KHR, .intersectionShader = VK_SHADER_UNUSED_KHR};
    }
    VkRayTracingPipelineCreateInfoKHR pipeline_info = {.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR, .stageCount = 4,
        .pStages = stages, .groupCount = 4, .pGroups = groups, .maxPipelineRayRecursionDepth = 1, .layout = pipeline_layout};
    VkPipeline pipeline;
    CHECK(vkCreateRayTracingPipelinesKHR(dev, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));

    // The binding table: raygen at 0, miss at 64, the hit records at 128 and 192.
    uint8_t handles[128];
    CHECK(vkGetRayTracingShaderGroupHandlesKHR(dev, pipeline, 0, 4, sizeof handles, handles));
    Buffer table = make_buffer(256, VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR);
    memset(table.mapped, 0, 256);
    for (int g = 0; g < 4; ++g) memcpy(table.mapped + 64 * g, handles + 32 * g, 32);
    Buffer results = make_buffer(16 * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memset(results.mapped, 0xff, 16 * 16);

    VkDescriptorPoolSize pool_sizes[2] = {{VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = pool_sizes};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo alloc_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &alloc_info, &set));
    VkWriteDescriptorSetAccelerationStructureKHR structure_write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR,
        .accelerationStructureCount = 1, .pAccelerationStructures = &top};
    VkDescriptorBufferInfo results_info = {.buffer = results.buffer, .range = VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = &structure_write, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &results_info}};
    vkUpdateDescriptorSets(dev, 2, writes, 0, NULL);

    CHECK(vkBeginCommandBuffer(command, &begin));
    const VkStridedDeviceAddressRegionKHR raygen = {.deviceAddress = table.address, .stride = 64, .size = 64};
    const VkStridedDeviceAddressRegionKHR miss = {.deviceAddress = table.address + 64, .stride = 64, .size = 64};
    const VkStridedDeviceAddressRegionKHR hit = {.deviceAddress = table.address + 128, .stride = 64, .size = 128};
    const VkStridedDeviceAddressRegionKHR none = {0};
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline_layout, 0, 1, &set, 0, NULL);
    vkCmdTraceRaysKHR(command, &raygen, &miss, &hit, &none, 4, 4, 1);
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
        const float x = 0.1f + 0.25f * (float)ix, y = 0.1f + 0.25f * (float)iy;
        const float *w = r + 4 * ray;
        if (iy >= 2) {
            const float want[4] = {0, x, 10, 77};
            for (int k = 0; k < 4; ++k) expect(ray, k, w[k], want[k], 1e-6f);
        } else if (ix < 2) {
            // The first instance: primitive 0 left of the diagonal x + y = 0.5, its barycentrics against
            // (0,0), (0.5,0), (0,0.5); primitive 1's against (0.5,0), (0.5,0.5), (0,0.5).
            const int p = x + y < 0.5f ? 0 : 1;
            const float u = p == 0 ? x / 0.5f : 2 * x + 2 * y - 1, v = p == 0 ? y / 0.5f : 1 - 2 * x;
            const float want[4] = {2, 5, u, v};
            for (int k = 0; k < 4; ++k) expect(ray, k, w[k], want[k], 1e-5f);
        } else {
            const float lx = x - 0.5f;
            const int p = lx + y < 0.5f ? 0 : 1;
            const float want[4] = {2, 9, (float)(p + 10 * 1), 255};
            for (int k = 0; k < 4; ++k) expect(ray, k, w[k], want[k], 1e-5f);
        }
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    for (int k = 0; k < 4; ++k) vkDestroyShaderModule(dev, modules[k], NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyAccelerationStructureKHR(dev, top, NULL);
    vkDestroyAccelerationStructureKHR(dev, bottom, NULL);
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
    printf("ray trace: raygen, miss and closest-hit groups by record, payloads, hit attributes and built-ins\n");
    return 0;
}
