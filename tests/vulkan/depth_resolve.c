// Depth and stencil resolves (VK_KHR_depth_stencil_resolve) in render passes from
// VK_KHR_create_renderpass2, every texel checked:
//  - the device reports depth resolves by sample zero, minimum and maximum, stencil by
//    sample zero, and independent modes (none among them);
//  - each case clears a 32x32 4-sample depth attachment to depth 1 and stencil 1, then draws
//    two rectangles at depth 0.5 that write stencil 5: rows 0-15 up to x = 16.25 and rows
//    16-31 up to x = 16.5. With Vulkan's standard 4-sample locations, column 16 of the upper
//    rows covers sample 2 alone (sample 0 keeps depth 1, stencil 1) and of the lower rows
//    samples 0 and 2 (sample 0 has depth 0.5, stencil 5); columns left of 16 are covered
//    whole, those right of it not at all;
//  - the pass resolves into a single-sampled image cleared beforehand to depth 0.75 and
//    stencil 9: the aspects it resolves must hold sample 0's, the minimum's or the
//    maximum's values, the others their cleared ones. Cases: D32S8 with depth and stencil by
//    sample zero; minimum depth alone, keeping the multisampled image's own samples
//    (store); maximum depth and stencil by sample zero; stencil alone; maximum depth into a
//    D32 resolve attachment (the depth alone, as Vulkan allows; with TEZHIP_DEPTH_ALONE only:
//    Tezhip on Metal refuses it, as Metal resolves into no other format); depth by sample zero
//    with the resolve attachment's stencil cleared to 3 by its own load op (the aspect it
//    does not resolve; with TEZHIP_RESOLVE_LOAD_OPS only: MoltenVK 1.4.1 leaves that aspect
//    as it was); depth and stencil by sample zero with their layouts named apart
//    (VK_KHR_separate_depth_stencil_layouts: stencil layouts chained to the attachments and
//    references, barriers of one aspect each); D32 by sample zero; D16 by maximum.
//
// usage: vulkan_depth_resolve quad.vert.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { size = 32 };

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties memory_properties;
static atomic_uint validation_errors;
static int failures;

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
static void *read_file(const char *path, size_t *length) {
    FILE *file = fopen(path, "rb");
    if (!file) { fprintf(stderr, "cannot open %s\n", path); exit(1); }
    fseek(file, 0, SEEK_END);
    *length = (size_t)ftell(file);
    fseek(file, 0, SEEK_SET);
    void *data = malloc(*length);
    if (fread(data, 1, *length, file) != *length) { fprintf(stderr, "cannot read %s\n", path); exit(1); }
    fclose(file);
    return data;
}

typedef struct { VkImage image; VkDeviceMemory memory; VkImageView view; } Image;
static Image make_image(VkFormat format, VkSampleCountFlagBits samples, VkImageUsageFlags usage, VkImageAspectFlags aspects) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {size, size, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = samples, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    Image result;
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    VkMemoryAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
        .memoryTypeIndex = memory_type(req.memoryTypeBits, 0)};
    CHECK(vkAllocateMemory(dev, &allocate, NULL, &result.memory));
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = result.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {aspects, 0, 1, 0, 1}};
    CHECK(vkCreateImageView(dev, &view_info, NULL, &result.view));
    return result;
}
static void drop_image(Image image) {
    vkDestroyImageView(dev, image.view, NULL);
    vkDestroyImage(dev, image.image, NULL);
    vkFreeMemory(dev, image.memory, NULL);
}

typedef struct {
    const char *name;
    VkFormat format;
    VkResolveModeFlagBits depth, stencil;
    int store;  // the multisampled attachment stores its samples as well
    int clear;  // the resolve attachment clears (depth 0.25, stencil 3) rather than loads
    VkFormat resolve_format;  // the resolve attachment's format, when not the depth attachment's
    int separate;  // depth and stencil in layouts of their own (VK_KHR_separate_depth_stencil_layouts)
} Case;

// The resolved depth at (x, y) for `mode`, from the samples the rectangles cover.
static float resolved_depth(VkResolveModeFlagBits mode, int x, int y) {
    if (x < 16) return 0.5f;
    if (x > 16) return 1.0f;
    // Column 16: the upper rows cover sample 2 alone, the lower rows samples 0 and 2.
    if (mode == VK_RESOLVE_MODE_MIN_BIT) return 0.5f;
    if (mode == VK_RESOLVE_MODE_MAX_BIT) return 1.0f;
    return y < 16 ? 1.0f : 0.5f;
}
static uint8_t resolved_stencil(int x, int y) {
    if (x < 16) return 5;
    if (x > 16) return 1;
    return y < 16 ? 1 : 5;
}

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: vulkan_depth_resolve quad.vert.spv\n"); return 2; }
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip depth resolve",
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

    // The extensions, and what the device reports of its resolves.
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *wanted[] = {"VK_KHR_depth_stencil_resolve", "VK_KHR_create_renderpass2", "VK_KHR_multiview", "VK_KHR_maintenance2",
        "VK_KHR_separate_depth_stencil_layouts"};
    const char *names[6];
    uint32_t name_count = 0;
    for (size_t k = 0; k < sizeof wanted / sizeof *wanted; ++k) {
        if (!has_extension(device_extensions, device_count, wanted[k])) {
            fprintf(stderr, "%s is not offered\n", wanted[k]);
            return 1;
        }
        names[name_count++] = wanted[k];
    }
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) names[name_count++] = "VK_KHR_portability_subset";
    free(device_extensions);
    PFN_vkGetPhysicalDeviceProperties2KHR properties2 =
        (PFN_vkGetPhysicalDeviceProperties2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2KHR");
    VkPhysicalDeviceDepthStencilResolveProperties resolve_properties = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES};
    VkPhysicalDeviceProperties2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &resolve_properties};
    properties2(adapter, &all);
    const VkResolveModeFlags depth_modes = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT | VK_RESOLVE_MODE_MIN_BIT | VK_RESOLVE_MODE_MAX_BIT;
    if ((resolve_properties.supportedDepthResolveModes & depth_modes) != depth_modes ||
        !(resolve_properties.supportedStencilResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT) ||
        !resolve_properties.independentResolveNone || !resolve_properties.independentResolve) {
        fprintf(stderr, "resolve properties: depth 0x%x, stencil 0x%x, independent none %u, independent %u\n",
            resolve_properties.supportedDepthResolveModes, resolve_properties.supportedStencilResolveModes,
            resolve_properties.independentResolveNone, resolve_properties.independentResolve);
        ++failures;
    }
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceSeparateDepthStencilLayoutsFeatures separate_layouts = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES, .separateDepthStencilLayouts = VK_TRUE};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &separate_layouts, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    PFN_vkCreateRenderPass2KHR create_pass2 = (PFN_vkCreateRenderPass2KHR)vkGetDeviceProcAddr(dev, "vkCreateRenderPass2KHR");
    if (!create_pass2) { fprintf(stderr, "no vkCreateRenderPass2KHR\n"); return 1; }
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
    // Readback: the depth aspect (4 bytes a texel at most), then the stencil aspect.
    const VkDeviceSize stencil_offset = 4 * size * size;
    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 5 * size * size,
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

    // A vertex-only pipeline layout: the rectangle and depth in push constants (quad.vert).
    size_t code_length;
    void *code = read_file(argv[1], &code_length);
    VkShaderModuleCreateInfo module_info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = code_length, .pCode = code};
    VkShaderModule vertex;
    CHECK(vkCreateShaderModule(dev, &module_info, NULL, &vertex));
    free(code);
    VkPushConstantRange push_range = {VK_SHADER_STAGE_VERTEX_BIT, 0, 36};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));

    static const Case cases[] = {
        {"D32S8 depth and stencil by sample zero", VK_FORMAT_D32_SFLOAT_S8_UINT, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT,
            VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, 0, 0, VK_FORMAT_UNDEFINED, 0},
        {"D32S8 minimum depth alone, samples stored", VK_FORMAT_D32_SFLOAT_S8_UINT, VK_RESOLVE_MODE_MIN_BIT, VK_RESOLVE_MODE_NONE, 1, 0, VK_FORMAT_UNDEFINED, 0},
        {"D32S8 maximum depth, stencil by sample zero", VK_FORMAT_D32_SFLOAT_S8_UINT, VK_RESOLVE_MODE_MAX_BIT,
            VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, 0, 0, VK_FORMAT_UNDEFINED, 0},
        {"D32S8 depth and stencil by sample zero, separate layouts", VK_FORMAT_D32_SFLOAT_S8_UINT, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT,
            VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, 0, 0, VK_FORMAT_UNDEFINED, 1},
        {"D32S8 stencil alone", VK_FORMAT_D32_SFLOAT_S8_UINT, VK_RESOLVE_MODE_NONE, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, 0, 0, VK_FORMAT_UNDEFINED, 0},
        {"D32S8 depth by sample zero, stencil cleared by its load op", VK_FORMAT_D32_SFLOAT_S8_UINT, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT,
            VK_RESOLVE_MODE_NONE, 0, 1, VK_FORMAT_UNDEFINED, 0},
        {"D32S8 maximum depth into D32", VK_FORMAT_D32_SFLOAT_S8_UINT, VK_RESOLVE_MODE_MAX_BIT, VK_RESOLVE_MODE_NONE, 0, 0,
            VK_FORMAT_D32_SFLOAT, 0},
        {"D32 by sample zero", VK_FORMAT_D32_SFLOAT, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, VK_RESOLVE_MODE_NONE, 0, 0, VK_FORMAT_UNDEFINED, 0},
        {"D16 by maximum", VK_FORMAT_D16_UNORM, VK_RESOLVE_MODE_MAX_BIT, VK_RESOLVE_MODE_NONE, 0, 0, VK_FORMAT_UNDEFINED, 0},
    };
    int tested = 0;
    for (size_t c = 0; c < sizeof cases / sizeof *cases; ++c) {
        const Case *test = &cases[c];
        if (test->clear && !getenv("TEZHIP_RESOLVE_LOAD_OPS")) continue;
        if (test->resolve_format && !getenv("TEZHIP_DEPTH_ALONE")) continue;
        const int stencil = test->format == VK_FORMAT_D32_SFLOAT_S8_UINT;
        const VkImageAspectFlags aspects = VK_IMAGE_ASPECT_DEPTH_BIT | (stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
        // The resolve attachment's format, and so its aspects.
        const VkFormat resolve_format = test->resolve_format ? test->resolve_format : test->format;
        const int resolve_stencil = resolve_format == VK_FORMAT_D32_SFLOAT_S8_UINT;
        const VkImageAspectFlags resolve_aspects = VK_IMAGE_ASPECT_DEPTH_BIT | (resolve_stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
        Image samples = make_image(test->format, VK_SAMPLE_COUNT_4_BIT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, aspects);
        Image resolved = make_image(resolve_format, VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            resolve_aspects);
        // Depth's layout, and with separate layouts stencil's beside it.
        const VkImageLayout depth_layout = test->separate ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        const VkImageLayout stencil_layout = VK_IMAGE_LAYOUT_STENCIL_ATTACHMENT_OPTIMAL;
        VkAttachmentDescriptionStencilLayout stencil_layouts[2] = {
            {.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_STENCIL_LAYOUT, .stencilInitialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                .stencilFinalLayout = stencil_layout},
            {.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_STENCIL_LAYOUT, .stencilInitialLayout = stencil_layout,
                .stencilFinalLayout = stencil_layout}};
        VkAttachmentReferenceStencilLayout stencil_reference = {.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_STENCIL_LAYOUT,
            .stencilLayout = stencil_layout};
        VkAttachmentDescription2 attachments[2] = {
            {.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, .format = test->format, .samples = VK_SAMPLE_COUNT_4_BIT,
                .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                .storeOp = test->store ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE,
                .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = depth_layout},
            {.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, .format = resolve_format, .samples = VK_SAMPLE_COUNT_1_BIT,
                .loadOp = test->clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                .stencilLoadOp = test->clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
                .stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE,
                .initialLayout = depth_layout, .finalLayout = depth_layout}};
        VkAttachmentReference2 depth_reference = {.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, .attachment = 0,
            .layout = depth_layout, .aspectMask = aspects};
        VkAttachmentReference2 resolve_reference = {.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, .attachment = 1,
            .layout = depth_layout, .aspectMask = resolve_aspects};
        if (test->separate) {
            attachments[0].pNext = &stencil_layouts[0];
            attachments[1].pNext = &stencil_layouts[1];
            depth_reference.pNext = &stencil_reference;
            resolve_reference.pNext = &stencil_reference;
        }
        VkSubpassDescriptionDepthStencilResolve depth_resolve = {.sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE,
            .depthResolveMode = test->depth, .stencilResolveMode = test->stencil, .pDepthStencilResolveAttachment = &resolve_reference};
        VkSubpassDescription2 subpass = {.sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2, .pNext = &depth_resolve,
            .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .pDepthStencilAttachment = &depth_reference};
        // The draws' depth and stencil writes before the resolve, and the resolve before the copy.
        VkSubpassDependency2 dependencies[2] = {
            {.sType = VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2, .srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0,
                .srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT},
            {.sType = VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2, .srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL,
                .srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
                .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT}};
        VkRenderPassCreateInfo2 pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2, .attachmentCount = 2,
            .pAttachments = attachments, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 2, .pDependencies = dependencies};
        VkRenderPass pass;
        CHECK(create_pass2(dev, &pass_info, NULL, &pass));
        VkImageView views[2] = {samples.view, resolved.view};
        VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
            .attachmentCount = 2, .pAttachments = views, .width = size, .height = size, .layers = 1};
        VkFramebuffer framebuffer;
        CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));

        // Depth tested and written, stencil replaced by 5 where drawn.
        VkPipelineShaderStageCreateInfo stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"};
        VkPipelineVertexInputStateCreateInfo vertex_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        VkViewport viewport = {0, 0, size, size, 0, 1};
        VkRect2D scissor = {{0, 0}, {size, size}};
        VkPipelineViewportStateCreateInfo viewport_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
            .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
        VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
            .lineWidth = 1};
        VkPipelineMultisampleStateCreateInfo multisample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = VK_SAMPLE_COUNT_4_BIT};
        VkStencilOpState face = {.failOp = VK_STENCIL_OP_KEEP, .passOp = VK_STENCIL_OP_REPLACE, .depthFailOp = VK_STENCIL_OP_KEEP,
            .compareOp = VK_COMPARE_OP_ALWAYS, .compareMask = 0xff, .writeMask = 0xff, .reference = 5};
        VkPipelineDepthStencilStateCreateInfo depth_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS,
            .stencilTestEnable = stencil ? VK_TRUE : VK_FALSE, .front = face, .back = face};
        VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 1,
            .pStages = &stage, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
            .pRasterizationState = &raster, .pMultisampleState = &multisample, .pDepthStencilState = &depth_state, .layout = layout,
            .renderPass = pass};
        VkPipeline pipeline;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));

        CHECK(vkResetCommandBuffer(command, 0));
        VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        CHECK(vkBeginCommandBuffer(command, &begin));
        // The resolve image starts at depth 0.75, stencil 9.
        VkImageSubresourceRange range = {resolve_aspects, 0, 1, 0, 1};
        VkImageMemoryBarrier to_clear = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = resolved.image, .subresourceRange = range};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_clear);
        const VkClearDepthStencilValue before = {0.75f, 9};
        vkCmdClearDepthStencilImage(command, resolved.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &before, 1, &range);
        // With separate layouts, a barrier for each aspect.
        VkImageMemoryBarrier to_attachment[2] = {{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .newLayout = depth_layout,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = resolved.image, .subresourceRange = range}};
        if (test->separate) {
            to_attachment[0].subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            to_attachment[1] = to_attachment[0];
            to_attachment[1].subresourceRange.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
            to_attachment[1].newLayout = stencil_layout;
        }
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            0, 0, NULL, 0, NULL, test->separate ? 2 : 1, to_attachment);
        VkClearValue clear[2] = {{.depthStencil = {1.0f, 1}}, {.depthStencil = {0.25f, 3}}};
        VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
            .framebuffer = framebuffer, .renderArea = {{0, 0}, {size, size}}, .clearValueCount = test->clear ? 2 : 1,
            .pClearValues = clear};
        vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        // Rows 0-15 to x = 16.25 pixels, rows 16-31 to x = 16.5 (normalized: x / 16 - 1).
        const float rects[2][4] = {{-1, -1, 16.25f / 16 - 1, 0}, {-1, 0, 16.5f / 16 - 1, 1}};
        for (int k = 0; k < 2; ++k) {
            float push[9] = {rects[k][0], rects[k][1], rects[k][2], rects[k][3], 0, 0, 0, 0, 0.5f};
            vkCmdPushConstants(command, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof push, push);
            vkCmdDraw(command, 6, 1, 0, 0);
        }
        vkCmdEndRenderPass(command);
        // To the copy (the synchronization validation layer misses a final layout transition
        // of an aspect the pass does not resolve, so the barrier moves the layout).
        VkImageMemoryBarrier to_copy[2] = {{.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = depth_layout,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = resolved.image, .subresourceRange = range}};
        if (test->separate) {
            to_copy[0].subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            to_copy[1] = to_copy[0];
            to_copy[1].subresourceRange.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
            to_copy[1].oldLayout = stencil_layout;
        }
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, test->separate ? 2 : 1, to_copy);
        VkBufferImageCopy depth_copy = {.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, .imageExtent = {size, size, 1}};
        vkCmdCopyImageToBuffer(command, resolved.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &depth_copy);
        if (resolve_stencil) {
            VkBufferImageCopy stencil_copy = {.bufferOffset = stencil_offset, .imageSubresource = {VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1},
                .imageExtent = {size, size, 1}};
            vkCmdCopyImageToBuffer(command, resolved.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &stencil_copy);
        }
        VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
        CHECK(vkEndCommandBuffer(command));
        memset(bytes, 0xee, 5 * size * size);
        VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
        CHECK(vkQueueSubmit(queue, 1, &submit, fence));
        CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10ull * 1000 * 1000 * 1000));
        CHECK(vkResetFences(dev, 1, &fence));

        int wrong = 0;
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) {
                const float want = test->depth ? resolved_depth(test->depth, x, y) : test->clear ? 0.25f : 0.75f;
                float got;
                int off;
                if (test->format == VK_FORMAT_D16_UNORM) {
                    uint16_t unorm;
                    memcpy(&unorm, bytes + 2 * (y * size + x), 2);
                    got = unorm / 65535.0f;
                    off = got < want - 1.5f / 65535 || got > want + 1.5f / 65535;
                } else {
                    memcpy(&got, bytes + 4 * (y * size + x), 4);
                    off = got != want;
                }
                if (off && wrong++ < 6) fprintf(stderr, "%s: depth at (%d, %d) %g, expected %g\n", test->name, x, y, got, want);
                if (resolve_stencil) {
                    const uint8_t want_stencil = test->stencil ? resolved_stencil(x, y) : test->clear ? 3 : 9;
                    const uint8_t got_stencil = bytes[stencil_offset + y * size + x];
                    if (got_stencil != want_stencil && wrong++ < 6)
                        fprintf(stderr, "%s: stencil at (%d, %d) %u, expected %u\n", test->name, x, y, got_stencil, want_stencil);
                }
            }
        if (wrong) ++failures;
        ++tested;
        vkDestroyPipeline(dev, pipeline, NULL);
        vkDestroyFramebuffer(dev, framebuffer, NULL);
        vkDestroyRenderPass(dev, pass, NULL);
        drop_image(samples);
        drop_image(resolved);
    }

    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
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
    printf("depth resolve: %d cases resolve depth and stencil by their modes\n", tested);
    return 0;
}
