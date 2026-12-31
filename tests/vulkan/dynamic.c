// Dynamic uniform buffers beside other bindings in their sets, on a Vulkan driver. The
// graphics pipeline layout has two sets: set 0 holds a plain uniform buffer (binding 0) and
// two dynamic ones (bindings 1 and 2), set 1 a dynamic one (binding 0) and a plain one
// (binding 1), so the three dynamic offsets are numbered across both sets. Four draws fill
// the quadrants of a 32x32 target, each at a rectangle, color and tint that its offsets pick:
//  - quadrant 0: offsets (0, 0) and (0);
//  - quadrant 1: (256, 256) and (256), both sets bound at once;
//  - quadrant 2: set 0 alone rebound at (512, 512), set 1 keeping its tint;
//  - quadrant 3: a copy of set 1 alone bound at (768), then set 0 at (768, 0); the copy is
//    a fourth set filled by copying set 1's two bindings, so its dynamic buffer and that
//    buffer's offset limit come with the copy.
// A compute pipeline's set holds a storage buffer and two dynamic uniform buffers; two
// dispatches at different offsets write different rows. Every texel and word is checked.
//
// usage: vulkan_dynamic DYNAMIC.vert.spv DYNAMIC.frag.spv DYNAMIC.comp.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 32 };
// Byte offsets in the uniform buffer: plain blocks, then four 256-byte-apart entries of each
// dynamic block.
enum { base_at = 0, scale_at = 256, rects_at = 512, colors_at = 1536, tints_at = 2560, adds_at = 3584, muls_at = 4608,
       uniform_bytes = 5632 };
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip dynamic",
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
    if (props.limits.maxDescriptorSetUniformBuffersDynamic < 3 || props.limits.minUniformBufferOffsetAlignment > 256) {
        fprintf(stderr, "needs three dynamic uniform buffers at 256-byte offsets\n");
        return 1;
    }
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *subset = "VK_KHR_portability_subset";
    int needs_subset = has_extension(device_extensions, device_count, subset);
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // The uniform values. Colors are multiples of 1/255 that sum exactly.
    Buffer uniforms = make_buffer(uniform_bytes, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    const float base[4] = {16 / 255.0f, 0, 0, 1}, scale[4] = {1, 1, 0, 0};
    memcpy(uniforms.mapped + base_at, base, sizeof base);
    memcpy(uniforms.mapped + scale_at, scale, sizeof scale);
    for (int i = 0; i < 4; ++i) {
        // Quadrant i, inset by a texel: x0, y0, x1, y1 as fractions of the target.
        const float x0 = (float)(i % 2) * 0.5f + 1 / 32.0f, y0 = (float)(i / 2) * 0.5f + 1 / 32.0f;
        const float rect[4] = {x0, y0, x0 + 14 / 32.0f, y0 + 14 / 32.0f};
        const float color[4] = {(float)(20 * i) / 255.0f, (float)(30 + 40 * i) / 255.0f, 0, 0};
        const float tint[4] = {0, 0, (float)(50 + 60 * i) / 255.0f, 0};
        const uint32_t add[4] = {10u * (uint32_t)i, 20u * (uint32_t)i + 1, 30u * (uint32_t)i + 2, (uint32_t)i};
        const uint32_t mul[4] = {3u + (uint32_t)i, 5u + (uint32_t)i, 7u + (uint32_t)i, 0};
        memcpy(uniforms.mapped + rects_at + 256 * i, rect, sizeof rect);
        memcpy(uniforms.mapped + colors_at + 256 * i, color, sizeof color);
        memcpy(uniforms.mapped + tints_at + 256 * i, tint, sizeof tint);
        memcpy(uniforms.mapped + adds_at + 256 * i, add, sizeof add);
        memcpy(uniforms.mapped + muls_at + 256 * i, mul, sizeof mul);
    }
    Buffer results = make_buffer(64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memset(results.mapped, 0xff, 64);
    Buffer readback = make_buffer(side * side * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    // Set layouts: graphics sets 0 and 1, and the compute set.
    const VkShaderStageFlags both = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutBinding set0_bindings[3] = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, both, NULL},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, both, NULL},
        {2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, both, NULL}};
    VkDescriptorSetLayoutBinding set1_bindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, both, NULL},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, both, NULL}};
    VkDescriptorSetLayoutBinding compute_bindings[3] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo lc[3] = {
        {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3, .pBindings = set0_bindings},
        {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = set1_bindings},
        {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 3, .pBindings = compute_bindings}};
    VkDescriptorSetLayout set_layouts[3];
    for (int i = 0; i < 3; ++i) CHECK(vkCreateDescriptorSetLayout(dev, &lc[i], NULL, &set_layouts[i]));
    VkDescriptorPoolSize sizes[3] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 3}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 6},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    VkDescriptorPoolCreateInfo dpc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 4, .poolSizeCount = 3,
        .pPoolSizes = sizes};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &dpc, NULL, &descriptor_pool));
    VkDescriptorSetLayout allocated_layouts[4] = {set_layouts[0], set_layouts[1], set_layouts[2], set_layouts[1]};
    VkDescriptorSetAllocateInfo dsa = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 4, .pSetLayouts = allocated_layouts};
    VkDescriptorSet sets[4];
    CHECK(vkAllocateDescriptorSets(dev, &dsa, sets));
    VkDescriptorBufferInfo infos[8] = {
        {uniforms.buffer, base_at, 16}, {uniforms.buffer, rects_at, 16}, {uniforms.buffer, colors_at, 16},
        {uniforms.buffer, tints_at, 16}, {uniforms.buffer, scale_at, 16},
        {results.buffer, 0, 64}, {uniforms.buffer, adds_at, 16}, {uniforms.buffer, muls_at, 16}};
    const struct { int set, binding; VkDescriptorType type; } writes_of[8] = {
        {0, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER}, {0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC},
        {0, 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC}, {1, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC},
        {1, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER}, {2, 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
        {2, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC}, {2, 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC}};
    VkWriteDescriptorSet writes[8];
    for (int i = 0; i < 8; ++i)
        writes[i] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = sets[writes_of[i].set],
            .dstBinding = (uint32_t)writes_of[i].binding, .descriptorCount = 1, .descriptorType = writes_of[i].type,
            .pBufferInfo = &infos[i]};
    vkUpdateDescriptorSets(dev, 8, writes, 0, NULL);
    // Set 3: both of set 1's descriptors, copied.
    VkCopyDescriptorSet copies[2] = {
        {.sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, .srcSet = sets[1], .srcBinding = 0, .dstSet = sets[3], .dstBinding = 0,
         .descriptorCount = 1},
        {.sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, .srcSet = sets[1], .srcBinding = 1, .dstSet = sets[3], .dstBinding = 1,
         .descriptorCount = 1}};
    vkUpdateDescriptorSets(dev, 0, NULL, 2, copies);

    VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage target;
    CHECK(vkCreateImage(dev, &ic, NULL, &target));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, target, &req);
    VkDeviceMemory target_memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, target, target_memory, 0));
    VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = target, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &vc, NULL, &view));
    VkAttachmentDescription color = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &ref};
    VkSubpassDependency dependencies[2] = {
        {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT},
        {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT}};
    VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &color,
        .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 2, .pDependencies = dependencies};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &rc, NULL, &pass));
    VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 1,
        .pAttachments = &view, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &fc, NULL, &framebuffer));

    VkPipelineLayoutCreateInfo glc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 2,
        .pSetLayouts = set_layouts};
    VkPipelineLayout graphics_layout;
    CHECK(vkCreatePipelineLayout(dev, &glc, NULL, &graphics_layout));
    VkShaderModule vertex = shader(argv[1]), fragment = shader(argv[2]), kernel = shader(argv[3]);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment,
         .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport = {0, 0, side, side, 0, 1};
    VkRect2D scissor = {{0, 0}, {side, side}};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
        .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkGraphicsPipelineCreateInfo gpc = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
        .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = graphics_layout, .renderPass = pass};
    VkPipeline graphics;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpc, NULL, &graphics));
    VkPipelineLayoutCreateInfo clc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layouts[2]};
    VkPipelineLayout compute_layout;
    CHECK(vkCreatePipelineLayout(dev, &clc, NULL, &compute_layout));
    VkComputePipelineCreateInfo cpc = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = kernel,
                  .pName = "main"},
        .layout = compute_layout};
    VkPipeline compute;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpc, NULL, &compute));

    VkCommandPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &pc, NULL, &command_pool));
    VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &ca, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    // Two dispatches writing rows 0 and 1 (the offsets pick add.w).
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compute);
    const uint32_t first_offsets[2] = {0, 0}, second_offsets[2] = {256, 512};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compute_layout, 0, 1, &sets[2], 2, first_offsets);
    vkCmdDispatch(cmd, 1, 1, 1);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compute_layout, 0, 1, &sets[2], 2, second_offsets);
    vkCmdDispatch(cmd, 1, 1, 1);
    VkMemoryBarrier computed = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &computed, 0, NULL, 0, NULL);
    VkClearValue clear = {.color = {.float32 = {0, 0, 0, 0}}};
    VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {side, side}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, graphics);
    // Quadrant 0, then 1 with both sets bound at once.
    const uint32_t q0[3] = {0, 0, 0}, q1[3] = {256, 256, 256}, q2[2] = {512, 512}, q3_set1[1] = {768}, q3_set0[2] = {768, 0};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, graphics_layout, 0, 2, sets, 3, q0);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, graphics_layout, 0, 2, sets, 3, q1);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    // Quadrant 2: set 0 alone; set 1 keeps quadrant 1's tint.
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, graphics_layout, 0, 1, &sets[0], 2, q2);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    // Quadrant 3: set 1's copy, then set 0 with color 0.
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, graphics_layout, 1, 1, &sets[3], 1, q3_set1);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, graphics_layout, 0, 1, &sets[0], 2, q3_set0);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fci, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 5000000000ull));

    // Quadrant i's rectangle, color and tint entries.
    const int rect_of[4] = {0, 1, 2, 3}, color_of[4] = {0, 1, 2, 0}, tint_of[4] = {0, 1, 1, 3};
    int wrong = 0;
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        const int q = (y / 16) * 2 + x / 16, qx = x % 16, qy = y % 16;
        uint8_t want[4] = {0, 0, 0, 0};
        if (rect_of[q] == q && qx >= 1 && qx < 15 && qy >= 1 && qy < 15) {
            want[0] = (uint8_t)(16 + 20 * color_of[q]);
            want[1] = (uint8_t)(30 + 40 * color_of[q]);
            want[2] = (uint8_t)(50 + 60 * tint_of[q]);
            want[3] = 255;
        }
        const uint8_t *got = readback.mapped + 4 * (y * side + x);
        if (memcmp(got, want, 4) && wrong++ < 12)
            fprintf(stderr, "texel (%d,%d) quadrant %d: got %u %u %u %u, expected %u %u %u %u\n", x, y, q, got[0], got[1], got[2],
                got[3], want[0], want[1], want[2], want[3]);
    }
    // Row r of the results from add entry r and mul entry: row 0 from (0, 0), row 1 from (1, 2).
    const int add_of[2] = {0, 1}, mul_of[2] = {0, 2};
    for (int row = 0; row < 2; ++row) for (int i = 0; i < 4; ++i) {
        const uint32_t a = (uint32_t)(10 * add_of[row] * (i == 0) + (20 * add_of[row] + 1) * (i == 1) + (30 * add_of[row] + 2) * (i == 2) +
            (uint32_t)add_of[row] * (i == 3));
        const uint32_t m = i < 3 ? (uint32_t)(3 + 2 * i + mul_of[row]) : 0;
        uint32_t got;
        memcpy(&got, results.mapped + 16 * row + 4 * i, 4);
        if (got != (a + 1) * m && wrong++ < 12) fprintf(stderr, "result row %d word %d: got %u, expected %u\n", row, i, got, (a + 1) * m);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, compute, NULL);
    vkDestroyPipelineLayout(dev, compute_layout, NULL);
    vkDestroyPipeline(dev, graphics, NULL);
    vkDestroyPipelineLayout(dev, graphics_layout, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyShaderModule(dev, kernel, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    for (int i = 0; i < 3; ++i) vkDestroyDescriptorSetLayout(dev, set_layouts[i], NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, target, NULL);
    vkFreeMemory(dev, target_memory, NULL);
    Buffer buffers[3] = {uniforms, results, readback};
    for (int i = 0; i < 3; ++i) {
        vkDestroyBuffer(dev, buffers[i].buffer, NULL);
        vkFreeMemory(dev, buffers[i].memory, NULL);
    }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy) destroy(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (wrong || atomic_load(&validation_errors)) {
        fprintf(stderr, "%d checks wrong, %u validation errors\n", wrong, atomic_load(&validation_errors));
        return 1;
    }
    printf("dynamic: three dynamic uniform buffers across two mixed sets, rebound in parts, and two in a compute set\n");
    return 0;
}
