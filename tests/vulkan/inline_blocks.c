// Inline uniform blocks (VK_EXT_inline_uniform_block) on a Vulkan driver
// (tests/vulkan/inline_blocks.comp), every word checked, with the four blocks a pipeline layout
// may have at Vulkan's minimum limits:
//  - set A (layout 0: blocks a at binding 0 of 16 bytes, b at 2 of 32, c at 3 of 16, and a
//    storage buffer at 1): a written whole; b1 and c by one write of 32 bytes from byte 16 of
//    binding 2, rolling into binding 3; b0 by an update template (its data at an offset);
//  - set E (layout 1: one block of 256 bytes, the largest Vulkan guarantees, at binding 40, the
//    set's only binding): its first 192 bytes written, then its last 64, then its first 32
//    copied over its last 32 (a copy within one set);
//  - set C (layout 0): every block written with its own values (b and c by one rolling write),
//    then 32 bytes copied from set A's binding 2 byte 8 to set C's binding 2 byte 8 (rolling
//    into binding 3 on both sides), and 8 bytes from A's a byte 4 to C's a byte 4;
//  - a dispatch with A and E, then one with C and E, each writing every word it reads.
// The limits and feature are checked as reported.
//
// TEZHIP_ROBUST=1 enables robustBufferAccess (Metal then reads blocks through robust stages).
//
// usage: vulkan_inline_blocks INLINE_BLOCKS.comp.spv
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

enum { words = 80, outs_stride = 512 };

static VkWriteDescriptorSet inline_write(VkDescriptorSet set, uint32_t binding, uint32_t offset,
        VkWriteDescriptorSetInlineUniformBlockEXT *block, const void *data, uint32_t bytes) {
    *block = (VkWriteDescriptorSetInlineUniformBlockEXT){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_INLINE_UNIFORM_BLOCK_EXT,
        .dataSize = bytes, .pData = data};
    return (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .pNext = block, .dstSet = set,
        .dstBinding = binding, .dstArrayElement = offset, .descriptorCount = bytes,
        .descriptorType = VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK_EXT};
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    int robust = getenv("TEZHIP_ROBUST") != NULL;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip inline blocks",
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

    // The extension, its feature and Vulkan's minimum limits.
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    if (!has_extension(device_extensions, device_count, VK_EXT_INLINE_UNIFORM_BLOCK_EXTENSION_NAME) ||
        !has_extension(device_extensions, device_count, VK_KHR_DESCRIPTOR_UPDATE_TEMPLATE_EXTENSION_NAME)) {
        fprintf(stderr, "no inline uniform blocks or update templates\n");
        return 1;
    }
    int needs_subset = has_extension(device_extensions, device_count, "VK_KHR_portability_subset");
    // VK_EXT_inline_uniform_block requires VK_KHR_maintenance1.
    if (!has_extension(device_extensions, device_count, VK_KHR_MAINTENANCE_1_EXTENSION_NAME)) return 1;
    free(device_extensions);
    PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    PFN_vkGetPhysicalDeviceProperties2KHR properties2 =
        (PFN_vkGetPhysicalDeviceProperties2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2KHR");
    if (!features2 || !properties2) return 1;
    VkPhysicalDeviceInlineUniformBlockFeaturesEXT offered = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INLINE_UNIFORM_BLOCK_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &offered};
    features2(adapter, &query);
    if (!offered.inlineUniformBlock) { fprintf(stderr, "inlineUniformBlock not offered\n"); return 1; }
    if (robust && !query.features.robustBufferAccess) { fprintf(stderr, "robustBufferAccess not offered\n"); return 1; }
    VkPhysicalDeviceInlineUniformBlockPropertiesEXT limits = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INLINE_UNIFORM_BLOCK_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 props2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &limits};
    properties2(adapter, &props2);
    if (limits.maxInlineUniformBlockSize < 256) fail("maxInlineUniformBlockSize", 0, limits.maxInlineUniformBlockSize, 256);
    if (limits.maxPerStageDescriptorInlineUniformBlocks < 4)
        fail("maxPerStageDescriptorInlineUniformBlocks", 0, limits.maxPerStageDescriptorInlineUniformBlocks, 4);
    if (limits.maxDescriptorSetInlineUniformBlocks < 4)
        fail("maxDescriptorSetInlineUniformBlocks", 0, limits.maxDescriptorSetInlineUniformBlocks, 4);

    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceInlineUniformBlockFeaturesEXT wanted = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INLINE_UNIFORM_BLOCK_FEATURES_EXT,
        .inlineUniformBlock = VK_TRUE};
    VkPhysicalDeviceFeatures features = {.robustBufferAccess = robust ? VK_TRUE : VK_FALSE};
    const char *device_enabled[4] = {VK_EXT_INLINE_UNIFORM_BLOCK_EXTENSION_NAME, VK_KHR_DESCRIPTOR_UPDATE_TEMPLATE_EXTENSION_NAME,
        VK_KHR_MAINTENANCE_1_EXTENSION_NAME, "VK_KHR_portability_subset"};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &wanted, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = needs_subset ? 4 : 3, .ppEnabledExtensionNames = device_enabled,
        .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    PFN_vkCreateDescriptorUpdateTemplateKHR make_template =
        (PFN_vkCreateDescriptorUpdateTemplateKHR)vkGetDeviceProcAddr(dev, "vkCreateDescriptorUpdateTemplateKHR");
    PFN_vkUpdateDescriptorSetWithTemplateKHR apply_template =
        (PFN_vkUpdateDescriptorSetWithTemplateKHR)vkGetDeviceProcAddr(dev, "vkUpdateDescriptorSetWithTemplateKHR");
    PFN_vkDestroyDescriptorUpdateTemplateKHR drop_template =
        (PFN_vkDestroyDescriptorUpdateTemplateKHR)vkGetDeviceProcAddr(dev, "vkDestroyDescriptorUpdateTemplateKHR");
    if (!make_template || !apply_template || !drop_template) return 1;

    Buffer outs = make_buffer(2 * outs_stride, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkDescriptorSetLayoutBinding main_bindings[4] = {
        {0, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK_EXT, 16, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK_EXT, 32, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK_EXT, 16, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutBinding large_binding = {40, VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK_EXT, 256, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo main_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 4,
        .pBindings = main_bindings};
    VkDescriptorSetLayoutCreateInfo large_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
        .pBindings = &large_binding};
    VkDescriptorSetLayout layouts[2];
    CHECK(vkCreateDescriptorSetLayout(dev, &main_info, NULL, &layouts[0]));
    CHECK(vkCreateDescriptorSetLayout(dev, &large_info, NULL, &layouts[1]));
    VkPipelineLayoutCreateInfo pipeline_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 2,
        .pSetLayouts = layouts};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &pipeline_layout_info, NULL, &pipeline_layout));
    // Two main sets (64 bytes of blocks, three bindings each) and the large one.
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2}, {VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK_EXT, 2 * 64 + 256}};
    VkDescriptorPoolInlineUniformBlockCreateInfoEXT pool_blocks = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_INLINE_UNIFORM_BLOCK_CREATE_INFO_EXT, .maxInlineUniformBlockBindings = 7};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .pNext = &pool_blocks, .maxSets = 3,
        .poolSizeCount = 2, .pPoolSizes = sizes};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSetLayout set_layouts[3] = {layouts[0], layouts[1], layouts[0]};
    VkDescriptorSetAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 3, .pSetLayouts = set_layouts};
    enum { set_a, set_e, set_c };
    VkDescriptorSet sets[3];
    CHECK(vkAllocateDescriptorSets(dev, &alloc, sets));

    // Set A: a = 1..4, b0 = 11..14, b1 = 21..24, c = 31..34. Set E: e[k] = 1000 + 10k + (0..3).
    // Set C: word w of a..c (0..15) is 900 + w.
    uint32_t a[4], b0_data[4 + 4], b1_c[8], e[64], c_words[16];
    for (uint32_t i = 0; i < 4; ++i) {
        a[i] = 1 + i;
        b0_data[i] = 0xdeadbeef;
        b0_data[4 + i] = 11 + i;
        b1_c[i] = 21 + i;
        b1_c[4 + i] = 31 + i;
    }
    for (uint32_t k = 0; k < 16; ++k) for (uint32_t i = 0; i < 4; ++i) e[4 * k + i] = 1000 + 10 * k + i;
    for (uint32_t w = 0; w < 16; ++w) c_words[w] = 900 + w;
    VkWriteDescriptorSetInlineUniformBlockEXT blocks[6];
    VkDescriptorBufferInfo out_a = {outs.buffer, 0, words * 4}, out_c = {outs.buffer, outs_stride, words * 4};
    VkWriteDescriptorSet writes[8] = {
        inline_write(sets[set_a], 0, 0, &blocks[0], a, 16),
        inline_write(sets[set_a], 2, 16, &blocks[1], b1_c, 32),
        inline_write(sets[set_e], 40, 0, &blocks[2], e, 192),
        inline_write(sets[set_e], 40, 192, &blocks[3], e + 48, 64),
        inline_write(sets[set_c], 0, 0, &blocks[4], c_words, 16),
        inline_write(sets[set_c], 2, 0, &blocks[5], c_words + 4, 48),
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[set_a], .dstBinding = 1, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &out_a},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[set_c], .dstBinding = 1, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &out_c}};
    vkUpdateDescriptorSets(dev, 8, writes, 0, NULL);
    // b0 from a template, its data 16 bytes into the application's.
    VkDescriptorUpdateTemplateEntryKHR entry = {.dstBinding = 2, .dstArrayElement = 0, .descriptorCount = 16,
        .descriptorType = VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK_EXT, .offset = 16, .stride = 0};
    VkDescriptorUpdateTemplateCreateInfoKHR template_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO_KHR,
        .descriptorUpdateEntryCount = 1, .pDescriptorUpdateEntries = &entry,
        .templateType = VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET_KHR, .descriptorSetLayout = layouts[0]};
    VkDescriptorUpdateTemplateKHR update_template;
    CHECK(make_template(dev, &template_info, NULL, &update_template));
    apply_template(dev, sets[set_a], update_template, b0_data);
    VkCopyDescriptorSet copies[3] = {
        {.sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, .srcSet = sets[set_a], .srcBinding = 2, .srcArrayElement = 8,
            .dstSet = sets[set_c], .dstBinding = 2, .dstArrayElement = 8, .descriptorCount = 32},
        {.sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, .srcSet = sets[set_a], .srcBinding = 0, .srcArrayElement = 4,
            .dstSet = sets[set_c], .dstBinding = 0, .dstArrayElement = 4, .descriptorCount = 8},
        {.sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, .srcSet = sets[set_e], .srcBinding = 40, .srcArrayElement = 0,
            .dstSet = sets[set_e], .dstBinding = 40, .dstArrayElement = 224, .descriptorCount = 32}};
    vkUpdateDescriptorSets(dev, 0, NULL, 3, copies);

    VkShaderModule kernel = shader(argv[1]);
    VkComputePipelineCreateInfo compute_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = kernel,
            .pName = "main"}, .layout = pipeline_layout};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &compute_info, NULL, &pipeline));

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_alloc, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 1, 1, &sets[set_e], 0, NULL);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &sets[set_a], 0, NULL);
    vkCmdDispatch(command, 1, 1, 1);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &sets[set_c], 0, NULL);
    vkCmdDispatch(command, 1, 1, 1);
    VkMemoryBarrier shader_writes = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &shader_writes, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    // Expected words: set A's as written; set C's own values, with a[1..2], b0[2..3], b1 and
    // c[0..1] from set A; e with its first 8 words also its last 8.
    uint32_t want_a[words], want_c[words];
    for (uint32_t i = 0; i < 4; ++i) {
        want_a[i] = a[i];
        want_a[4 + i] = b0_data[4 + i];
        want_a[8 + i] = b1_c[i];
        want_a[12 + i] = b1_c[4 + i];
    }
    for (uint32_t w = 0; w < 16; ++w) want_c[w] = c_words[w];
    for (uint32_t w = 1; w < 3; ++w) want_c[w] = want_a[w];
    for (uint32_t w = 6; w < 14; ++w) want_c[w] = want_a[w];
    for (uint32_t w = 0; w < 64; ++w) want_a[16 + w] = want_c[16 + w] = w < 56 ? e[w] : e[w - 56];
    for (int set = 0; set < 2; ++set) {
        const uint32_t *got = (const uint32_t *)(outs.mapped + set * outs_stride);
        const uint32_t *want = set ? want_c : want_a;
        for (int w = 0; w < words; ++w) if (got[w] != want[w]) fail(set ? "set C word" : "set A word", w, got[w], want[w]);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyShaderModule(dev, kernel, NULL);
    drop_template(dev, update_template, NULL);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, layouts[0], NULL);
    vkDestroyDescriptorSetLayout(dev, layouts[1], NULL);
    vkDestroyBuffer(dev, outs.buffer, NULL);
    vkFreeMemory(dev, outs.memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("inline blocks: every word matches, written, rolled over, templated and copied\n");
    return 0;
}
