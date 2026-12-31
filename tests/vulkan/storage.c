// Storage images and fragment-shader stores on a Vulkan driver, every result checked:
//  - two dependent dispatches (storage.comp) copy a storage image into another with red and
//    blue swapped and back again, each adding every invocation's column plus one to an R32
//    UINT storage image's 4x4 tile counters with image atomics;
//  - a pass without attachments whose fragment shader (storage_write.frag) counts its
//    fragments in a storage buffer atomically, records each one's position there and adds one
//    to an 8x8 tile counter image, a linear one also read through its mapping; then a pass
//    (storage_read.frag) draws from what that buffer holds.
//
// usage: vulkan_storage STORAGE.comp.spv FULLSCREEN.vert.spv STORAGE_WRITE.frag.spv STORAGE_READ.frag.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 32, tile = 8 };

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
static void expect(const char *what, int x, int y, const uint8_t *got, const uint8_t want[4]) {
    if (!memcmp(got, want, 4)) return;
    if (failures++ < 12)
        fprintf(stderr, "%s at (%d, %d): (%u, %u, %u, %u), expected (%u, %u, %u, %u)\n", what, x, y, got[0], got[1], got[2], got[3],
            want[0], want[1], want[2], want[3]);
}

int main(int argc, char **argv) {
    if (argc != 5) return 2;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip storage",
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
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    if (!supported.fragmentStoresAndAtomics) { fprintf(stderr, "needs fragmentStoresAndAtomics\n"); return 1; }
    VkPhysicalDeviceFeatures features = {.fragmentStoresAndAtomics = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);


    const VkImageUsageFlags storage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    Image source = make_image(VK_FORMAT_R8G8B8A8_UNORM, side, side, storage);
    Image middle = make_image(VK_FORMAT_R8G8B8A8_UNORM, side, side, storage);
    Image last = make_image(VK_FORMAT_R8G8B8A8_UNORM, side, side, storage);
    Image counters = make_image(VK_FORMAT_R32_UINT, tile, tile, storage);
    // The fragments' tile counters are a linear image, read through its mapping too.
    Image tiles = make_tiled_image(VK_FORMAT_R32_UINT, tile, tile, storage, VK_IMAGE_TILING_LINEAR);
    Image target = make_image(VK_FORMAT_R8G8B8A8_UNORM, side, side, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    // The source texels: x, y, x ^ y and 255 - x.
    Buffer upload = make_buffer(side * side * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        uint8_t *texel = upload.mapped + 4 * (y * side + x);
        texel[0] = (uint8_t)(x * 7); texel[1] = (uint8_t)(y * 5); texel[2] = (uint8_t)(x ^ y); texel[3] = (uint8_t)(255 - x);
    }
    Buffer ids = make_buffer(4 + side * side * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    // Readbacks: middle, last, the counters, the tiles, the target.
    enum { middle_at = 0, last_at = side * side * 4, counters_at = 2 * side * side * 4, tiles_at = counters_at + tile * tile * 4,
           target_at = tiles_at + tile * tile * 4, total = target_at + side * side * 4 };
    Buffer readback = make_buffer(total, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    // Compute: two sets of three storage images; graphics: the writing set and the reading set.
    VkDescriptorSetLayoutBinding compute_bindings[3];
    for (uint32_t b = 0; b < 3; ++b)
        compute_bindings[b] = (VkDescriptorSetLayoutBinding){b, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutBinding write_bindings[2] = {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL}};
    VkDescriptorSetLayout layouts[3];
    VkDescriptorSetLayoutCreateInfo layout_infos[3] = {
        {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3, .pBindings = compute_bindings},
        {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = write_bindings},
        {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = write_bindings}};
    for (int k = 0; k < 3; ++k) CHECK(vkCreateDescriptorSetLayout(dev, &layout_infos[k], NULL, &layouts[k]));
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 7}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 4, .poolSizeCount = 2,
        .pPoolSizes = sizes};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSetLayout set_layouts[4] = {layouts[0], layouts[0], layouts[1], layouts[2]};
    VkDescriptorSetAllocateInfo set_alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 4, .pSetLayouts = set_layouts};
    VkDescriptorSet sets[4];
    CHECK(vkAllocateDescriptorSets(dev, &set_alloc, sets));
    const VkImageLayout general = VK_IMAGE_LAYOUT_GENERAL;
    VkDescriptorImageInfo first_images[3] = {{NULL, source.view, general}, {NULL, middle.view, general}, {NULL, counters.view, general}};
    VkDescriptorImageInfo second_images[3] = {{NULL, middle.view, general}, {NULL, last.view, general}, {NULL, counters.view, general}};
    VkDescriptorImageInfo tile_image = {NULL, tiles.view, general};
    VkDescriptorBufferInfo ids_info = {ids.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[5] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[0], .descriptorCount = 3,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = first_images},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[1], .descriptorCount = 3,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = second_images},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[2], .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &ids_info},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[2], .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &tile_image},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[3], .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &ids_info}};
    vkUpdateDescriptorSets(dev, 5, writes, 0, NULL);

    VkShaderModule compute = shader(argv[1]), fullscreen = shader(argv[2]), writer = shader(argv[3]), reader = shader(argv[4]);
    VkPipelineLayout pipeline_layouts[3];
    for (int k = 0; k < 3; ++k) {
        VkPipelineLayoutCreateInfo info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
            .pSetLayouts = &layouts[k]};
        CHECK(vkCreatePipelineLayout(dev, &info, NULL, &pipeline_layouts[k]));
    }
    VkComputePipelineCreateInfo compute_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = compute, .pName = "main"}, .layout = pipeline_layouts[0]};
    VkPipeline compute_pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &compute_info, NULL, &compute_pipeline));

    VkAttachmentDescription color = {0, VK_FORMAT_R8G8B8A8_UNORM, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR,
        VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref};
    VkSubpassDependency dependencies[2] = {
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
         VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT, 0}};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
        .pAttachments = &color, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 2, .pDependencies = dependencies};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
    // The writing pass has no attachments: its fragments only store.
    VkSubpassDescription bare_subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS};
    VkSubpassDependency bare_dependencies[2] = {
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
         VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
         VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, 0}};
    VkRenderPassCreateInfo bare_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .subpassCount = 1,
        .pSubpasses = &bare_subpass, .dependencyCount = 2, .pDependencies = bare_dependencies};
    VkRenderPass bare_pass;
    CHECK(vkCreateRenderPass(dev, &bare_info, NULL, &bare_pass));
    VkFramebufferCreateInfo bare_framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = bare_pass,
        .width = side, .height = side, .layers = 1};
    VkFramebuffer bare_framebuffer;
    CHECK(vkCreateFramebuffer(dev, &bare_framebuffer_info, NULL, &bare_framebuffer));
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
        .attachmentCount = 1, .pAttachments = &target.view, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = fullscreen,
         .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = writer,
         .pName = "main"}};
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
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blend_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pColorBlendState = &blend_state,
        .layout = pipeline_layouts[1], .renderPass = pass};
    VkPipeline write_pipeline, read_pipeline;
    pipeline_info.renderPass = bare_pass;
    blend_state.attachmentCount = 0;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &write_pipeline));
    pipeline_info.renderPass = pass;
    blend_state.attachmentCount = 1;
    stages[1].module = reader;
    pipeline_info.layout = pipeline_layouts[2];
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &read_pipeline));

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(command, &begin));
    const VkPipelineStageFlags top = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, transfer = VK_PIPELINE_STAGE_TRANSFER_BIT,
        compute_stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, fragment = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    const VkAccessFlags shader_rw = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    // Upload the source; clear the counters and tiles to zero; everything else to the
    // general layout.
    image_barrier(command, source.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
        VK_ACCESS_TRANSFER_WRITE_BIT, top, transfer);
    VkBufferImageCopy upload_copy = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyBufferToImage(command, upload.buffer, source.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &upload_copy);
    image_barrier(command, source.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, general, VK_ACCESS_TRANSFER_WRITE_BIT, shader_rw,
        transfer, compute_stage);
    const VkClearColorValue zero = {.uint32 = {0, 0, 0, 0}};
    const VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    Image cleared[2] = {counters, tiles};
    for (int k = 0; k < 2; ++k) {
        image_barrier(command, cleared[k].image, VK_IMAGE_LAYOUT_UNDEFINED, general, 0, VK_ACCESS_TRANSFER_WRITE_BIT, top, transfer);
        vkCmdClearColorImage(command, cleared[k].image, general, &zero, 1, &range);
        image_barrier(command, cleared[k].image, general, general, VK_ACCESS_TRANSFER_WRITE_BIT, shader_rw, transfer,
            compute_stage | fragment);
    }
    image_barrier(command, middle.image, VK_IMAGE_LAYOUT_UNDEFINED, general, 0, shader_rw, top, compute_stage);
    image_barrier(command, last.image, VK_IMAGE_LAYOUT_UNDEFINED, general, 0, shader_rw, top, compute_stage);
    vkCmdFillBuffer(command, ids.buffer, 0, VK_WHOLE_SIZE, 0);
    memory_barrier(command, VK_ACCESS_TRANSFER_WRITE_BIT, shader_rw, transfer, fragment);
    // Two dispatches: source to middle, then middle to last, both counting.
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, compute_pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layouts[0], 0, 1, &sets[0], 0, NULL);
    vkCmdDispatch(command, side / 8, side / 8, 1);
    memory_barrier(command, VK_ACCESS_SHADER_WRITE_BIT, shader_rw, compute_stage, compute_stage);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layouts[0], 0, 1, &sets[1], 0, NULL);
    vkCmdDispatch(command, side / 8, side / 8, 1);
    memory_barrier(command, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, compute_stage, transfer);
    // A pass writing the ids buffer and tiles from its fragments, then one reading the ids.
    VkClearValue black = {.color = {{0, 0, 0, 1}}};
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
        .framebuffer = framebuffer, .renderArea = whole, .clearValueCount = 1, .pClearValues = &black};
    VkRenderPassBeginInfo bare_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = bare_pass,
        .framebuffer = bare_framebuffer, .renderArea = whole};
    vkCmdBeginRenderPass(command, &bare_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, write_pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layouts[1], 0, 1, &sets[2], 0, NULL);
    vkCmdDraw(command, 3, 1, 0, 0);
    vkCmdEndRenderPass(command);
    vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, read_pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layouts[2], 0, 1, &sets[3], 0, NULL);
    vkCmdDraw(command, 3, 1, 0, 0);
    vkCmdEndRenderPass(command);
    memory_barrier(command, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, fragment, transfer);
    VkBufferImageCopy copies[5] = {
        {.bufferOffset = middle_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}},
        {.bufferOffset = last_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}},
        {.bufferOffset = counters_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {tile, tile, 1}},
        {.bufferOffset = tiles_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {tile, tile, 1}},
        {.bufferOffset = target_at, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}}};
    vkCmdCopyImageToBuffer(command, middle.image, general, readback.buffer, 1, &copies[0]);
    vkCmdCopyImageToBuffer(command, last.image, general, readback.buffer, 1, &copies[1]);
    vkCmdCopyImageToBuffer(command, counters.image, general, readback.buffer, 1, &copies[2]);
    vkCmdCopyImageToBuffer(command, tiles.image, general, readback.buffer, 1, &copies[3]);
    vkCmdCopyImageToBuffer(command, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &copies[4]);
    memory_barrier(command, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT,
        transfer | fragment, VK_PIPELINE_STAGE_HOST_BIT);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    // middle is the source with red and blue swapped, last the source again; each counter
    // tile (i, j) gathered 2 * 8 * (sum of x + 1 over its eight columns) = 128 i + 1920.
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        const uint8_t *s = upload.mapped + 4 * (y * side + x);
        const uint8_t swapped[4] = {s[2], s[1], s[0], s[3]};
        expect("middle", x, y, readback.mapped + middle_at + 4 * (y * side + x), swapped);
        expect("last", x, y, readback.mapped + last_at + 4 * (y * side + x), s);
        const uint8_t want[4] = {(uint8_t)((x * 100 + y) % 256), 255, 0, 255};
        expect("pass reading the ids", x, y, readback.mapped + target_at + 4 * (y * side + x), want);
    }
    for (int y = 0; y < tile; ++y) for (int x = 0; x < tile; ++x) {
        uint32_t counter, tiled;
        memcpy(&counter, readback.mapped + counters_at + 4 * (y * tile + x), 4);
        memcpy(&tiled, readback.mapped + tiles_at + 4 * (y * tile + x), 4);
        const uint32_t want_counter = x < 4 && y < 4 ? 128u * (uint32_t)x + 1920u : 0;
        if (counter != want_counter && failures++ < 12) fprintf(stderr, "counter (%d, %d): %u, expected %u\n", x, y, counter, want_counter);
        if (tiled != 16 && failures++ < 12) fprintf(stderr, "tile (%d, %d): %u, expected 16\n", x, y, tiled);
    }
    // The linear tile image read where its layout says its rows are.
    VkImageSubresource first = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
    VkSubresourceLayout tile_layout;
    vkGetImageSubresourceLayout(dev, tiles.image, &first, &tile_layout);
    const uint8_t *mapped;
    CHECK(vkMapMemory(dev, tiles.memory, 0, VK_WHOLE_SIZE, 0, (void **)&mapped));
    for (int y = 0; y < tile; ++y) for (int x = 0; x < tile; ++x) {
        uint32_t tiled;
        memcpy(&tiled, mapped + tile_layout.offset + (size_t)y * tile_layout.rowPitch + 4 * (size_t)x, 4);
        if (tiled != 16 && failures++ < 12) fprintf(stderr, "mapped tile (%d, %d): %u, expected 16\n", x, y, tiled);
    }
    vkUnmapMemory(dev, tiles.memory);
    uint32_t fragments;
    memcpy(&fragments, ids.mapped, 4);
    if (fragments != side * side) { fprintf(stderr, "fragment count %u, expected %d\n", fragments, side * side); failures++; }
    for (int k = 0; k < side * side; ++k) {
        uint32_t id;
        memcpy(&id, ids.mapped + 4 + 4 * k, 4);
        const uint32_t want = (uint32_t)((k % side) * 100 + k / side);
        if (id != want && failures++ < 12) fprintf(stderr, "id %d: %u, expected %u\n", k, id, want);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, compute_pipeline, NULL);
    vkDestroyPipeline(dev, write_pipeline, NULL);
    vkDestroyPipeline(dev, read_pipeline, NULL);
    for (int k = 0; k < 3; ++k) {
        vkDestroyPipelineLayout(dev, pipeline_layouts[k], NULL);
        vkDestroyDescriptorSetLayout(dev, layouts[k], NULL);
    }
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyFramebuffer(dev, bare_framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyRenderPass(dev, bare_pass, NULL);
    VkShaderModule modules[4] = {compute, fullscreen, writer, reader};
    for (int k = 0; k < 4; ++k) vkDestroyShaderModule(dev, modules[k], NULL);
    Image images[6] = {source, middle, last, counters, tiles, target};
    for (int k = 0; k < 6; ++k) drop_image(images[k]);
    Buffer buffers[3] = {upload, ids, readback};
    for (int k = 0; k < 3; ++k) {
        vkDestroyBuffer(dev, buffers[k].buffer, NULL);
        vkFreeMemory(dev, buffers[k].memory, NULL);
    }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("storage: every texel, counter and word matches\n");
    return 0;
}
