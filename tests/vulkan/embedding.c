// The embedding ABI (include/tezhip/embedding.h) on libtezhip_vulkan called directly, as a
// host that embeds Tezhip does: no loader, and direct ICD handles.
//
// Metal target:
//  - Shared pages. The granule is the host page size. A size of zero or one that is not a
//    multiple of it is refused with the output cleared. An allocation is page-aligned and
//    zeroed, maps at its own address, and backs the vertex buffer and the readback buffer.
//    Its lease keeps the pages after the Vulkan memory and the device are gone.
//  - Display surfaces. A 32x32 B8G8R8A8_UNORM attachment on IOSurface memory, cleared to
//    blue with its left half drawn from vertices in shared pages. Each frame is checked twice:
//    in a copy to shared pages, and in the IOSurface itself, locked on the CPU. Renewing keeps
//    the image, memory and framebuffer, and the same recorded command buffer renders the next
//    frame into a new IOSurface while the previous one keeps its pixels, also after the device
//    is destroyed. v2 recycles the spare only when no lease or IOSurface use count holds it.
//    Misuse is refused: a budget below the image's size, an RGBA image, an image already
//    bound, renewing before binding or through other memory, mapping the memory, and binding
//    another image or a buffer to it.
// Host Vulkan target (TEZHIP_VULKAN_TARGET=vulkan): the granule is zero and both allocations
// report VK_ERROR_FEATURE_NOT_PRESENT.
//
// usage: vulkan_embedding VERT.spv FRAG.spv (tests/vulkan/fans.vert and .frag)
#define VK_NO_PROTOTYPES
#include <IOSurface/IOSurfaceRef.h>
#include <tezhip/embedding.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern PFN_vkVoidFunction vk_icdGetInstanceProcAddr(VkInstance, const char *);

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)
#define EXPECT(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

#define FUNCTIONS(X) \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkEnumerateDeviceExtensionProperties) X(vkCreateDevice) \
    X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkBindBufferMemory) X(vkCreateImage) \
    X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkBindImageMemory) X(vkMapMemory) X(vkUnmapMemory) \
    X(vkFreeMemory) X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateRenderPass) X(vkDestroyRenderPass) \
    X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCreateShaderModule) X(vkDestroyShaderModule) \
    X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) \
    X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) \
    X(vkEndCommandBuffer) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) \
    X(vkCmdBindVertexBuffers) X(vkCmdDraw) X(vkCmdCopyImageToBuffer) X(vkCmdPipelineBarrier) X(vkCreateFence) \
    X(vkDestroyFence) X(vkResetFences) X(vkWaitForFences) X(vkQueueSubmit)
#define DECLARE(name) static PFN_##name name;
FUNCTIONS(DECLARE)

enum { side = 32, half = side / 2, texel_bytes = 4, vertex_count = 6 };
static const uint32_t vertex_stride = 3 * sizeof(uint32_t); // x and y as floats, then an RGBA8 color
// Little-endian RGBA8 words, as the vertex buffer holds them.
static const uint32_t red = 0xff0000ffu, green = 0xff00ff00u, white = 0xffffffffu, blue = 0xffff0000u;
static const uint32_t bgra_format = 0x42475241u; // 'BGRA', kCVPixelFormatType_32BGRA
static const uint64_t deadline_ns = UINT64_C(10) * 1000000000;

static VkDevice device;
static VkQueue queue;

static VkInstance open_device(void) {
    PFN_vkCreateInstance create_instance = (PFN_vkCreateInstance)vk_icdGetInstanceProcAddr(NULL, "vkCreateInstance");
    EXPECT(create_instance);
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
    VkInstanceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
    VkInstance instance;
    CHECK(create_instance(&info, NULL, &instance));
#define LOAD(name) name = (PFN_##name)vk_icdGetInstanceProcAddr(instance, #name); \
    if (!name) { fprintf(stderr, "vulkan_embedding: no %s\n", #name); exit(1); }
    FUNCTIONS(LOAD)
#undef LOAD
    uint32_t count = 1;
    VkPhysicalDevice physical;
    VkResult listed = vkEnumeratePhysicalDevices(instance, &count, &physical);
    EXPECT((listed == VK_SUCCESS || listed == VK_INCOMPLETE) && count == 1);
    // The portability subset must be enabled when the device offers it.
    uint32_t extension_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(physical, NULL, &extension_count, NULL));
    VkExtensionProperties *extensions = calloc(extension_count ? extension_count : 1, sizeof *extensions);
    EXPECT(extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(physical, NULL, &extension_count, extensions));
    const char *portability = "VK_KHR_portability_subset";
    uint32_t enabled = 0;
    for (uint32_t i = 0; i < extension_count; ++i)
        if (strcmp(extensions[i].extensionName, portability) == 0) enabled = 1;
    free(extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
        .pQueuePriorities = &priority};
    VkDeviceCreateInfo create = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = enabled, .ppEnabledExtensionNames = &portability};
    CHECK(vkCreateDevice(physical, &create, NULL, &device));
    vkGetDeviceQueue(device, 0, 0, &queue);
    EXPECT(queue);
    return instance;
}

static VkImage make_image(VkFormat format) {
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = format, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage image;
    CHECK(vkCreateImage(device, &info, NULL, &image));
    return image;
}

static VkBuffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    VkBuffer buffer;
    CHECK(vkCreateBuffer(device, &info, NULL, &buffer));
    return buffer;
}

static int allocation_cleared(const gpu_embed_allocation *out) { return !out->memory && !out->address && !out->lease; }
static int surface_cleared(const gpu_embed_surface *out) {
    return !out->memory && !out->surface && !out->lease && !out->row_bytes;
}

// The host Vulkan target has neither kind of memory, and says so.
static void check_host_route(void) {
    EXPECT(gpu_embed_granule_v1(device) == 0);
    gpu_embed_allocation pages;
    memset(&pages, 0xff, sizeof pages);
    EXPECT(gpu_embed_allocate_v1(device, (uint64_t)getpagesize(), &pages) == VK_ERROR_FEATURE_NOT_PRESENT);
    EXPECT(allocation_cleared(&pages));
    VkImage image = make_image(VK_FORMAT_B8G8R8A8_UNORM);
    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(device, image, &requirements);
    gpu_embed_surface surface;
    memset(&surface, 0xff, sizeof surface);
    EXPECT(gpu_embed_allocate_surface_v1(device, image, requirements.size, &surface) == VK_ERROR_FEATURE_NOT_PRESENT);
    EXPECT(surface_cleared(&surface));
    vkDestroyImage(device, image, NULL);
}

static VkShaderModule load_shader(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) { fprintf(stderr, "vulkan_embedding: cannot open %s\n", path); exit(1); }
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    EXPECT(size > 0 && size % 4 == 0);
    uint32_t *code = malloc((size_t)size);
    EXPECT(code && fread(code, 1, (size_t)size, file) == (size_t)size);
    fclose(file);
    VkShaderModuleCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = (size_t)size,
        .pCode = code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(device, &info, NULL, &module));
    free(code);
    return module;
}

static VkPipeline make_pipeline(VkRenderPass pass, VkPipelineLayout layout, const char *vert, const char *frag) {
    VkPipelineShaderStageCreateInfo stages[] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = load_shader(vert), .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .module = load_shader(frag), .pName = "main"}};
    VkVertexInputBindingDescription binding = {.stride = vertex_stride};
    VkVertexInputAttributeDescription attributes[] = {
        {.location = 0, .format = VK_FORMAT_R32G32_SFLOAT},
        {.location = 1, .format = VK_FORMAT_R8G8B8A8_UNORM, .offset = 2 * sizeof(uint32_t)}};
    VkPipelineVertexInputStateCreateInfo vertices = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = attributes};
    VkPipelineInputAssemblyStateCreateInfo assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {.width = side, .height = side, .maxDepth = 1};
    VkRect2D area = {.extent = {side, side}};
    VkPipelineViewportStateCreateInfo view = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &area};
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo samples = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState rgba = {.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT};
    VkPipelineColorBlendStateCreateInfo blend = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &rgba};
    VkGraphicsPipelineCreateInfo info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vertices, .pInputAssemblyState = &assembly, .pViewportState = &view,
        .pRasterizationState = &raster, .pMultisampleState = &samples, .pColorBlendState = &blend, .layout = layout,
        .renderPass = pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, NULL, &pipeline));
    for (unsigned i = 0; i < 2; ++i) vkDestroyShaderModule(device, stages[i].module, NULL);
    return pipeline;
}

// The left half of the target, x in [-1, 0]: its edge falls between texel columns 15 and 16,
// on no texel center.
static void write_quad(void *address, uint32_t color) {
    static const float corners[vertex_count][2] = {{-1, -1}, {0, -1}, {-1, 1}, {0, -1}, {0, 1}, {-1, 1}};
    uint32_t *words = address;
    for (unsigned i = 0; i < vertex_count; ++i) {
        memcpy(&words[3 * i], corners[i], sizeof corners[i]);
        words[3 * i + 2] = color;
    }
}

// Every texel of a frame in B8G8R8A8 bytes: `left` in columns below `half`, else `right`.
static void check_texels(const char *what, const uint8_t *base, uint64_t row_bytes, uint32_t left, uint32_t right) {
    for (unsigned y = 0; y < side; ++y)
        for (unsigned x = 0; x < side; ++x) {
            const uint32_t rgba = x < half ? left : right;
            const uint8_t *texel = base + y * row_bytes + x * texel_bytes;
            const uint8_t expected[4] = {(uint8_t)(rgba >> 16), (uint8_t)(rgba >> 8), (uint8_t)rgba, (uint8_t)(rgba >> 24)};
            if (memcmp(texel, expected, sizeof expected) != 0) {
                fprintf(stderr, "vulkan_embedding: %s texel (%u, %u) is BGRA %u %u %u %u, expected %u %u %u %u\n",
                        what, x, y, texel[0], texel[1], texel[2], texel[3],
                        expected[0], expected[1], expected[2], expected[3]);
                exit(1);
            }
        }
}

// The frame as the display sees it: the IOSurface's own pixels, locked on the CPU.
static void check_surface(const char *what, const gpu_embed_surface *frame, uint32_t left, uint32_t right) {
    IOSurfaceRef surface = frame->surface;
    EXPECT(IOSurfaceGetWidth(surface) == side && IOSurfaceGetHeight(surface) == side);
    EXPECT(IOSurfaceGetBytesPerRow(surface) == frame->row_bytes && IOSurfaceGetPixelFormat(surface) == bgra_format);
    EXPECT(IOSurfaceLock(surface, kIOSurfaceLockReadOnly, NULL) == 0);
    check_texels(what, IOSurfaceGetBaseAddress(surface), frame->row_bytes, left, right);
    EXPECT(IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, NULL) == 0);
}

static VkCommandBuffer command;
static VkFence fence;

static void submit_and_wait(void) {
    VkSubmitInfo info = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &info, fence));
    CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, deadline_ns));
    CHECK(vkResetFences(device, 1, &fence));
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: vulkan_embedding VERT.spv FRAG.spv\n");
        return 2;
    }
    const char *target = getenv("TEZHIP_VULKAN_TARGET");
    VkInstance instance = open_device();
    if (target && strcmp(target, "vulkan") == 0) {
        check_host_route();
        vkDestroyDevice(device, NULL);
        vkDestroyInstance(instance, NULL);
        printf("vulkan_embedding: host Vulkan reports no shared pages or display surfaces\n");
        return 0;
    }

    // Shared pages.
    const uint64_t granule = gpu_embed_granule_v1(device);
    EXPECT(granule == (uint64_t)getpagesize());
    const uint64_t refused_sizes[] = {0, granule - 1, granule + 1};
    for (unsigned i = 0; i < sizeof refused_sizes / sizeof *refused_sizes; ++i) {
        gpu_embed_allocation refused;
        memset(&refused, 0xff, sizeof refused);
        EXPECT(gpu_embed_allocate_v1(device, refused_sizes[i], &refused) != VK_SUCCESS);
        EXPECT(allocation_cleared(&refused));
    }
    const uint64_t frame_bytes = side * side * texel_bytes;
    gpu_embed_allocation vertices, readback;
    CHECK(gpu_embed_allocate_v1(device, granule, &vertices));
    CHECK(gpu_embed_allocate_v1(device, (frame_bytes + granule - 1) / granule * granule, &readback));
    EXPECT(vertices.memory && vertices.address && vertices.lease);
    EXPECT((uintptr_t)vertices.address % granule == 0 && (uintptr_t)readback.address % granule == 0);
    for (uint64_t i = 0; i < granule; ++i) EXPECT(((const uint8_t *)vertices.address)[i] == 0);
    void *mapped = NULL;
    CHECK(vkMapMemory(device, vertices.memory, 0, VK_WHOLE_SIZE, 0, &mapped));
    EXPECT(mapped == vertices.address);
    vkUnmapMemory(device, vertices.memory);
    VkBuffer vertex_buffer = make_buffer(granule, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    CHECK(vkBindBufferMemory(device, vertex_buffer, vertices.memory, 0));
    VkBuffer readback_buffer = make_buffer(frame_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    CHECK(vkBindBufferMemory(device, readback_buffer, readback.memory, 0));

    // Display surface layout, independent of any device.
    uint64_t pitch = 0, ignored = 0;
    const uint64_t layout_bytes = gpu_embed_surface_layout_v1(side, side, &pitch);
    EXPECT(pitch >= side * texel_bytes && layout_bytes >= pitch * side);
    EXPECT(gpu_embed_surface_layout_v1(0, side, &ignored) == 0 && gpu_embed_surface_layout_v1(side, side, NULL) == 0);

    // The display surface and what it refuses.
    VkImage image = make_image(VK_FORMAT_B8G8R8A8_UNORM);
    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(device, image, &requirements);
    const uint64_t budget = requirements.size > layout_bytes ? requirements.size : layout_bytes;
    gpu_embed_surface refused;
    memset(&refused, 0xff, sizeof refused);
    EXPECT(gpu_embed_allocate_surface_v1(device, image, requirements.size - 1, &refused) != VK_SUCCESS);
    EXPECT(surface_cleared(&refused));
    VkImage rgba = make_image(VK_FORMAT_R8G8B8A8_UNORM);
    EXPECT(gpu_embed_allocate_surface_v1(device, rgba, budget, &refused) == VK_ERROR_FEATURE_NOT_PRESENT);
    gpu_embed_surface first;
    CHECK(gpu_embed_allocate_surface_v1(device, image, budget, &first));
    EXPECT(first.memory && first.surface && first.lease && first.row_bytes == pitch);
    EXPECT(gpu_embed_renew_surface_v1(device, image, first.memory, &refused) != VK_SUCCESS); // not yet bound
    EXPECT(surface_cleared(&refused));
    EXPECT(vkMapMemory(device, first.memory, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_ERROR_MEMORY_MAP_FAILED);
    VkImage twin = make_image(VK_FORMAT_B8G8R8A8_UNORM);
    EXPECT(vkBindImageMemory(device, twin, first.memory, 0) != VK_SUCCESS); // only the image it was made for
    vkDestroyImage(device, twin, NULL);
    EXPECT(vkBindImageMemory(device, rgba, first.memory, 0) != VK_SUCCESS);
    vkDestroyImage(device, rgba, NULL);
    VkBuffer stray = make_buffer(256, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    EXPECT(vkBindBufferMemory(device, stray, first.memory, 0) != VK_SUCCESS);
    vkDestroyBuffer(device, stray, NULL);
    CHECK(vkBindImageMemory(device, image, first.memory, 0));
    EXPECT(gpu_embed_allocate_surface_v1(device, image, budget, &refused) != VK_SUCCESS); // already bound
    EXPECT(gpu_embed_renew_surface_v1(device, image, vertices.memory, &refused) != VK_SUCCESS); // other memory
    EXPECT(surface_cleared(&refused));

    // One recorded command buffer: clear to blue, draw the left half from the shared
    // vertices, and copy the frame to the shared readback pages.
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_B8G8R8A8_UNORM,
        .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1}};
    VkImageView view;
    CHECK(vkCreateImageView(device, &view_info, NULL, &view));
    VkAttachmentDescription color = {.format = VK_FORMAT_B8G8R8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkAttachmentReference reference = {.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.colorAttachmentCount = 1, .pColorAttachments = &reference};
    VkSubpassDependency dependency = {.dstSubpass = VK_SUBPASS_EXTERNAL,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
        .pAttachments = &color, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1,
        .pDependencies = &dependency};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(device, &pass_info, NULL, &pass));
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
        .attachmentCount = 1, .pAttachments = &view, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(device, &framebuffer_info, NULL, &framebuffer));
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(device, &layout_info, NULL, &layout));
    VkPipeline pipeline = make_pipeline(pass, layout, argv[1], argv[2]);
    VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(device, &pool_info, NULL, &pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool, .commandBufferCount = 1};
    CHECK(vkAllocateCommandBuffers(device, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    VkClearValue clear = {.color = {.float32 = {0, 0, 1, 1}}};
    VkRenderPassBeginInfo render = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
        .framebuffer = framebuffer, .renderArea = {.extent = {side, side}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(command, &render, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    VkDeviceSize start = 0;
    vkCmdBindVertexBuffers(command, 0, 1, &vertex_buffer, &start);
    vkCmdDraw(command, vertex_count, 1, 0, 0);
    vkCmdEndRenderPass(command);
    VkBufferImageCopy copy = {.imageExtent = {side, side, 1},
        .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1}};
    vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback_buffer, 1, &copy);
    VkMemoryBarrier host_read = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host_read,
                         0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CHECK(vkCreateFence(device, &fence_info, NULL, &fence));

    // Frame 1, red, into the first surface.
    write_quad(vertices.address, red);
    submit_and_wait();
    check_texels("frame 1 readback", readback.address, side * texel_bytes, red, blue);
    check_surface("frame 1", &first, red, blue);

    // Frame 2, green: the same image, memory and command buffer render into a new surface,
    // and the first keeps its pixels.
    gpu_embed_surface second;
    CHECK(gpu_embed_renew_surface_v1(device, image, first.memory, &second));
    EXPECT(second.memory == first.memory && second.row_bytes == first.row_bytes);
    EXPECT(second.surface != first.surface && second.lease != first.lease);
    write_quad(vertices.address, green);
    submit_and_wait();
    check_texels("frame 2 readback", readback.address, side * texel_bytes, green, blue);
    check_surface("frame 2", &second, green, blue);
    check_surface("frame 1 after renewal", &first, red, blue);

    // Recycling. Each renewal leaves the previous backing as the spare. A spare that a lease
    // or an IOSurface use count holds is never handed out again; an idle one is.
    uint32_t reused = 1;
    gpu_embed_surface held, idle, fresh, recycled;
    CHECK(gpu_embed_renew_surface_v2(device, image, first.memory, &held, &reused)); // spare: frame 1's, leased
    EXPECT(reused == 0 && held.surface != first.surface && held.surface != second.surface);
    CHECK(gpu_embed_renew_surface_v2(device, image, first.memory, &idle, &reused)); // spare: frame 2's, leased
    EXPECT(reused == 0 && idle.surface != second.surface);
    // A display layer that outlives the lease holds its own use count.
    IOSurfaceRef busy = held.surface;
    CFRetain(busy);
    IOSurfaceIncrementUseCount(busy);
    gpu_embed_release_v1(held.lease);
    CHECK(gpu_embed_renew_surface_v2(device, image, first.memory, &fresh, &reused)); // spare: `held`, in use
    EXPECT(reused == 0 && fresh.surface != busy);
    IOSurfaceDecrementUseCount(busy);
    CFRelease(busy);
    // Retaining the IOSurface only to compare pointers does not pin its pixels.
    IOSurfaceRef spare = idle.surface;
    CFRetain(spare);
    gpu_embed_release_v1(idle.lease);
    CHECK(gpu_embed_renew_surface_v2(device, image, first.memory, &recycled, &reused)); // spare: `idle`, free
    EXPECT(reused == 1 && recycled.surface == spare && recycled.memory == first.memory);
    EXPECT(recycled.row_bytes == first.row_bytes && IOSurfaceIsInUse(spare));
    CFRelease(spare);
    gpu_embed_release_v1(fresh.lease);
    // Frame 3, white, into the recycled backing.
    write_quad(vertices.address, white);
    submit_and_wait();
    check_texels("frame 3 readback", readback.address, side * texel_bytes, white, blue);
    check_surface("frame 3", &recycled, white, blue);

    // The memory is freed once whatever its surface; gpu_embed_free_v1 drops the readback's.
    vkDestroyFence(device, fence, NULL);
    vkDestroyCommandPool(device, pool, NULL);
    vkDestroyPipeline(device, pipeline, NULL);
    vkDestroyPipelineLayout(device, layout, NULL);
    vkDestroyFramebuffer(device, framebuffer, NULL);
    vkDestroyRenderPass(device, pass, NULL);
    vkDestroyImageView(device, view, NULL);
    vkDestroyImage(device, image, NULL);
    vkFreeMemory(device, first.memory, NULL);
    vkDestroyBuffer(device, vertex_buffer, NULL);
    vkDestroyBuffer(device, readback_buffer, NULL);
    vkFreeMemory(device, vertices.memory, NULL);
    gpu_embed_free_v1(device, readback.memory);
    vkDestroyDevice(device, NULL);
    vkDestroyInstance(instance, NULL);

    // The leases outlive the device: each surface keeps its frame, the shared pages theirs.
    check_surface("frame 1 after the device", &first, red, blue);
    check_surface("frame 2 after the device", &second, green, blue);
    check_surface("frame 3 after the device", &recycled, white, blue);
    check_texels("readback after the device", readback.address, side * texel_bytes, white, blue);
    EXPECT(((const uint32_t *)vertices.address)[2] == white);
    gpu_embed_release_v1(first.lease);
    gpu_embed_release_v1(second.lease);
    gpu_embed_release_v1(recycled.lease);
    gpu_embed_release_v1(vertices.lease);
    gpu_embed_release_v1(readback.lease);
    printf("vulkan_embedding: shared pages and three display frames checked (granule %llu, row %llu bytes)\n",
           (unsigned long long)granule, (unsigned long long)pitch);
    return 0;
}
