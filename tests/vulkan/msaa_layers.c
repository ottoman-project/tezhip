// Multisampled array images on a Vulkan driver (the portability subset's
// multisampleArrayImage), every result checked, at 4 samples of RGBA8 UNORM in 16x16:
//  - vkCmdClearColorImage clears a three-layer multisampled image's layers red, green and
//    blue;
//  - a pass renders into layer 1 through a 2D view, drawing white over a triangle covering
//    the top-left half (msaa_int.vert, msaa_layers.frag; each sample is covered when its
//    standard 4x position lies inside), and resolves it into a single-sampled image;
//  - a second pass reads samples of all three layers through a 2D-array view as a
//    sampler2DMSArray (msaa_layers_read.frag);
//  - vkCmdResolveImage resolves the three layers whole into a three-layer image, and a
//    rectangle of layer 1 across the triangle's edge into another image at an offset.
// Resolved texels must be their samples' means (within 1 of the rounding), the rest of the
// rectangle's image its clear.
//
// usage: vulkan_msaa_layers MSAA_INT.vert.spv MSAA_LAYERS.frag.spv MSAA_LAYERS_READ.frag.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
// VkPhysicalDevicePortabilitySubsetFeaturesKHR, for multisampled arrays.
#define VK_ENABLE_BETA_EXTENSIONS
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

enum { side = 16 };

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip multisampled arrays",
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
    VkPhysicalDeviceFeatures features = {0};
    // A portability device must offer, and the device enable, multisampled arrays.
    VkPhysicalDevicePortabilitySubsetFeaturesKHR portability = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR};
    if (needs_subset) {
        PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
            (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
        VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &portability};
        features2(adapter, &query);
        if (!portability.multisampleArrayImage) { fprintf(stderr, "no multisampled arrays\n"); return 1; }
        portability = (VkPhysicalDevicePortabilitySubsetFeaturesKHR){.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR,
            .multisampleArrayImage = VK_TRUE};
    }
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = needs_subset ? &portability : NULL, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset,
        .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    // Images: the multisampled array, the pass's resolve, the reading pass's output, the
    // three-layer resolve and the rectangle's.
    enum { ms, pass_resolve, out, layered, rect_image, image_count };
    const uint32_t layer_counts[image_count] = {3, 1, 1, 3, 1};
    VkImage images[image_count];
    VkDeviceMemory image_memory[image_count];
    for (int k = 0; k < image_count; ++k) {
        VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
            .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = layer_counts[k],
            .samples = k == ms ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                (k == ms ? VK_IMAGE_USAGE_SAMPLED_BIT : 0)};
        CHECK(vkCreateImage(dev, &info, NULL, &images[k]));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(dev, images[k], &req);
        image_memory[k] = bind(req, 0);
        CHECK(vkBindImageMemory(dev, images[k], image_memory[k], 0));
    }
    // Views: layer 1 of the array (2D), all its layers (2D array), the resolve and the output.
    VkImageView layer_view, array_view, resolve_view, out_view;
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = images[ms],
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 1, 1}};
    CHECK(vkCreateImageView(dev, &view_info, NULL, &layer_view));
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    view_info.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 3};
    CHECK(vkCreateImageView(dev, &view_info, NULL, &array_view));
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.subresourceRange = (VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    view_info.image = images[pass_resolve];
    CHECK(vkCreateImageView(dev, &view_info, NULL, &resolve_view));
    view_info.image = images[out];
    CHECK(vkCreateImageView(dev, &view_info, NULL, &out_view));
    const VkDeviceSize texels = side * side * 4;
    Buffer readback = make_buffer(7 * texels, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    // The drawing pass: layer 1, loaded after its clear, and its resolve.
    VkAttachmentDescription attachments[2] = {
        {0, format, VK_SAMPLE_COUNT_4_BIT, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {0, format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL}};
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, resolve_ref = {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref, .pResolveAttachments = &resolve_ref};
    VkSubpassDependency dependencies[2] = {
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT, 0}};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 2,
        .pAttachments = attachments, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 2, .pDependencies = dependencies};
    VkRenderPass draw_pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &draw_pass));
    VkImageView draw_views[2] = {layer_view, resolve_view};
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = draw_pass,
        .attachmentCount = 2, .pAttachments = draw_views, .width = side, .height = side, .layers = 1};
    VkFramebuffer draw_framebuffer;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &draw_framebuffer));
    // The reading pass: one single-sampled attachment.
    VkAttachmentDescription read_attachment = {0, format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkSubpassDescription read_subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref};
    VkSubpassDependency read_after = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0};
    VkRenderPassCreateInfo read_pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
        .pAttachments = &read_attachment, .subpassCount = 1, .pSubpasses = &read_subpass, .dependencyCount = 1, .pDependencies = &read_after};
    VkRenderPass read_pass;
    CHECK(vkCreateRenderPass(dev, &read_pass_info, NULL, &read_pass));
    framebuffer_info.renderPass = read_pass;
    framebuffer_info.attachmentCount = 1;
    framebuffer_info.pAttachments = &out_view;
    VkFramebuffer read_framebuffer;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &read_framebuffer));

    // Pipelines: the drawing one, and the reading one with its set.
    VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo set_layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
        .pBindings = &binding};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_layout_info, NULL, &set_layout));
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout draw_layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &draw_layout));
    layout_info.setLayoutCount = 1;
    layout_info.pSetLayouts = &set_layout;
    VkPipelineLayout read_layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &read_layout));
    VkSamplerCreateInfo sampler_info = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    VkSampler sampler;
    CHECK(vkCreateSampler(dev, &sampler_info, NULL, &sampler));
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
        .pPoolSizes = &size};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSetAllocateInfo set_alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &set_alloc, &set));
    VkDescriptorImageInfo image_info = {sampler, array_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &image_info};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);
    VkShaderModule vertex = shader(argv[1]), draw_fragment = shader(argv[2]), read_fragment = shader(argv[3]);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = draw_fragment,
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
        .rasterizationSamples = VK_SAMPLE_COUNT_4_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blend_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pColorBlendState = &blend_state,
        .layout = draw_layout, .renderPass = draw_pass};
    VkPipeline draw_pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &draw_pipeline));
    stages[1].module = read_fragment;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    pipeline_info.layout = read_layout;
    pipeline_info.renderPass = read_pass;
    VkPipeline read_pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &read_pipeline));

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
#define BARRIER(image_, base_, count_, old_, new_, src_access_, dst_access_) \
    ((VkImageMemoryBarrier){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = (src_access_), \
        .dstAccessMask = (dst_access_), .oldLayout = (old_), .newLayout = (new_), .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, \
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = (image_), \
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, (base_), (count_)}})
    // Each layer of the array cleared to its own color.
    VkImageMemoryBarrier to_clear = BARRIER(images[ms], 0, 3, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
        VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_clear);
    const float colors[3][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}};
    for (uint32_t layer = 0; layer < 3; ++layer) {
        VkClearColorValue value;
        memcpy(value.float32, colors[layer], sizeof value.float32);
        VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1};
        vkCmdClearColorImage(command, images[ms], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value, 1, &range);
    }
    // White over the triangle in layer 1, resolved by the pass.
    VkRenderPassBeginInfo draw_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = draw_pass,
        .framebuffer = draw_framebuffer, .renderArea = whole};
    vkCmdBeginRenderPass(command, &draw_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, draw_pipeline);
    vkCmdDraw(command, 3, 1, 0, 0);
    vkCmdEndRenderPass(command);
    // Every layer read as a multisampled array.
    VkImageMemoryBarrier to_read[2] = {
        BARRIER(images[ms], 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT),
        BARRIER(images[ms], 2, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT)};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 2, to_read);
    VkRenderPassBeginInfo read_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = read_pass,
        .framebuffer = read_framebuffer, .renderArea = whole};
    vkCmdBeginRenderPass(command, &read_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, read_pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, read_layout, 0, 1, &set, 0, NULL);
    vkCmdDraw(command, 3, 1, 0, 1);
    vkCmdEndRenderPass(command);
    // The three layers resolved whole, and a rectangle of layer 1 into a cleared image.
    VkImageMemoryBarrier to_resolve[3] = {
        BARRIER(images[ms], 0, 3, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
            VK_ACCESS_TRANSFER_READ_BIT),
        BARRIER(images[layered], 0, 3, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT),
        BARRIER(images[rect_image], 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT)};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 3, to_resolve);
    VkClearColorValue cleared = {.float32 = {0, 0, 0, 0}};
    vkCmdClearColorImage(command, images[rect_image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cleared, 1, &to_resolve[2].subresourceRange);
    VkMemoryBarrier clear_written = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &clear_written, 0, NULL, 0, NULL);
    VkImageResolve all_layers = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 3}, .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 3},
        .extent = {side, side, 1}};
    vkCmdResolveImage(command, images[ms], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images[layered], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
        &all_layers);
    enum { rx = 4, ry = 2, rw = 8, rh = 10, dx = 3, dy = 5 };
    VkImageResolve part = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 1}, .srcOffset = {rx, ry, 0},
        .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffset = {dx, dy, 0}, .extent = {rw, rh, 1}};
    vkCmdResolveImage(command, images[ms], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images[rect_image], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        1, &part);
    VkImageMemoryBarrier to_copy[2] = {
        BARRIER(images[layered], 0, 3, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
        BARRIER(images[rect_image], 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT)};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 2, to_copy);
    // Read back: the pass's resolve, the reading pass's output, the three resolved layers and
    // the rectangle's image.
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    region.bufferOffset = 0;
    vkCmdCopyImageToBuffer(command, images[pass_resolve], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    region.bufferOffset = texels;
    vkCmdCopyImageToBuffer(command, images[out], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    region.bufferOffset = 2 * texels;
    region.imageSubresource.layerCount = 3;
    vkCmdCopyImageToBuffer(command, images[layered], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    region.bufferOffset = 5 * texels;
    region.imageSubresource.layerCount = 1;
    vkCmdCopyImageToBuffer(command, images[rect_image], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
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

    // Vulkan's standard 4x sample positions; sample i of texel (x, y) is covered when
    // x + y < 16 there.
    const float positions[4][2] = {{0.375f, 0.125f}, {0.875f, 0.375f}, {0.125f, 0.625f}, {0.625f, 0.875f}};
    const uint8_t *resolved = readback.mapped, *read = readback.mapped + texels, *layers = readback.mapped + 2 * texels,
                  *rect = readback.mapped + 5 * texels;
    // Layer 1's resolved texel at (x, y): white over its covered samples, green elsewhere.
    #define COVERED(x_, y_, i_) ((x_) + positions[i_][0] + (y_) + positions[i_][1] < side)
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            const int at = y * side + x;
            int covered = 0;
            for (int i = 0; i < 4; ++i) covered += COVERED(x, y, i);
            const int mean = (covered * 255 + 2) / 4;
            const int want1[4] = {mean, 255, mean, 255};
            for (int c = 0; c < 4; ++c) {
                if (abs(resolved[at * 4 + c] - want1[c]) > 1) fail("pass resolve of layer 1", at * 4 + c, resolved[at * 4 + c], want1[c]);
                if (abs(layers[(side * side + at) * 4 + c] - want1[c]) > 1)
                    fail("vkCmdResolveImage of layer 1", at * 4 + c, layers[(side * side + at) * 4 + c], want1[c]);
                const uint8_t want0 = (uint8_t)(colors[0][c] * 255), want2 = (uint8_t)(colors[2][c] * 255);
                if (layers[at * 4 + c] != want0) fail("vkCmdResolveImage of layer 0", at * 4 + c, layers[at * 4 + c], want0);
                if (layers[(2 * side * side + at) * 4 + c] != want2)
                    fail("vkCmdResolveImage of layer 2", at * 4 + c, layers[(2 * side * side + at) * 4 + c], want2);
            }
            // The reading pass: layer 1's samples 0 and 3, layer 2's blue, layer 0's red.
            const int want_read[4] = {COVERED(x, y, 0) ? 255 : 0, COVERED(x, y, 3) ? 255 : 0, 255, 255};
            for (int c = 0; c < 4; ++c)
                if (read[at * 4 + c] != want_read[c]) fail("samples read", at * 4 + c, read[at * 4 + c], want_read[c]);
            // The rectangle: layer 1's texel it maps from, its clear outside.
            const int inside = x >= dx && x < dx + rw && y >= dy && y < dy + rh;
            int want_rect[4] = {0, 0, 0, 0};
            if (inside) {
                const int sx = x - dx + rx, sy = y - dy + ry;
                int n = 0;
                for (int i = 0; i < 4; ++i) n += COVERED(sx, sy, i);
                const int m = (n * 255 + 2) / 4;
                want_rect[0] = m, want_rect[1] = 255, want_rect[2] = m, want_rect[3] = 255;
            }
            for (int c = 0; c < 4; ++c)
                if (abs(rect[at * 4 + c] - want_rect[c]) > 1) fail("rectangle resolve", at * 4 + c, rect[at * 4 + c], want_rect[c]);
        }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, draw_pipeline, NULL);
    vkDestroyPipeline(dev, read_pipeline, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, draw_fragment, NULL);
    vkDestroyShaderModule(dev, read_fragment, NULL);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroySampler(dev, sampler, NULL);
    vkDestroyPipelineLayout(dev, draw_layout, NULL);
    vkDestroyPipelineLayout(dev, read_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyFramebuffer(dev, draw_framebuffer, NULL);
    vkDestroyFramebuffer(dev, read_framebuffer, NULL);
    vkDestroyRenderPass(dev, draw_pass, NULL);
    vkDestroyRenderPass(dev, read_pass, NULL);
    vkDestroyImageView(dev, layer_view, NULL);
    vkDestroyImageView(dev, array_view, NULL);
    vkDestroyImageView(dev, resolve_view, NULL);
    vkDestroyImageView(dev, out_view, NULL);
    for (int k = 0; k < image_count; ++k) {
        vkDestroyImage(dev, images[k], NULL);
        vkFreeMemory(dev, image_memory[k], NULL);
    }
    vkDestroyBuffer(dev, readback.buffer, NULL);
    vkFreeMemory(dev, readback.memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("multisampled arrays: layers cleared, rendered, read and resolved\n");
    return 0;
}
