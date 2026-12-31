// 8-bit integers in shaders (shaderInt8) and 8-bit integers in storage, uniform and push-constant
// blocks (VK_KHR_8bit_storage) on a Vulkan driver, every result checked: one dispatch of
// storage8.comp (64 invocations) reads uint8 and int8 arrays, a std430 struct array with an
// i8vec3, a uint8 and an int8 array, i8vec4s, a std140 uniform block's int8 and i8vec4, and a
// push constant's uint8; it writes 8-bit results each invocation its own byte of a shared word
// (so a word rewritten whole would lose its neighbours'), with 8-bit wrapping arithmetic and an
// arithmetic shift, and values widened. It also indexes a buffer with an 8-bit index, shifts a
// 32-bit value by an 8-bit amount and switches on an 8-bit value (short_switch.py). The bytes
// around the written members keep their sentinels.
//
// TEZHIP_ROBUST=reads or =writes enables robustBufferAccess and binds the input or the output
// with a range of 62 bytes, ending inside a word: reads of bytes past it give 0, and writes
// there are dropped.
//
// usage: vulkan_storage8 storage8.comp.spv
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
// The blocks' layouts (std430 storage, std140 uniform), in bytes.
enum { at_u = 0, at_i = 64, at_mixed = 128, at_quads = 160, at_wide = 168, at_extra = 424, in_bytes = 168, out_bytes = 680 };

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: vulkan_storage8 storage8.comp.spv\n"); return 2; }
    const int validate = getenv("TEZHIP_VALIDATE") != NULL;
    const char *robust = getenv("TEZHIP_ROBUST");
    const uint32_t in_range = robust && !strcmp(robust, "reads") ? 62 : in_bytes;
    const uint32_t out_range = robust && !strcmp(robust, "writes") ? 62 : out_bytes;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip 8-bit storage",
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
    const char *names[4] = {"VK_KHR_8bit_storage", "VK_KHR_shader_float16_int8", "VK_KHR_storage_buffer_storage_class"};
    uint32_t name_count = 3;
    for (uint32_t k = 0; k < name_count; ++k)
        if (!has_extension(device_extensions, device_count, names[k])) { fprintf(stderr, "%s is not offered\n", names[k]); return 1; }
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) names[name_count++] = "VK_KHR_portability_subset";
    free(device_extensions);
    PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    VkPhysicalDeviceShaderFloat16Int8Features arithmetic = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES};
    VkPhysicalDevice8BitStorageFeatures storage = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES, .pNext = &arithmetic};
    VkPhysicalDeviceFeatures2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &storage};
    features2(adapter, &all);
    if (!arithmetic.shaderInt8 || !storage.storageBuffer8BitAccess || !storage.uniformAndStorageBuffer8BitAccess || !storage.storagePushConstant8) {
        fprintf(stderr, "features: shaderInt8 %u, storage buffers %u, uniform buffers %u, push constants %u\n", arithmetic.shaderInt8,
            storage.storageBuffer8BitAccess, storage.uniformAndStorageBuffer8BitAccess, storage.storagePushConstant8);
        return 1;
    }
    arithmetic.shaderFloat16 = VK_FALSE;
    VkPhysicalDeviceFeatures wanted = {.robustBufferAccess = robust != NULL};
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

    // Inputs. Every output byte starts as a sentinel, so bytes the shader must not write are checked.
    Buffer in = make_buffer(in_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Buffer out = make_buffer(out_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Buffer ubo = make_buffer(16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    uint8_t *src = (uint8_t *)in.words, *dst = (uint8_t *)out.words, *uniform = (uint8_t *)ubo.words;
    const uint8_t sentinel = 0xa5;
    memset(dst, sentinel, out_bytes);
    for (int x = 0; x < 64; ++x) {
        src[at_u + x] = (uint8_t)(37 * x + 11);
        src[at_i + x] = (uint8_t)(int8_t)((x - 32) * 4);
    }
    for (int k = 0; k < 4; ++k) {
        int8_t *m = (int8_t *)(src + at_mixed + 8 * k);
        m[0] = (int8_t)(k + 1); m[1] = (int8_t)-(k + 2); m[2] = (int8_t)(3 * k - 5);
        m[3] = (int8_t)(uint8_t)(253 + k);
        m[4] = (int8_t)k; m[5] = (int8_t)-k; m[6] = (int8_t)(100 + k);
    }
    for (int x = 0; x < 2; ++x) {
        int8_t *q = (int8_t *)(src + at_quads + 4 * x);
        q[0] = (int8_t)(10 * x); q[1] = (int8_t)(-10 * x - 1); q[2] = 127; q[3] = -128;
    }
    const int8_t scale = -3;
    const int8_t bias[4] = {5, -7, 100, -128};
    uniform[0] = (uint8_t)scale;
    memcpy(uniform + 4, bias, 4);
    const uint8_t add = 200;
    uint8_t push[4] = {add, 0, 0, 0};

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

    // What the shader reads of the input: 0 for bytes outside its range (TEZHIP_ROBUST=reads).
    uint8_t seen[in_bytes];
    memcpy(seen, src, in_bytes);
    memset(seen + in_range, 0, in_bytes - in_range);
    // Every byte of the output: what the shader writes there, or the sentinel.
    uint8_t want[out_bytes];
    memset(want, sentinel, out_bytes);
    for (int x = 0; x < 64; ++x) {
        want[at_u + x] = (uint8_t)(seen[at_u + x] * 3u + add);
        const int8_t product = (int8_t)(uint8_t)((uint32_t)(int32_t)(int8_t)seen[at_i + x] * (uint32_t)(int32_t)scale);
        want[at_i + x] = (uint8_t)(int8_t)(product >> 1);
        const int32_t wide = (int32_t)(int8_t)seen[at_i + x] + bias[x & 3];
        memcpy(want + at_wide + 4 * x, &wide, 4);
        const int s = x - 30;
        const uint32_t picked = s == -2 ? 5u : s == 0 ? 7u : s == 3 ? 11u : 1u;
        const uint32_t extra = (((uint32_t)seen[at_u + 63 - x] << 16) ^ (0x80000000u >> (x & 31))) + picked;
        memcpy(want + at_extra + 4 * x, &extra, 4);
    }
    for (int k = 0; k < 4; ++k) {
        const int8_t *m = (const int8_t *)(seen + at_mixed + 8 * k);
        uint8_t *to = want + at_mixed + 8 * (3 - k);
        for (int n = 0; n < 3; ++n) to[n] = (uint8_t)(int8_t)(m[n] * 2);
        to[3] = (uint8_t)((uint8_t)m[3] + 1u);
        to[4] = (uint8_t)m[6]; to[5] = (uint8_t)m[5]; to[6] = (uint8_t)m[4];
    }
    for (int x = 0; x < 2; ++x)
        for (int n = 0; n < 4; ++n) want[at_quads + 4 * (1 - x) + n] = (uint8_t)(seen[at_quads + 4 * x + n] + 1u);
    // Writes past the output's range are dropped (TEZHIP_ROBUST=writes): every byte there keeps
    // its sentinel.
    for (uint32_t k = out_range; k < out_bytes; ++k) want[k] = sentinel;
    int failures = 0;
    for (int k = 0; k < out_bytes; ++k)
        if (dst[k] != want[k] && failures++ < 16) fprintf(stderr, "byte %d: %02x, expected %02x\n", k, dst[k], want[k]);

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
    if (failures) { fprintf(stderr, "%d bytes wrong\n", failures); return 1; }
    printf("8-bit storage: 8-bit integers read and written in storage, uniform and push-constant blocks\n");
    return 0;
}
