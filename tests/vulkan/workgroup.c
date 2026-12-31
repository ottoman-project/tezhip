// Workgroup memory and Vulkan 1.1's subgroups on a Vulkan driver (workgroup.comp), every
// result checked:
//  - the device reports at least Vulkan 1.1, subgroups in compute with basic and vote
//    operations, and a subgroup size;
//  - eight workgroups of 64 invocations each tally into two shared uvec4s with atomics on
//    their components (or, add, max, compare-exchange; MSL takes no address of a vector
//    component, so Rumi addresses the vector as atomics), between two barriers;
//  - every invocation reports its subgroup invocation id, the subgroup size and its
//    subgroup's id: the size is the reported one, and each subgroup's ids are distinct and
//    below it; the elected count equals the workgroup's number of subgroups, subgroupAll
//    holds for all 64, and subgroupAny(index == 0) for exactly the invocations of the
//    subgroup holding invocation 0; one compare-exchange wins with a valid index.
//
// usage: vulkan_workgroup WORKGROUP.comp.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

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

enum { workgroups = 8, invocations = 64, group_words = 16 * 4, total_words = group_words + workgroups * invocations };

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    FILE *file = fopen(argv[1], "rb");
    if (!file) { fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
    fseek(file, 0, SEEK_END);
    const long code_size = ftell(file);
    fseek(file, 0, SEEK_SET);
    uint32_t *code = malloc((size_t)code_size);
    if (fread(code, 1, (size_t)code_size, file) != (size_t)code_size) return 1;
    fclose(file);

    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[2];
    uint32_t enabled_count = 0;
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip workgroup",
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

    VkPhysicalDeviceSubgroupProperties subgroup = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
    VkPhysicalDeviceProperties2 properties = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &subgroup};
    PFN_vkGetPhysicalDeviceProperties2 properties2 =
        (PFN_vkGetPhysicalDeviceProperties2)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2");
    if (!properties2) { fprintf(stderr, "no vkGetPhysicalDeviceProperties2\n"); return 1; }
    properties2(adapter, &properties);
    if (VK_API_VERSION_MAJOR(properties.properties.apiVersion) == 1 && VK_API_VERSION_MINOR(properties.properties.apiVersion) == 0) {
        fprintf(stderr, "%s reports Vulkan 1.0\n", properties.properties.deviceName);
        return 1;
    }
    const VkSubgroupFeatureFlags needed = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_VOTE_BIT;
    if (!(subgroup.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) || (subgroup.supportedOperations & needed) != needed ||
        subgroup.subgroupSize == 0) {
        fprintf(stderr, "subgroups: stages 0x%x operations 0x%x size %u\n", subgroup.supportedStages,
            subgroup.supportedOperations, subgroup.subgroupSize);
        return 1;
    }
    VkPhysicalDeviceMemoryProperties memory_properties;
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);

    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *subset = "VK_KHR_portability_subset";
    int needs_subset = has_extension(device_extensions, device_count, subset);
    free(device_extensions);
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset};
    VkDevice dev;
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // The output buffer, host-visible and coherent, cleared to a pattern no result has.
    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = total_words * 4,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    VkBuffer buffer;
    CHECK(vkCreateBuffer(dev, &buffer_info, NULL, &buffer));
    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(dev, buffer, &requirements);
    const VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = 0;
    while (type < memory_properties.memoryTypeCount && (!(requirements.memoryTypeBits & (1u << type)) ||
           (memory_properties.memoryTypes[type].propertyFlags & visible) != visible)) ++type;
    if (type == memory_properties.memoryTypeCount) { fprintf(stderr, "no host-visible memory\n"); return 1; }
    VkMemoryAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = requirements.size,
        .memoryTypeIndex = type};
    VkDeviceMemory memory;
    CHECK(vkAllocateMemory(dev, &allocate, NULL, &memory));
    CHECK(vkBindBufferMemory(dev, buffer, memory, 0));
    uint32_t *words;
    CHECK(vkMapMemory(dev, memory, 0, VK_WHOLE_SIZE, 0, (void **)&words));
    for (int k = 0; k < total_words; ++k) words[k] = 0xdeadbeefu;

    VkShaderModuleCreateInfo module_info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = (size_t)code_size,
        .pCode = code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(dev, &module_info, NULL, &module));
    VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
        .pBindings = &binding};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &layout_info, NULL, &set_layout));
    VkPipelineLayoutCreateInfo pipeline_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &pipeline_layout_info, NULL, &pipeline_layout));
    VkComputePipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = module, .pName = "main"},
        .layout = pipeline_layout};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));
    VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
        .pPoolSizes = &pool_size};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSetAllocateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &set_info, &set));
    VkDescriptorBufferInfo described = {buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0,
        .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &described};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &set, 0, NULL);
    vkCmdDispatch(command, workgroups, 1, 1);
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

    // Each workgroup: its subgroups from the lanes, then its tallies.
    const uint32_t size = subgroup.subgroupSize;
    for (int g = 0; g < workgroups; ++g) {
        const uint32_t *lane = &words[group_words + g * invocations];
        uint32_t subgroups = 0, with_first = 0;
        uint64_t seen[invocations] = {0};   // per subgroup id, the invocation ids met (subgroups of up to 64)
        for (int i = 0; i < invocations; ++i) {
            const uint32_t id = lane[i] & 0xff, reported = (lane[i] >> 8) & 0xff, which = lane[i] >> 16;
            if (reported != size) fail("subgroup size of invocation", g * invocations + i, reported, size);
            if (id >= size || which >= invocations) { fail("subgroup id of invocation", g * invocations + i, lane[i], size); continue; }
            if (seen[which] & (1ull << id)) fail("repeated subgroup invocation id", g * invocations + i, id, 0);
            if (!seen[which]) ++subgroups;
            seen[which] |= 1ull << id;
            if (which == lane[0] >> 16) ++with_first;
        }
        const uint32_t *tally = &words[g * 8];
        if (tally[0] != 0xffffffffu) fail("or of the bits, workgroup", g, tally[0], 0xffffffffu);
        if (tally[1] != invocations * (invocations - 1) / 2) fail("sum of the indices, workgroup", g, tally[1], invocations * (invocations - 1) / 2);
        if (tally[2] != invocations - 1 + 100u * (uint32_t)g) fail("largest index, workgroup", g, tally[2], invocations - 1 + 100u * (uint32_t)g);
        if (tally[3] != invocations) fail("count, workgroup", g, tally[3], invocations);
        if (tally[4] != subgroups) fail("elected invocations, workgroup", g, tally[4], subgroups);
        if (tally[5] != invocations) fail("subgroupAll, workgroup", g, tally[5], invocations);
        if (tally[6] != with_first) fail("subgroupAny, workgroup", g, tally[6], with_first);
        if (tally[7] == 0 || tally[7] > invocations) fail("compare-exchange winner, workgroup", g, tally[7], 1);
    }
    for (int k = 8 * workgroups; k < group_words; ++k)
        if (words[k] != 0xdeadbeefu) fail("untouched word", k, words[k], 0xdeadbeefu);

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyShaderModule(dev, module, NULL);
    vkUnmapMemory(dev, memory);
    vkDestroyBuffer(dev, buffer, NULL);
    vkFreeMemory(dev, memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    free(code);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("workgroup: %d workgroups of %d, subgroups of %u: tallies and subgroup operations match\n", workgroups, invocations, size);
    return 0;
}
