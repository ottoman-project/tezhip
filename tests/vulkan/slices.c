// Rendering into a 3D image's depth slices on a Vulkan driver (VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT,
// Vulkan 1.1's VK_KHR_maintenance1): an 8x8x4 RGBA8 image of two levels, cleared gray, then
//  - slice 2 of level 0 through a 2D view: cleared red as the pass loads, the left half drawn green;
//  - slices 0 and 1 of level 0 through a 2D-array view in a framebuffer of two layers: cleared blue
//    as the pass loads, then a quarter of slice 1 cleared yellow (vkCmdClearAttachments);
//  - slice 3 of level 0 through a 2D view as the resolve attachment of a 4x multisampled image
//    cleared cyan;
//  - slice 1 of level 1 (4x4x2) through a 2D view, by vkCmdBeginRendering where the driver has
//    dynamic rendering (else a render pass): cleared white as it loads.
// Both levels are copied out and every texel checked; level 1's slice 0 keeps its gray.
//
// usage: vulkan_slices FULLSCREEN.vert.spv GREEN.frag.spv
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 8, depth = 4 };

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

static int has_extension(const VkExtensionProperties *list, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; ++i) if (!strcmp(list[i].extensionName, name)) return 1;
    return 0;
}

static VkImageView view_of(VkImage image, VkImageViewType type, uint32_t level, uint32_t slice, uint32_t slices) {
    VkImageViewCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = type,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, slice, slices}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &info, NULL, &view));
    return view;
}

// A pass of one color attachment loaded by clearing (and with `samples` > 1 a resolve attachment).
static VkRenderPass pass_of(VkSampleCountFlagBits samples) {
    VkAttachmentDescription attachments[2] = {
        {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = samples, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = samples > 1 ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_GENERAL,
            .finalLayout = VK_IMAGE_LAYOUT_GENERAL}};
    VkAttachmentReference color = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, resolve = {1, VK_IMAGE_LAYOUT_GENERAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color, .pResolveAttachments = samples > 1 ? &resolve : NULL};
    VkSubpassDependency after = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0};
    VkRenderPassCreateInfo info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = samples > 1 ? 2 : 1,
        .pAttachments = attachments, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &after};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &info, NULL, &pass));
    return pass;
}

static VkFramebuffer framebuffer_of(VkRenderPass pass, const VkImageView *views, uint32_t count, uint32_t size, uint32_t layers) {
    VkFramebufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = count,
        .pAttachments = views, .width = size, .height = size, .layers = layers};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &info, NULL, &framebuffer));
    return framebuffer;
}

static void begin_pass(VkCommandBuffer command, VkRenderPass pass, VkFramebuffer framebuffer, uint32_t size, VkClearColorValue color) {
    VkClearValue clear = {.color = color};
    VkRenderPassBeginInfo info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {size, size}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(command, &info, VK_SUBPASS_CONTENTS_INLINE);
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s FULLSCREEN.vert.spv GREEN.frag.spv\n", argv[0]); return 2; }
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *extensions = calloc(count ? count : 1, sizeof *extensions);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, extensions));
    const char *portability = "VK_KHR_portability_enumeration";
    const int portable = has_extension(extensions, count, portability);
    free(extensions);
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
    VkInstanceCreateInfo create = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .flags = portable ? VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR : 0, .pApplicationInfo = &app,
        .enabledExtensionCount = portable ? 1 : 0, .ppEnabledExtensionNames = &portability};
    VkInstance instance;
    CHECK(vkCreateInstance(&create, NULL, &instance));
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
    const char *names[3];
    uint32_t name_count = 0;
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) names[name_count++] = "VK_KHR_portability_subset";
    const int dynamic = has_extension(device_extensions, device_count, "VK_KHR_dynamic_rendering");
    if (dynamic) {
        names[name_count++] = "VK_KHR_dynamic_rendering";
        if (has_extension(device_extensions, device_count, "VK_KHR_depth_stencil_resolve")) names[name_count++] = "VK_KHR_depth_stencil_resolve";
    }
    free(device_extensions);
    VkPhysicalDeviceDynamicRenderingFeaturesKHR rendering = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR,
        .dynamicRendering = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = dynamic ? &rendering : NULL, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    PFN_vkCmdBeginRenderingKHR begin_rendering = dynamic ? (PFN_vkCmdBeginRenderingKHR)vkGetDeviceProcAddr(dev, "vkCmdBeginRenderingKHR") : NULL;
    PFN_vkCmdEndRenderingKHR end_rendering = dynamic ? (PFN_vkCmdEndRenderingKHR)vkGetDeviceProcAddr(dev, "vkCmdEndRenderingKHR") : NULL;

    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT,
        .imageType = VK_IMAGE_TYPE_3D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {side, side, depth}, .mipLevels = 2, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            VK_IMAGE_USAGE_SAMPLED_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VkImageFormatProperties limits;
    CHECK(vkGetPhysicalDeviceImageFormatProperties(adapter, image_info.format, image_info.imageType, image_info.tiling, image_info.usage,
        image_info.flags, &limits));
    VkImage volume;
    CHECK(vkCreateImage(dev, &image_info, NULL, &volume));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, volume, &req);
    CHECK(vkBindImageMemory(dev, volume, bind(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), 0));
    VkImageCreateInfo samples_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_4_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VkImage multisampled;
    CHECK(vkCreateImage(dev, &samples_info, NULL, &multisampled));
    vkGetImageMemoryRequirements(dev, multisampled, &req);
    CHECK(vkBindImageMemory(dev, multisampled, bind(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), 0));
    VkImageViewCreateInfo samples_view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = multisampled,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView samples_view;
    CHECK(vkCreateImageView(dev, &samples_view_info, NULL, &samples_view));

    const VkImageView slice2 = view_of(volume, VK_IMAGE_VIEW_TYPE_2D, 0, 2, 1);
    const VkImageView slices01 = view_of(volume, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, 0, 2);
    const VkImageView slice3 = view_of(volume, VK_IMAGE_VIEW_TYPE_2D, 0, 3, 1);
    const VkImageView level1 = view_of(volume, VK_IMAGE_VIEW_TYPE_2D, 1, 1, 1);
    const VkRenderPass pass = pass_of(VK_SAMPLE_COUNT_1_BIT), resolving = pass_of(VK_SAMPLE_COUNT_4_BIT);
    const VkFramebuffer slice2_fb = framebuffer_of(pass, &slice2, 1, side, 1);
    const VkFramebuffer slices01_fb = framebuffer_of(pass, &slices01, 1, side, 2);
    const VkImageView resolve_views[2] = {samples_view, slice3};
    const VkFramebuffer slice3_fb = framebuffer_of(resolving, resolve_views, 2, side, 1);
    const VkFramebuffer level1_fb = dynamic ? VK_NULL_HANDLE : framebuffer_of(pass, &level1, 1, side / 2, 1);

    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = shader(argv[1]),
            .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = shader(argv[2]),
            .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo input = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, side, side, 0, 1};
    VkRect2D left = {{0, 0}, {side / 2, side}};
    VkPipelineViewportStateCreateInfo viewports = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
        .pViewports = &viewport, .scissorCount = 1, .pScissors = &left};
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo multisample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blending = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1,
        .pAttachments = &blend};
    VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &input, .pInputAssemblyState = &assembly, .pViewportState = &viewports,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pColorBlendState = &blending, .layout = layout, .renderPass = pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));

    const VkDeviceSize level0_bytes = side * side * depth * 4, level1_bytes = (side / 2) * (side / 2) * (depth / 2) * 4;
    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = level0_bytes + level1_bytes,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer readback;
    CHECK(vkCreateBuffer(dev, &buffer_info, NULL, &readback));
    VkMemoryRequirements buffer_req;
    vkGetBufferMemoryRequirements(dev, readback, &buffer_req);
    VkDeviceMemory readback_memory = bind(buffer_req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, readback, readback_memory, 0));

    VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(dev, &pool_info, NULL, &pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    const VkImageSubresourceRange everything = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 0, 1};
    VkImageMemoryBarrier to_transfer = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = volume, .subresourceRange = everything};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_transfer);
    const VkClearColorValue gray = {.float32 = {0.5f, 0.5f, 0.5f, 1}};
    vkCmdClearColorImage(command, volume, VK_IMAGE_LAYOUT_GENERAL, &gray, 1, &everything);
    VkMemoryBarrier cleared = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 1, &cleared, 0, NULL, 0, NULL);

    begin_pass(command, pass, slice2_fb, side, (VkClearColorValue){.float32 = {1, 0, 0, 1}});
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdDraw(command, 3, 1, 0, 0);
    vkCmdEndRenderPass(command);
    begin_pass(command, pass, slices01_fb, side, (VkClearColorValue){.float32 = {0, 0, 1, 1}});
    VkClearAttachment yellow = {VK_IMAGE_ASPECT_COLOR_BIT, 0, {.color = {.float32 = {1, 1, 0, 1}}}};
    VkClearRect quarter = {{{side / 2, side / 2}, {side / 2, side / 2}}, 1, 1};
    vkCmdClearAttachments(command, 1, &yellow, 1, &quarter);
    vkCmdEndRenderPass(command);
    begin_pass(command, resolving, slice3_fb, side, (VkClearColorValue){.float32 = {0, 1, 1, 1}});
    vkCmdEndRenderPass(command);
    const VkClearColorValue white = {.float32 = {1, 1, 1, 1}};
    if (dynamic) {
        VkRenderingAttachmentInfoKHR attachment = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR, .imageView = level1,
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue = {.color = white}};
        VkRenderingInfoKHR info = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO_KHR, .renderArea = {{0, 0}, {side / 2, side / 2}},
            .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &attachment};
        begin_rendering(command, &info);
        end_rendering(command);
    } else {
        begin_pass(command, pass, level1_fb, side / 2, white);
        vkCmdEndRenderPass(command);
    }
    VkMemoryBarrier rendered = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &rendered, 0, NULL,
        0, NULL);
    VkBufferImageCopy regions[2] = {
        {.bufferOffset = 0, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, depth}},
        {.bufferOffset = level0_bytes, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1}, .imageExtent = {side / 2, side / 2, depth / 2}}};
    vkCmdCopyImageToBuffer(command, volume, VK_IMAGE_LAYOUT_GENERAL, readback, 2, regions);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    const uint32_t *texels;
    CHECK(vkMapMemory(dev, readback_memory, 0, VK_WHOLE_SIZE, 0, (void **)&texels));
    // RGBA8 words, red in the low byte; gray is 0.5 (128, or 127 by another rounding).
    const uint32_t red = 0xff0000ff, green = 0xff00ff00, blue = 0xffff0000, yellow_word = 0xff00ffff, cyan = 0xffffff00,
        white_word = 0xffffffff;
    int wrong = 0;
    for (int level = 0; level < 2; ++level) {
        const int size = side >> level, slices = depth >> level;
        const uint32_t *at = texels + (level ? level0_bytes / 4 : 0);
        for (int z = 0; z < slices; ++z)
            for (int y = 0; y < size; ++y)
                for (int x = 0; x < size; ++x) {
                    const uint32_t got = at[(z * size + y) * size + x];
                    uint32_t want = 0;
                    int gray_texel = 0;
                    if (level == 0 && z == 2) want = x < size / 2 ? green : red;
                    else if (level == 0 && z == 0) want = blue;
                    else if (level == 0 && z == 1) want = x >= size / 2 && y >= size / 2 ? yellow_word : blue;
                    else if (level == 0 && z == 3) want = cyan;
                    else if (level == 1 && z == 1) want = white_word;
                    else gray_texel = 1;
                    const int ok = gray_texel ? (got == 0xff808080 || got == 0xff7f7f7f) : got == want;
                    if (!ok) {
                        if (wrong < 8) fprintf(stderr, "level %d slice %d (%d, %d): 0x%08x, expected 0x%08x\n", level, z, x, y, got,
                            gray_texel ? 0xff808080 : want);
                        ++wrong;
                    }
                }
    }
    if (wrong) { fprintf(stderr, "%d texels wrong\n", wrong); return 1; }
    printf("slices: 3D slices rendered by a 2D view, a layered 2D-array view, a resolve and %s\n",
        dynamic ? "dynamic rendering" : "a render pass");
    vkDestroyDevice(dev, NULL);
    vkDestroyInstance(instance, NULL);
    return 0;
}
