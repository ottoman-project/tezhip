// Ray tracing pipeline launches (VK_KHR_ray_tracing_pipeline, raygen stages alone) on a Vulkan
// driver. One pipeline of two raygen groups (ray_launch_a.rgen, ray_launch_b.rgen), each its
// own general group, writing each ray's word of a 16 x 8 grid of a storage buffer; a binding
// table of both groups' handles, 64 bytes apart (shaderGroupBaseAlignment):
//  - group 1's record launched over 16 x 8 rays: every word its launch id;
//  - a compute pipeline, another set and other push constants bound at the compute point
//    (ray_launch.comp marks its own buffer), which the ray tracing point must keep apart from;
//  - group 0's record launched over 8 x 4 rays with push constant 3: those words its launch id,
//    size and push constant, the rest group 1's.
// Every word is checked, and the compute stage's mark.
//
// Tezhip offers ray tracing
// pipelines on Metal unless TEZHIP_RAY_PIPELINES=0.
//
// usage: vulkan_ray_launch RAYGEN_A.spv RAYGEN_B.spv COMPUTE.spv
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip ray launch", .apiVersion = VK_API_VERSION_1_1};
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
    LOAD(vkCreateRayTracingPipelinesKHR)
    LOAD(vkGetRayTracingShaderGroupHandlesKHR)
    LOAD(vkCmdTraceRaysKHR)

    // The layout: a storage buffer and a push constant for raygen and compute stages alike.
    VkDescriptorSetLayoutBinding binding = {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_COMPUTE_BIT};
    VkDescriptorSetLayoutCreateInfo set_layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &binding};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_layout_info, NULL, &set_layout));
    // Independent pushes at the same offset need layouts whose ranges name
    // only the stage being updated.
    VkPushConstantRange push_range = {.stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR, .offset = 0, .size = 4};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &set_layout,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &push_range};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &pipeline_layout));
    VkPipelineLayout compute_layout;
    push_range.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &compute_layout));

    VkShaderModule raygen_a = shader(argv[1]), raygen_b = shader(argv[2]), compute_module = shader(argv[3]);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR, .module = raygen_a, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR, .module = raygen_b, .pName = "main"}};
    VkRayTracingShaderGroupCreateInfoKHR groups[2];
    for (uint32_t g = 0; g < 2; ++g)
        groups[g] = (VkRayTracingShaderGroupCreateInfoKHR){.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR,
            .type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR, .generalShader = g, .closestHitShader = VK_SHADER_UNUSED_KHR,
            .anyHitShader = VK_SHADER_UNUSED_KHR, .intersectionShader = VK_SHADER_UNUSED_KHR};
    VkRayTracingPipelineCreateInfoKHR pipeline_info = {.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR, .stageCount = 2,
        .pStages = stages, .groupCount = 2, .pGroups = groups, .maxPipelineRayRecursionDepth = 1, .layout = pipeline_layout};
    VkPipeline pipeline;
    CHECK(vkCreateRayTracingPipelinesKHR(dev, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));
    VkComputePipelineCreateInfo compute_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = compute_module,
            .pName = "main"}, .layout = compute_layout};
    VkPipeline compute;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &compute_info, NULL, &compute));

    // The binding table: group 0's handle at 0, group 1's at 64.
    uint8_t handles[64];
    CHECK(vkGetRayTracingShaderGroupHandlesKHR(dev, pipeline, 0, 2, sizeof handles, handles));
    Buffer table = make_buffer(128, VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR);
    memset(table.mapped, 0, 128);
    memcpy(table.mapped, handles, 32);
    memcpy(table.mapped + 64, handles + 32, 32);
    Buffer out = make_buffer(16 * 8 * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Buffer decoy = make_buffer(16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memset(out.mapped, 0, 16 * 8 * 4);
    memset(decoy.mapped, 0, 16);

    VkDescriptorPoolSize pool_size = {.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 2};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2, .poolSizeCount = 1, .pPoolSizes = &pool_size};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    VkDescriptorSetLayout layouts[2] = {set_layout, set_layout};
    VkDescriptorSetAllocateInfo alloc_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 2, .pSetLayouts = layouts};
    VkDescriptorSet sets[2];
    CHECK(vkAllocateDescriptorSets(dev, &alloc_info, sets));
    VkDescriptorBufferInfo infos[2] = {{.buffer = out.buffer, .range = VK_WHOLE_SIZE}, {.buffer = decoy.buffer, .range = VK_WHOLE_SIZE}};
    VkWriteDescriptorSet writes[2];
    for (int k = 0; k < 2; ++k)
        writes[k] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[k], .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &infos[k]};
    vkUpdateDescriptorSets(dev, 2, writes, 0, NULL);

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(command, &begin));
    const VkStridedDeviceAddressRegionKHR none = {0};
    const VkStridedDeviceAddressRegionKHR raygen_0 = {.deviceAddress = table.address, .stride = 64, .size = 64};
    const VkStridedDeviceAddressRegionKHR raygen_1 = {.deviceAddress = table.address + 64, .stride = 64, .size = 64};
    const uint32_t bias = 3, decoy_bias = 9;
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline_layout, 0, 1, &sets[0], 0, NULL);
    vkCmdPushConstants(command, pipeline_layout, VK_SHADER_STAGE_RAYGEN_BIT_KHR, 0, 4, &bias);
    vkCmdTraceRaysKHR(command, &raygen_1, &none, &none, &none, 16, 8, 1);
    VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
        0, 1, &barrier, 0, NULL, 0, NULL);
    // The compute point's own pipeline, set and push constant, between the launches.
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, compute);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, compute_layout, 0, 1, &sets[1], 0, NULL);
    vkCmdPushConstants(command, compute_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &decoy_bias);
    vkCmdDispatch(command, 1, 1, 1);
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, 0, 1, &barrier, 0, NULL, 0, NULL);
    vkCmdTraceRaysKHR(command, &raygen_0, &none, &none, &none, 8, 4, 1);
    VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
        0, 1, &host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    const uint32_t *words = (const uint32_t *)out.mapped;
    for (uint32_t y = 0; y < 8; ++y)
        for (uint32_t x = 0; x < 16; ++x) {
            const uint32_t want = x < 8 && y < 4 ? 1000000u + x + 100u * y + 10000u * 8u + 100000u * 4u + bias : 7u + x + 100u * y;
            const uint32_t got = words[16 * y + x];
            if (got != want && failures++ < 16) fprintf(stderr, "word (%u, %u): %u, expected %u\n", x, y, got, want);
        }
    const uint32_t mark = ((const uint32_t *)decoy.mapped)[0];
    if (mark != 0xdead0000u + decoy_bias && failures++ < 16) fprintf(stderr, "compute mark %#x, expected %#x\n", mark, 0xdead0000u + decoy_bias);

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipeline(dev, compute, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyShaderModule(dev, raygen_a, NULL);
    vkDestroyShaderModule(dev, raygen_b, NULL);
    vkDestroyShaderModule(dev, compute_module, NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyPipelineLayout(dev, compute_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    drop_buffer(table);
    drop_buffer(out);
    drop_buffer(decoy);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("ray launch: raygen groups by record, launch ids and sizes, push constants, compute point kept apart\n");
    return 0;
}
