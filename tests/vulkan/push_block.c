// A push-constant block of 256 bytes (maxPushConstantsSize; Tezhip Metal's, 128 on host Vulkan) on a
// Vulkan driver, every word and texel checked:
//  - a dispatch copies the block's 64 words (pushed in two halves: 1000 + i) into buffer A; then word
//    50 alone is pushed again (7777) and a second dispatch copies the block into buffer B, which so
//    differs from A in word 50 alone;
//  - on a 16x16 RGBA8 target cleared to zeros, a triangle past every edge (its vertex stage reading
//    word 40, 2.0, which it takes back) draws the left half (its scissor) in the color words 60-63
//    give (255, 0, 0, 255), then, those four words alone pushed again (0, 255, 0, 255), the right half.
// Where the device's limit is below 256 bytes, the test says so and passes.
//
// usage: vulkan_push_block push_block.comp.spv push_block.vert.spv push_block.frag.spv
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

static VkShaderModule load_module(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) { fprintf(stderr, "cannot open %s\n", path); exit(1); }
    fseek(file, 0, SEEK_END);
    const size_t length = (size_t)ftell(file);
    fseek(file, 0, SEEK_SET);
    void *code = malloc(length);
    if (fread(code, 1, length, file) != length) exit(1);
    fclose(file);
    VkShaderModuleCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = length, .pCode = code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(dev, &info, NULL, &module));
    free(code);
    return module;
}

int main(int argc, char **argv) {
    if (argc != 4) { fprintf(stderr, "usage: vulkan_push_block COMP VERT FRAG\n"); return 2; }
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip push blocks",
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
    const int subset = has_extension(device_extensions, device_count, "VK_KHR_portability_subset");
    free(device_extensions);
    const char *device_names[2];
    uint32_t name_count = 0;
    if (subset) device_names[name_count++] = "VK_KHR_portability_subset";
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = NULL,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info, .enabledExtensionCount = name_count,
        .ppEnabledExtensionNames = device_names};
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);



    if (props.limits.maxPushConstantsSize < 256) {
        printf("push blocks: maxPushConstantsSize %u, below 256, on %s\n", props.limits.maxPushConstantsSize, props.deviceName);
        vkDestroyDevice(dev, NULL);
        vkDestroyInstance(instance, NULL);
        return 0;
    }
    const uint32_t side = 16;
    // The two output buffers, and the readback of the target.
    Buffer copies[2] = {make_buffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), make_buffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)};
    Buffer readback = make_buffer(4 * side * side, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, image, &req);
    VkDeviceMemory image_memory = allocate(req.size, req.memoryTypeBits, 0);
    CHECK(vkBindImageMemory(dev, image, image_memory, 0));
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &view));
    VkAttachmentDescription attachment = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkAttachmentReference reference = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &reference};
    VkSubpassDependency dependency = {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
        .pAttachments = &attachment, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &dependency};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
        .attachmentCount = 1, .pAttachments = &view, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));

    // The compute pipeline: the block, and the output buffer at set 0.
    VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo set_layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
        .pBindings = &binding};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_layout_info, NULL, &set_layout));
    VkPushConstantRange compute_range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 256};
    VkPipelineLayoutCreateInfo compute_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &compute_range};
    VkPipelineLayout compute_layout;
    CHECK(vkCreatePipelineLayout(dev, &compute_layout_info, NULL, &compute_layout));
    VkShaderModule kernel = load_module(argv[1]), vertex = load_module(argv[2]), fragment = load_module(argv[3]);
    VkComputePipelineCreateInfo compute_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = kernel, .pName = "main"}, .layout = compute_layout};
    VkPipeline compute_pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &compute_info, NULL, &compute_pipeline));
    VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2, .poolSizeCount = 1,
        .pPoolSizes = &pool_size};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    const VkDescriptorSetLayout set_layouts[2] = {set_layout, set_layout};
    VkDescriptorSetAllocateInfo allocate_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 2, .pSetLayouts = set_layouts};
    VkDescriptorSet sets[2];
    CHECK(vkAllocateDescriptorSets(dev, &allocate_info, sets));
    for (int k = 0; k < 2; ++k) {
        VkDescriptorBufferInfo out_info = {copies[k].buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[k], .dstBinding = 0, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &out_info};
        vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);
    }

    // The graphics pipeline: both stages read the one block.
    VkPushConstantRange graphics_range = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 256};
    VkPipelineLayoutCreateInfo graphics_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &graphics_range};
    VkPipelineLayout graphics_layout;
    CHECK(vkCreatePipelineLayout(dev, &graphics_layout_info, NULL, &graphics_layout));
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vertex_input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, side, side, 0, 1};
    VkPipelineViewportStateCreateInfo viewport_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f};
    VkPipelineMultisampleStateCreateInfo multisample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend_attachment = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blend = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend_attachment};
    const VkDynamicState scissor_state = VK_DYNAMIC_STATE_SCISSOR;
    VkPipelineDynamicStateCreateInfo dynamic_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 1,
        .pDynamicStates = &scissor_state};
    VkGraphicsPipelineCreateInfo graphics_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pColorBlendState = &blend, .pDynamicState = &dynamic_info,
        .layout = graphics_layout, .renderPass = pass};
    VkPipeline graphics_pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &graphics_info, NULL, &graphics_pipeline));

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    // The dispatches: the whole block in two halves, then word 50 alone.
    uint32_t words[64];
    for (int i = 0; i < 64; ++i) words[i] = 1000 + (uint32_t)i;
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, compute_pipeline);
    vkCmdPushConstants(command, compute_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 128, &words[0]);
    vkCmdPushConstants(command, compute_layout, VK_SHADER_STAGE_COMPUTE_BIT, 128, 128, &words[32]);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, compute_layout, 0, 1, &sets[0], 0, NULL);
    vkCmdDispatch(command, 1, 1, 1);
    const uint32_t changed = 7777;
    vkCmdPushConstants(command, compute_layout, VK_SHADER_STAGE_COMPUTE_BIT, 200, 4, &changed);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, compute_layout, 0, 1, &sets[1], 0, NULL);
    vkCmdDispatch(command, 1, 1, 1);
    // The draws: the whole block (the color red, word 40 2.0), then words 60-63 alone (green).
    uint32_t block[64] = {0};
    const float shift = 2.0f;
    memcpy(&block[40], &shift, 4);
    block[60] = 255; block[63] = 255;
    VkClearValue clear = {.color = {.float32 = {0.0f, 0.0f, 0.0f, 0.0f}}};
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
        .framebuffer = framebuffer, .renderArea = {{0, 0}, {side, side}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, graphics_pipeline);
    vkCmdPushConstants(command, graphics_layout, graphics_range.stageFlags, 0, 256, block);
    const VkRect2D halves[2] = {{{0, 0}, {side / 2, side}}, {{side / 2, 0}, {side / 2, side}}};
    vkCmdSetScissor(command, 0, 1, &halves[0]);
    vkCmdDraw(command, 3, 1, 0, 0);
    const uint32_t green[4] = {0, 255, 0, 255};
    vkCmdPushConstants(command, graphics_layout, graphics_range.stageFlags, 240, 16, green);
    vkCmdSetScissor(command, 0, 1, &halves[1]);
    vkCmdDraw(command, 3, 1, 0, 0);
    vkCmdEndRenderPass(command);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
        &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    int failures = 0;
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < 64; ++i) {
            const uint32_t want = k == 1 && i == 50 ? 7777u : 1000u + (uint32_t)i;
            if (copies[k].words[i] != want && failures++ < 8) fprintf(stderr, "copy %d word %d: %u, expected %u\n", k, i, copies[k].words[i], want);
        }
    }
    for (uint32_t p = 0; p < side * side; ++p) {
        const uint32_t want = p % side < side / 2 ? 0xff0000ffu : 0xff00ff00u;
        if (readback.words[p] != want && failures++ < 16)
            fprintf(stderr, "texel (%u, %u): 0x%08x, expected 0x%08x\n", p % side, p / side, readback.words[p], want);
    }

    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, graphics_pipeline, NULL);
    vkDestroyPipeline(dev, compute_pipeline, NULL);
    vkDestroyPipelineLayout(dev, graphics_layout, NULL);
    vkDestroyPipelineLayout(dev, compute_layout, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    VkShaderModule modules[3] = {kernel, vertex, fragment};
    for (int k = 0; k < 3; ++k) vkDestroyShaderModule(dev, modules[k], NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, image, NULL);
    vkFreeMemory(dev, image_memory, NULL);
    Buffer buffers[3] = {copies[0], copies[1], readback};
    for (int k = 0; k < 3; ++k) { vkDestroyBuffer(dev, buffers[k].buffer, NULL); vkFreeMemory(dev, buffers[k].memory, NULL); }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (failures) { fprintf(stderr, "%d words or texels wrong\n", failures); return 1; }
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    printf("push blocks: 256 bytes, compute and graphics, updated in part, on %s\n", props.deviceName);
    return 0;
}
