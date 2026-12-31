// Subgroup rotations (VK_KHR_shader_subgroup_rotate), expect and assume (VK_KHR_shader_expect_assume)
// and, with `forward`, non-semantic instructions referring forward
// (VK_KHR_shader_relaxed_extended_instruction), with `uniform` a module whose control flow is
// declared uniform for subgroups (VK_KHR_shader_subgroup_uniform_control_flow, subgroup_rotate_uniform.comp),
// with `maximal` one also maximally reconverging (VK_KHR_shader_maximal_reconvergence,
// subgroup_rotate_maximal.comp),
// on a Vulkan driver, every word checked against a
// model at the reported subgroup size: subgroup_rotate.comp's 64 invocations rotate x * 7 + 3 by
// 5 and by a uniform delta (11) in the subgroup, by 3 in clusters of 4 and by the delta in clusters
// of 8, and pass x * 7 + 4 through expectEXT.
//
// usage: vulkan_subgroup_rotate SHADER.spv [forward | uniform | maximal]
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
static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
    fprintf(stderr, "no memory type\n");
    exit(1);
}
typedef struct { VkBuffer buffer; VkDeviceMemory memory; uint32_t *words; } Buffer;
static Buffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    Buffer b;
    CHECK(vkCreateBuffer(dev, &info, NULL, &b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, b.buffer, &req);
    VkMemoryAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
        .memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    CHECK(vkAllocateMemory(dev, &allocate, NULL, &b.memory));
    CHECK(vkBindBufferMemory(dev, b.buffer, b.memory, 0));
    CHECK(vkMapMemory(dev, b.memory, 0, VK_WHOLE_SIZE, 0, (void **)&b.words));
    memset(b.words, 0, size);
    return b;
}
static void drop_buffer(Buffer b) {
    vkUnmapMemory(dev, b.memory);
    vkDestroyBuffer(dev, b.buffer, NULL);
    vkFreeMemory(dev, b.memory, NULL);
}
// The value (x * 7 + 3) of the invocation `by` lanes after `x`, wrapping within a cluster of
// `cluster` lanes of its subgroup of `lanes`.
static uint32_t rotated(uint32_t x, uint32_t by, uint32_t cluster, uint32_t lanes) {
    const uint32_t lane = x % lanes, base = x - lane;
    const uint32_t source = (lane & ~(cluster - 1)) | ((lane + by) & (cluster - 1));
    return (base + source) * 7u + 3u;
}

int main(int argc, char **argv) {
    if (argc < 2 || argc > 3) { fprintf(stderr, "usage: vulkan_subgroup_rotate SHADER.spv [forward | uniform | maximal]\n"); return 2; }
    const int forward = argc == 3 && !strcmp(argv[2], "forward");
    const int maximal = argc == 3 && !strcmp(argv[2], "maximal");
    const int uniform = maximal || (argc == 3 && !strcmp(argv[2], "uniform"));
    const int validate = getenv("TEZHIP_VALIDATE") != NULL;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip subgroup rotate",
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
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const int subset = has_extension(device_extensions, device_count, "VK_KHR_portability_subset");
    const char *names[5] = {"VK_KHR_shader_subgroup_rotate", "VK_KHR_shader_expect_assume", "VK_KHR_shader_relaxed_extended_instruction",
        "VK_KHR_shader_maximal_reconvergence", "VK_KHR_portability_subset"};
    if (uniform) names[2] = "VK_KHR_shader_subgroup_uniform_control_flow";
    const int extras = maximal ? 2 : forward || uniform ? 1 : 0;
    for (int k = 0; k < 2 + extras; ++k) if (!has_extension(device_extensions, device_count, names[k])) { fprintf(stderr, "no %s\n", names[k]); return 1; }
    free(device_extensions);
    VkPhysicalDeviceShaderMaximalReconvergenceFeaturesKHR reconverge = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_MAXIMAL_RECONVERGENCE_FEATURES_KHR};
    VkPhysicalDeviceShaderSubgroupUniformControlFlowFeaturesKHR flow = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_UNIFORM_CONTROL_FLOW_FEATURES_KHR, .pNext = &reconverge};
    VkPhysicalDeviceShaderRelaxedExtendedInstructionFeaturesKHR relaxed = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_RELAXED_EXTENDED_INSTRUCTION_FEATURES_KHR, .pNext = &flow};
    VkPhysicalDeviceShaderExpectAssumeFeatures expect = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_EXPECT_ASSUME_FEATURES,
        .pNext = &relaxed};
    VkPhysicalDeviceShaderSubgroupRotateFeatures rotate = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_ROTATE_FEATURES,
        .pNext = &expect};
    VkPhysicalDeviceFeatures2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &rotate};
    vkGetPhysicalDeviceFeatures2(adapter, &all);
    if (!rotate.shaderSubgroupRotate || !rotate.shaderSubgroupRotateClustered || !expect.shaderExpectAssume ||
        (forward && !relaxed.shaderRelaxedExtendedInstruction) || (uniform && !flow.shaderSubgroupUniformControlFlow) ||
        (maximal && !reconverge.shaderMaximalReconvergence)) {
        fprintf(stderr, "a feature is missing\n");
        return 1;
    }
    VkPhysicalDeviceSubgroupProperties groups = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceProperties2 props2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &groups};
    vkGetPhysicalDeviceProperties2(adapter, &props2);
    if (!(groups.supportedOperations & VK_SUBGROUP_FEATURE_ROTATE_BIT_KHR) || !(groups.supportedOperations & VK_SUBGROUP_FEATURE_ROTATE_CLUSTERED_BIT_KHR) ||
        !(groups.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT)) { fprintf(stderr, "rotations are not supported in compute\n"); return 1; }
    VkPhysicalDeviceShaderRelaxedExtendedInstructionFeaturesKHR enable_relaxed = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_RELAXED_EXTENDED_INSTRUCTION_FEATURES_KHR, .shaderRelaxedExtendedInstruction = VK_TRUE};
    VkPhysicalDeviceShaderMaximalReconvergenceFeaturesKHR enable_reconverge = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_MAXIMAL_RECONVERGENCE_FEATURES_KHR, .shaderMaximalReconvergence = VK_TRUE};
    VkPhysicalDeviceShaderSubgroupUniformControlFlowFeaturesKHR enable_flow = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_UNIFORM_CONTROL_FLOW_FEATURES_KHR,
        .pNext = maximal ? &enable_reconverge : NULL, .shaderSubgroupUniformControlFlow = VK_TRUE};
    VkPhysicalDeviceShaderExpectAssumeFeatures enable_expect = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_EXPECT_ASSUME_FEATURES,
        .pNext = forward ? (void *)&enable_relaxed : uniform ? (void *)&enable_flow : NULL, .shaderExpectAssume = VK_TRUE};
    VkPhysicalDeviceShaderSubgroupRotateFeatures model = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_ROTATE_FEATURES,
        .pNext = &enable_expect, .shaderSubgroupRotate = VK_TRUE, .shaderSubgroupRotateClustered = VK_TRUE};
    // The enabled names: the first two, those the mode adds, and the portability subset.
    const char *enabled_names[5];
    uint32_t name_count = 0;
    for (int k = 0; k < 2 + extras; ++k) enabled_names[name_count++] = names[k];
    if (subset) enabled_names[name_count++] = names[4];
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &model, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = enabled_names};
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // delta, size, rotated[64], by_delta[64], fours[64], eights[64], expected[64].
    enum { words_count = 2 + 64 * 5, delta = 11 };
    Buffer out = make_buffer(words_count * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    for (int k = 0; k < words_count; ++k) out.words[k] = 0xdeadbeef;
    out.words[0] = delta;

    FILE *file = fopen(argv[1], "rb");
    if (!file) { fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
    fseek(file, 0, SEEK_END);
    size_t length = (size_t)ftell(file);
    fseek(file, 0, SEEK_SET);
    void *code = malloc(length);
    if (fread(code, 1, length, file) != length) return 1;
    fclose(file);
    VkShaderModuleCreateInfo module_info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = length, .pCode = code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(dev, &module_info, NULL, &module));
    free(code);
    VkDescriptorSetLayoutBinding bindings[1] = {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo set_layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
        .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_layout_info, NULL, &set_layout));
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));
    VkComputePipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module,
            .pName = "main"}, .layout = layout};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
        .pPoolSizes = &size};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &allocate, &set));
    VkDescriptorBufferInfo info = {out.buffer, 0, words_count * 4};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0,
        .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &info};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);
    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
    vkCmdDispatch(command, 1, 1, 1);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10ull * 1000 * 1000 * 1000));

    int failures = 0;
    const uint32_t lanes = out.words[1];
    if (lanes == 0 || lanes > 64 || (lanes & (lanes - 1)) != 0) { fprintf(stderr, "subgroup lanes %u\n", lanes); ++failures; }
    else {
        for (uint32_t x = 0; x < 64; ++x) {
            const uint32_t want[5] = {rotated(x, 5u, lanes, lanes), rotated(x, delta, lanes, lanes), rotated(x, 3u, 4u, lanes),
                rotated(x, delta, 8u, lanes), x * 7u + 4u};
            for (int k = 0; k < 5; ++k) {
                const uint32_t got = out.words[2 + 64 * k + x];
                if (got != want[k] && failures++ < 16) fprintf(stderr, "result %d of invocation %u: %u, expected %u\n", k, x, got, want[k]);
            }
        }
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyShaderModule(dev, module, NULL);
    drop_buffer(out);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d results wrong\n", failures); return 1; }
    // `lanes`, read before the buffer was freed.
    printf("subgroup rotate: rotations in subgroups of %u and clusters of 4 and 8, expectEXT%s\n", lanes, forward ? ", forward references" : maximal ? ", maximal reconvergence" : uniform ? ", uniform control flow" : "");
    return 0;
}
