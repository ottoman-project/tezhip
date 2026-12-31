// A render pass of four subpasses on a Vulkan driver, every result checked. Attachments: an
// albedo and a factor color image and a depth image (a G-buffer), a 4x multisampled color
// image, and an output image.
//  - Subpass 0 clears the G-buffer and draws its left half: albedo (1, 0.5, 0, 1), factor
//    (0.25, 0, 0, 1), depth 0.25.
//  - Subpass 1 clears the multisampled image and draws a yellow triangle over its top-left
//    half, whose edge leaves texels of mixed samples.
//  - Subpass 2 reads all four as input attachments, the multisampled one per sample, and
//    draws over the output's left three quarters: red albedo.r times factor.r, green the
//    depth, blue the mean of the samples' red, alpha albedo.g. The output is first used
//    here, so its clear (0, 0, 1, 1) shows in the last quarter.
//  - Subpass 3 draws a green square into the albedo image again, which keeps what subpass 0
//    drew around it.
// The output and the albedo image are read back.
//
// TEZHIP_INPUT_ARRAY=1 lays albedo and factor out as an array of two input attachments
// (COMBINE.frag.spv then reads them so: subpass_combine_array.frag).
//
// usage: vulkan_subpass MSAA.vert.spv MSAA.frag.spv GBUFFER.frag.spv FULLSCREEN.vert.spv COMBINE.frag.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include "renderpass2.h"

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 32, drawn_columns = 24, square_at = 2, square_side = 4 };
enum { albedo_index, factor_index, depth_index, coverage_index, output_index, attachment_count };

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
static Image make_image(VkFormat format, VkSampleCountFlagBits samples, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
        .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = samples, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage};
    Image result;
    CHECK(vkCreateImage(dev, &info, NULL, &result.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, result.image, &req);
    result.memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, result.image, result.memory, 0));
    VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = result.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {aspect, 0, 1, 0, 1}};
    CHECK(vkCreateImageView(dev, &view, NULL, &result.view));
    return result;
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

// The push constants of tests/vulkan/msaa.vert: color, three corners in clip space, depth.
typedef struct { float color[4]; float corners[6]; float depth; } Triangle;

static int failures;
static void expect(const char *what, int x, int y, const uint8_t *got, const uint8_t want[4], int tolerance) {
    for (int c = 0; c < 4; ++c)
        if (got[c] + tolerance < want[c] || got[c] > want[c] + tolerance) {
            if (failures++ < 12)
                fprintf(stderr, "%s at (%d, %d): (%u, %u, %u, %u), expected (%u, %u, %u, %u)\n", what, x, y, got[0], got[1], got[2],
                    got[3], want[0], want[1], want[2], want[3]);
            return;
        }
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip subpass",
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
    // With TEZHIP_RENDERPASS2, the passes go through VK_KHR_create_renderpass2 (renderpass2.h).
    renderpass2_choose();
    const char *device_names[4];
    uint32_t name_count = 0;
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) device_names[name_count++] = "VK_KHR_portability_subset";
    for (int k = 0; use_renderpass2 && k < 3; ++k) {
        if (!has_extension(device_extensions, device_count, renderpass2_extensions[k])) { fprintf(stderr, "no %s\n", renderpass2_extensions[k]); return 1; }
        device_names[name_count++] = renderpass2_extensions[k];
    }
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = name_count, .ppEnabledExtensionNames = device_names};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    if (!renderpass2_load(dev)) { fprintf(stderr, "no VK_KHR_create_renderpass2 commands\n"); return 1; }
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    const VkFormat rgba = VK_FORMAT_R8G8B8A8_UNORM, depth_format = VK_FORMAT_D32_SFLOAT;
    const VkImageUsageFlags input = VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT, color = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    Image albedo = make_image(rgba, VK_SAMPLE_COUNT_1_BIT, color | input | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    Image factor = make_image(rgba, VK_SAMPLE_COUNT_1_BIT, color | input, VK_IMAGE_ASPECT_COLOR_BIT);
    Image depth = make_image(depth_format, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | input,
        VK_IMAGE_ASPECT_DEPTH_BIT);
    Image coverage = make_image(rgba, VK_SAMPLE_COUNT_4_BIT, color | input, VK_IMAGE_ASPECT_COLOR_BIT);
    Image output = make_image(rgba, VK_SAMPLE_COUNT_1_BIT, color | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);

    // The render pass.
    const VkAttachmentLoadOp clear = VK_ATTACHMENT_LOAD_OP_CLEAR;
    const VkAttachmentStoreOp store = VK_ATTACHMENT_STORE_OP_STORE, discard = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    const VkAttachmentLoadOp ignore = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    VkAttachmentDescription attachments[attachment_count] = {
        {0, rgba, VK_SAMPLE_COUNT_1_BIT, clear, store, ignore, discard, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        {0, rgba, VK_SAMPLE_COUNT_1_BIT, clear, discard, ignore, discard, VK_IMAGE_LAYOUT_UNDEFINED,
         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {0, depth_format, VK_SAMPLE_COUNT_1_BIT, clear, discard, ignore, discard, VK_IMAGE_LAYOUT_UNDEFINED,
         VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
        {0, rgba, VK_SAMPLE_COUNT_4_BIT, clear, discard, ignore, discard, VK_IMAGE_LAYOUT_UNDEFINED,
         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {0, rgba, VK_SAMPLE_COUNT_1_BIT, clear, store, ignore, discard, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL}};
    const VkImageLayout writing = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, reading = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkAttachmentReference gbuffer[2] = {{albedo_index, writing}, {factor_index, writing}};
    VkAttachmentReference depth_write = {depth_index, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkAttachmentReference coverage_write = {coverage_index, writing};
    VkAttachmentReference inputs[4] = {{albedo_index, reading}, {factor_index, reading},
        {depth_index, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}, {coverage_index, reading}};
    VkAttachmentReference output_write = {output_index, writing};
    VkAttachmentReference albedo_again = {albedo_index, writing};
    uint32_t keep_output = output_index;
    VkSubpassDescription subpasses[4] = {
        {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 2, .pColorAttachments = gbuffer,
         .pDepthStencilAttachment = &depth_write},
        {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &coverage_write},
        {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .inputAttachmentCount = 4, .pInputAttachments = inputs,
         .colorAttachmentCount = 1, .pColorAttachments = &output_write},
        {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &albedo_again,
         .preserveAttachmentCount = 1, .pPreserveAttachments = &keep_output}};
    // Subpass 2 reads what subpasses 0 and 1 wrote, and the attachments it reads end there,
    // with stores of their own (attachment writes) after the layout transitions.
    const VkPipelineStageFlags draws = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags written = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    const VkPipelineStageFlags reads = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | draws;
    const VkAccessFlags read = VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | written;
    VkSubpassDependency dependencies[6] = {
        {0, 2, draws, reads, written, read, VK_DEPENDENCY_BY_REGION_BIT},
        {1, 2, draws, reads, written, read, VK_DEPENDENCY_BY_REGION_BIT},
        {2, 3, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_DEPENDENCY_BY_REGION_BIT},
        {0, 3, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_DEPENDENCY_BY_REGION_BIT},
        {2, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0},
        {3, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0}};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = attachment_count,
        .pAttachments = attachments, .subpassCount = 4, .pSubpasses = subpasses, .dependencyCount = 6, .pDependencies = dependencies};
    VkRenderPass pass;
    CHECK(create_pass(dev, &pass_info, &pass));
    VkImageView views[attachment_count] = {albedo.view, factor.view, depth.view, coverage.view, output.view};
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
        .attachmentCount = attachment_count, .pAttachments = views, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));

    // The input attachments' set: four bindings, or (TEZHIP_INPUT_ARRAY) albedo and factor as an
    // array of two at binding 0, then depth and coverage, which the one write below rolls into.
    const int input_array = getenv("TEZHIP_INPUT_ARRAY") != NULL;
    VkDescriptorSetLayoutBinding bindings[4];
    for (uint32_t b = 0; b < 4; ++b)
        bindings[b] = (VkDescriptorSetLayoutBinding){b, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    if (input_array) {
        bindings[0].descriptorCount = 2;
        bindings[1].binding = 1;
        bindings[2].binding = 2;
    }
    VkDescriptorSetLayoutCreateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = input_array ? 3 : 4, .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_info, NULL, &set_layout));
    VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 4};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
        .poolSizeCount = 1, .pPoolSizes = &pool_size};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSetAllocateInfo set_alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &set_alloc, &set));
    VkDescriptorImageInfo images[4] = {{VK_NULL_HANDLE, albedo.view, reading}, {VK_NULL_HANDLE, factor.view, reading},
        {VK_NULL_HANDLE, depth.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}, {VK_NULL_HANDLE, coverage.view, reading}};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .descriptorCount = 4,
        .descriptorType = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, .pImageInfo = images};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);

    // Pipelines, one for each subpass.
    VkShaderModule triangle_vertex = shader(argv[1]), triangle_fragment = shader(argv[2]), gbuffer_fragment = shader(argv[3]);
    VkShaderModule fullscreen = shader(argv[4]), combine = shader(argv[5]);
    VkPushConstantRange push = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Triangle)};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &push};
    VkPipelineLayout triangle_layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &triangle_layout));
    VkPipelineLayoutCreateInfo combine_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout};
    VkPipelineLayout combine_layout;
    CHECK(vkCreatePipelineLayout(dev, &combine_layout_info, NULL, &combine_layout));
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = triangle_vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .module = gbuffer_fragment, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vertex_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, side, side, 0, 1};
    VkRect2D whole = {{0, 0}, {side, side}};
    VkPipelineViewportStateCreateInfo viewport_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &whole};
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo single = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineMultisampleStateCreateInfo four = single;
    four.rasterizationSamples = VK_SAMPLE_COUNT_4_BIT;
    VkPipelineDepthStencilStateCreateInfo depth_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS};
    VkPipelineColorBlendAttachmentState blends[2] = {{.colorWriteMask = 0xf}, {.colorWriteMask = 0xf}};
    VkPipelineColorBlendStateCreateInfo blend_two = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 2, .pAttachments = blends};
    VkPipelineColorBlendStateCreateInfo blend_one = blend_two;
    blend_one.attachmentCount = 1;
    VkDynamicState dynamic[1] = {VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 1, .pDynamicStates = dynamic};
    VkGraphicsPipelineCreateInfo info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &single, .pDepthStencilState = &depth_state,
        .pColorBlendState = &blend_two, .pDynamicState = &dynamic_state, .layout = triangle_layout, .renderPass = pass, .subpass = 0};
    VkPipeline pipelines[4];
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &info, NULL, &pipelines[0]));
    stages[1].module = triangle_fragment;
    info.subpass = 1;
    info.pMultisampleState = &four;
    info.pDepthStencilState = NULL;
    info.pColorBlendState = &blend_one;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &info, NULL, &pipelines[1]));
    VkPipelineShaderStageCreateInfo combine_stages[2] = {stages[0], stages[1]};
    combine_stages[0].module = fullscreen;
    combine_stages[1].module = combine;
    info.pStages = combine_stages;
    info.subpass = 2;
    info.pMultisampleState = &single;
    info.layout = combine_layout;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &info, NULL, &pipelines[2]));
    info.pStages = stages;
    info.subpass = 3;
    info.layout = triangle_layout;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &info, NULL, &pipelines[3]));

    // Readbacks: the output, then the albedo image.
    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 2 * side * side * 4,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer buffer;
    CHECK(vkCreateBuffer(dev, &buffer_info, NULL, &buffer));
    VkMemoryRequirements buffer_req;
    vkGetBufferMemoryRequirements(dev, buffer, &buffer_req);
    VkDeviceMemory buffer_memory = bind(buffer_req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, buffer, buffer_memory, 0));
    uint8_t *mapped;
    CHECK(vkMapMemory(dev, buffer_memory, 0, VK_WHOLE_SIZE, 0, (void **)&mapped));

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
    VkClearValue clears[attachment_count] = {{.color = {{0, 0, 0, 1}}}, {.color = {{0.5f, 0.5f, 0.5f, 1}}}, {.depthStencil = {1, 0}},
        {.color = {{0, 0, 0, 1}}}, {.color = {{0, 0, 1, 1}}}};
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
        .framebuffer = framebuffer, .renderArea = whole, .clearValueCount = attachment_count, .pClearValues = clears};
    const VkShaderStageFlags pushed = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    begin_pass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    // Subpass 0: the left half, as two triangles.
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[0]);
    vkCmdSetScissor(command, 0, 1, &whole);
    Triangle left[2] = {{{1, 0.5f, 0, 1}, {-1, -1, 0, -1, -1, 1}, 0.25f}, {{1, 0.5f, 0, 1}, {0, -1, 0, 1, -1, 1}, 0.25f}};
    for (int k = 0; k < 2; ++k) {
        vkCmdPushConstants(command, triangle_layout, pushed, 0, sizeof left[k], &left[k]);
        vkCmdDraw(command, 3, 1, 0, 0);
    }
    // Subpass 1: a yellow triangle over the top-left half of the multisampled image.
    next_subpass(command, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[1]);
    vkCmdSetScissor(command, 0, 1, &whole);
    Triangle yellow = {{1, 1, 0, 1}, {-1, -1, 1, -1, -1, 1}, 0.5f};
    vkCmdPushConstants(command, triangle_layout, pushed, 0, sizeof yellow, &yellow);
    vkCmdDraw(command, 3, 1, 0, 0);
    // Subpass 2: the inputs combined over the left three quarters.
    next_subpass(command, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[2]);
    VkRect2D drawn = {{0, 0}, {drawn_columns, side}};
    vkCmdSetScissor(command, 0, 1, &drawn);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, combine_layout, 0, 1, &set, 0, NULL);
    vkCmdDraw(command, 3, 1, 0, 0);
    // Subpass 3: a green square on the albedo image.
    next_subpass(command, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[3]);
    VkRect2D square = {{square_at, square_at}, {square_side, square_side}};
    vkCmdSetScissor(command, 0, 1, &square);
    Triangle green = {{0, 1, 0, 1}, {-1, -1, 3, -1, -1, 3}, 0.5f};
    vkCmdPushConstants(command, triangle_layout, pushed, 0, sizeof green, &green);
    vkCmdDraw(command, 3, 1, 0, 0);
    end_pass(command);
    VkBufferImageCopy copies[2] = {{.bufferOffset = 0, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {side, side, 1}}, {.bufferOffset = side * side * 4, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
        .imageExtent = {side, side, 1}}};
    vkCmdCopyImageToBuffer(command, output.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copies[0]);
    vkCmdCopyImageToBuffer(command, albedo.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copies[1]);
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

    // The output: inside the drawn columns, (albedo.r * factor.r, depth, mean coverage,
    // albedo.g); beyond them, its clear. Coverage is 1 wholly inside the yellow triangle
    // (x + y <= 30), 0 wholly outside (x + y >= 32), and in between at its edge.
    int mixed = 0;
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        const uint8_t *got = mapped + 4 * (y * side + x);
        if (x >= drawn_columns) {
            const uint8_t blue[4] = {0, 0, 255, 255};
            expect("output's clear", x, y, got, blue, 0);
            continue;
        }
        const int left_half = x < side / 2;
        const uint8_t coverage_mean = x + y <= 30 ? 255 : x + y >= 32 ? 0 : got[2];
        const uint8_t want[4] = {left_half ? 64 : 0, left_half ? 64 : 255, coverage_mean, left_half ? 128 : 0};
        expect("output", x, y, got, want, 1);
        if (x + y == 31 && got[2] > 1 && got[2] < 254) mixed += 1;
    }
    if (mixed < 16) { fprintf(stderr, "only %d output texels read mixed samples\n", mixed); failures++; }
    // The albedo image: subpass 0's left half and clear, and subpass 3's square.
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        const uint8_t *got = mapped + side * side * 4 + 4 * (y * side + x);
        const int in_square = x >= square_at && x < square_at + square_side && y >= square_at && y < square_at + square_side;
        const uint8_t green[4] = {0, 255, 0, 255}, orange[4] = {255, 128, 0, 255}, black[4] = {0, 0, 0, 255};
        expect("albedo", x, y, got, in_square ? green : x < side / 2 ? orange : black, 1);
    }
    printf("subpass: %d edge texels read mixed samples\n", mixed);

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyBuffer(dev, buffer, NULL);
    vkFreeMemory(dev, buffer_memory, NULL);
    for (int k = 0; k < 4; ++k) vkDestroyPipeline(dev, pipelines[k], NULL);
    vkDestroyPipelineLayout(dev, triangle_layout, NULL);
    vkDestroyPipelineLayout(dev, combine_layout, NULL);
    vkDestroyShaderModule(dev, triangle_vertex, NULL);
    vkDestroyShaderModule(dev, triangle_fragment, NULL);
    vkDestroyShaderModule(dev, gbuffer_fragment, NULL);
    vkDestroyShaderModule(dev, fullscreen, NULL);
    vkDestroyShaderModule(dev, combine, NULL);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    Image all[5] = {albedo, factor, depth, coverage, output};
    for (int k = 0; k < 5; ++k) {
        vkDestroyImageView(dev, all[k].view, NULL);
        vkDestroyImage(dev, all[k].image, NULL);
        vkFreeMemory(dev, all[k].memory, NULL);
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
    printf("subpass: every texel matches\n");
    return 0;
}
