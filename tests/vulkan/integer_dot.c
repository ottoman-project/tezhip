// Integer dot products (VK_KHR_shader_integer_dot_product) on a Vulkan driver, every result checked
// against an exact 128-bit reference: integer_dot.comp's four invocations take signed, unsigned and
// mixed dot products of 32-bit vectors and of packed 4x8-bit words, wrapping and saturating with
// accumulators, over data that wraps past 64 bits and saturates at both bounds. A saturating result
// is checked only where the dot product's positive and negative parts each fit the result type, as
// the CTS checks them: SPV_KHR_integer_dot_product leaves it undefined otherwise.
//
// usage: vulkan_integer_dot integer_dot.comp.spv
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
int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: vulkan_integer_dot integer_dot.comp.spv\n"); return 2; }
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip integer dot",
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
    const int subset = has_extension(device_extensions, device_count, "VK_KHR_portability_subset");
    if (!has_extension(device_extensions, device_count, "VK_KHR_shader_integer_dot_product")) { fprintf(stderr, "no VK_KHR_shader_integer_dot_product\n"); return 1; }
    free(device_extensions);
    VkPhysicalDeviceShaderIntegerDotProductFeatures offered = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_FEATURES};
    // The extension's query, as Tezhip over host Vulkan is a 1.0 device.
    PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    if (!features2) { fprintf(stderr, "no vkGetPhysicalDeviceFeatures2KHR\n"); return 1; }
    VkPhysicalDeviceFeatures2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &offered};
    features2(adapter, &all);
    if (!offered.shaderIntegerDotProduct) { fprintf(stderr, "shaderIntegerDotProduct missing\n"); return 1; }
    VkPhysicalDeviceShaderIntegerDotProductFeatures model = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_FEATURES,
        .shaderIntegerDotProduct = VK_TRUE};
    const char *names[2] = {"VK_KHR_shader_integer_dot_product", "VK_KHR_portability_subset"};
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &model, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = subset ? 2 : 1, .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // w[64] (four sets of 16 input words), o[64] (four sets of 13 results).
    enum { words_count = 128 };
    Buffer out = make_buffer(words_count * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    static const uint32_t sets[4][13] = {
        // Lanes at the extremes: unsigned products wrap past 64 bits and saturate high; signed ones low.
        {0xffffffffu, 0x80000000u, 0x7fffffffu, 12345u, 0xffffffffu, 0x80000000u, 0x7fffffffu, 0xffff0000u,
         0xfffffff0u, 0x7ffffff0u, 0x80000010u, 0x80ff7f01u, 0xff80807fu},
        // Small positive dot products, accumulators near the upper bounds: saturation high.
        {3u, 2u, 7u, 1u, 5u, 9u, 3u, 11u, 0xfffffff0u, 0x7ffffff0u, 0x80000010u, 0x01020304u, 0x05060708u},
        // Small negative signed dot products, an accumulator near INT32_MIN: saturation low.
        {0xfffffffdu, 0xfffffffeu, 0xfffffff9u, 0xffffffffu, 5u, 9u, 3u, 11u, 0x00000010u, 0x7ffffff0u, 0x80000010u,
         0xfdfefcffu, 0x05060708u},
        // Mixed lanes, an accumulator at each signed bound.
        {0x12345678u, 0x9abcdef0u, 0x0fedcba9u, 0x87654321u, 0x11111111u, 0xeeeeeeeeu, 0x22222222u, 0xddddddddu,
         0x00000001u, 0x7fffffffu, 0x80000000u, 0x80808080u, 0x80808080u}};
    for (int k = 0; k < words_count; ++k) out.words[k] = 0xdeadbeef;
    for (int x = 0; x < 4; ++x) for (int k = 0; k < 13; ++k) out.words[16 * x + k] = sets[x][k];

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

    int failures = 0, checked = 0, undefined = 0;
    for (int x = 0; x < 4; ++x) {
        const uint32_t *w = sets[x];
        uint32_t want[13];
        // Vectors: signed by signed, unsigned by unsigned, signed by unsigned, exactly.
        __int128 ss = 0, uu = 0, su = 0;
        for (int k = 0; k < 4; ++k) {
            ss += (__int128)(int32_t)w[k] * (int32_t)w[4 + k];
            uu += (__int128)w[k] * w[4 + k];
            su += (__int128)(int32_t)w[k] * w[4 + k];
        }
        // Packed bytes, likewise.
        __int128 pss = 0, puu = 0, psu = 0;
        for (int k = 0; k < 4; ++k) {
            const uint8_t a = (uint8_t)(w[11] >> (8 * k)), b = (uint8_t)(w[12] >> (8 * k));
            pss += (int8_t)a * (int8_t)b; puu += a * b; psu += (int8_t)a * b;
        }
        // Whether each saturating result is defined: its positive and its negative products' sums
        // each within the result type (the CTS's rule).
        __int128 pos[6] = {0}, neg[6] = {0};
        for (int k = 0; k < 4; ++k) {
            const __int128 terms[6] = {(__int128)(int32_t)w[k] * (int32_t)w[4 + k], (__int128)w[k] * w[4 + k],
                (__int128)(int32_t)w[k] * w[4 + k], (int8_t)(uint8_t)(w[11] >> (8 * k)) * (int8_t)(uint8_t)(w[12] >> (8 * k)),
                (uint8_t)(w[11] >> (8 * k)) * (uint8_t)(w[12] >> (8 * k)), (int8_t)(uint8_t)(w[11] >> (8 * k)) * (uint8_t)(w[12] >> (8 * k))};
            for (int j = 0; j < 6; ++j) { if (terms[j] < 0) neg[j] += terms[j]; else pos[j] += terms[j]; }
        }
        int defined[6];
        for (int j = 0; j < 6; ++j) {
            const int unsigned_dot = j == 1 || j == 4;
            defined[j] = unsigned_dot ? pos[j] <= UINT32_MAX : (pos[j] <= INT32_MAX && neg[j] >= INT32_MIN);
        }
        const int32_t acc_s = (int32_t)w[9], acc_n = (int32_t)w[10];
        #define SAT_S(v) ((uint32_t)(int32_t)((v) > INT32_MAX ? INT32_MAX : (v) < INT32_MIN ? INT32_MIN : (v)))
        #define SAT_U(v) ((uint32_t)((v) > UINT32_MAX ? UINT32_MAX : (v)))
        want[0] = (uint32_t)ss; want[1] = (uint32_t)uu; want[2] = (uint32_t)su;
        want[3] = SAT_S(ss + acc_s); want[4] = SAT_S(ss + acc_n); want[5] = SAT_U(uu + w[8]); want[6] = SAT_S(su + acc_n);
        want[7] = (uint32_t)pss; want[8] = (uint32_t)puu; want[9] = (uint32_t)psu;
        want[10] = SAT_S(pss + acc_s); want[11] = SAT_U(puu + w[8]); want[12] = SAT_S(psu + acc_n);
        // Results 3-6 and 10-12 saturate: those of a ss, ss, uu, su, pss, puu, psu dot product.
        const int saturating_dot[13] = {-1, -1, -1, 0, 0, 1, 2, -1, -1, -1, 3, 4, 5};
        for (int k = 0; k < 13; ++k) {
            if (saturating_dot[k] >= 0 && !defined[saturating_dot[k]]) { ++undefined; continue; }
            ++checked;
            if (out.words[64 + 16 * x + k] != want[k] && failures++ < 16)
                fprintf(stderr, "set %d result %d: %#x, expected %#x\n", x, k, out.words[64 + 16 * x + k], want[k]);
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
    if (failures) { fprintf(stderr, "%d checks failed\n", failures); return 1; }
    printf("integer dot: %d dot products exact, wrapping and saturating (%d saturating ones undefined)\n", checked, undefined);
    return 0;
}
