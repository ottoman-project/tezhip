// 16-bit integers in shaders (shaderInt16) and 16-bit integers and floats in storage, uniform
// and push-constant blocks (VK_KHR_16bit_storage) on a Vulkan driver, every result checked:
// one dispatch of storage16.comp (64 invocations) reads uint16, int16 and float16 arrays, a
// std430 struct array with an f16vec3, an int16 and a uint16 array, f16vec2 columns, a std140
// uniform block's int16 and f16vec4, and push constants' uint16 and float16; it writes 16-bit
// results each invocation its own half of a shared word (so a word rewritten whole would lose
// a neighbour's), with 16-bit wrapping arithmetic and an arithmetic shift, and halves widened.
// The halves around the written members keep their sentinels. It also indexes a buffer with a
// 16-bit index, shifts a 32-bit value by a 16-bit amount and switches on a 16-bit value.
//
// TEZHIP_ROBUST=reads or =writes enables robustBufferAccess and binds the input or the output
// with a range of 126 bytes, ending inside a word: reads of halves past it give 0, and writes
// there are dropped (the half after u[62], which shares its word, included).
//
// usage: vulkan_storage16 storage16.comp.spv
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
static uint16_t half_bits(float value) { _Float16 h = (_Float16)value; uint16_t bits; memcpy(&bits, &h, 2); return bits; }
static float half_value(uint16_t bits) { _Float16 h; memcpy(&h, &bits, 2); return (float)h; }

// The blocks' layouts (std430 storage, std140 uniform), in bytes.
enum { at_u = 0, at_i = 128, at_h = 256, at_mixed = 384, at_column = 448, at_wide = 456, at_extra = 712, in_bytes = 456, out_bytes = 968 };

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: vulkan_storage16 storage16.comp.spv\n"); return 2; }
    const int validate = getenv("TEZHIP_VALIDATE") != NULL;
    const char *robust = getenv("TEZHIP_ROBUST");
    const uint32_t in_range = robust && !strcmp(robust, "reads") ? 126 : in_bytes;
    const uint32_t out_range = robust && !strcmp(robust, "writes") ? 126 : out_bytes;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip 16-bit storage",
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
    const char *names[3] = {"VK_KHR_16bit_storage", "VK_KHR_storage_buffer_storage_class"};
    uint32_t name_count = 2;
    for (uint32_t k = 0; k < name_count; ++k)
        if (!has_extension(device_extensions, device_count, names[k])) { fprintf(stderr, "%s is not offered\n", names[k]); return 1; }
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) names[name_count++] = "VK_KHR_portability_subset";
    free(device_extensions);
    PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    VkPhysicalDevice16BitStorageFeatures storage = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES};
    VkPhysicalDeviceFeatures2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &storage};
    features2(adapter, &all);
    if (!all.features.shaderInt16 || !storage.storageBuffer16BitAccess || !storage.uniformAndStorageBuffer16BitAccess ||
        !storage.storagePushConstant16) {
        fprintf(stderr, "features: shaderInt16 %u, storage buffers %u, uniform buffers %u, push constants %u\n", all.features.shaderInt16,
            storage.storageBuffer16BitAccess, storage.uniformAndStorageBuffer16BitAccess, storage.storagePushConstant16);
        return 1;
    }
    storage.storageInputOutput16 = VK_FALSE;
    VkPhysicalDeviceFeatures wanted = {.shaderInt16 = VK_TRUE, .robustBufferAccess = robust != NULL};
    if (robust && !all.features.robustBufferAccess) { fprintf(stderr, "no robustBufferAccess\n"); return 1; }
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &storage, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names,
        .pEnabledFeatures = &wanted};
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // Inputs. Every output half starts as a sentinel, so halves the shader must not write are checked.
    Buffer in = make_buffer(in_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Buffer out = make_buffer(out_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Buffer ubo = make_buffer(16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    uint8_t *src = (uint8_t *)in.words, *dst = (uint8_t *)out.words, *uniform = (uint8_t *)ubo.words;
    uint16_t sentinel = 0xbeef;
    for (int k = 0; k < out_bytes / 2; ++k) memcpy(dst + 2 * k, &sentinel, 2);
    uint16_t u_in[64]; int16_t i_in[64]; uint16_t h_in[64];
    for (int x = 0; x < 64; ++x) {
        u_in[x] = (uint16_t)(1000 * x + 7);
        i_in[x] = (int16_t)((x - 32) * 900);
        h_in[x] = half_bits((float)(x - 20) * 0.25f);
        memcpy(src + at_u + 2 * x, &u_in[x], 2);
        memcpy(src + at_i + 2 * x, &i_in[x], 2);
        memcpy(src + at_h + 2 * x, &h_in[x], 2);
    }
    for (int k = 0; k < 4; ++k) {
        uint8_t *m = src + at_mixed + 16 * k;
        const uint16_t a[3] = {half_bits((float)(k + 1)), half_bits(-(float)(k + 2)), half_bits((float)k * 0.5f)};
        const int16_t b = (int16_t)(100 * k - 150);
        const uint16_t c[3] = {(uint16_t)k, (uint16_t)(k + 10), (uint16_t)(k + 20)};
        memcpy(m, a, 6); memcpy(m + 6, &b, 2); memcpy(m + 8, c, 6);
    }
    for (int x = 0; x < 2; ++x) {
        const uint16_t column[2] = {half_bits((float)x + 0.25f), half_bits(-(float)x - 1.5f)};
        memcpy(src + at_column + 4 * x, column, 4);
    }
    const int16_t scale = -3;
    const float bias[4] = {0.5f, -1.0f, 2.0f, 0.25f};
    memcpy(uniform, &scale, 2);
    for (int k = 0; k < 4; ++k) { uint16_t bits = half_bits(bias[k]); memcpy(uniform + 8 + 2 * k, &bits, 2); }
    const uint16_t add = 40000;
    const uint16_t factor = half_bits(1.5f);
    uint16_t push[2] = {add, factor};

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
    VkDescriptorSetLayoutBinding bindings[3] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo set_layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3,
        .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_layout_info, NULL, &set_layout));
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &range};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));
    VkComputePipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module,
            .pName = "main"}, .layout = layout};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2,
        .pPoolSizes = sizes};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &allocate, &set));
    VkDescriptorBufferInfo infos[3] = {{in.buffer, 0, in_range}, {out.buffer, 0, out_range}, {ubo.buffer, 0, 16}};
    VkWriteDescriptorSet writes[3];
    for (uint32_t k = 0; k < 3; ++k)
        writes[k] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = k,
            .descriptorCount = 1, .descriptorType = bindings[k].descriptorType, .pBufferInfo = &infos[k]};
    vkUpdateDescriptorSets(dev, 3, writes, 0, NULL);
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
    vkCmdPushConstants(command, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, push);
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

    // What the shader reads of the input: 0 for halves outside its range (TEZHIP_ROBUST=reads).
    uint8_t seen[in_bytes];
    memcpy(seen, src, in_bytes);
    memset(seen + in_range, 0, in_bytes - in_range);
    for (int x = 0; x < 64; ++x) {
        memcpy(&u_in[x], seen + at_u + 2 * x, 2); memcpy(&i_in[x], seen + at_i + 2 * x, 2); memcpy(&h_in[x], seen + at_h + 2 * x, 2);
    }
    // Every half of the output: what the shader writes there, or the sentinel.
    uint16_t want[out_bytes / 2];
    for (int k = 0; k < out_bytes / 2; ++k) want[k] = sentinel;
    for (int x = 0; x < 64; ++x) {
        want[(at_u >> 1) + x] = (uint16_t)(u_in[x] * 3u + add);
        const int16_t product = (int16_t)(uint16_t)((uint32_t)(int32_t)i_in[x] * (uint32_t)(int32_t)scale);
        want[(at_i >> 1) + x] = (uint16_t)(int16_t)(product >> 1);
        want[(at_h >> 1) + x] = half_bits(half_value(h_in[x]) * 1.5f + bias[x & 3]);
        float wide = half_value(h_in[x]);
        uint32_t bits; memcpy(&bits, &wide, 4);
        want[(at_wide >> 1) + 2 * x] = (uint16_t)bits;
        want[(at_wide >> 1) + 2 * x + 1] = (uint16_t)(bits >> 16);
    }
    for (int x = 0; x < 64; ++x) {
        const int s = x - 30;
        const uint32_t picked = s == -2 ? 5u : s == 0 ? 7u : s == 3 ? 11u : 1u;
        const uint32_t extra = (((uint32_t)u_in[63 - x] << 16) ^ (0x80000000u >> (x & 31))) + picked;
        want[(at_extra >> 1) + 2 * x] = (uint16_t)extra;
        want[(at_extra >> 1) + 2 * x + 1] = (uint16_t)(extra >> 16);
    }
    for (int k = 0; k < 4; ++k) {
        const uint8_t *m = seen + at_mixed + 16 * k;
        uint16_t a[3]; int16_t b; uint16_t c[3];
        memcpy(a, m, 6); memcpy(&b, m + 6, 2); memcpy(c, m + 8, 6);
        const int to = (at_mixed + 16 * (3 - k)) >> 1;
        for (int n = 0; n < 3; ++n) want[to + n] = half_bits(half_value(a[n]) * 2.0f);
        want[to + 3] = (uint16_t)(int16_t)(b - 1);
        want[to + 4] = c[2]; want[to + 5] = c[1]; want[to + 6] = c[0];
    }
    for (int x = 0; x < 2; ++x) {
        uint16_t column[2]; memcpy(column, seen + at_column + 4 * x, 4);
        for (int n = 0; n < 2; ++n) want[(at_column + 4 * (1 - x)) / 2 + n] = half_bits(half_value(column[n]) + 0.5f);
    }
    // Writes past the output's range are dropped (TEZHIP_ROBUST=writes): every half there keeps
    // its sentinel.
    for (int k = (int)out_range / 2; k < out_bytes / 2; ++k) want[k] = sentinel;
    int failures = 0;
    for (int k = 0; k < out_bytes / 2; ++k) {
        uint16_t got; memcpy(&got, dst + 2 * k, 2);
        if (got != want[k] && failures++ < 16) fprintf(stderr, "half at byte %d: %04x, expected %04x\n", 2 * k, got, want[k]);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyShaderModule(dev, module, NULL);
    drop_buffer(in);
    drop_buffer(out);
    drop_buffer(ubo);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d halves wrong\n", failures); return 1; }
    printf("16-bit storage: 16-bit integers and halves read and written in storage, uniform and push-constant blocks\n");
    return 0;
}
