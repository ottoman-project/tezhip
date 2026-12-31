// Image accesses bounded by their views (VK_EXT_image_robustness's robustImageAccess) on a Vulkan
// driver, every result checked: image_robust.comp's 256 invocations at coordinates -4..11 of two
// 8x8 R32 UINT storage images, `a` and `b`, placed side by side in one allocation, load from `a`,
// add 1 to it atomically and store into `b`, and fetch a 4x4 R32 UINT image of two levels and two
// layers at layer 1 and (the first 64) at levels 0-3 and layers -1..2. Inside the views every
// value must be the image's; outside, loads and fetches read 0, and stores and atomics change
// nothing (both images are read back whole).
//
// usage: vulkan_image_robust image_robust.comp.spv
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

typedef struct { VkBuffer buffer; VkDeviceMemory memory; uint32_t *words; } Buffer;
static Buffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    Buffer result;
    CHECK(vkCreateBuffer(dev, &info, NULL, &result.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, result.buffer, &req);
    result.memory = allocate(req.size, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, result.buffer, result.memory, 0));
    CHECK(vkMapMemory(dev, result.memory, 0, VK_WHOLE_SIZE, 0, (void **)&result.words));
    memset(result.words, 0, (size_t)size);
    return result;
}

static VkImage make_image(uint32_t side, uint32_t levels, uint32_t layers, VkImageUsageFlags usage) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R32_UINT,
        .extent = {side, side, 1}, .mipLevels = levels, .arrayLayers = layers, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    VkImage image;
    CHECK(vkCreateImage(dev, &info, NULL, &image));
    return image;
}

static VkImageView make_view(VkImage image, VkImageViewType type, uint32_t levels, uint32_t layers) {
    VkImageViewCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = type,
        .format = VK_FORMAT_R32_UINT, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &info, NULL, &view));
    return view;
}

static void image_barrier(VkCommandBuffer command, VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags source,
    VkAccessFlags destination, VkPipelineStageFlags after, VkPipelineStageFlags before) {
    VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = source, .dstAccessMask = destination,
        .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
    vkCmdPipelineBarrier(command, after, before, 0, 0, NULL, 0, NULL, 1, &barrier);
}

// The images' starting values: a's texel k 1000 + k, b's 7, c's (level, layer, texel k)
// 5000 + 100 layer + 10 level + k.
static uint32_t a_value(int k) { return 1000u + (uint32_t)k; }
static uint32_t c_value(int level, int layer, int k) { return 5000u + 100u * (uint32_t)layer + 10u * (uint32_t)level + (uint32_t)k; }

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: vulkan_image_robust image_robust.comp.spv\n"); return 2; }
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip image robustness",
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

    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    if (!has_extension(device_extensions, device_count, "VK_EXT_image_robustness")) { fprintf(stderr, "no VK_EXT_image_robustness\n"); return 1; }
    const int subset = has_extension(device_extensions, device_count, "VK_KHR_portability_subset");
    free(device_extensions);
    // The extension's query, as a portability-subset device may be Vulkan 1.0.
    VkPhysicalDeviceImageRobustnessFeatures offered = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_ROBUSTNESS_FEATURES};
    PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    if (!features2) { fprintf(stderr, "no vkGetPhysicalDeviceFeatures2KHR\n"); return 1; }
    VkPhysicalDeviceFeatures2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &offered};
    features2(adapter, &all);
    if (!offered.robustImageAccess) { fprintf(stderr, "robustImageAccess is not reported\n"); return 1; }
    VkPhysicalDeviceImageRobustnessFeatures robustness = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_ROBUSTNESS_FEATURES,
        .robustImageAccess = VK_TRUE};
    const char *names[2] = {"VK_EXT_image_robustness", "VK_KHR_portability_subset"};
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &robustness, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = subset ? 2 : 1, .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // a and b side by side in one allocation; c in its own.
    const VkImageUsageFlags storage_usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkImage a = make_image(8, 1, 1, storage_usage), b = make_image(8, 1, 1, storage_usage);
    VkImage c = make_image(4, 2, 2, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    VkMemoryRequirements a_req, b_req, c_req;
    vkGetImageMemoryRequirements(dev, a, &a_req);
    vkGetImageMemoryRequirements(dev, b, &b_req);
    vkGetImageMemoryRequirements(dev, c, &c_req);
    const VkDeviceSize b_offset = (a_req.size + b_req.alignment - 1) / b_req.alignment * b_req.alignment;
    VkDeviceMemory pair = allocate(b_offset + b_req.size, a_req.memoryTypeBits & b_req.memoryTypeBits, 0);
    CHECK(vkBindImageMemory(dev, a, pair, 0));
    CHECK(vkBindImageMemory(dev, b, pair, b_offset));
    VkDeviceMemory c_memory = allocate(c_req.size, c_req.memoryTypeBits, 0);
    CHECK(vkBindImageMemory(dev, c, c_memory, 0));
    VkImageView a_view = make_view(a, VK_IMAGE_VIEW_TYPE_2D, 1, 1), b_view = make_view(b, VK_IMAGE_VIEW_TYPE_2D, 1, 1);
    VkImageView c_view = make_view(c, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 2, 2);
    VkSamplerCreateInfo sampler_info = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST, .maxLod = 1.0f};
    VkSampler sampler;
    CHECK(vkCreateSampler(dev, &sampler_info, NULL, &sampler));

    // Staging: a (64 words), b (64), c level 0 layers 0-1 (32), level 1 layers 0-1 (8); then read back
    // a and b. Output: reads, olds, fetches (256 each), by_level, by_layer (64 each).
    enum { staging_words = 64 + 64 + 32 + 8, back_words = 128, out_words = 256 * 3 + 64 * 2 };
    Buffer staging = make_buffer(4 * staging_words, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    Buffer back = make_buffer(4 * back_words, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Buffer out = make_buffer(4 * out_words, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    for (int k = 0; k < 64; ++k) { staging.words[k] = a_value(k); staging.words[64 + k] = 7u; }
    for (int layer = 0; layer < 2; ++layer) for (int k = 0; k < 16; ++k) staging.words[128 + 16 * layer + k] = c_value(0, layer, k);
    for (int layer = 0; layer < 2; ++layer) for (int k = 0; k < 4; ++k) staging.words[160 + 4 * layer + k] = c_value(1, layer, k);
    for (int k = 0; k < out_words; ++k) out.words[k] = 0xdeadbeef;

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
    VkDescriptorSetLayoutBinding bindings[4] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo set_layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 4,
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
    VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 3,
        .pPoolSizes = sizes};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo allocate_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &allocate_info, &set));
    VkDescriptorBufferInfo out_info = {out.buffer, 0, VK_WHOLE_SIZE};
    VkDescriptorImageInfo images[3] = {{VK_NULL_HANDLE, a_view, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, b_view, VK_IMAGE_LAYOUT_GENERAL},
        {sampler, c_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet writes[4] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &out_info},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &images[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 2, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &images[1]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 3, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &images[2]}};
    vkUpdateDescriptorSets(dev, 4, writes, 0, NULL);

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    const VkImage uploads[3] = {a, b, c};
    for (int k = 0; k < 3; ++k)
        image_barrier(command, uploads[k], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy pair_copy = {.bufferOffset = 0, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {8, 8, 1}};
    vkCmdCopyBufferToImage(command, staging.buffer, a, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &pair_copy);
    pair_copy.bufferOffset = 4 * 64;
    vkCmdCopyBufferToImage(command, staging.buffer, b, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &pair_copy);
    VkBufferImageCopy c_copies[2] = {
        {.bufferOffset = 4 * 128, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 2}, .imageExtent = {4, 4, 1}},
        {.bufferOffset = 4 * 160, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 2}, .imageExtent = {2, 2, 1}}};
    vkCmdCopyBufferToImage(command, staging.buffer, c, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2, c_copies);
    for (int k = 0; k < 2; ++k)
        image_barrier(command, uploads[k], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    image_barrier(command, c, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    // The dispatch.
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
    vkCmdDispatch(command, 1, 1, 1);
    // Read a and b back whole.
    for (int k = 0; k < 2; ++k)
        image_barrier(command, uploads[k], VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    pair_copy.bufferOffset = 0;
    vkCmdCopyImageToBuffer(command, a, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.buffer, 1, &pair_copy);
    pair_copy.bufferOffset = 4 * 64;
    vkCmdCopyImageToBuffer(command, b, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.buffer, 1, &pair_copy);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
        &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    int failures = 0;
    const uint32_t *reads = out.words, *olds = out.words + 256, *fetches = out.words + 512;
    const uint32_t *by_level = out.words + 768, *by_layer = out.words + 832;
    for (int i = 0; i < 256; ++i) {
        const int x = i % 16 - 4, y = i / 16 - 4;
        const int inside = x >= 0 && x < 8 && y >= 0 && y < 8;
        const uint32_t texel = inside ? a_value(8 * y + x) : 0u;
        if (reads[i] != texel && failures++ < 16) fprintf(stderr, "load at (%d, %d): %u, expected %u\n", x, y, reads[i], texel);
        if (inside && olds[i] != texel && failures++ < 16) fprintf(stderr, "atomic at (%d, %d) returned %u, expected %u\n", x, y, olds[i], texel);
        const int inside_c = x >= 0 && x < 4 && y >= 0 && y < 4;
        const uint32_t fetched = inside_c ? c_value(0, 1, 4 * y + x) : 0u;
        if (fetches[i] != fetched && failures++ < 16) fprintf(stderr, "fetch at (%d, %d): %u, expected %u\n", x, y, fetches[i], fetched);
    }
    for (int i = 0; i < 64; ++i) {
        const int x = i % 4, y = (i / 4) % 4, level = i / 16, layer = i / 16 - 1;
        const int side = 4 >> level;
        const uint32_t at_level = level < 2 && x < side && y < side ? c_value(level, 0, side * y + x) : 0u;
        if (by_level[i] != at_level && failures++ < 16)
            fprintf(stderr, "fetch at level %d (%d, %d): %u, expected %u\n", level, x, y, by_level[i], at_level);
        const uint32_t at_layer = layer >= 0 && layer < 2 ? c_value(0, layer, 4 * y + x) : 0u;
        if (by_layer[i] != at_layer && failures++ < 16)
            fprintf(stderr, "fetch at layer %d (%d, %d): %u, expected %u\n", layer, x, y, by_layer[i], at_layer);
    }
    // a: each texel added to once; b: each texel its invocation's store. Neither changed elsewhere.
    for (int k = 0; k < 64; ++k) {
        const int x = k % 8, y = k / 8;
        const uint32_t invocation = (uint32_t)((y + 4) * 16 + (x + 4));
        if (back.words[k] != a_value(k) + 1u && failures++ < 16) fprintf(stderr, "a texel %d: %u, expected %u\n", k, back.words[k], a_value(k) + 1u);
        if (back.words[64 + k] != invocation + 1u && failures++ < 16) fprintf(stderr, "b texel %d: %u, expected %u\n", k, back.words[64 + k], invocation + 1u);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyShaderModule(dev, module, NULL);
    vkDestroySampler(dev, sampler, NULL);
    VkImageView views[3] = {a_view, b_view, c_view};
    for (int k = 0; k < 3; ++k) { vkDestroyImageView(dev, views[k], NULL); vkDestroyImage(dev, uploads[k], NULL); }
    vkFreeMemory(dev, pair, NULL);
    vkFreeMemory(dev, c_memory, NULL);
    Buffer buffers[3] = {staging, back, out};
    for (int k = 0; k < 3; ++k) { vkDestroyBuffer(dev, buffers[k].buffer, NULL); vkFreeMemory(dev, buffers[k].memory, NULL); }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (failures) { fprintf(stderr, "%d results wrong\n", failures); return 1; }
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    printf("image robustness: loads, fetches, stores and atomics bounded by their views on %s\n", props.deviceName);
    return 0;
}
