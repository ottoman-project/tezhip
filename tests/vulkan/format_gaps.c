// Formats Vulkan requires and Tezhip added (tests/vulkan/format_gaps.comp), every byte checked:
//  - storage images of RG32 SFLOAT, SINT and UINT (declared without a format) and RGBA8 SNORM
//    (where the device's format properties report storage: Apple 8 GPUs on Metal), each texel
//    read and written back changed in one shader;
//  - an A8B8G8R8 SNORM storage texel buffer, written;
//  - B4G4R4A4: an uploaded image sampled (texelFetch) into a buffer and blitted into an RGBA8
//    image, and another cleared by vkCmdClearColorImage, then copied out.
//
// TEZHIP_NARROW_STORAGE=1 (a driver without the wider storage formats) runs the B4G4R4A4 part
// alone, sampling through FORMAT_GAPS_SAMPLE.comp.spv.
//
// format_gaps_nontemporal.comp.spv is the shader compiled for Vulkan 1.3 (SPIR-V 1.6), each image
// access given SPIR-V 1.6's Nontemporal image operand; TEZHIP_INSTANCE_MINOR=3 asks for the Vulkan
// 1.3 instance such a module needs.
//
// usage: vulkan_format_gaps FORMAT_GAPS.comp.spv FORMAT_GAPS_SAMPLE.comp.spv
#include <math.h>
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
typedef struct { VkImage image; VkDeviceMemory memory; VkImageView view; } Image;
// A linear image lives in host-visible, coherent memory.
static Image make_tiled_image(VkFormat format, uint32_t width, uint32_t height, VkImageUsageFlags usage, VkImageTiling tiling) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {width, height, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = tiling, .usage = usage};
    Image result;
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    result.memory = bind(req, tiling == VK_IMAGE_TILING_LINEAR ?
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT : 0);
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = result.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    CHECK(vkCreateImageView(dev, &view, NULL, &result.view));
    return result;
}
static Image make_image(VkFormat format, uint32_t width, uint32_t height, VkImageUsageFlags usage) {
    return make_tiled_image(format, width, height, usage, VK_IMAGE_TILING_OPTIMAL);
}
static void drop_image(Image image) {
    vkDestroyImageView(dev, image.view, NULL);
    vkDestroyImage(dev, image.image, NULL);
    vkFreeMemory(dev, image.memory, NULL);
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
static void image_barrier(VkCommandBuffer command, VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src_access,
                          VkAccessFlags dst_access, VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage) {
    VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = src_access,
        .dstAccessMask = dst_access, .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(command, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1, &barrier);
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
#define EXPECT(cond, ...) do { if (!(cond)) { if (failures++ < 16) { fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } } while (0)

static int8_t snorm8(float v) { v = v < -1 ? -1 : v > 1 ? 1 : v; return (int8_t)lrintf(v * 127.0f); }

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    const int wide = getenv("TEZHIP_NARROW_STORAGE") == NULL;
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
    const char *instance_minor = getenv("TEZHIP_INSTANCE_MINOR");
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip format gaps",
        .apiVersion = instance_minor ? VK_MAKE_API_VERSION(0, 1, (uint32_t)atoi(instance_minor), 0) : VK_API_VERSION_1_0};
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
    // Every format here, with the features this test uses.
    const VkFormat storage_formats[4] = {VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32_SINT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R8G8B8A8_SNORM};
    for (int k = 0; k < 4 && wide; ++k) {
        VkFormatProperties p;
        vkGetPhysicalDeviceFormatProperties(adapter, storage_formats[k], &p);
        if (!(p.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) { fprintf(stderr, "format %d: no storage\n", storage_formats[k]); return 1; }
    }
    VkFormatProperties texel, swapped;
    vkGetPhysicalDeviceFormatProperties(adapter, VK_FORMAT_A8B8G8R8_SNORM_PACK32, &texel);
    vkGetPhysicalDeviceFormatProperties(adapter, VK_FORMAT_B4G4R4A4_UNORM_PACK16, &swapped);
    const VkFormatFeatureFlags swapped_needs = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT |
        VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if ((wide && !(texel.bufferFeatures & VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT)) || (swapped.optimalTilingFeatures & swapped_needs) != swapped_needs) {
        fprintf(stderr, "A8B8G8R8 SNORM or B4G4R4A4 features missing\n");
        return 1;
    }
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    if (wide && (!supported.shaderStorageImageReadWithoutFormat || !supported.shaderStorageImageWriteWithoutFormat)) {
        fprintf(stderr, "no storage image access without format\n");
        return 1;
    }
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *subset = "VK_KHR_portability_subset";
    int needs_subset = has_extension(device_extensions, device_count, subset);
    free(device_extensions);
    VkPhysicalDeviceFeatures features = {.shaderStorageImageReadWithoutFormat = wide, .shaderStorageImageWriteWithoutFormat = wide};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    const VkImageUsageFlags storage_usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    Image images[4] = {0};
    for (int k = 0; k < 4 && wide; ++k) images[k] = make_image(storage_formats[k], 4, 1, storage_usage);
    const VkImageUsageFlags swapped_usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    Image source = make_image(VK_FORMAT_B4G4R4A4_UNORM_PACK16, 4, 1, swapped_usage);
    Image cleared = make_image(VK_FORMAT_B4G4R4A4_UNORM_PACK16, 4, 1, swapped_usage);
    Image blitted = make_image(VK_FORMAT_R8G8B8A8_UNORM, 4, 1, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_SAMPLED_BIT);
    // Uploads: RG32 float, int and uint texels (8 bytes each), RGBA8 SNORM texels, B4G4R4A4 texels.
    enum { rg_at = 0, snorm_at = 96, swapped_at = 112, upload_bytes = 128 };
    Buffer upload = make_buffer(upload_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    float *f = (float *)(upload.mapped + rg_at);
    int32_t *si = (int32_t *)(upload.mapped + rg_at + 32);
    uint32_t *ui = (uint32_t *)(upload.mapped + rg_at + 64);
    int8_t *sn = (int8_t *)(upload.mapped + snorm_at);
    uint16_t *bgra4 = (uint16_t *)(upload.mapped + swapped_at);
    for (int i = 0; i < 4; ++i) {
        f[2 * i] = 0.25f * (float)i - 1.0f; f[2 * i + 1] = 3.5f + (float)i;
        si[2 * i] = -5 * i + 2; si[2 * i + 1] = 1000 * i - 7;
        ui[2 * i] = 7u * (uint32_t)i + 1u; ui[2 * i + 1] = 0x10000u + (uint32_t)i;
        for (int c = 0; c < 4; ++c) sn[4 * i + c] = (int8_t)(37 * i - 20 * c + 11);
        // B in bits 15:12, G 11:8, R 7:4, A 3:0.
        bgra4[i] = (uint16_t)(((i + 1) << 12) | ((i + 5) << 8) | ((i + 9) << 4) | (15 - i));
    }
    enum { out_rg = 0, out_snorm = 96, out_cleared = 112, out_blitted = 120, out_bytes = 160 };
    Buffer readback = make_buffer(out_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Buffer texels = make_buffer(16, VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT);
    Buffer sampled = make_buffer(64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkBufferViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, .buffer = texels.buffer,
        .format = VK_FORMAT_A8B8G8R8_SNORM_PACK32, .range = VK_WHOLE_SIZE};
    VkBufferView texel_view = VK_NULL_HANDLE;
    if (wide) CHECK(vkCreateBufferView(dev, &view_info, NULL, &texel_view));
    VkSamplerCreateInfo sampler_info = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST};
    VkSampler sampler;
    CHECK(vkCreateSampler(dev, &sampler_info, NULL, &sampler));

    VkDescriptorSetLayoutBinding bindings[8];
    for (uint32_t b = 0; b < 8; ++b)
        bindings[b] = (VkDescriptorSetLayoutBinding){b, b < 4 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : b == 4 ? VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER
            : b == 5 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : b == 6 ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 8,
        .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &layout_info, NULL, &set_layout));
    VkDescriptorPoolSize sizes[5] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4}, {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1}, {VK_DESCRIPTOR_TYPE_SAMPLER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 5,
        .pPoolSizes = sizes};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSetAllocateInfo set_alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &set_alloc, &set));
    VkDescriptorImageInfo storage_infos[4];
    for (int k = 0; k < 4; ++k) storage_infos[k] = (VkDescriptorImageInfo){VK_NULL_HANDLE, images[k].view, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo source_info = {VK_NULL_HANDLE, source.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo sampler_write = {sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    VkDescriptorBufferInfo sampled_info = {sampled.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[5] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 4,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = storage_infos},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 4, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, .pTexelBufferView = &texel_view},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 5, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .pImageInfo = &source_info},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 6, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .pImageInfo = &sampler_write},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 7, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &sampled_info}};
    // Without the storage formats only the B4G4R4A4 read's bindings are written (the sampling
    // shader reads no others).
    if (wide) vkUpdateDescriptorSets(dev, 5, writes, 0, NULL);
    else vkUpdateDescriptorSets(dev, 3, writes + 2, 0, NULL);
    VkPipelineLayoutCreateInfo pipeline_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &pipeline_layout_info, NULL, &pipeline_layout));
    VkShaderModule kernel = shader(argv[wide ? 1 : 2]);
    VkComputePipelineCreateInfo compute_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = kernel, .pName = "main"}, .layout = pipeline_layout};
    VkPipeline compute;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &compute_info, NULL, &compute));

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    const VkPipelineStageFlags top = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, transfer = VK_PIPELINE_STAGE_TRANSFER_BIT,
        compute_stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    const VkImageLayout dst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, src = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    for (int k = 0; k < 4 && wide; ++k) {
        image_barrier(cmd, images[k].image, VK_IMAGE_LAYOUT_UNDEFINED, dst, 0, VK_ACCESS_TRANSFER_WRITE_BIT, top, transfer);
        VkBufferImageCopy up = {.bufferOffset = (VkDeviceSize)(k < 3 ? rg_at + 32 * k : snorm_at),
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {4, 1, 1}};
        vkCmdCopyBufferToImage(cmd, upload.buffer, images[k].image, dst, 1, &up);
        image_barrier(cmd, images[k].image, dst, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, transfer, compute_stage);
    }
    image_barrier(cmd, source.image, VK_IMAGE_LAYOUT_UNDEFINED, dst, 0, VK_ACCESS_TRANSFER_WRITE_BIT, top, transfer);
    VkBufferImageCopy up_swapped = {.bufferOffset = swapped_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {4, 1, 1}};
    vkCmdCopyBufferToImage(cmd, upload.buffer, source.image, dst, 1, &up_swapped);
    image_barrier(cmd, source.image, dst, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT, transfer, compute_stage | transfer);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compute);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &set, 0, NULL);
    vkCmdDispatch(cmd, 1, 1, 1);
    for (int k = 0; k < 4 && wide; ++k) {
        image_barrier(cmd, images[k].image, VK_IMAGE_LAYOUT_GENERAL, src, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
            compute_stage, transfer);
        VkBufferImageCopy out = {.bufferOffset = (VkDeviceSize)(k < 3 ? out_rg + 32 * k : out_snorm),
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {4, 1, 1}};
        vkCmdCopyImageToBuffer(cmd, images[k].image, src, readback.buffer, 1, &out);
    }
    // B4G4R4A4: a clear (red 1, green 0, blue 0.4, alpha 1 → nibbles 15, 0, 6, 15), and a blit into RGBA8.
    image_barrier(cmd, cleared.image, VK_IMAGE_LAYOUT_UNDEFINED, dst, 0, VK_ACCESS_TRANSFER_WRITE_BIT, top, transfer);
    VkClearColorValue color = {.float32 = {1.0f, 0.0f, 0.4f, 1.0f}};
    VkImageSubresourceRange whole = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cmd, cleared.image, dst, &color, 1, &whole);
    image_barrier(cmd, cleared.image, dst, src, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, transfer, transfer);
    VkBufferImageCopy out_clear = {.bufferOffset = out_cleared, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {4, 1, 1}};
    vkCmdCopyImageToBuffer(cmd, cleared.image, src, readback.buffer, 1, &out_clear);
    image_barrier(cmd, blitted.image, VK_IMAGE_LAYOUT_UNDEFINED, dst, 0, VK_ACCESS_TRANSFER_WRITE_BIT, top, transfer);
    VkImageBlit blit = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{0, 0, 0}, {4, 1, 1}},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{0, 0, 0}, {4, 1, 1}}};
    image_barrier(cmd, source.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, src, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT,
        compute_stage, transfer);
    vkCmdBlitImage(cmd, source.image, src, blitted.image, dst, 1, &blit, VK_FILTER_NEAREST);
    image_barrier(cmd, blitted.image, dst, src, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, transfer, transfer);
    VkBufferImageCopy out_blit = {.bufferOffset = out_blitted, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {4, 1, 1}};
    vkCmdCopyImageToBuffer(cmd, blitted.image, src, readback.buffer, 1, &out_blit);
    memory_barrier(cmd, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, transfer | compute_stage,
        VK_PIPELINE_STAGE_HOST_BIT);
    CHECK(vkEndCommandBuffer(cmd));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    const float *rf = (const float *)(readback.mapped + out_rg);
    const int32_t *ri = (const int32_t *)(readback.mapped + out_rg + 32);
    const uint32_t *ru = (const uint32_t *)(readback.mapped + out_rg + 64);
    const int8_t *rs = (const int8_t *)(readback.mapped + out_snorm);
    for (int i = 0; i < 8 && wide; ++i) {
        EXPECT(rf[i] == f[i] * 2.0f + 1.0f, "rg32f %d: %g, expected %g", i, rf[i], f[i] * 2.0f + 1.0f);
        EXPECT(ri[i] == si[i] * -3 + 1, "rg32i %d: %d, expected %d", i, ri[i], si[i] * -3 + 1);
        EXPECT(ru[i] == ui[i] * 3u + 1u, "rg32ui %d: %u, expected %u", i, ru[i], ui[i] * 3u + 1u);
    }
    for (int i = 0; i < 16 && wide; ++i) {
        // -v of an SNORM byte: -127 stays -127's negation 127, and v's negation otherwise (-128 reads -1).
        const int v = sn[i] == -128 ? -127 : sn[i];
        EXPECT(rs[i] == -v, "rgba8 snorm %d: %d, expected %d", i, rs[i], -v);
    }
    const int8_t *tb = (const int8_t *)texels.mapped;
    for (int i = 0; i < 4 && wide; ++i) {
        const float scale = (float)(i + 1) / 4.0f, want[4] = {-1.0f * scale, 0.5f * scale, 1.0f * scale, -0.5f * scale};
        for (int c = 0; c < 4; ++c) EXPECT(abs(tb[4 * i + c] - snorm8(want[c])) <= 1, "texel %d channel %d: %d, expected %d", i, c,
            tb[4 * i + c], snorm8(want[c]));
    }
    const float *sm = (const float *)sampled.mapped;
    const uint8_t *bl = readback.mapped + out_blitted;
    for (int i = 0; i < 4; ++i) {
        // Red, green, blue, alpha nibbles: 9 + i, 5 + i, 1 + i, 15 - i.
        const int nibbles[4] = {9 + i, 5 + i, 1 + i, 15 - i};
        for (int c = 0; c < 4; ++c) {
            EXPECT(fabsf(sm[4 * i + c] - (float)nibbles[c] / 15.0f) < 1e-3f, "sampled %d channel %d: %g, expected %g", i, c,
                sm[4 * i + c], (float)nibbles[c] / 15.0f);
            EXPECT(bl[4 * i + c] == nibbles[c] * 17, "blitted %d channel %d: %u, expected %u", i, c, bl[4 * i + c], nibbles[c] * 17);
        }
        const uint16_t clear_bits = ((const uint16_t *)(readback.mapped + out_cleared))[i];
        EXPECT(clear_bits == ((6 << 12) | (0 << 8) | (15 << 4) | 15), "cleared %d: %04x, expected %04x", i, clear_bits,
            (6 << 12) | (15 << 4) | 15);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, compute, NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyShaderModule(dev, kernel, NULL);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroySampler(dev, sampler, NULL);
    if (wide) vkDestroyBufferView(dev, texel_view, NULL);
    for (int k = 0; k < 4 && wide; ++k) drop_image(images[k]);
    drop_image(source); drop_image(cleared); drop_image(blitted);
    Buffer buffers[4] = {upload, readback, texels, sampled};
    for (int k = 0; k < 4; ++k) { vkDestroyBuffer(dev, buffers[k].buffer, NULL); vkFreeMemory(dev, buffers[k].memory, NULL); }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("format gaps: %sB4G4R4A4 sampled, cleared and blitted\n", wide ? "storage RG32 and RGBA8 SNORM, A8B8G8R8 SNORM texels, " : "");
    return 0;
}
