// VK_KHR_maintenance6 on a Vulkan driver, every result checked. pushes.comp writes
// value * 1000 + i at words[base + i] from a uniform value (binding 0) and an output buffer
// (binding 1), base a push constant:
//  - the uniform and output buffers are bound in one vkBindBufferMemory2 call, each bind with
//    VkBindMemoryStatus, which receives VK_SUCCESS;
//  - vkCmdPushDescriptorSet2KHR pushes the value 11 and the output, vkCmdPushConstants2KHR base 0:
//    words 0-63;
//  - vkCmdPushDescriptorSetWithTemplate2KHR pushes the value 22 and the output, base 64: words
//    64-127;
//  - vkCmdBindDescriptorSets2KHR binds a plain set (another pipeline of the same shader) of the
//    value 33 for the compute and vertex stages, so for both bind points, base 128: words 128-191;
//  - words 192-255 stay zero.
// VK_KHR_maintenance6 requires Vulkan 1.1; the push commands need VK_KHR_push_descriptor.
//
// usage: vulkan_maintenance6 pushes.comp.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)
#define EXPECT(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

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

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: vulkan_maintenance6 pushes.comp.spv\n"); return 2; }
    const int validate = getenv("TEZHIP_VALIDATE") != NULL;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip maintenance6",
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
    const char *names[4] = {"VK_KHR_maintenance6", VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME, VK_KHR_DESCRIPTOR_UPDATE_TEMPLATE_EXTENSION_NAME,
        "VK_KHR_portability_subset"};
    for (int k = 0; k < 3; ++k) if (!has_extension(device_extensions, device_count, names[k])) { fprintf(stderr, "no %s\n", names[k]); return 1; }
    const int subset = has_extension(device_extensions, device_count, names[3]);
    free(device_extensions);
    VkPhysicalDeviceMaintenance6FeaturesKHR offered = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_6_FEATURES_KHR};
    VkPhysicalDeviceFeatures2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &offered};
    vkGetPhysicalDeviceFeatures2(adapter, &all);
    EXPECT(offered.maintenance6);
    VkPhysicalDeviceMaintenance6FeaturesKHR maintenance6 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_6_FEATURES_KHR,
        .maintenance6 = VK_TRUE};
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &maintenance6, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = subset ? 4 : 3, .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    PFN_vkCmdBindDescriptorSets2KHR bind_sets2 = (PFN_vkCmdBindDescriptorSets2KHR)vkGetDeviceProcAddr(dev, "vkCmdBindDescriptorSets2KHR");
    PFN_vkCmdPushConstants2KHR push_constants2 = (PFN_vkCmdPushConstants2KHR)vkGetDeviceProcAddr(dev, "vkCmdPushConstants2KHR");
    PFN_vkCmdPushDescriptorSet2KHR push2 = (PFN_vkCmdPushDescriptorSet2KHR)vkGetDeviceProcAddr(dev, "vkCmdPushDescriptorSet2KHR");
    PFN_vkCmdPushDescriptorSetWithTemplate2KHR push_template2 =
        (PFN_vkCmdPushDescriptorSetWithTemplate2KHR)vkGetDeviceProcAddr(dev, "vkCmdPushDescriptorSetWithTemplate2KHR");
    PFN_vkBindBufferMemory2KHR bind_memory2 = (PFN_vkBindBufferMemory2KHR)vkGetDeviceProcAddr(dev, "vkBindBufferMemory2");
    EXPECT(bind_sets2 && push_constants2 && push2 && push_template2 && bind_memory2);

    // The buffers, bound in one call, each bind reporting its result.
    VkBufferCreateInfo value_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 768, .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT};
    VkBufferCreateInfo out_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 1024, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    VkBuffer values, out;
    CHECK(vkCreateBuffer(dev, &value_info, NULL, &values));
    CHECK(vkCreateBuffer(dev, &out_info, NULL, &out));
    VkMemoryRequirements value_req, out_req;
    vkGetBufferMemoryRequirements(dev, values, &value_req);
    vkGetBufferMemoryRequirements(dev, out, &out_req);
    const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkDeviceMemory value_memory = allocate(value_req.size, value_req.memoryTypeBits, host);
    VkDeviceMemory out_memory = allocate(out_req.size, out_req.memoryTypeBits, host);
    VkResult statuses[2] = {VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN};
    VkBindMemoryStatusKHR status_infos[2] = {{.sType = VK_STRUCTURE_TYPE_BIND_MEMORY_STATUS_KHR, .pResult = &statuses[0]},
        {.sType = VK_STRUCTURE_TYPE_BIND_MEMORY_STATUS_KHR, .pResult = &statuses[1]}};
    VkBindBufferMemoryInfo binds[2] = {
        {.sType = VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, .pNext = &status_infos[0], .buffer = values, .memory = value_memory},
        {.sType = VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, .pNext = &status_infos[1], .buffer = out, .memory = out_memory}};
    CHECK(bind_memory2(dev, 2, binds));
    EXPECT(statuses[0] == VK_SUCCESS && statuses[1] == VK_SUCCESS);
    uint32_t *value_words, *words;
    CHECK(vkMapMemory(dev, value_memory, 0, VK_WHOLE_SIZE, 0, (void **)&value_words));
    CHECK(vkMapMemory(dev, out_memory, 0, VK_WHOLE_SIZE, 0, (void **)&words));
    value_words[0] = 11;
    value_words[64] = 22;
    value_words[128] = 33;
    memset(words, 0, 1024);

    // A push layout and a plain one over the same bindings, a pipeline of each.
    FILE *file = fopen(argv[1], "rb");
    if (!file) { fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
    fseek(file, 0, SEEK_END);
    const size_t length = (size_t)ftell(file);
    fseek(file, 0, SEEK_SET);
    void *code = malloc(length);
    if (fread(code, 1, length, file) != length) return 1;
    fclose(file);
    VkShaderModuleCreateInfo module_info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = length, .pCode = code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(dev, &module_info, NULL, &module));
    free(code);
    VkDescriptorSetLayoutBinding bindings[2] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, .bindingCount = 2, .pBindings = bindings};
    VkDescriptorSetLayout push_layout, plain_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &layout_info, NULL, &push_layout));
    layout_info.flags = 0;
    CHECK(vkCreateDescriptorSetLayout(dev, &layout_info, NULL, &plain_layout));
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
    VkPipelineLayoutCreateInfo pipeline_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &push_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &range};
    VkPipelineLayout push_pipeline_layout, plain_pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &pipeline_layout_info, NULL, &push_pipeline_layout));
    pipeline_layout_info.pSetLayouts = &plain_layout;
    CHECK(vkCreatePipelineLayout(dev, &pipeline_layout_info, NULL, &plain_pipeline_layout));
    VkComputePipelineCreateInfo compute_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module,
            .pName = "main"}, .layout = push_pipeline_layout};
    VkPipeline push_pipeline, plain_pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &compute_info, NULL, &push_pipeline));
    compute_info.layout = plain_pipeline_layout;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &compute_info, NULL, &plain_pipeline));

    // The plain set: the value 33 and the output.
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2,
        .pPoolSizes = sizes};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo set_alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &plain_layout};
    VkDescriptorSet plain_set;
    CHECK(vkAllocateDescriptorSets(dev, &set_alloc, &plain_set));
    VkDescriptorBufferInfo value_11 = {values, 0, 4}, value_33 = {values, 512, 4}, out_all = {out, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = plain_set, .dstBinding = 0, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &value_33},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = plain_set, .dstBinding = 1, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &out_all}};
    vkUpdateDescriptorSets(dev, 2, writes, 0, NULL);
    // A push template over padded data: the value 22 and the output.
    typedef struct { uint32_t pad; VkDescriptorBufferInfo value; uint64_t gap; VkDescriptorBufferInfo out; } Data;
    VkDescriptorUpdateTemplateEntry entries[2] = {
        {0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, offsetof(Data, value), sizeof(Data)},
        {1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, offsetof(Data, out), sizeof(Data)}};
    VkDescriptorUpdateTemplateCreateInfo template_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO,
        .descriptorUpdateEntryCount = 2, .pDescriptorUpdateEntries = entries,
        .templateType = VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS_KHR, .descriptorSetLayout = push_layout,
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_COMPUTE, .pipelineLayout = push_pipeline_layout};
    VkDescriptorUpdateTemplate pushed_template;
    CHECK(vkCreateDescriptorUpdateTemplate(dev, &template_info, NULL, &pushed_template));

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, push_pipeline);
    VkWriteDescriptorSet pushed[2] = {writes[0], writes[1]};
    pushed[0].dstSet = pushed[1].dstSet = VK_NULL_HANDLE;
    pushed[0].pBufferInfo = &value_11;
    VkPushDescriptorSetInfoKHR push_info = {.sType = VK_STRUCTURE_TYPE_PUSH_DESCRIPTOR_SET_INFO_KHR, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .layout = push_pipeline_layout, .set = 0, .descriptorWriteCount = 2, .pDescriptorWrites = pushed};
    push2(command, &push_info);
    uint32_t base = 0;
    VkPushConstantsInfoKHR constants = {.sType = VK_STRUCTURE_TYPE_PUSH_CONSTANTS_INFO_KHR, .layout = push_pipeline_layout,
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .offset = 0, .size = 4, .pValues = &base};
    push_constants2(command, &constants);
    vkCmdDispatch(command, 1, 1, 1);
    const Data data = {0, {values, 256, 4}, 0, {out, 0, VK_WHOLE_SIZE}};
    VkPushDescriptorSetWithTemplateInfoKHR template_push = {.sType = VK_STRUCTURE_TYPE_PUSH_DESCRIPTOR_SET_WITH_TEMPLATE_INFO_KHR,
        .descriptorUpdateTemplate = pushed_template, .layout = push_pipeline_layout, .set = 0, .pData = &data};
    push_template2(command, &template_push);
    base = 64;
    push_constants2(command, &constants);
    vkCmdDispatch(command, 1, 1, 1);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, plain_pipeline);
    VkBindDescriptorSetsInfoKHR bind_info = {.sType = VK_STRUCTURE_TYPE_BIND_DESCRIPTOR_SETS_INFO_KHR,
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_VERTEX_BIT, .layout = plain_pipeline_layout, .firstSet = 0,
        .descriptorSetCount = 1, .pDescriptorSets = &plain_set};
    bind_sets2(command, &bind_info);
    base = 128;
    constants.layout = plain_pipeline_layout;
    push_constants2(command, &constants);
    vkCmdDispatch(command, 1, 1, 1);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    int failures = 0;
    for (uint32_t k = 0; k < 256; ++k) {
        const uint32_t block = k / 64, x = k % 64;
        const uint32_t want = block == 0 ? 11000u + x : block == 1 ? 22000u + x : block == 2 ? 33000u + x : 0u;
        if (words[k] != want && failures++ < 16) fprintf(stderr, "word %u: %u, expected %u\n", k, words[k], want);
    }

    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDescriptorUpdateTemplate(dev, pushed_template, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipeline(dev, push_pipeline, NULL);
    vkDestroyPipeline(dev, plain_pipeline, NULL);
    vkDestroyPipelineLayout(dev, push_pipeline_layout, NULL);
    vkDestroyPipelineLayout(dev, plain_pipeline_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, push_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, plain_layout, NULL);
    vkDestroyShaderModule(dev, module, NULL);
    vkDestroyBuffer(dev, values, NULL);
    vkDestroyBuffer(dev, out, NULL);
    vkFreeMemory(dev, value_memory, NULL);
    vkFreeMemory(dev, out_memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (failures) { fprintf(stderr, "%d words wrong\n", failures); return 1; }
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    printf("maintenance6: bind results, pushes, a push template, sets for two bind points and push constants from structures on %s\n",
        props.deviceName);
    return 0;
}
