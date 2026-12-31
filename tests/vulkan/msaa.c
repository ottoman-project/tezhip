// Multisampled rendering on a Vulkan driver, at 4 and then 2 samples, every result checked:
//  - a pass of a multisampled color attachment, a multisampled depth attachment and a
//    single-sampled resolve attachment (listed resolve first, to check indexing), with
//    pipelines made for the same pass without its resolve attachment (compatible, as
//    Vulkan ignores resolve attachments in passes of one subpass), draws a
//    red triangle over the top-left half, then a green one behind it over the right, then,
//    with alpha to coverage and alpha to one, a blue band of alpha 0.5 over the top rows,
//    and with sample shading of every sample a band over the bottom rows, white where an
//    invocation's coverage input holds one sample;
//  - a second pass reads every sample of the multisampled color image through a
//    sampler2DMS and writes them out packed;
//  - vkCmdCopyImage copies it into another multisampled image, which vkCmdResolveImage
//    resolves whole into a third; and vkCmdResolveImage resolves a 10x12 rectangle of it
//    at (10, 12), across red's edge, into level 1, layer 1 of a cleared two-level, two-layer image at (3, 2). On
//    any driver but Tezhip's Metal target the image has one level, and level 0 takes the
//    rectangle: MoltenVK 1.4.1 aborts resolving part of an image into one of several levels
//    (Metal refuses the multisampled texture of that many levels it makes), which also
//    reaches Tezhip's host Vulkan target over it.
// Each sample must be one of the colors drawn, exactly the expected one wherever a texel
// lies wholly inside or outside each triangle (red over green proves the per-sample depth
// test), triangle edges must hold texels of mixed samples, alpha to coverage must cover
// about half the band's samples, every sample of the bottom band must be white, and the
// resolved texels must be the samples' average, as must the resolved rectangle, with the
// rest of its level and layer keeping its clear.
//
// usage: vulkan_msaa MSAA.vert.spv MSAA.frag.spv FULLSCREEN.vert.spv MSAA_READ.frag.spv MSAA_SHADING.frag.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 32, band_rows = 4, shaded_from = 28 };
// Colors packed as the read shader packs them: R in the low byte, A in the high one.
enum { clear_word = 0xff000000u, red_word = 0xff0000ffu, green_word = 0xff00ff00u, white_word = 0xffffffffu };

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
static Image make_layered(VkFormat format, VkSampleCountFlagBits samples, VkImageUsageFlags usage, VkImageAspectFlags aspect,
                          uint32_t levels, uint32_t layers) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {side, side, 1}, .mipLevels = levels, .arrayLayers = layers, .samples = samples,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    Image result;
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    result.memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    // A view of the first level and layer, for images whose usage takes views.
    result.view = VK_NULL_HANDLE;
    if (usage & ~(VkImageUsageFlags)(VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = result.image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {aspect, 0, 1, 0, 1}};
        CHECK(vkCreateImageView(dev, &view, NULL, &result.view));
    }
    return result;
}
static Image make_image(VkFormat format, VkSampleCountFlagBits samples, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    return make_layered(format, samples, usage, aspect, 1, 1);
}
static void image_barrier(VkCommandBuffer command, VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src_access,
                          VkAccessFlags dst_access, VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage) {
    VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = src_access,
        .dstAccessMask = dst_access, .oldLayout = from, .newLayout = to, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
    vkCmdPipelineBarrier(command, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1, &barrier);
}
static void drop_image(Image image) {
    vkDestroyImageView(dev, image.view, NULL);
    vkDestroyImage(dev, image.image, NULL);
    vkFreeMemory(dev, image.memory, NULL);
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

// The triangle push constants: color, three corners in clip space, depth.
typedef struct { float color[4]; float corners[6]; float depth; } Triangle;

static int failures;
static void fail(const char *what, int samples, int x, int y, uint32_t got, uint32_t want) {
    if (failures++ < 12)
        fprintf(stderr, "%d samples: %s at (%d, %d): 0x%08x, expected 0x%08x\n", samples, what, x, y, got, want);
}

int main(int argc, char **argv) {
    if (argc != 6) return 2;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip msaa",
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
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(adapter, &props);
    const VkSampleCountFlags needed = VK_SAMPLE_COUNT_2_BIT | VK_SAMPLE_COUNT_4_BIT;
    if ((props.limits.framebufferColorSampleCounts & needed) != needed ||
        (props.limits.framebufferDepthSampleCounts & needed) != needed ||
        (props.limits.sampledImageColorSampleCounts & needed) != needed) {
        fprintf(stderr, "needs 2 and 4 samples\n");
        return 1;
    }
    VkImageFormatProperties format_props;
    CHECK(vkGetPhysicalDeviceImageFormatProperties(adapter, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, 0, &format_props));
    if ((format_props.sampleCounts & needed) != needed) { fprintf(stderr, "RGBA8 images need 2 and 4 samples\n"); return 1; }
    // Only Tezhip's Metal target resolves into an image of several levels (see above).
    const int deep = strstr(props.deviceName, "Tezhip Metal") != NULL;
    const uint32_t part_levels = deep ? 2 : 1, part_level = deep ? 1 : 0;
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    const int alpha_to_one = supported.alphaToOne;
    if (!supported.sampleRateShading) { fprintf(stderr, "needs sample rate shading\n"); return 1; }
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *subset = "VK_KHR_portability_subset";
    int needs_subset = has_extension(device_extensions, device_count, subset);
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures features = {.alphaToOne = alpha_to_one ? VK_TRUE : VK_FALSE, .sampleRateShading = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    VkShaderModule triangle_vertex = shader(argv[1]), triangle_fragment = shader(argv[2]), shading_fragment = shader(argv[5]);
    VkPushConstantRange triangle_push = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Triangle)};
    VkPipelineLayoutCreateInfo triangle_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &triangle_push};
    VkPipelineLayout triangle_layout;
    CHECK(vkCreatePipelineLayout(dev, &triangle_layout_info, NULL, &triangle_layout));
    VkDescriptorSetLayoutBinding read_binding = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
        .pBindings = &read_binding};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_info, NULL, &set_layout));
    VkPushConstantRange read_push = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4};
    VkPipelineLayoutCreateInfo read_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &read_push};
    VkPipelineLayout read_layout;
    CHECK(vkCreatePipelineLayout(dev, &read_layout_info, NULL, &read_layout));
    VkSamplerCreateInfo sampler_info = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkSampler sampler;
    CHECK(vkCreateSampler(dev, &sampler_info, NULL, &sampler));
    VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2,
        .poolSizeCount = 1, .pPoolSizes = &pool_size};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));

    // Readbacks: the resolved image (RGBA8) and the read pass's packed samples (RGBA32_UINT).
    // Then the whole image vkCmdResolveImage resolved, and level 1, layer 1 of the image it
    // resolved a rectangle into.
    enum { resolved_at = 0, samples_at = side * side * 4, full_at = samples_at + side * side * 16, part_at = full_at + side * side * 4,
           total = part_at + (side / 2) * (side / 2) * 4 };
    enum { part_x = 3, part_y = 2, part_from_x = 10, part_from_y = 12, part_width = 10, part_height = 12 };
    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = total,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer buffer;
    CHECK(vkCreateBuffer(dev, &buffer_info, NULL, &buffer));
    VkMemoryRequirements buffer_req;
    vkGetBufferMemoryRequirements(dev, buffer, &buffer_req);
    VkDeviceMemory buffer_memory = bind(buffer_req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, buffer, buffer_memory, 0));
    uint8_t *mapped;
    CHECK(vkMapMemory(dev, buffer_memory, 0, VK_WHOLE_SIZE, 0, (void **)&mapped));

    const VkSampleCountFlagBits counts[2] = {VK_SAMPLE_COUNT_4_BIT, VK_SAMPLE_COUNT_2_BIT};
    VkShaderModule fullscreen = shader(argv[3]), read_fragment = shader(argv[4]);
    for (int round = 0; round < 2; ++round) {
        const VkSampleCountFlagBits samples = counts[round];
        Image color = make_image(VK_FORMAT_R8G8B8A8_UNORM, samples,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        const VkImageUsageFlags transfers = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        Image full = make_image(VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, transfers, VK_IMAGE_ASPECT_COLOR_BIT);
        Image copied = make_image(VK_FORMAT_R8G8B8A8_UNORM, samples, transfers, VK_IMAGE_ASPECT_COLOR_BIT);
        Image part = make_layered(VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, transfers, VK_IMAGE_ASPECT_COLOR_BIT, part_levels, 2);
        Image depth = make_image(VK_FORMAT_D32_SFLOAT, samples,
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
        Image resolved = make_image(VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        Image packed = make_image(VK_FORMAT_R32G32B32A32_UINT, VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);

        // The multisampled pass: resolve image, color, depth.
        VkAttachmentDescription attachments[3] = {
            {0, VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE,
             VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
             VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
            {0, VK_FORMAT_R8G8B8A8_UNORM, samples, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
             VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
             VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {0, VK_FORMAT_D32_SFLOAT, samples, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE,
             VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
             VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
        VkAttachmentReference color_ref = {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference resolve_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference depth_ref = {2, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
            .pColorAttachments = &color_ref, .pResolveAttachments = &resolve_ref, .pDepthStencilAttachment = &depth_ref};
        VkSubpassDependency after = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT, 0};
        VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 3,
            .pAttachments = attachments, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &after};
        VkRenderPass pass, unresolved;
        CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
        subpass.pResolveAttachments = NULL;
        CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &unresolved));
        VkImageView views[3] = {resolved.view, color.view, depth.view};
        VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
            .attachmentCount = 3, .pAttachments = views, .width = side, .height = side, .layers = 1};
        VkFramebuffer framebuffer;
        CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));

        // The read pass: one RGBA32_UINT attachment.
        VkAttachmentDescription packed_attachment = {0, VK_FORMAT_R32G32B32A32_UINT, VK_SAMPLE_COUNT_1_BIT,
            VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
        VkAttachmentReference packed_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription read_subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
            .pColorAttachments = &packed_ref};
        VkSubpassDependency read_after = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0};
        VkRenderPassCreateInfo read_pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
            .pAttachments = &packed_attachment, .subpassCount = 1, .pSubpasses = &read_subpass, .dependencyCount = 1,
            .pDependencies = &read_after};
        VkRenderPass read_pass;
        CHECK(vkCreateRenderPass(dev, &read_pass_info, NULL, &read_pass));
        VkFramebufferCreateInfo read_framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = read_pass, .attachmentCount = 1, .pAttachments = &packed.view, .width = side, .height = side, .layers = 1};
        VkFramebuffer read_framebuffer;
        CHECK(vkCreateFramebuffer(dev, &read_framebuffer_info, NULL, &read_framebuffer));

        // Pipelines: triangles with a depth test, the band with alpha to coverage (and alpha
        // to one when offered), and the read pass's.
        VkPipelineShaderStageCreateInfo triangle_stages[2] = {
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
             .module = triangle_vertex, .pName = "main"},
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
             .module = triangle_fragment, .pName = "main"}};
        VkPipelineShaderStageCreateInfo read_stages[2] = {
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
             .module = fullscreen, .pName = "main"},
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
             .module = read_fragment, .pName = "main"}};
        VkPipelineVertexInputStateCreateInfo vertex_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        VkViewport viewport = {0, 0, side, side, 0, 1};
        VkRect2D whole = {{0, 0}, {side, side}};
        VkPipelineViewportStateCreateInfo viewport_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
            .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &whole};
        VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
        VkPipelineMultisampleStateCreateInfo multisample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = samples};
        VkPipelineDepthStencilStateCreateInfo depth_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS};
        VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
        VkPipelineColorBlendStateCreateInfo blend_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &blend};
        VkDynamicState dynamic[1] = {VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
            .dynamicStateCount = 1, .pDynamicStates = dynamic};
        VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
            .pStages = triangle_stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly,
            .pViewportState = &viewport_state, .pRasterizationState = &raster, .pMultisampleState = &multisample,
            .pDepthStencilState = &depth_state, .pColorBlendState = &blend_state, .pDynamicState = &dynamic_state,
            .layout = triangle_layout, .renderPass = unresolved};
        VkPipeline triangles, band, shaded;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &triangles));
        multisample.alphaToCoverageEnable = VK_TRUE;
        multisample.alphaToOneEnable = alpha_to_one ? VK_TRUE : VK_FALSE;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &band));
        VkPipelineMultisampleStateCreateInfo per_sample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = samples, .sampleShadingEnable = VK_TRUE, .minSampleShading = 1.0f};
        VkPipelineShaderStageCreateInfo shading_stages[2] = {triangle_stages[0], triangle_stages[1]};
        shading_stages[1].module = shading_fragment;
        VkGraphicsPipelineCreateInfo shading_info = pipeline_info;
        shading_info.pStages = shading_stages;
        shading_info.pMultisampleState = &per_sample;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &shading_info, NULL, &shaded));
        VkPipelineMultisampleStateCreateInfo single = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
        VkGraphicsPipelineCreateInfo read_info = pipeline_info;
        read_info.pStages = read_stages;
        read_info.pMultisampleState = &single;
        read_info.pDepthStencilState = NULL;
        read_info.pDynamicState = NULL;
        read_info.layout = read_layout;
        read_info.renderPass = read_pass;
        VkPipeline reader;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &read_info, NULL, &reader));

        VkDescriptorSetAllocateInfo set_alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
            .descriptorSetCount = 1, .pSetLayouts = &set_layout};
        VkDescriptorSet set;
        CHECK(vkAllocateDescriptorSets(dev, &set_alloc, &set));
        VkDescriptorImageInfo image_info = {sampler, color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &image_info};
        vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);

        VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        VkCommandBuffer command;
        CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
        VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        CHECK(vkBeginCommandBuffer(command, &begin));
        VkClearValue clears[3] = {{.color = {{0, 0, 0, 0}}}, {.color = {{0, 0, 0, 1}}}, {.depthStencil = {1, 0}}};
        VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
            .framebuffer = framebuffer, .renderArea = whole, .clearValueCount = 3, .pClearValues = clears};
        vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, triangles);
        vkCmdSetScissor(command, 0, 1, &whole);
        // Red over the top-left half at depth 0.5; green behind it, over the right.
        Triangle red = {{1, 0, 0, 1}, {-1, -1, 1, -1, -1, 1}, 0.5f};
        Triangle green = {{0, 1, 0, 1}, {0, -1, 1, -1, 1, 1}, 0.75f};
        vkCmdPushConstants(command, triangle_layout, triangle_push.stageFlags, 0, sizeof red, &red);
        vkCmdDraw(command, 3, 1, 0, 0);
        vkCmdPushConstants(command, triangle_layout, triangle_push.stageFlags, 0, sizeof green, &green);
        vkCmdDraw(command, 3, 1, 0, 0);
        // Blue at alpha 0.5 in front of everything, over the band's rows only.
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, band);
        VkRect2D band_rect = {{0, 0}, {side, band_rows}};
        vkCmdSetScissor(command, 0, 1, &band_rect);
        Triangle blue = {{0, 0, 1, 0.5f}, {-1, -1, 3, -1, -1, 3}, 0.1f};
        vkCmdPushConstants(command, triangle_layout, triangle_push.stageFlags, 0, sizeof blue, &blue);
        vkCmdDraw(command, 3, 1, 0, 0);
        // Each sample shaded alone over the bottom rows.
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, shaded);
        VkRect2D shaded_rect = {{0, shaded_from}, {side, side - shaded_from}};
        vkCmdSetScissor(command, 0, 1, &shaded_rect);
        Triangle cover = {{0, 0, 0, 1}, {-1, -1, 3, -1, -1, 3}, 0.05f};
        vkCmdPushConstants(command, triangle_layout, triangle_push.stageFlags, 0, sizeof cover, &cover);
        vkCmdDraw(command, 3, 1, 0, 0);
        vkCmdEndRenderPass(command);
        // The pass's external dependency already orders its writes before the read pass;
        // MoltenVK 1.4.1 alone needs this barrier too (without it, about 1 run in 10 reads
        // every sample as the channel-wise maximum of the texel's samples). Tezhip over the
        // same MoltenVK passed 30 of 30 runs without it.
        VkMemoryBarrier drawn = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &drawn,
            0, NULL, 0, NULL);

        VkClearValue packed_clear = {.color = {.uint32 = {7, 7, 7, 7}}};
        VkRenderPassBeginInfo read_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = read_pass,
            .framebuffer = read_framebuffer, .renderArea = whole, .clearValueCount = 1, .pClearValues = &packed_clear};
        vkCmdBeginRenderPass(command, &read_begin, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, reader);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, read_layout, 0, 1, &set, 0, NULL);
        int32_t sample_count = (int32_t)samples;
        vkCmdPushConstants(command, read_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4, &sample_count);
        vkCmdDraw(command, 3, 1, 0, 0);
        vkCmdEndRenderPass(command);

        VkBufferImageCopy resolved_copy = {.bufferOffset = resolved_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageExtent = {side, side, 1}};
        vkCmdCopyImageToBuffer(command, resolved.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &resolved_copy);
        VkBufferImageCopy packed_copy = resolved_copy;
        packed_copy.bufferOffset = samples_at;
        vkCmdCopyImageToBuffer(command, packed.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &packed_copy);

        // Resolves: the whole image, then a rectangle into a level and layer of a cleared image.
        image_barrier(command, color.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        image_barrier(command, full.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        image_barrier(command, copied.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkImageCopy every_sample = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0},
            {side, side, 1}};
        vkCmdCopyImage(command, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, copied.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1, &every_sample);
        image_barrier(command, copied.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        image_barrier(command, part.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        const VkClearColorValue gray = {.float32 = {0.25f, 0.5f, 0.75f, 1.0f}};
        const VkImageSubresourceRange everything = {VK_IMAGE_ASPECT_COLOR_BIT, 0, part_levels, 0, 2};
        vkCmdClearColorImage(command, part.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &gray, 1, &everything);
        VkMemoryBarrier cleared = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &cleared, 0, NULL, 0, NULL);
        VkImageResolve entire = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0},
            {side, side, 1}};
        vkCmdResolveImage(command, copied.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, full.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1, &entire);
        VkImageResolve rectangle = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {part_from_x, part_from_y, 0},
            {VK_IMAGE_ASPECT_COLOR_BIT, part_level, 1, 1}, {part_x, part_y, 0}, {part_width, part_height, 1}};
        vkCmdResolveImage(command, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, part.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1, &rectangle);
        image_barrier(command, full.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        image_barrier(command, part.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy full_copy = resolved_copy;
        full_copy.bufferOffset = full_at;
        vkCmdCopyImageToBuffer(command, full.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &full_copy);
        VkBufferImageCopy part_copy = {.bufferOffset = part_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, part_level, 1, 1},
            .imageExtent = {side / 2, side / 2, 1}};
        vkCmdCopyImageToBuffer(command, part.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &part_copy);
        VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
        CHECK(vkEndCommandBuffer(command));
        VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence fence;
        CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
        VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
        CHECK(vkQueueSubmit(queue, 1, &submit, fence));
        CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

        // Every sample is a color drawn: blue's alpha is one with alpha to one, else 0.5.
        const uint32_t blue_word = alpha_to_one ? 0xffff0000u : 0x80ff0000u;
        const uint32_t *packed_words = (const uint32_t *)(mapped + samples_at);
        const uint8_t *resolved_bytes = mapped + resolved_at;
        int mixed = 0, band_samples = 0, band_blue = 0;
        for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
            const uint32_t *texel = packed_words + 4 * (y * side + x);
            for (int s = (int)samples; s < 4; ++s)
                if (texel[s] != 0) fail("sample past the count", (int)samples, x, y, texel[s], 0);
            // The triangles' coverage of the texel's square: red's edge is x + y = 32,
            // green's 2x - y = 32 (green lies right of it).
            const int in_red = x + y <= 30, out_red = x + y >= 32;
            const int in_green = 2 * x - y >= 33, out_green = 2 * x - y <= 30;
            const uint32_t under = y >= shaded_from ? white_word : in_red ? red_word : out_red && in_green ? green_word :
                out_red && out_green ? clear_word : 0;
            int differs = 0;
            float sums[4] = {0, 0, 0, 0};
            for (int s = 0; s < (int)samples; ++s) {
                const uint32_t word = texel[s];
                if (word != clear_word && word != red_word && word != green_word && word != blue_word && word != white_word)
                    fail("sample of no drawn color", (int)samples, x, y, word, under);
                if (y < band_rows) {
                    band_samples += 1;
                    if (word == blue_word) band_blue += 1;
                    else if (under && word != under) fail("sample under the band", (int)samples, x, y, word, under);
                } else if (under && word != under) {
                    fail("sample", (int)samples, x, y, word, under);
                }
                if (word != texel[0]) differs = 1;
                for (int c = 0; c < 4; ++c) sums[c] += (float)((word >> (8 * c)) & 0xff);
            }
            if (y >= band_rows && y < shaded_from && differs) mixed += 1;
            // The resolved texel: the samples' average, within rounding.
            for (int c = 0; c < 4; ++c) {
                const float average = sums[c] / (float)samples;
                const float got = resolved_bytes[4 * (y * side + x) + c];
                if (got < average - 1.01f || got > average + 1.01f) {
                    uint32_t word = 0;
                    memcpy(&word, resolved_bytes + 4 * (y * side + x), 4);
                    fail("resolved texel", (int)samples, x, y, word, (uint32_t)(average + 0.5f) << (8 * c));
                    break;
                }
            }
        }
        // The resolved images: each texel the mean of its source texel's samples, within
        // rounding; outside the resolved rectangle, the clear (0.25, 0.5, 0.75, 1.0).
        for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
            const int in_part = x < side / 2 && y < side / 2;
            const int inside = x >= part_x && x < part_x + part_width && y >= part_y && y < part_y + part_height;
            for (int image = 0; image < 2; ++image) {
                if (image == 1 && !in_part) continue;
                const uint8_t *got = mapped + (image == 0 ? full_at + 4 * (y * side + x) : part_at + 4 * (y * (side / 2) + x));
                if (image == 1 && !inside) {
                    const uint8_t clear[4] = {64, 128, 191, 255};
                    for (int c = 0; c < 4; ++c)
                        if (got[c] < clear[c] - 1 || got[c] > clear[c] + 1) {
                            fail("texel outside the resolved rectangle", (int)samples, x, y, got[0] | got[1] << 8 | got[2] << 16 |
                                (uint32_t)got[3] << 24, 0xffbf8040u);
                            break;
                        }
                    continue;
                }
                const int sx = image == 0 ? x : x - part_x + part_from_x, sy = image == 0 ? y : y - part_y + part_from_y;
                const uint32_t *texel = packed_words + 4 * (sy * side + sx);
                for (int c = 0; c < 4; ++c) {
                    float sum = 0;
                    for (int s = 0; s < (int)samples; ++s) sum += (float)((texel[s] >> (8 * c)) & 0xff);
                    const float average = sum / (float)samples;
                    if (got[c] < average - 1.01f || got[c] > average + 1.01f) {
                        fail(image == 0 ? "whole resolve of the copy" : "rectangle resolve", (int)samples, x, y,
                            got[0] | got[1] << 8 | got[2] << 16 | (uint32_t)got[3] << 24, (uint32_t)(average + 0.5f) << (8 * c));
                        break;
                    }
                }
            }
        }
        // Red's diagonal edge alone crosses about 30 texels.
        if (mixed < 20) { fprintf(stderr, "%d samples: only %d texels of mixed samples\n", (int)samples, mixed); failures++; }
        if (band_blue * 4 < band_samples || band_blue * 4 > band_samples * 3) {
            fprintf(stderr, "%d samples: alpha 0.5 covered %d of %d samples\n", (int)samples, band_blue, band_samples);
            failures++;
        }
        printf("%d samples: %d texels of mixed samples, alpha 0.5 covered %d of %d samples\n", (int)samples, mixed, band_blue,
            band_samples);

        vkDestroyFence(dev, fence, NULL);
        vkFreeCommandBuffers(dev, command_pool, 1, &command);
        CHECK(vkResetDescriptorPool(dev, pool, 0));
        vkDestroyPipeline(dev, triangles, NULL);
        vkDestroyPipeline(dev, band, NULL);
        vkDestroyPipeline(dev, shaded, NULL);
        vkDestroyPipeline(dev, reader, NULL);
        vkDestroyFramebuffer(dev, framebuffer, NULL);
        vkDestroyFramebuffer(dev, read_framebuffer, NULL);
        vkDestroyRenderPass(dev, pass, NULL);
        vkDestroyRenderPass(dev, unresolved, NULL);
        vkDestroyRenderPass(dev, read_pass, NULL);
        drop_image(color);
        drop_image(depth);
        drop_image(resolved);
        drop_image(packed);
        drop_image(full);
        drop_image(copied);
        drop_image(part);
    }

    vkDestroyBuffer(dev, buffer, NULL);
    vkFreeMemory(dev, buffer_memory, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroySampler(dev, sampler, NULL);
    vkDestroyPipelineLayout(dev, triangle_layout, NULL);
    vkDestroyPipelineLayout(dev, read_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyShaderModule(dev, triangle_vertex, NULL);
    vkDestroyShaderModule(dev, triangle_fragment, NULL);
    vkDestroyShaderModule(dev, shading_fragment, NULL);
    vkDestroyShaderModule(dev, fullscreen, NULL);
    vkDestroyShaderModule(dev, read_fragment, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("msaa: every sample and resolved texel matches\n");
    return 0;
}
