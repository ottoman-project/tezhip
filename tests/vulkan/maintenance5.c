// VK_KHR_maintenance5 on a Vulkan driver, every result checked:
//  - a compute pipeline made with no module, its SPIR-V in the stage's own VkShaderModuleCreateInfo,
//    and VkPipelineCreateFlags2CreateInfoKHR in place of its flags, writes 64 words into a buffer
//    whose usage VkBufferUsageFlags2CreateInfoKHR gives (its 32-bit usage left 0);
//  - those words go into a three-layer image and back with VK_REMAINING_ARRAY_LAYERS as the
//    copies' layer count (from layer 1: layers 1 and 2), layer 0 keeping its clear;
//  - a row of that image's layer 2 is copied into a cleared 1D image (copies between image types,
//    which maintenance5 allows), read back whole;
//  - vkGetRenderingAreaGranularityKHR answers at least 1x1, and vkGetDeviceImageSubresourceLayoutKHR
//    of a linear image's create info answers as vkGetImageSubresourceLayout2KHR of such an image;
//  - the maintenance5 feature is reported.
// VK_KHR_maintenance5 requires VK_KHR_dynamic_rendering, which the device enables with its own
// requirements.
//
// usage: vulkan_maintenance5 maintenance5_inline.comp.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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
    if (argc != 2) { fprintf(stderr, "usage: vulkan_maintenance5 maintenance5_inline.comp.spv\n"); return 2; }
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip maintenance5",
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
    // maintenance5, and dynamic rendering with what it requires.
    const char *names[7] = {"VK_KHR_maintenance5", "VK_KHR_dynamic_rendering", "VK_KHR_depth_stencil_resolve", "VK_KHR_create_renderpass2",
        "VK_KHR_multiview", "VK_KHR_maintenance2", "VK_KHR_portability_subset"};
    for (int k = 0; k < 6; ++k) if (!has_extension(device_extensions, device_count, names[k])) { fprintf(stderr, "no %s\n", names[k]); return 1; }
    const int subset = has_extension(device_extensions, device_count, names[6]);
    free(device_extensions);
    VkPhysicalDeviceMaintenance5FeaturesKHR offered = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR};
    VkPhysicalDeviceFeatures2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &offered};
    vkGetPhysicalDeviceFeatures2(adapter, &all);
    EXPECT(offered.maintenance5);
    VkPhysicalDeviceDynamicRenderingFeaturesKHR rendering = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR,
        .dynamicRendering = VK_TRUE};
    VkPhysicalDeviceMaintenance5FeaturesKHR maintenance5 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR,
        .pNext = &rendering, .maintenance5 = VK_TRUE};
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &maintenance5, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = subset ? 7 : 6, .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    PFN_vkGetRenderingAreaGranularityKHR granularity_of =
        (PFN_vkGetRenderingAreaGranularityKHR)vkGetDeviceProcAddr(dev, "vkGetRenderingAreaGranularityKHR");
    PFN_vkGetDeviceImageSubresourceLayoutKHR device_layout =
        (PFN_vkGetDeviceImageSubresourceLayoutKHR)vkGetDeviceProcAddr(dev, "vkGetDeviceImageSubresourceLayoutKHR");
    PFN_vkGetImageSubresourceLayout2KHR image_layout =
        (PFN_vkGetImageSubresourceLayout2KHR)vkGetDeviceProcAddr(dev, "vkGetImageSubresourceLayout2KHR");
    PFN_vkCmdBindIndexBuffer2KHR bind_index2 = (PFN_vkCmdBindIndexBuffer2KHR)vkGetDeviceProcAddr(dev, "vkCmdBindIndexBuffer2KHR");
    EXPECT(granularity_of && device_layout && image_layout && bind_index2);

    // The queries.
    VkFormat color = VK_FORMAT_R8G8B8A8_UNORM;
    VkRenderingAreaInfoKHR area = {.sType = VK_STRUCTURE_TYPE_RENDERING_AREA_INFO_KHR, .colorAttachmentCount = 1, .pColorAttachmentFormats = &color};
    VkExtent2D granularity = {0, 0};
    granularity_of(dev, &area, &granularity);
    EXPECT(granularity.width >= 1 && granularity.height >= 1);
    VkImageCreateInfo linear_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = color,
        .extent = {24, 7, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_LINEAR,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT, .initialLayout = VK_IMAGE_LAYOUT_PREINITIALIZED};
    VkImageSubresource2KHR subresource = {.sType = VK_STRUCTURE_TYPE_IMAGE_SUBRESOURCE_2_KHR, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0}};
    VkDeviceImageSubresourceInfoKHR device_subresource = {.sType = VK_STRUCTURE_TYPE_DEVICE_IMAGE_SUBRESOURCE_INFO_KHR,
        .pCreateInfo = &linear_info, .pSubresource = &subresource};
    VkSubresourceLayout2KHR from_info = {.sType = VK_STRUCTURE_TYPE_SUBRESOURCE_LAYOUT_2_KHR};
    device_layout(dev, &device_subresource, &from_info);
    VkImage linear;
    CHECK(vkCreateImage(dev, &linear_info, NULL, &linear));
    VkMemoryRequirements linear_req;
    vkGetImageMemoryRequirements(dev, linear, &linear_req);
    VkDeviceMemory linear_memory = allocate(linear_req.size, linear_req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    CHECK(vkBindImageMemory(dev, linear, linear_memory, 0));
    VkSubresourceLayout2KHR from_image = {.sType = VK_STRUCTURE_TYPE_SUBRESOURCE_LAYOUT_2_KHR};
    image_layout(dev, linear, &subresource, &from_image);
    EXPECT(from_info.subresourceLayout.rowPitch == from_image.subresourceLayout.rowPitch &&
        from_info.subresourceLayout.size == from_image.subresourceLayout.size &&
        from_info.subresourceLayout.offset == from_image.subresourceLayout.offset && from_image.subresourceLayout.rowPitch >= 24 * 4);

    // The buffer, its usage from VkBufferUsageFlags2CreateInfoKHR.
    VkBufferUsageFlags2CreateInfoKHR usage2 = {.sType = VK_STRUCTURE_TYPE_BUFFER_USAGE_FLAGS_2_CREATE_INFO_KHR,
        .usage = VK_BUFFER_USAGE_2_STORAGE_BUFFER_BIT_KHR | VK_BUFFER_USAGE_2_TRANSFER_SRC_BIT_KHR | VK_BUFFER_USAGE_2_TRANSFER_DST_BIT_KHR};
    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .pNext = &usage2, .size = 4 * 64 * 4, .usage = 0};
    VkBuffer buffer;
    CHECK(vkCreateBuffer(dev, &buffer_info, NULL, &buffer));
    VkMemoryRequirements buffer_req;
    vkGetBufferMemoryRequirements(dev, buffer, &buffer_req);
    VkDeviceMemory buffer_memory = allocate(buffer_req.size, buffer_req.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, buffer, buffer_memory, 0));
    uint32_t *words;
    CHECK(vkMapMemory(dev, buffer_memory, 0, VK_WHOLE_SIZE, 0, (void **)&words));
    for (int k = 0; k < 4 * 64; ++k) words[k] = 0xdeadbeef;

    // The compute pipeline: no module, the SPIR-V in the stage's chain; flags2 in the pipeline's.
    FILE *file = fopen(argv[1], "rb");
    if (!file) { fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
    fseek(file, 0, SEEK_END);
    const size_t length = (size_t)ftell(file);
    fseek(file, 0, SEEK_SET);
    void *code = malloc(length);
    if (fread(code, 1, length, file) != length) return 1;
    fclose(file);
    VkShaderModuleCreateInfo inline_module = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = length, .pCode = code};
    VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo set_layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
        .pBindings = &binding};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_layout_info, NULL, &set_layout));
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));
    VkPipelineCreateFlags2CreateInfoKHR flags2 = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO_KHR,
        .flags = VK_PIPELINE_CREATE_2_DISABLE_OPTIMIZATION_BIT_KHR};
    VkComputePipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .pNext = &flags2,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .pNext = &inline_module, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = VK_NULL_HANDLE, .pName = "main"}, .layout = layout};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));
    free(code);
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
        .pPoolSizes = &size};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo allocate_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &allocate_info, &set));
    VkDescriptorBufferInfo buffer_descriptor = {buffer, 0, 4 * 64};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &buffer_descriptor};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);

    // A three-layer 8x8 R32 UINT image: layer 0 cleared, layers 1 and 2 copied in and out with
    // VK_REMAINING_ARRAY_LAYERS (each layer the 64 words).
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R32_UINT,
        .extent = {8, 8, 1}, .mipLevels = 1, .arrayLayers = 3, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements image_req;
    vkGetImageMemoryRequirements(dev, image, &image_req);
    VkDeviceMemory image_memory = allocate(image_req.size, image_req.memoryTypeBits, 0);
    CHECK(vkBindImageMemory(dev, image, image_memory, 0));
    // A 64-texel 1D image of the same format.
    VkImageCreateInfo line_info = image_info;
    line_info.imageType = VK_IMAGE_TYPE_1D;
    line_info.extent = (VkExtent3D){64, 1, 1};
    line_info.arrayLayers = 1;
    VkImage line;
    CHECK(vkCreateImage(dev, &line_info, NULL, &line));
    VkMemoryRequirements line_req;
    vkGetImageMemoryRequirements(dev, line, &line_req);
    VkDeviceMemory line_memory = allocate(line_req.size, line_req.memoryTypeBits, 0);
    CHECK(vkBindImageMemory(dev, line, line_memory, 0));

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
    // The words twice more in the buffer (layers 1 and 2's sources), after the dispatch.
    VkMemoryBarrier after_dispatch = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &after_dispatch, 0, NULL, 0, NULL);
    VkBufferCopy twice[2] = {{0, 4 * 64, 4 * 64}, {0, 2 * 4 * 64, 4 * 64}};
    vkCmdCopyBuffer(command, buffer, buffer, 2, twice);
    VkImageMemoryBarrier to_destination = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = 0,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 3}};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_destination);
    VkClearColorValue clear = {.uint32 = {77, 0, 0, 0}};
    VkImageSubresourceRange layer0 = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(command, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &layer0);
    VkMemoryBarrier copies = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &copies, 0, NULL, 0, NULL);
    VkBufferImageCopy in = {.bufferOffset = 4 * 64, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, VK_REMAINING_ARRAY_LAYERS},
        .imageExtent = {8, 8, 1}};
    vkCmdCopyBufferToImage(command, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &in);
    VkImageMemoryBarrier to_source = to_destination;
    to_source.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; to_source.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    to_source.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; to_source.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_source);
    // Out again: layer 0 and (remaining from 1) layers 1-2 into the buffer's three blocks, in reverse.
    VkBufferImageCopy out[2] = {
        {.bufferOffset = 0, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {8, 8, 1}},
        {.bufferOffset = 4 * 64, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, VK_REMAINING_ARRAY_LAYERS}, .imageExtent = {8, 8, 1}}};
    VkMemoryBarrier before_out = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &before_out, 0, NULL, 0, NULL);
    vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 2, out);
    // Row 3 of layer 2 into texels 8-15 of the 1D image, cleared to 55, which then fills the
    // buffer's fourth block.
    VkImageMemoryBarrier line_destination = to_destination;
    line_destination.image = line;
    line_destination.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
        &line_destination);
    VkClearColorValue line_clear = {.uint32 = {55, 0, 0, 0}};
    vkCmdClearColorImage(command, line, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &line_clear, 1, &line_destination.subresourceRange);
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &copies, 0, NULL, 0, NULL);
    VkImageCopy row = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 1}, .srcOffset = {0, 3, 0},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffset = {8, 0, 0}, .extent = {8, 1, 1}};
    vkCmdCopyImage(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, line, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &row);
    VkImageMemoryBarrier line_source = to_source;
    line_source.image = line;
    line_source.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &line_source);
    VkBufferImageCopy line_out = {.bufferOffset = 3 * 4 * 64, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {64, 1, 1}};
    vkCmdCopyImageToBuffer(command, line, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &line_out);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    int failures = 0;
    for (uint32_t k = 0; k < 4 * 64; ++k) {
        const uint32_t block = k / 64, x = k % 64;
        // Layer 0's clear, layers 1 and 2 the dispatch's words, the fourth block the 1D image:
        // its clear but texels 8-15, row 3 of layer 2 (words 24-31).
        const uint32_t want = block == 0 ? 77u : block < 3 ? x * 5u + 1u : x >= 8 && x < 16 ? (24 + x - 8) * 5u + 1u : 55u;
        if (words[k] != want && failures++ < 16) fprintf(stderr, "word %u: %u, expected %u\n", k, words[k], want);
    }

    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyImage(dev, image, NULL);
    vkFreeMemory(dev, image_memory, NULL);
    vkDestroyImage(dev, line, NULL);
    vkFreeMemory(dev, line_memory, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyBuffer(dev, buffer, NULL);
    vkFreeMemory(dev, buffer_memory, NULL);
    vkDestroyImage(dev, linear, NULL);
    vkFreeMemory(dev, linear_memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (failures) { fprintf(stderr, "%d words wrong\n", failures); return 1; }
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    printf("maintenance5: inline module, flags2, usage2, remaining layers, a 2D-to-1D copy and the queries on %s\n", props.deviceName);
    return 0;
}
