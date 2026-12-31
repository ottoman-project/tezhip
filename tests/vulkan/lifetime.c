// Object lifetimes across submission on the Tezhip Vulkan driver:
//  - objects destroyed right after vkQueueSubmit stay usable by that submission;
//  - a command buffer naming a destroyed buffer, or a set of a reset pool, is
//    refused at submission and the queue keeps working;
//  - a pending command buffer cannot be reset or begun, and can be freed;
//  - a descriptor set keeps the image it names alive after the image is destroyed;
//  - threads waiting on fences of submissions in flight at once all return.
// Every check reads results back; the test also runs under Metal's debug layer.
//
// usage: vulkan_lifetime TILE.vert.spv TILE.frag.spv
#include <pthread.h>
#include <vulkan/vulkan.h>
#include "../scene/tile.h"

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)
#define EXPECT(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

static VkDevice dev;
static VkQueue queue;
static VkPhysicalDeviceMemoryProperties memory_properties;
static VkCommandPool pool;
static VkFence fence;

typedef struct { VkBuffer buffer; VkDeviceMemory memory; uint8_t *mapped; VkDeviceSize size; } Buffer;
typedef struct { VkImage image; VkDeviceMemory memory; VkImageView view; } Image;

static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
    fprintf(stderr, "no memory type\n");
    exit(1);
}
static VkDeviceMemory allocate(VkMemoryRequirements req, VkMemoryPropertyFlags flags) {
    VkMemoryAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
        .memoryTypeIndex = memory_type(req.memoryTypeBits, flags)};
    VkDeviceMemory memory;
    CHECK(vkAllocateMemory(dev, &info, NULL, &memory));
    return memory;
}
static Buffer buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
    Buffer b = {.size = size};
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    CHECK(vkCreateBuffer(dev, &info, NULL, &b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, b.buffer, &req);
    b.memory = allocate(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, b.buffer, b.memory, 0));
    void *mapped;
    CHECK(vkMapMemory(dev, b.memory, 0, VK_WHOLE_SIZE, 0, &mapped));
    b.mapped = mapped;
    return b;
}
static void drop_buffer(Buffer b) {
    vkDestroyBuffer(dev, b.buffer, NULL);
    vkFreeMemory(dev, b.memory, NULL);
}
static Image image(unsigned size, VkImageUsageFlags usage) {
    Image img = {0};
    VkImageCreateInfo info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {size, size, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage};
    CHECK(vkCreateImage(dev, &info, NULL, &img.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, img.image, &req);
    img.memory = allocate(req, 0);
    CHECK(vkBindImageMemory(dev, img.image, img.memory, 0));
    VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = info.format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    CHECK(vkCreateImageView(dev, &view, NULL, &img.view));
    return img;
}
static void drop_image(Image img) {
    vkDestroyImageView(dev, img.view, NULL);
    vkDestroyImage(dev, img.image, NULL);
    vkFreeMemory(dev, img.memory, NULL);
}
static VkCommandBuffer command_buffer(void) {
    VkCommandBufferAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &info, &cmd));
    return cmd;
}
static void begin(VkCommandBuffer cmd) {
    VkCommandBufferBeginInfo info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(cmd, &info));
}
static VkResult submit(VkCommandBuffer cmd) {
    VkSubmitInfo info = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    return vkQueueSubmit(queue, 1, &info, fence);
}
static void finish(void) {
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));
    CHECK(vkResetFences(dev, 1, &fence));
}
// A submission that does nothing must still complete after a refused one.
static void queue_works(void) {
    VkCommandBuffer cmd = command_buffer();
    begin(cmd);
    CHECK(vkEndCommandBuffer(cmd));
    CHECK(submit(cmd));
    finish();
    vkFreeCommandBuffers(dev, pool, 1, &cmd);
}
// A thread that waits on some of a round's fences.
typedef struct { const VkFence *fences; uint32_t count; VkBool32 all; VkResult result; } Waiter;
static void *wait_fences(void *argument) {
    Waiter *w = argument;
    w->result = vkWaitForFences(dev, w->count, w->fences, w->all, 5000000000ull);
    return NULL;
}
static VkShaderModule shader(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file || fseek(file, 0, SEEK_END)) { perror(path); exit(1); }
    long count = ftell(file);
    if (count < 20 || count % 4 || fseek(file, 0, SEEK_SET)) exit(1);
    uint32_t *code = malloc((size_t)count);
    if (!code || fread(code, 1, (size_t)count, file) != (size_t)count) exit(1);
    fclose(file);
    VkShaderModuleCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = (size_t)count, .pCode = code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(dev, &info, NULL, &module));
    free(code);
    return module;
}
static void barrier(VkCommandBuffer cmd, VkImage img, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .oldLayout = from, .newLayout = to,
        .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = img,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
// A 2x2 texture holding tiles[which], ready to sample.
static Image texture(Buffer upload, unsigned which) {
    Image img = image(2, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    memcpy(upload.mapped, tiles[which], sizeof(tiles[which]));
    VkCommandBuffer cmd = command_buffer();
    begin(cmd);
    barrier(cmd, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {2, 2, 1}};
    vkCmdCopyBufferToImage(cmd, upload.buffer, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    barrier(cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    CHECK(vkEndCommandBuffer(cmd));
    CHECK(submit(cmd));
    finish();
    vkFreeCommandBuffers(dev, pool, 1, &cmd);
    return img;
}

typedef struct {
    VkRenderPass pass;
    VkFramebuffer framebuffer;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    Buffer vertices, indices, readback;
    Image target;
} Scene;

static VkPipeline pipeline(const Scene *s, VkShaderModule vertex, VkShaderModule fragment) {
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"}};
    VkVertexInputBindingDescription binding = {0, sizeof(vertices[0]), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attribute = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = 1, .pVertexAttributeDescriptions = &attribute};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, width, height, 0, 1};
    VkRect2D scissor = {{0, 0}, {width, height}};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 15};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkGraphicsPipelineCreateInfo info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = s->layout,
        .renderPass = s->pass};
    VkPipeline result;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &info, NULL, &result));
    return result;
}
// Draws the full-screen tile with `set` and copies the target to the readback buffer.
static VkCommandBuffer draw(const Scene *s, VkDescriptorSet set) {
    VkCommandBuffer cmd = command_buffer();
    begin(cmd);
    VkClearValue clear = {0};
    VkRenderPassBeginInfo rp = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = s->pass,
        .framebuffer = s->framebuffer, .renderArea = {{0, 0}, {width, height}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s->pipeline);
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &s->vertices.buffer, &offset);
    vkCmdBindIndexBuffer(cmd, s->indices.buffer, 0, VK_INDEX_TYPE_UINT16);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s->layout, 0, 1, &set, 0, NULL);
    vkCmdDrawIndexed(cmd, 6, 1, 0, 0, 0);
    vkCmdEndRenderPass(cmd);
    barrier(cmd, s->target.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {width, height, 1}};
    vkCmdCopyImageToBuffer(cmd, s->target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->readback.buffer, 1, &region);
    CHECK(vkEndCommandBuffer(cmd));
    return cmd;
}
static int tile_pixels(const Scene *s, unsigned which) {
    for (unsigned y = 0; y < height; ++y) for (unsigned x = 0; x < width; ++x) {
        const uint8_t *expected = tiles[which][2 * (y >= height / 2) + (x >= width / 2)];
        const uint8_t *actual = s->readback.mapped + (y * width + x) * 4;
        if (memcmp(expected, actual, 4)) {
            fprintf(stderr, "pixel (%u,%u): got %u %u %u %u, expected tile %u\n", x, y, actual[0], actual[1], actual[2],
                actual[3], which);
            return 0;
        }
    }
    return 1;
}
static void write_set(VkDescriptorSet set, VkSampler sampler, VkImageView view) {
    VkDescriptorImageInfo image_info = {sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &image_info};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    // VK_KHR_portability_subset, which the device enables, requires the second extension.
    const char *extensions[] = {VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0};
    VkInstanceCreateInfo create = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
        .flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR, .enabledExtensionCount = 2, .ppEnabledExtensionNames = extensions};
    VkInstance instance;
    CHECK(vkCreateInstance(&create, NULL, &instance));
    uint32_t count = 1;
    VkPhysicalDevice adapter;
    VkResult listed = vkEnumeratePhysicalDevices(instance, &count, &adapter);
    EXPECT((listed == VK_SUCCESS || listed == VK_INCOMPLETE) && count == 1);
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(adapter, &properties);
    EXPECT(strstr(properties.deviceName, "Tezhip") != NULL);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    // Tezhip reports VK_KHR_portability_subset, which Vulkan then requires the device to enable.
    const char *subset = "VK_KHR_portability_subset";
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = 1, .ppEnabledExtensionNames = &subset};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    vkGetDeviceQueue(dev, 0, 0, &queue);
    VkCommandPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    CHECK(vkCreateCommandPool(dev, &pc, NULL, &pool));
    VkFenceCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CHECK(vkCreateFence(dev, &fc, NULL, &fence));
    const VkBufferUsageFlags transfer = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;

    // A buffer destroyed, and its memory freed, right after the submission that
    // reads it; resubmitting the command buffer is then refused.
    {
        Buffer source = buffer(1 << 20, transfer), destination = buffer(1 << 20, transfer);
        for (unsigned i = 0; i < source.size; ++i) source.mapped[i] = (uint8_t)(i * 7 + 3);
        VkCommandBuffer cmd = command_buffer();
        begin(cmd);
        VkBufferCopy region = {0, 0, source.size};
        vkCmdCopyBuffer(cmd, source.buffer, destination.buffer, 1, &region);
        CHECK(vkEndCommandBuffer(cmd));
        CHECK(submit(cmd));
        drop_buffer(source);
        finish();
        for (unsigned i = 0; i < destination.size; ++i) EXPECT(destination.mapped[i] == (uint8_t)(i * 7 + 3));
        EXPECT(submit(cmd) != VK_SUCCESS);
        queue_works();
        vkFreeCommandBuffers(dev, pool, 1, &cmd);
        drop_buffer(destination);
    }

    // A pending command buffer: resetting or beginning it is refused, and freeing it
    // leaves its submission to finish. 64 copies of 32 MiB keep the GPU busy for
    // milliseconds after the submit returns.
    {
        Buffer source = buffer(32 << 20, transfer), destination = buffer(32 << 20, transfer);
        memset(source.mapped, 0x5a, source.size);
        VkCommandBuffer cmd = command_buffer();
        begin(cmd);
        VkBufferCopy region = {0, 0, source.size};
        for (unsigned i = 0; i < 64; ++i) vkCmdCopyBuffer(cmd, source.buffer, destination.buffer, 1, &region);
        CHECK(vkEndCommandBuffer(cmd));
        CHECK(submit(cmd));
        VkResult reset = vkResetCommandBuffer(cmd, 0);
        VkCommandBufferBeginInfo info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        VkResult began = vkBeginCommandBuffer(cmd, &info);
        VkResult status = vkGetFenceStatus(dev, fence);
        if (status != VK_NOT_READY) {
            fprintf(stderr, "the copies finished before the pending checks; make them longer\n");
            return 1;
        }
        EXPECT(reset != VK_SUCCESS && began != VK_SUCCESS);
        vkFreeCommandBuffers(dev, pool, 1, &cmd);
        finish();
        for (unsigned i = 0; i < destination.size; i += 4093) EXPECT(destination.mapped[i] == 0x5a);
        drop_buffer(source);
        drop_buffer(destination);
    }

    Scene s = {0};
    s.vertices = buffer(sizeof(vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    s.indices = buffer(sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    s.readback = buffer(width * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    memcpy(s.vertices.mapped, vertices, sizeof(vertices));
    memcpy(s.indices.mapped, indices, sizeof(indices));
    Buffer upload = buffer(sizeof(tiles[0]), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    s.target = image(width, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    VkAttachmentDescription attachment = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference color = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color};
    VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
        .pAttachments = &attachment, .subpassCount = 1, .pSubpasses = &subpass};
    CHECK(vkCreateRenderPass(dev, &rc, NULL, &s.pass));
    VkFramebufferCreateInfo fb = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = s.pass,
        .attachmentCount = 1, .pAttachments = &s.target.view, .width = width, .height = height, .layers = 1};
    CHECK(vkCreateFramebuffer(dev, &fb, NULL, &s.framebuffer));
    VkDescriptorSetLayoutBinding binding = {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT};
    VkDescriptorSetLayoutCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
        .pBindings = &binding};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &lc, NULL, &set_layout));
    VkPipelineLayoutCreateInfo plc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout};
    CHECK(vkCreatePipelineLayout(dev, &plc, NULL, &s.layout));
    VkShaderModule vertex = shader(argv[1]), fragment = shader(argv[2]);
    s.pipeline = pipeline(&s, vertex, fragment);
    VkSamplerCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkSampler sampler;
    CHECK(vkCreateSampler(dev, &sc, NULL, &sampler));
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
    VkDescriptorPoolCreateInfo dp = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2,
        .poolSizeCount = 1, .pPoolSizes = &size};
    VkDescriptorPool descriptors;
    CHECK(vkCreateDescriptorPool(dev, &dp, NULL, &descriptors));
    VkDescriptorSetAllocateInfo da = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptors,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    Image textures[2] = {texture(upload, 0), texture(upload, 1)};

    // A command buffer that bound a set of a pool reset since is refused; a set
    // allocated from the reset pool draws.
    {
        VkDescriptorSet set, second, third;
        CHECK(vkAllocateDescriptorSets(dev, &da, &set));
        CHECK(vkAllocateDescriptorSets(dev, &da, &second));
        EXPECT(vkAllocateDescriptorSets(dev, &da, &third) == VK_ERROR_OUT_OF_POOL_MEMORY);
        write_set(set, sampler, textures[0].view);
        VkCommandBuffer stale = draw(&s, set);
        CHECK(vkResetDescriptorPool(dev, descriptors, 0));
        EXPECT(submit(stale) != VK_SUCCESS);
        queue_works();
        CHECK(vkAllocateDescriptorSets(dev, &da, &set));
        write_set(set, sampler, textures[1].view);
        VkCommandBuffer cmd = draw(&s, set);
        CHECK(submit(cmd));
        finish();
        EXPECT(tile_pixels(&s, 1));
        VkCommandBuffer used[] = {stale, cmd};
        vkFreeCommandBuffers(dev, pool, 2, used);
        CHECK(vkResetDescriptorPool(dev, descriptors, 0));
    }

    // Pools account for each descriptor type, and a pool created with the free flag
    // frees sets one by one: a command buffer that bound a freed set is refused, and
    // the freed descriptor can be allocated again.
    {
        VkDescriptorPoolSize one = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
        VkDescriptorPoolCreateInfo fp = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, .maxSets = 4, .poolSizeCount = 1, .pPoolSizes = &one};
        VkDescriptorPool freeing;
        CHECK(vkCreateDescriptorPool(dev, &fp, NULL, &freeing));
        VkDescriptorSetAllocateInfo fa = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = freeing,
            .descriptorSetCount = 1, .pSetLayouts = &set_layout};
        VkDescriptorSet first, second;
        CHECK(vkAllocateDescriptorSets(dev, &fa, &first));
        // Four sets fit, but only one combined image sampler.
        EXPECT(vkAllocateDescriptorSets(dev, &fa, &second) == VK_ERROR_OUT_OF_POOL_MEMORY);
        write_set(first, sampler, textures[0].view);
        VkCommandBuffer stale = draw(&s, first);
        CHECK(vkFreeDescriptorSets(dev, freeing, 1, &first));
        EXPECT(submit(stale) != VK_SUCCESS);
        queue_works();
        CHECK(vkAllocateDescriptorSets(dev, &fa, &second));
        write_set(second, sampler, textures[1].view);
        VkCommandBuffer cmd = draw(&s, second);
        CHECK(submit(cmd));
        finish();
        EXPECT(tile_pixels(&s, 1));
        VkCommandBuffer used[] = {stale, cmd};
        vkFreeCommandBuffers(dev, pool, 2, used);
        vkDestroyDescriptorPool(dev, freeing, NULL);
        // A pool without the flag frees sets only by reset.
        VkDescriptorSet kept;
        CHECK(vkAllocateDescriptorSets(dev, &da, &kept));
        EXPECT(vkFreeDescriptorSets(dev, descriptors, 1, &kept) != VK_SUCCESS);
        CHECK(vkResetDescriptorPool(dev, descriptors, 0));
    }

    // A set keeps the image it names alive after the image, its view and its memory
    // are destroyed. The pipeline and framebuffer are destroyed right after the
    // submission that uses them.
    {
        VkDescriptorSet set;
        CHECK(vkAllocateDescriptorSets(dev, &da, &set));
        write_set(set, sampler, textures[0].view);
        drop_image(textures[0]);
        VkCommandBuffer cmd = draw(&s, set);
        CHECK(submit(cmd));
        vkDestroyPipeline(dev, s.pipeline, NULL);
        vkDestroyFramebuffer(dev, s.framebuffer, NULL);
        finish();
        EXPECT(tile_pixels(&s, 0));
        // The command buffer named the destroyed pipeline.
        EXPECT(submit(cmd) != VK_SUCCESS);
        queue_works();
        vkFreeCommandBuffers(dev, pool, 1, &cmd);
    }

    // Threads wait on the fences of four copies in flight while the main thread waits on
    // the first: some on all four, some on one each. The copies are large enough to
    // keep the queue busy while the waits overlap.
    {
        enum { copies = 4, threads = 4, rounds = 50 };
        const VkDeviceSize bytes = 4 << 20;
        Buffer source = buffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        memset(source.mapped, 0x5a, bytes);
        Buffer copied[copies];
        VkFence fences[copies];
        VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        for (unsigned i = 0; i < copies; ++i) {
            copied[i] = buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            CHECK(vkCreateFence(dev, &fence_info, NULL, &fences[i]));
        }
        for (unsigned round = 0; round < rounds; ++round) {
            VkCommandBuffer commands[copies];
            for (unsigned i = 0; i < copies; ++i) {
                memset(copied[i].mapped, 0, bytes);
                commands[i] = command_buffer();
                begin(commands[i]);
                VkBufferCopy region = {0, 0, bytes};
                vkCmdCopyBuffer(commands[i], source.buffer, copied[i].buffer, 1, &region);
                VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                    .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
                vkCmdPipelineBarrier(commands[i], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
                CHECK(vkEndCommandBuffer(commands[i]));
                VkSubmitInfo info = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &commands[i]};
                CHECK(vkQueueSubmit(queue, 1, &info, fences[i]));
            }
            Waiter waiters[threads];
            pthread_t ids[threads];
            for (unsigned k = 0; k < threads; ++k) {
                waiters[k] = k % 2 == 0 ? (Waiter){fences, copies, VK_TRUE, VK_NOT_READY}
                    : (Waiter){&fences[k % copies], 1, VK_TRUE, VK_NOT_READY};
                EXPECT(pthread_create(&ids[k], NULL, wait_fences, &waiters[k]) == 0);
            }
            CHECK(vkWaitForFences(dev, 1, &fences[0], VK_TRUE, 5000000000ull));
            for (unsigned k = 0; k < threads; ++k) {
                EXPECT(pthread_join(ids[k], NULL) == 0);
                EXPECT(waiters[k].result == VK_SUCCESS);
            }
            for (unsigned i = 0; i < copies; ++i) {
                EXPECT(vkGetFenceStatus(dev, fences[i]) == VK_SUCCESS);
                EXPECT(copied[i].mapped[0] == 0x5a && copied[i].mapped[bytes - 1] == 0x5a);
                vkFreeCommandBuffers(dev, pool, 1, &commands[i]);
            }
            CHECK(vkResetFences(dev, copies, fences));
        }
        for (unsigned i = 0; i < copies; ++i) {
            vkDestroyFence(dev, fences[i], NULL);
            drop_buffer(copied[i]);
        }
        drop_buffer(source);
    }

    CHECK(vkDeviceWaitIdle(dev));
    // Objects left alive here are destroyed with the device.
    vkDestroyDescriptorPool(dev, descriptors, NULL);
    vkDestroySampler(dev, sampler, NULL);
    drop_image(textures[1]);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyPipelineLayout(dev, s.layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyRenderPass(dev, s.pass, NULL);
    drop_image(s.target);
    drop_buffer(upload);
    drop_buffer(s.vertices);
    drop_buffer(s.indices);
    drop_buffer(s.readback);
    vkDestroyFence(dev, fence, NULL);
    vkDestroyDevice(dev, NULL);
    vkDestroyInstance(instance, NULL);
    printf("lifetime checks passed\n");
    return 0;
}
