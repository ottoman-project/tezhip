// Push descriptors on a Vulkan driver, every word checked. A compute shader (pushes.comp)
// writes value * 1000 + i at words[base + i] from a uniform value (binding 0) and an output
// buffer (binding 1) of a pushed set:
//  - push both, the value 11 and buffer A; words 0-63 of A;
//  - push the value 22 alone (the output stays A); words 64-127 of A;
//  - push buffer B alone (the value stays 22); words 0-63 of B.
// Where the device offers VK_KHR_descriptor_update_template, a plain set (another pipeline of
// the same shader) takes the value 33 and buffer A from a template over padded data, for words
// 128-191 of A, and a push template pushes the value 11 and buffer B, for words 64-127 of B.
//
// usage: vulkan_pushes PUSHES.comp.spv
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)


static VkDevice dev;
static VkPhysicalDeviceMemoryProperties memory_properties;

static VkDeviceMemory bind(VkMemoryRequirements req, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i)
        if ((req.memoryTypeBits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & flags) == flags) {
            VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = i};
            VkDeviceMemory memory;
            CHECK(vkAllocateMemory(dev, &info, NULL, &memory));
            return memory;
        }
    fprintf(stderr, "no memory type\n");
    exit(1);
}
typedef struct { VkBuffer buffer; VkDeviceMemory memory; uint8_t *mapped; } Buffer;
static Buffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    Buffer result;
    CHECK(vkCreateBuffer(dev, &info, NULL, &result.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, result.buffer, &req);
    result.memory = bind(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, result.buffer, result.memory, 0));
    CHECK(vkMapMemory(dev, result.memory, 0, VK_WHOLE_SIZE, 0, (void **)&result.mapped));
    memset(result.mapped, 0, (size_t)size);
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
static void memory_barrier(VkCommandBuffer command, VkAccessFlags src_access, VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
                           VkPipelineStageFlags dst_stage) {
    VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = src_access, .dstAccessMask = dst_access};
    vkCmdPipelineBarrier(command, src_stage, dst_stage, 0, 1, &barrier, 0, NULL, 0, NULL);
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
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip pushes",
        .apiVersion = VK_API_VERSION_1_0};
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
    const char *subset = "VK_KHR_portability_subset";
    int needs_subset = has_extension(device_extensions, device_count, subset);
    if (!has_extension(device_extensions, device_count, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME)) {
        fprintf(stderr, "no VK_KHR_push_descriptor\n");
        return 1;
    }
    const int templates = has_extension(device_extensions, device_count, VK_KHR_DESCRIPTOR_UPDATE_TEMPLATE_EXTENSION_NAME);
    free(device_extensions);
    const char *device_names[3] = {VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME, templates ? VK_KHR_DESCRIPTOR_UPDATE_TEMPLATE_EXTENSION_NAME : subset,
        subset};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    (void)supported;
    VkPhysicalDeviceFeatures features = {0};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = 1 + (uint32_t)templates + (needs_subset ? 1 : 0), .ppEnabledExtensionNames = device_names, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    PFN_vkCmdPushDescriptorSetKHR push = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(dev, "vkCmdPushDescriptorSetKHR");
    if (!push) { fprintf(stderr, "no vkCmdPushDescriptorSetKHR\n"); return 1; }
    Buffer values = make_buffer(768, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    ((uint32_t *)values.mapped)[0] = 11;
    ((uint32_t *)(values.mapped + 256))[0] = 22;
    ((uint32_t *)(values.mapped + 512))[0] = 33;
    Buffer outputs[2] = {make_buffer(1024, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), make_buffer(1024, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)};

    VkDescriptorSetLayoutBinding bindings[2] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, .bindingCount = 2, .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &layout_info, NULL, &set_layout));
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
    VkPipelineLayoutCreateInfo pipeline_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &range};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &pipeline_layout_info, NULL, &pipeline_layout));
    VkShaderModule module = shader(argv[1]);
    VkComputePipelineCreateInfo compute_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module,
            .pName = "main"}, .layout = pipeline_layout};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &compute_info, NULL, &pipeline));
    // The templates' data: padded, so offsets and the stride matter.
    typedef struct { uint32_t pad; VkDescriptorBufferInfo value; uint64_t gap; VkDescriptorBufferInfo out; } Data;
    PFN_vkCreateDescriptorUpdateTemplateKHR create_template = NULL;
    PFN_vkDestroyDescriptorUpdateTemplateKHR destroy_template = NULL;
    PFN_vkUpdateDescriptorSetWithTemplateKHR update_template = NULL;
    PFN_vkCmdPushDescriptorSetWithTemplateKHR push_template = NULL;
    VkDescriptorSetLayout plain_layout = VK_NULL_HANDLE;
    VkPipelineLayout plain_pipeline_layout = VK_NULL_HANDLE;
    VkPipeline plain_pipeline = VK_NULL_HANDLE;
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    VkDescriptorSet plain_set = VK_NULL_HANDLE;
    VkDescriptorUpdateTemplateKHR set_template = VK_NULL_HANDLE, pushed_template = VK_NULL_HANDLE;
    if (templates) {
        create_template = (PFN_vkCreateDescriptorUpdateTemplateKHR)vkGetDeviceProcAddr(dev, "vkCreateDescriptorUpdateTemplateKHR");
        destroy_template = (PFN_vkDestroyDescriptorUpdateTemplateKHR)vkGetDeviceProcAddr(dev, "vkDestroyDescriptorUpdateTemplateKHR");
        update_template = (PFN_vkUpdateDescriptorSetWithTemplateKHR)vkGetDeviceProcAddr(dev, "vkUpdateDescriptorSetWithTemplateKHR");
        push_template = (PFN_vkCmdPushDescriptorSetWithTemplateKHR)vkGetDeviceProcAddr(dev, "vkCmdPushDescriptorSetWithTemplateKHR");
        if (!create_template || !destroy_template || !update_template || !push_template) { fprintf(stderr, "template commands missing\n"); return 1; }
        VkDescriptorSetLayoutCreateInfo plain_info = layout_info;
        plain_info.flags = 0;
        CHECK(vkCreateDescriptorSetLayout(dev, &plain_info, NULL, &plain_layout));
        VkPipelineLayoutCreateInfo plain_pipeline_info = pipeline_layout_info;
        plain_pipeline_info.pSetLayouts = &plain_layout;
        CHECK(vkCreatePipelineLayout(dev, &plain_pipeline_info, NULL, &plain_pipeline_layout));
        VkComputePipelineCreateInfo plain_compute = compute_info;
        plain_compute.layout = plain_pipeline_layout;
        CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &plain_compute, NULL, &plain_pipeline));
        VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
        VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2,
            .pPoolSizes = sizes};
        CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
        VkDescriptorSetAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
            .descriptorSetCount = 1, .pSetLayouts = &plain_layout};
        CHECK(vkAllocateDescriptorSets(dev, &alloc, &plain_set));
        VkDescriptorUpdateTemplateEntry entries[2] = {
            {0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, offsetof(Data, value), sizeof(Data)},
            {1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, offsetof(Data, out), sizeof(Data)}};
        VkDescriptorUpdateTemplateCreateInfo template_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO,
            .descriptorUpdateEntryCount = 2, .pDescriptorUpdateEntries = entries,
            .templateType = VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET, .descriptorSetLayout = plain_layout};
        CHECK(create_template(dev, &template_info, NULL, &set_template));
        template_info.templateType = VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS_KHR;
        template_info.descriptorSetLayout = set_layout;
        template_info.pipelineBindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
        template_info.pipelineLayout = pipeline_layout;
        CHECK(create_template(dev, &template_info, NULL, &pushed_template));
        const Data data = {0, {values.buffer, 512, 4}, 0, {outputs[0].buffer, 0, VK_WHOLE_SIZE}};
        update_template(dev, plain_set, set_template, &data);
    }

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_alloc, &command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    // Twice: the second recording reuses the command buffer's pools.
    for (int round = 0; round < 2; ++round) {
        memset(outputs[0].mapped, 0, 1024);
        memset(outputs[1].mapped, 0, 1024);
        VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        CHECK(vkBeginCommandBuffer(command, &begin));
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        VkDescriptorBufferInfo value_11 = {values.buffer, 0, 4}, value_22 = {values.buffer, 256, 4};
        VkDescriptorBufferInfo out_a = {outputs[0].buffer, 0, VK_WHOLE_SIZE}, out_b = {outputs[1].buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet both[2] = {
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &value_11},
            {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &out_a}};
        uint32_t base = 0;
        push(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 2, both);
        vkCmdPushConstants(command, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &base);
        vkCmdDispatch(command, 1, 1, 1);
        VkWriteDescriptorSet value_only = both[0];
        value_only.pBufferInfo = &value_22;
        push(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &value_only);
        base = 64;
        vkCmdPushConstants(command, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &base);
        vkCmdDispatch(command, 1, 1, 1);
        VkWriteDescriptorSet output_only = both[1];
        output_only.pBufferInfo = &out_b;
        push(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &output_only);
        base = 0;
        vkCmdPushConstants(command, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &base);
        vkCmdDispatch(command, 1, 1, 1);
        if (templates) {
            const Data pushed = {0, {values.buffer, 0, 4}, 0, {outputs[1].buffer, 0, VK_WHOLE_SIZE}};
            push_template(command, pushed_template, pipeline_layout, 0, &pushed);
            base = 64;
            vkCmdPushConstants(command, pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &base);
            vkCmdDispatch(command, 1, 1, 1);
            vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, plain_pipeline);
            vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, plain_pipeline_layout, 0, 1, &plain_set, 0, NULL);
            base = 128;
            vkCmdPushConstants(command, plain_pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &base);
            vkCmdDispatch(command, 1, 1, 1);
        }
        memory_barrier(command, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_HOST_BIT);
        CHECK(vkEndCommandBuffer(command));
        VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
        CHECK(vkResetFences(dev, 1, &fence));
        CHECK(vkQueueSubmit(queue, 1, &submit, fence));
        CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));
        const uint32_t *a = (const uint32_t *)outputs[0].mapped, *b = (const uint32_t *)outputs[1].mapped;
        for (uint32_t i = 0; i < 64; ++i) {
            if (a[i] != 11000 + i && failures++ < 16) fprintf(stderr, "round %d: A[%u] = %u, expected %u\n", round, i, a[i], 11000 + i);
            if (a[64 + i] != 22000 + i && failures++ < 16) fprintf(stderr, "round %d: A[%u] = %u, expected %u\n", round, 64 + i, a[64 + i], 22000 + i);
            if (b[i] != 22000 + i && failures++ < 16) fprintf(stderr, "round %d: B[%u] = %u, expected %u\n", round, i, b[i], 22000 + i);
            if (templates && b[64 + i] != 11000 + i && failures++ < 16)
                fprintf(stderr, "round %d: B[%u] = %u, expected %u (push template)\n", round, 64 + i, b[64 + i], 11000 + i);
            if (templates && a[128 + i] != 33000 + i && failures++ < 16)
                fprintf(stderr, "round %d: A[%u] = %u, expected %u (set template)\n", round, 128 + i, a[128 + i], 33000 + i);
        }
        CHECK(vkResetCommandBuffer(command, 0));
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    if (templates) {
        destroy_template(dev, set_template, NULL);
        destroy_template(dev, pushed_template, NULL);
        vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
        vkDestroyPipeline(dev, plain_pipeline, NULL);
        vkDestroyPipelineLayout(dev, plain_pipeline_layout, NULL);
        vkDestroyDescriptorSetLayout(dev, plain_layout, NULL);
    }
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyShaderModule(dev, module, NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    Buffer buffers[3] = {values, outputs[0], outputs[1]};
    for (int k = 0; k < 3; ++k) {
        vkDestroyBuffer(dev, buffers[k].buffer, NULL);
        vkFreeMemory(dev, buffers[k].memory, NULL);
    }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("pushes: pushed sets, kept bindings, reused pools%s match\n", templates ? " and update templates" : "");
    return 0;
}
