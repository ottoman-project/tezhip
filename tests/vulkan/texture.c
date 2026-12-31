// Images of several levels and layers on a Vulkan driver. A 64x64 RGBA8 image of 7 levels
// and 12 layers (two cubes) gets a solid color in each level and layer from one buffer, a
// copy per level covering all its layers. vkCmdClearColorImage then clears level 4 of
// layers 2 and 3, and within the same image level 1 of layer 0 is copied over level 1 of
// layer 11. texture.frag then samples every level and layer into a
// 7x19 target through a 2D-array view, a cube view of layers 6-11 and a 2D view of one
// level of one layer, and level 3 of layer 4 is copied back to a buffer. Every texel must
// be its level and layer's color.
//
// With TEZHIP_DEPTH_FORMAT set to a VkFormat (124 D16, 126 D32, 130 D32S8), the 2D view
// is instead of layer 0 of a two-layer depth image with attachment usage, whose layers
// vkCmdClearDepthStencilImage clears to depth 0.75 and 0.25 (stencil 3 and 7), after
// vkCmdCopyImage copies layer 1's depth over layer 0's; row 18 must then read 0.25 in red.
// With TEZHIP_DEPTH_ASPECT=stencil too, and D32S8 and texture_stencil.frag, the copy and
// the view are of the stencil alone, and row 18 must read 7 in red. With
// TEZHIP_DEPTH_FILTER=linear instead, layer 1's depth is uploaded as 0.25 in its left half
// and 0.5 in its right before the copy, and a linear sampler reads between columns 31 and
// 32: row 18 must read their mean, 0.375, as 96.
//
// With TEZHIP_CUBE_ARRAY set, and texture_cube_array.frag, the cube view is instead a
// cube-array view of all 12 layers (needing imageCubeArray), sampled at cube 1: rows 12-17
// must again read layers 6-11. With TEZHIP_CUBE_OFFSET set instead, the cube view is of
// layers 5-10, which rows 12-17 must read (a cube view need not start on a whole cube).
//
// With TEZHIP_SWIZZLE set, the 2D-array view swizzles its components to (B, 1, R, 0), so
// rows 0-11 must read each color so swizzled; with a depth format too, the depth view
// swizzles to (1, R, 0, R), so row 18 must read (255, d, 0, d) for depth d.
//
// With TEZHIP_BORDER set to a float VkBorderColor (0 transparent black, 2 opaque black, 4
// opaque white), and border.frag, the 2D view's sampler clamps to that border color, and
// row 18, which samples outside the view, must read it. With TEZHIP_IMMUTABLE set too, the
// set layout names the samplers (immutable samplers) and the writes name none.
//
// usage: vulkan_texture FULLSCREEN.vert.spv TEXTURE.frag.spv
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
// VkPhysicalDevicePortabilitySubsetFeaturesKHR, for swizzled views.
#define VK_ENABLE_BETA_EXTENSIONS
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 64, levels = 7, layers = 12, target_width = 7, target_height = 19 };
static VkDevice dev;
static VkPhysicalDeviceMemoryProperties memory_properties;

// The color of level `mip` of layer `layer`, as RGBA8: the cleared color, (0.2, 0.6, 1, 1),
// for level 4 of layers 2 and 3.
static void color_of(uint32_t mip, uint32_t layer, uint8_t out[4]) {
    if (mip == 4 && (layer == 2 || layer == 3)) {
        out[0] = 51, out[1] = 153, out[2] = 255, out[3] = 255;
        return;
    }
    out[0] = (uint8_t)(mip * 36);
    out[1] = (uint8_t)(layer * 20);
    out[2] = (uint8_t)(255 - mip * 10 - layer);
    out[3] = 255;
}

static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
    fprintf(stderr, "no memory type\n");
    exit(1);
}
static VkDeviceMemory bind(VkMemoryRequirements req, VkMemoryPropertyFlags flags) {
    VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
        .memoryTypeIndex = memory_type(req.memoryTypeBits, flags)};
    VkDeviceMemory memory;
    CHECK(vkAllocateMemory(dev, &info, NULL, &memory));
    return memory;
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
static VkImageView view_of(VkImage image, VkImageViewType type, uint32_t base_mip, uint32_t mips, uint32_t base_layer,
        uint32_t count) {
    VkImageViewCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = type,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, base_mip, mips, base_layer, count}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &info, NULL, &view));
    return view;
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

int main(int argc, char **argv) {
    if (argc != 3) return 2;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip texture",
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
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *subset = "VK_KHR_portability_subset";
    int needs_subset = has_extension(device_extensions, device_count, subset);
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    const int cube_array = getenv("TEZHIP_CUBE_ARRAY") != NULL;
    const uint32_t cube_first = getenv("TEZHIP_CUBE_OFFSET") ? 5 : 6;
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    if (cube_array && !supported.imageCubeArray) {
        fprintf(stderr, "needs imageCubeArray\n");
        return 1;
    }
    VkPhysicalDeviceFeatures features = {.imageCubeArray = cube_array ? VK_TRUE : VK_FALSE};
    // A portability-subset device swizzles views only with imageViewFormatSwizzle enabled.
    const int swizzled = getenv("TEZHIP_SWIZZLE") != NULL;
    VkPhysicalDevicePortabilitySubsetFeaturesKHR portability = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR};
    if (swizzled && needs_subset) {
        VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &portability};
        vkGetPhysicalDeviceFeatures2(adapter, &query);
        if (!portability.imageViewFormatSwizzle) {
            fprintf(stderr, "needs imageViewFormatSwizzle\n");
            return 1;
        }
        portability = (VkPhysicalDevicePortabilitySubsetFeaturesKHR){.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR,
            .imageViewFormatSwizzle = VK_TRUE};
    }
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = swizzled && needs_subset ? &portability : NULL,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // The image: every level and layer, cube-compatible.
    VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT,
        .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {side, side, 1}, .mipLevels = levels,
        .arrayLayers = layers, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage texture;
    CHECK(vkCreateImage(dev, &ic, NULL, &texture));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, texture, &req);
    VkDeviceMemory texture_memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, texture, texture_memory, 0));
    // The depth image, when sampled instead.
    const VkFormat depth_format = getenv("TEZHIP_DEPTH_FORMAT") ? (VkFormat)atoi(getenv("TEZHIP_DEPTH_FORMAT")) : VK_FORMAT_UNDEFINED;
    const VkImageAspectFlags depth_aspects = depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT ?
        VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
    const int stencil_view = getenv("TEZHIP_DEPTH_ASPECT") && !strcmp(getenv("TEZHIP_DEPTH_ASPECT"), "stencil");
    const int linear_depth = getenv("TEZHIP_DEPTH_FILTER") && !strcmp(getenv("TEZHIP_DEPTH_FILTER"), "linear");
    VkImage depth = VK_NULL_HANDLE;
    VkDeviceMemory depth_memory = VK_NULL_HANDLE;
    if (depth_format) {
        VkImageCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = depth_format,
            .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 2, .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT};
        CHECK(vkCreateImage(dev, &dc, NULL, &depth));
        vkGetImageMemoryRequirements(dev, depth, &req);
        depth_memory = bind(req, 0);
        CHECK(vkBindImageMemory(dev, depth, depth_memory, 0));
    }
    // The render target.
    VkImageCreateInfo tc = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {target_width, target_height, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage target;
    CHECK(vkCreateImage(dev, &tc, NULL, &target));
    vkGetImageMemoryRequirements(dev, target, &req);
    VkDeviceMemory target_memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, target, target_memory, 0));

    // The staging buffer: each level's layers in turn, then room for the readbacks.
    VkDeviceSize level_at[levels], bytes = 0;
    for (uint32_t m = 0; m < levels; ++m) {
        level_at[m] = bytes;
        uint32_t s = side >> m;
        bytes += (VkDeviceSize)s * s * 4 * layers;
    }
    const VkDeviceSize target_at = bytes, copy_at = bytes + target_width * target_height * 4, depth_at = copy_at + 8 * 8 * 4;
    bytes = depth_at + side * side * 4;
    VkBufferCreateInfo bc = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = bytes,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer staging;
    CHECK(vkCreateBuffer(dev, &bc, NULL, &staging));
    vkGetBufferMemoryRequirements(dev, staging, &req);
    VkDeviceMemory staging_memory = bind(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, staging, staging_memory, 0));
    uint8_t *mapped;
    CHECK(vkMapMemory(dev, staging_memory, 0, VK_WHOLE_SIZE, 0, (void **)&mapped));
    VkBufferImageCopy uploads[levels];
    for (uint32_t m = 0; m < levels; ++m) {
        uint32_t s = side >> m;
        for (uint32_t l = 0; l < layers; ++l) {
            uint8_t color[4];
            color_of(m == 4 && (l == 2 || l == 3) ? 5 : m, l, color);
            uint8_t *at = mapped + level_at[m] + (size_t)l * s * s * 4;
            for (uint32_t t = 0; t < s * s; ++t) memcpy(at + 4 * t, color, 4);
        }
        uploads[m] = (VkBufferImageCopy){.bufferOffset = level_at[m], .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, layers},
            .imageExtent = {s, s, 1}};
    }

    // Views, sampler and the descriptor set.
    VkImageView array_view = view_of(texture, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, levels, 0, layers);
    if (swizzled) {
        vkDestroyImageView(dev, array_view, NULL);
        VkImageViewCreateInfo sv = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = texture,
            .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .components = {VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_ZERO},
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers}};
        CHECK(vkCreateImageView(dev, &sv, NULL, &array_view));
    }
    VkImageView cube_view = cube_array ? view_of(texture, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS)
        : view_of(texture, VK_IMAGE_VIEW_TYPE_CUBE, 0, VK_REMAINING_MIP_LEVELS, cube_first, 6);
    VkImageView single_view;
    if (depth_format) {
        VkImageViewCreateInfo dv = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = depth, .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = depth_format, .subresourceRange = {stencil_view ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
        if (swizzled && !stencil_view)
            dv.components = (VkComponentMapping){VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_ZERO,
                VK_COMPONENT_SWIZZLE_R};
        CHECK(vkCreateImageView(dev, &dv, NULL, &single_view));
    } else {
        single_view = view_of(texture, VK_IMAGE_VIEW_TYPE_2D, 2, 1, 3, 1);
    }
    VkImageViewCreateInfo tv = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = target, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView target_view;
    CHECK(vkCreateImageView(dev, &tv, NULL, &target_view));
    VkSamplerCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
        .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 16};
    VkSampler sampler;
    CHECK(vkCreateSampler(dev, &sc, NULL, &sampler));
    const char *border_name = getenv("TEZHIP_BORDER");
    const VkBorderColor border = border_name ? (VkBorderColor)atoi(border_name) : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    VkSamplerCreateInfo bsc = sc;
    bsc.addressModeU = bsc.addressModeV = bsc.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    bsc.borderColor = border;
    VkSampler single_sampler = sampler;
    if (border_name) CHECK(vkCreateSampler(dev, &bsc, NULL, &single_sampler));
    if (linear_depth) {
        VkSamplerCreateInfo lsc = sc;
        lsc.magFilter = lsc.minFilter = VK_FILTER_LINEAR;
        CHECK(vkCreateSampler(dev, &lsc, NULL, &single_sampler));
    }
    const int immutable = getenv("TEZHIP_IMMUTABLE") != NULL;
    VkDescriptorSetLayoutBinding bindings[3];
    for (uint32_t b = 0; b < 3; ++b)
        bindings[b] = (VkDescriptorSetLayoutBinding){b, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
            immutable ? (b < 2 ? &sampler : &single_sampler) : NULL};
    VkDescriptorSetLayoutCreateInfo slc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3,
        .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &slc, NULL, &set_layout));
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3};
    VkDescriptorPoolCreateInfo dpc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
        .pPoolSizes = &size};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &dpc, NULL, &pool));
    VkDescriptorSetAllocateInfo dsa = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &dsa, &set));
    VkDescriptorImageInfo images[3] = {{sampler, array_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {sampler, cube_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, {single_sampler, single_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    if (immutable) for (int k = 0; k < 3; ++k) images[k].sampler = VK_NULL_HANDLE;
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .descriptorCount = 3,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = images};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);

    // The pass and pipeline.
    VkAttachmentDescription color = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &ref};
    VkSubpassDependency dependencies[2] = {
        // The texture's transfers before the reads, and the attachment's layout transition
        // before its clear.
        {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0,
         .srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT},
        {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT}};
    VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &color,
        .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 2, .pDependencies = dependencies};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &rc, NULL, &pass));
    VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 1,
        .pAttachments = &target_view, .width = target_width, .height = target_height, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &fc, NULL, &framebuffer));
    VkPipelineLayoutCreateInfo plc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &plc, NULL, &layout));
    VkShaderModule vertex = shader(argv[1]), fragment = shader(argv[2]);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, target_width, target_height, 0, 1};
    VkRect2D scissor = {{0, 0}, {target_width, target_height}};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
        .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 15};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkGraphicsPipelineCreateInfo gc = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = layout, .renderPass = pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gc, NULL, &pipeline));

    // Upload, copy within the image, sample, read back.
    VkCommandPoolCreateInfo cpc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &cpc, NULL, &command_pool));
    VkCommandBufferAllocateInfo cba = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &cba, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkImageMemoryBarrier to_dst = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = texture,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_dst);
    vkCmdCopyBufferToImage(cmd, staging, texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels, uploads);
    VkMemoryBarrier uploaded = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &uploaded, 0, NULL, 0, NULL);
    VkClearColorValue cleared = {.float32 = {0.2f, 0.6f, 1.0f, 1.0f}};
    VkImageSubresourceRange clear_range = {VK_IMAGE_ASPECT_COLOR_BIT, 4, 1, 2, 2};
    vkCmdClearColorImage(cmd, texture, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cleared, 1, &clear_range);
    // Within the image: level 1 of layer 0 over level 1 of layer 11, in the general layout.
    VkImageMemoryBarrier to_general = to_dst;
    to_general.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_general.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    to_general.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_general.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_general);
    VkImageCopy within = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 11, 1},
        .extent = {side >> 1, side >> 1, 1}};
    vkCmdCopyImage(cmd, texture, VK_IMAGE_LAYOUT_GENERAL, texture, VK_IMAGE_LAYOUT_GENERAL, 1, &within);
    VkImageMemoryBarrier to_read = to_general;
    to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    to_read.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &to_read);
    if (depth_format) {
        VkImageMemoryBarrier depth_dst = to_dst;
        depth_dst.image = depth;
        depth_dst.subresourceRange = (VkImageSubresourceRange){depth_aspects, 0, 1, 0, 2};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &depth_dst);
        const VkClearDepthStencilValue far_value = {0.75f, 3}, near_value = {0.25f, 7};
        VkImageSubresourceRange layer0 = {depth_aspects, 0, 1, 0, 1}, layer1 = {depth_aspects, 0, 1, 1, 1};
        vkCmdClearDepthStencilImage(cmd, depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &far_value, 1, &layer0);
        vkCmdClearDepthStencilImage(cmd, depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &near_value, 1, &layer1);
        if (linear_depth) {
            // Left half 0.25, right half 0.5, as D16's units or D32's floats.
            const int unorm = depth_format == VK_FORMAT_D16_UNORM;
            for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
                const float value = x < side / 2 ? 0.25f : 0.5f;
                if (unorm) {
                    const uint16_t bits = (uint16_t)lroundf(value * 65535);
                    memcpy(mapped + depth_at + 2 * (y * side + x), &bits, 2);
                } else {
                    memcpy(mapped + depth_at + 4 * (y * side + x), &value, 4);
                }
            }
            VkBufferImageCopy upload = {.bufferOffset = depth_at, .imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 1},
                .imageExtent = {side, side, 1}};
            VkMemoryBarrier cleared_first = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &cleared_first, 0, NULL,
                0, NULL);
            vkCmdCopyBufferToImage(cmd, staging, depth, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &upload);
        }
        // Layer 1's depth (D32S8's alone) or stencil over layer 0's, within the image.
        VkImageMemoryBarrier depth_general = depth_dst;
        depth_general.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        depth_general.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        depth_general.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        depth_general.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
            &depth_general);
        const VkImageAspectFlags copied = stencil_view ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
        VkImageCopy over = {.srcSubresource = {copied, 0, 1, 1}, .dstSubresource = {copied, 0, 0, 1}, .extent = {side, side, 1}};
        vkCmdCopyImage(cmd, depth, VK_IMAGE_LAYOUT_GENERAL, depth, VK_IMAGE_LAYOUT_GENERAL, 1, &over);
        VkImageMemoryBarrier depth_read = depth_general;
        depth_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        depth_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        depth_read.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        depth_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1,
            &depth_read);
    }
    VkClearValue clear = {.color = {{0, 0, 0, 0}}};
    VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {target_width, target_height}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, NULL);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy target_region = {.bufferOffset = target_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {target_width, target_height, 1}};
    vkCmdCopyImageToBuffer(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging, 1, &target_region);
    // Level 3 of layer 4 back to the buffer.
    VkImageMemoryBarrier to_src = to_read;
    to_src.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    to_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    to_src.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_src);
    VkBufferImageCopy level_region = {.bufferOffset = copy_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 3, 4, 1},
        .imageExtent = {8, 8, 1}};
    vkCmdCopyImageToBuffer(cmd, texture, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging, 1, &level_region);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fci, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10ull * 1000 * 1000 * 1000));

    // What each texel should hold: level 1 of layer 11 now holds layer 0's color.
    int wrong = 0;
    for (uint32_t y = 0; y < target_height; ++y) for (uint32_t x = 0; x < target_width; ++x) {
        uint32_t mip = y == 18 ? 2 : x;
        uint32_t layer = y < 12 ? y : y < 18 ? cube_first + (y - 12) : 3;
        if (mip == 1 && layer == 11) layer = 0;
        uint8_t want[4];
        color_of(mip, layer, want);
        const uint8_t *got = mapped + target_at + 4 * (y * target_width + x);
        // A sampled depth view reads (depth, 0, 0, 1); 0.25 is 63.75 of 255, rounded to 64. A
        // stencil view reads (7, 0, 0, 1), which the shader divides by 255.
        if (y == 18 && depth_format) want[0] = linear_depth ? 96 : 64, want[1] = 0, want[2] = 0, want[3] = 255;
        if (y < 12 && swizzled) {
            const uint8_t r = want[0], b = want[2];
            want[0] = b, want[1] = 255, want[2] = r, want[3] = 0;
        }
        if (y == 18 && depth_format && swizzled && !stencil_view) {
            const uint8_t d = want[0];
            want[0] = 255, want[1] = d, want[2] = 0, want[3] = d;
        }
        if (y == 18 && stencil_view) want[0] = 7, want[3] = 1;
        if (y == 18 && border_name) {
            const uint8_t rgb = border == VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE ? 255 : 0;
            want[0] = want[1] = want[2] = rgb;
            want[3] = border == VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK ? 0 : 255;
        }
        // Linear filtering may round the mean either way.
        const int close = y == 18 && linear_depth && abs(got[0] - want[0]) <= 1 && !memcmp(got + 1, want + 1, 3);
        if (memcmp(got, want, 4) && !close && wrong++ < 10)
            fprintf(stderr, "texel (%u,%u), level %u layer %u: got %u %u %u %u, expected %u %u %u %u\n", x, y, mip, layer, got[0],
                got[1], got[2], got[3], want[0], want[1], want[2], want[3]);
    }
    uint8_t want[4];
    color_of(3, 4, want);
    for (uint32_t t = 0; t < 64; ++t)
        if (memcmp(mapped + copy_at + 4 * t, want, 4) && wrong++ < 10) fprintf(stderr, "level 3 layer 4 texel %u is wrong\n", t);

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    if (single_sampler != sampler) vkDestroySampler(dev, single_sampler, NULL);
    vkDestroySampler(dev, sampler, NULL);
    vkDestroyImageView(dev, target_view, NULL);
    vkDestroyImageView(dev, single_view, NULL);
    vkDestroyImageView(dev, cube_view, NULL);
    vkDestroyImageView(dev, array_view, NULL);
    vkDestroyImage(dev, target, NULL);
    if (depth) {
        vkDestroyImage(dev, depth, NULL);
        vkFreeMemory(dev, depth_memory, NULL);
    }
    vkDestroyImage(dev, texture, NULL);
    vkFreeMemory(dev, target_memory, NULL);
    vkFreeMemory(dev, texture_memory, NULL);
    vkDestroyBuffer(dev, staging, NULL);
    vkFreeMemory(dev, staging_memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy) destroy(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (wrong || atomic_load(&validation_errors)) {
        fprintf(stderr, "%d texels wrong, %u validation errors\n", wrong, atomic_load(&validation_errors));
        return 1;
    }
    printf("texture: %d levels of %d layers sampled and copied\n", levels, layers);
    return 0;
}
