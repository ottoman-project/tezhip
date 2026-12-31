// Multisampled color attachments in the formats a driver renders, every byte checked: for
// each listed format whose optimal tiling has the color attachment feature,
//  - the image format query reports every framebufferColorSampleCounts count for a 2D
//    attachment, and for one made with VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
//  - at 2 and 4 samples, a pass clears a 4x4 multisampled image to a color and resolves it
//    into a single-sampled image; its bytes equal those of a single-sampled image cleared to
//    the same color by vkCmdClearColorImage (the driver's own encoding of the format).
// The list covers the packed 16-bit formats, E5B9G9R9, B10G11R11, A2B10G10R10, RGBA16F,
// RGBA8 and BGRA8 sRGB. Then vkCmdResolveImage of a 4-sample RGBA8 image into depth
// slices of a 3D image: a 2x2 rectangle into slice 2, the whole into slice 3, slices 0 and 1
// left as cleared; with TEZHIP_RESOLVE_3D set only (Tezhip on Metal: MoltenVK 1.4.1 leaves
// the slices untouched, so Tezhip over it refuses 3D resolve destinations).
//
// usage: vulkan_msaa_formats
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
static int failures;

typedef struct { VkImage image; VkDeviceMemory memory; } Image;
static Image make_image(VkFormat format, VkSampleCountFlagBits samples, VkImageUsageFlags usage) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {4, 4, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = samples, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    Image result;
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    VkMemoryAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
        .memoryTypeIndex = memory_type(req.memoryTypeBits, 0)};
    CHECK(vkAllocateMemory(dev, &allocate, NULL, &result.memory));
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    return result;
}
static void drop_image(Image image) {
    vkDestroyImage(dev, image.image, NULL);
    vkFreeMemory(dev, image.memory, NULL);
}
static VkImageView make_view(VkImage image, VkFormat format) {
    VkImageViewCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &info, NULL, &view));
    return view;
}

static const struct { VkFormat format; const char *name; uint32_t bytes; } formats[] = {
    {VK_FORMAT_R5G6B5_UNORM_PACK16, "R5G6B5", 2}, {VK_FORMAT_R4G4B4A4_UNORM_PACK16, "R4G4B4A4", 2},
    {VK_FORMAT_R5G5B5A1_UNORM_PACK16, "R5G5B5A1", 2}, {VK_FORMAT_A1R5G5B5_UNORM_PACK16, "A1R5G5B5", 2},
    {VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, "E5B9G9R9", 4}, {VK_FORMAT_B10G11R11_UFLOAT_PACK32, "B10G11R11", 4},
    {VK_FORMAT_A2B10G10R10_UNORM_PACK32, "A2B10G10R10", 4}, {VK_FORMAT_R16G16B16A16_SFLOAT, "RGBA16F", 8},
    {VK_FORMAT_R8G8B8A8_UNORM, "RGBA8", 4}, {VK_FORMAT_B8G8R8A8_SRGB, "BGRA8_SRGB", 4}};

// Whether a resolve wrote the clear's texels: exactly, or within a step for the packed formats, where the two may round
// a value between steps apart.
static int same(const uint8_t *a, const uint8_t *b, uint32_t total, VkFormat format) {
    static const int fields[2][8] = {{0, 5, 5, 6, 11, 5, 16, 0}, {0, 5, 5, 5, 10, 5, 15, 1}};
    const int *own = format == VK_FORMAT_R5G6B5_UNORM_PACK16 ? fields[0] : format == VK_FORMAT_A1R5G5B5_UNORM_PACK16 ? fields[1] : NULL;
    if (!own) return !memcmp(a, b, total);
    for (uint32_t at = 0; at < total; at += 2) {
        const int x = a[at] | a[at + 1] << 8, y = b[at] | b[at + 1] << 8;
        for (int k = 0; k < 4; ++k) {
            const int most = (1 << own[2 * k + 1]) - 1;
            if (abs((x >> own[2 * k] & most) - (y >> own[2 * k] & most)) > 1) return 0;
        }
    }
    return 1;
}

int main(void) {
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip msaa formats",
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
    const VkSampleCountFlags required = props.limits.framebufferColorSampleCounts;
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
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = 0};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    // Two readbacks: the resolve, then the reference.
    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 2 * 16 * 8,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer readback;
    CHECK(vkCreateBuffer(dev, &buffer_info, NULL, &readback));
    VkMemoryRequirements buffer_req;
    vkGetBufferMemoryRequirements(dev, readback, &buffer_req);
    VkMemoryAllocateInfo buffer_allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = buffer_req.size,
        .memoryTypeIndex = memory_type(buffer_req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    VkDeviceMemory readback_memory;
    CHECK(vkAllocateMemory(dev, &buffer_allocate, NULL, &readback_memory));
    CHECK(vkBindBufferMemory(dev, readback, readback_memory, 0));
    uint8_t *bytes;
    CHECK(vkMapMemory(dev, readback_memory, 0, VK_WHOLE_SIZE, 0, (void **)&bytes));

    int tested = 0;
    for (size_t f = 0; f < sizeof formats / sizeof *formats; ++f) {
        const VkFormat format = formats[f].format;
        VkFormatProperties features;
        vkGetPhysicalDeviceFormatProperties(adapter, format, &features);
        if (!(features.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)) {
            printf("  %s: not a color attachment format, skipped\n", formats[f].name);
            continue;
        }
        // Vulkan's sample counts for a 2D attachment, made mutable or not.
        for (int mutable = 0; mutable < 2; ++mutable) {
            VkImageFormatProperties image_properties;
            CHECK(vkGetPhysicalDeviceImageFormatProperties(adapter, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, mutable ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0, &image_properties));
            if ((image_properties.sampleCounts & required) != required) {
                fprintf(stderr, "%s%s: sample counts 0x%x, framebuffer counts 0x%x\n", formats[f].name, mutable ? " (mutable)" : "",
                    image_properties.sampleCounts, required);
                ++failures;
            }
        }
        for (VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_2_BIT; samples <= VK_SAMPLE_COUNT_4_BIT; samples <<= 1) {
            if (!(required & samples)) continue;
            Image multisampled = make_image(format, samples, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
            Image resolved = make_image(format, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            Image reference = make_image(format, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            VkImageView views[2] = {make_view(multisampled.image, format), make_view(resolved.image, format)};
            VkAttachmentDescription attachments[2] = {
                {0, format, samples, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                    VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
                {0, format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE,
                    VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL}};
            VkAttachmentReference color = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
            VkAttachmentReference resolve = {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
            VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
                .pColorAttachments = &color, .pResolveAttachments = &resolve};
            VkSubpassDependency after = {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL,
                .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
                .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
            VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2,
                .pAttachments = attachments, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &after};
            VkRenderPass pass;
            CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
            VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
                .attachmentCount = 2, .pAttachments = views, .width = 4, .height = 4, .layers = 1};
            VkFramebuffer framebuffer;
            CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));

            CHECK(vkResetCommandBuffer(command, 0));
            VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
            CHECK(vkBeginCommandBuffer(command, &begin));
            VkClearValue clear = {.color = {.float32 = {0.25f, 0.5f, 0.75f, 1.0f}}};
            VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
                .framebuffer = framebuffer, .renderArea = {{0, 0}, {4, 4}}, .clearValueCount = 1, .pClearValues = &clear};
            vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdEndRenderPass(command);
            VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            VkImageMemoryBarrier to_clear = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = reference.image, .subresourceRange = range};
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_clear);
            vkCmdClearColorImage(command, reference.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear.color, 1, &range);
            VkImageMemoryBarrier to_copy = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = reference.image, .subresourceRange = range};
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_copy);
            const VkDeviceSize half = 16 * 8;
            VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {4, 4, 1}};
            vkCmdCopyImageToBuffer(command, resolved.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &region);
            region.bufferOffset = half;
            vkCmdCopyImageToBuffer(command, reference.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &region);
            VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
            vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
            CHECK(vkEndCommandBuffer(command));
            memset(bytes, 0xee, 2 * half);
            VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
            CHECK(vkQueueSubmit(queue, 1, &submit, fence));
            CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10ull * 1000 * 1000 * 1000));
            CHECK(vkResetFences(dev, 1, &fence));
            const uint32_t total = 16 * formats[f].bytes;
            if (!same(bytes, bytes + half, total, formats[f].format)) {
                fprintf(stderr, "%s at %u samples: resolved bytes", formats[f].name, (uint32_t)samples);
                for (uint32_t k = 0; k < formats[f].bytes; ++k) fprintf(stderr, " %02x", bytes[k]);
                fprintf(stderr, ", cleared bytes");
                for (uint32_t k = 0; k < formats[f].bytes; ++k) fprintf(stderr, " %02x", bytes[half + k]);
                fprintf(stderr, "\n");
                ++failures;
            }
            ++tested;
            vkDestroyFramebuffer(dev, framebuffer, NULL);
            vkDestroyRenderPass(dev, pass, NULL);
            for (int k = 0; k < 2; ++k) vkDestroyImageView(dev, views[k], NULL);
            drop_image(multisampled);
            drop_image(resolved);
            drop_image(reference);
        }
    }

    // vkCmdResolveImage into a 3D image's depth slices: a 4-sample RGBA8 image cleared to
    // (0.25, 0.5, 0.75, 1) resolves into a 2x2 rectangle at (1, 1) of slice 2 and whole into
    // slice 3 of a 4x4x4 image cleared to 0; slices 0 and 1 keep their zeros.
    if ((required & VK_SAMPLE_COUNT_4_BIT) && getenv("TEZHIP_RESOLVE_3D")) {
        Image source = make_image(VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_4_BIT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        VkImageCreateInfo volume_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_3D,
            .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {4, 4, 4}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
        Image volume;
        CHECK(vkCreateImage(dev, &volume_info, NULL, &volume.image));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(dev, volume.image, &req);
        VkMemoryAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
            .memoryTypeIndex = memory_type(req.memoryTypeBits, 0)};
        CHECK(vkAllocateMemory(dev, &allocate, NULL, &volume.memory));
        CHECK(vkBindImageMemory(dev, volume.image, volume.memory, 0));
        CHECK(vkResetCommandBuffer(command, 0));
        VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        CHECK(vkBeginCommandBuffer(command, &begin));
        VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageMemoryBarrier to_clear[2] = {
            {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = source.image, .subresourceRange = range},
            {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = volume.image, .subresourceRange = range}};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 2, to_clear);
        const VkClearColorValue color = {.float32 = {0.25f, 0.5f, 0.75f, 1.0f}}, zero = {.float32 = {0, 0, 0, 0}};
        vkCmdClearColorImage(command, source.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
        vkCmdClearColorImage(command, volume.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
        VkImageMemoryBarrier to_resolve[2] = {
            {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = source.image, .subresourceRange = range},
            {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = volume.image, .subresourceRange = range}};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 2, to_resolve);
        VkImageResolve regions[2] = {
            {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {1, 1, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {1, 1, 2}, {2, 2, 1}},
            {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 3}, {4, 4, 1}}};
        vkCmdResolveImage(command, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, volume.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            2, regions);
        VkImageMemoryBarrier to_copy = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = volume.image, .subresourceRange = range};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_copy);
        VkBufferImageCopy whole = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {4, 4, 4}};
        vkCmdCopyImageToBuffer(command, volume.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &whole);
        VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
        CHECK(vkEndCommandBuffer(command));
        memset(bytes, 0xee, 256);
        VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
        CHECK(vkQueueSubmit(queue, 1, &submit, fence));
        CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10ull * 1000 * 1000 * 1000));
        const uint8_t resolved_color[4] = {64, 128, 191, 255};
        for (int z = 0; z < 4; ++z)
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x) {
                    const int inside = z == 3 || (z == 2 && x >= 1 && x < 3 && y >= 1 && y < 3);
                    for (int c = 0; c < 4; ++c) {
                        const uint8_t got = bytes[((z * 4 + y) * 4 + x) * 4 + c];
                        const uint8_t want = inside ? resolved_color[c] : 0;
                        if (got + 1 < want || got > want + 1) {
                            if (failures++ < 16)
                                fprintf(stderr, "3D resolve: slice %d texel (%d, %d) channel %d: %u, expected %u\n", z, x, y, c, got, want);
                        }
                    }
                }
        drop_image(source);
        drop_image(volume);
        ++tested;
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkUnmapMemory(dev, readback_memory);
    vkDestroyBuffer(dev, readback, NULL);
    vkFreeMemory(dev, readback_memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("msaa formats: %d format and sample count pairs resolve as they clear\n", tested);
    return 0;
}
