// Indirect draws and dispatches on a Vulkan driver. A 32x32 RGBA8 target is a 4x4 grid of
// 8x8 cells; indirect.vert draws a quad in cell (vertex group + instance index), so each
// indirect parameter decides where a quad lands, and indirect.frag colors it by its cell
// and by whether the draw was indexed. Draws come from one buffer of commands:
//  - written by the host: two plain draws 32 bytes apart from offset 16 (cell 0, then a
//    first vertex of 6 and two instances from 3: cells 4 and 5), and two indexed draws
//    packed 20 bytes apart (base vertex 8 and first instance 4: cell 6; first index 6 and
//    first instance 10: cell 11);
//  - written by vkCmdUpdateBuffer: one draw (cell 7);
//  - written by indirect.comp, dispatched indirectly with workgroup counts (2, 1, 1) that
//    vkCmdUpdateBuffer wrote: one draw per workgroup (cells 9 and 12; a second workgroup
//    that never ran would leave a zeroed command and no quad in cell 12);
//  - a draw of no instances, and a command of no draws, which draw nothing;
//  - where maxDrawIndirectCount allows, one command of 70,000 draws (past Vulkan's 65,535) from
//    a buffer of its own, every one of no instances but the last (cell 14);
//  - where the device offers VK_KHR_maintenance6, a null index buffer before the indexed draws:
//    indexed draws of no indices, direct and indirect, with a plain draw of no instances between
//    (which leaves no state to emit for the next), draw nothing. TEZHIP_MAINTENANCE6=1 requires it;
//  - with TEZHIP_INDIRECT_COUNT=1 (VK_KHR_draw_indirect_count required), draws counted by a buffer:
//    three plain records (cells 1, 2, 3) counted 2 by vkCmdUpdateBuffer (cells 1 and 2); two 32 bytes
//    apart (cells 8, 10) counted 5 but at most 1 (cell 8); two indexed (cells 13, 15) counted 1 (cell
//    13); and two (cells 10, 15) counted 0 (none).
// Every texel is checked: each drawn cell's inner 6x6 texels, and black everywhere else.
//
// usage: vulkan_indirect INDIRECT.vert.spv INDIRECT.frag.spv INDIRECT.comp.spv
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 32, cell_side = 8 };
// Byte offsets in the command buffer.
enum { plain_at = 16, plain_stride = 32, indexed_at = 96, indexed_stride = 20, updated_at = 160, computed_at = 256,
       empty_at = 320, groups_at = 400, zero_indexed_at = 480, commands_bytes = 512 };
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
static void put(uint8_t *at, const uint32_t *words, int count) { memcpy(at, words, (size_t)count * 4); }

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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip indirect",
        .apiVersion = VK_API_VERSION_1_1};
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
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(adapter, &props);
    if (!supported.multiDrawIndirect || !supported.drawIndirectFirstInstance || props.limits.maxDrawIndirectCount < 2) {
        fprintf(stderr, "needs multiDrawIndirect and drawIndirectFirstInstance\n");
        return 1;
    }
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *subset = "VK_KHR_portability_subset";
    int needs_subset = has_extension(device_extensions, device_count, subset);
    const int null_index = has_extension(device_extensions, device_count, "VK_KHR_maintenance6");
    const int counting = getenv("TEZHIP_INDIRECT_COUNT") != NULL;
    const int has_count = has_extension(device_extensions, device_count, "VK_KHR_draw_indirect_count");
    free(device_extensions);
    if (getenv("TEZHIP_MAINTENANCE6") && !null_index) { fprintf(stderr, "no VK_KHR_maintenance6\n"); return 1; }
    if (counting && !has_count) { fprintf(stderr, "no VK_KHR_draw_indirect_count\n"); return 1; }
    const char *device_names[3];
    uint32_t device_name_count = 0;
    if (needs_subset) device_names[device_name_count++] = subset;
    if (null_index) device_names[device_name_count++] = "VK_KHR_maintenance6";
    if (counting) device_names[device_name_count++] = "VK_KHR_draw_indirect_count";
    VkPhysicalDeviceMaintenance6FeaturesKHR maintenance6 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_6_FEATURES_KHR,
        .maintenance6 = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures features = {.multiDrawIndirect = VK_TRUE, .drawIndirectFirstInstance = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = null_index ? &maintenance6 : NULL,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues, .enabledExtensionCount = device_name_count,
        .ppEnabledExtensionNames = device_names, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    PFN_vkCmdDrawIndirectCountKHR draw_count = NULL;
    PFN_vkCmdDrawIndexedIndirectCountKHR draw_indexed_count = NULL;
    if (counting) {
        draw_count = (PFN_vkCmdDrawIndirectCountKHR)vkGetDeviceProcAddr(dev, "vkCmdDrawIndirectCountKHR");
        draw_indexed_count = (PFN_vkCmdDrawIndexedIndirectCountKHR)vkGetDeviceProcAddr(dev, "vkCmdDrawIndexedIndirectCountKHR");
        if (!draw_count || !draw_indexed_count) { fprintf(stderr, "no vkCmdDraw*IndirectCountKHR\n"); return 1; }
    }
    // The counted draws' records and counts: plain at 0 (cells 1-3), 32 bytes apart at 64 (8, 10),
    // indexed at 128 (13, 15), plain at 176 (10, 15); the counts at 224 (the first written later).
    Buffer counted = make_buffer(256, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    if (counting) {
        const uint32_t cells[3] = {1, 2, 3};
        for (int k = 0; k < 3; ++k) { const uint32_t r[4] = {6, 1, 0, cells[k]}; put(counted.mapped + 16 * k, r, 4); }
        const uint32_t far0[4] = {6, 1, 0, 8}, far1[4] = {6, 1, 0, 10};
        put(counted.mapped + 64, far0, 4);
        put(counted.mapped + 96, far1, 4);
        const uint32_t indexed2[5] = {6, 1, 0, 0, 13}, indexed3[5] = {6, 1, 0, 0, 15};
        put(counted.mapped + 128, indexed2, 5);
        put(counted.mapped + 148, indexed3, 5);
        const uint32_t none0[4] = {6, 1, 0, 10}, none1[4] = {6, 1, 0, 15};
        put(counted.mapped + 176, none0, 4);
        put(counted.mapped + 192, none1, 4);
        const uint32_t counts[4] = {0, 5, 1, 0};
        put(counted.mapped + 224, counts, 4);
    }

    // The commands the host writes; the rest of the buffer starts zeroed.
    Buffer commands = make_buffer(commands_bytes, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    const uint32_t plain0[4] = {6, 1, 0, 0}, plain1[4] = {6, 2, 6, 3}, empty[4] = {6, 0, 0, 14};
    const uint32_t indexed0[5] = {6, 1, 0, 8, 4}, indexed1[5] = {6, 1, 6, 0, 10};
    put(commands.mapped + plain_at, plain0, 4);
    put(commands.mapped + plain_at + plain_stride, plain1, 4);
    put(commands.mapped + indexed_at, indexed0, 5);
    put(commands.mapped + indexed_at + indexed_stride, indexed1, 5);
    put(commands.mapped + empty_at, empty, 4);
    Buffer indices = make_buffer(64, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    const uint16_t quad[12] = {0, 1, 2, 2, 1, 3, 4, 5, 6, 6, 5, 7};
    memcpy(indices.mapped, quad, sizeof quad);
    Buffer readback = make_buffer(side * side * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    enum { many_draws = 70000 };
    const int many = props.limits.maxDrawIndirectCount >= many_draws;
    Buffer lots = make_buffer(16 * many_draws, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    const uint32_t last[4] = {6, 1, 0, 14};
    put(lots.mapped + 16 * (many_draws - 1), last, 4);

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

    // The graphics pipeline: no vertex input, one push-constant word for both stages.
    VkPushConstantRange push_range = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4};
    VkPipelineLayoutCreateInfo glc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range};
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

    // The compute pipeline writes commands through one storage buffer at computed_at.
    VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo dlc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
        .pBindings = &binding};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &dlc, NULL, &set_layout));
    VkPipelineLayoutCreateInfo clc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout};
    VkPipelineLayout compute_layout;
    CHECK(vkCreatePipelineLayout(dev, &clc, NULL, &compute_layout));
    VkComputePipelineCreateInfo cpc = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = kernel,
                  .pName = "main"},
        .layout = compute_layout};
    VkPipeline compute;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpc, NULL, &compute));
    VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo dpc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
        .pPoolSizes = &pool_size};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &dpc, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo dsa = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &dsa, &set));
    VkDescriptorBufferInfo range = {commands.buffer, computed_at, 32};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &range};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);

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
    const uint32_t updated[4] = {6, 1, 0, 7}, groups[3] = {2, 1, 1};
    vkCmdUpdateBuffer(cmd, commands.buffer, updated_at, sizeof updated, updated);
    vkCmdUpdateBuffer(cmd, commands.buffer, groups_at, sizeof groups, groups);
    const uint32_t two = 2;
    if (counting) vkCmdUpdateBuffer(cmd, counted.buffer, 224, sizeof two, &two);
    VkMemoryBarrier written = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &written, 0, NULL, 0, NULL);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compute);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, compute_layout, 0, 1, &set, 0, NULL);
    vkCmdDispatchIndirect(cmd, commands.buffer, groups_at);
    VkMemoryBarrier computed = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &computed, 0, NULL, 0,
        NULL);
    VkClearValue clear = {.color = {.float32 = {0, 0, 0, 0}}};
    VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {side, side}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, graphics);
    const uint32_t plain = 0, indexed = 1;
    vkCmdPushConstants(cmd, graphics_layout, push_range.stageFlags, 0, 4, &plain);
    vkCmdDrawIndirect(cmd, commands.buffer, plain_at, 2, plain_stride);
    vkCmdDrawIndirect(cmd, commands.buffer, updated_at, 1, 0);
    vkCmdDrawIndirect(cmd, commands.buffer, computed_at, 2, 16);
    vkCmdDrawIndirect(cmd, commands.buffer, empty_at, 1, 16);
    vkCmdDrawIndirect(cmd, commands.buffer, 0, 0, 0);
    if (many) vkCmdDrawIndirect(cmd, lots.buffer, 0, many_draws, 16);
    vkCmdPushConstants(cmd, graphics_layout, push_range.stageFlags, 0, 4, &indexed);
    if (null_index) {
        // The buffer's indexed command at zero_indexed_at is all zeros: no indices.
        vkCmdBindIndexBuffer(cmd, VK_NULL_HANDLE, 0, VK_INDEX_TYPE_UINT16);
        vkCmdDrawIndexed(cmd, 0, 1, 0, 0, 0);
        vkCmdDrawIndirect(cmd, commands.buffer, empty_at, 1, 16);
        vkCmdDrawIndexed(cmd, 0, 1, 0, 0, 0);
        vkCmdDrawIndexedIndirect(cmd, commands.buffer, zero_indexed_at, 1, indexed_stride);
    }
    vkCmdBindIndexBuffer(cmd, indices.buffer, 0, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexedIndirect(cmd, commands.buffer, indexed_at, 2, indexed_stride);
    if (counting) {
        draw_indexed_count(cmd, counted.buffer, 128, counted.buffer, 232, 2, 20);
        vkCmdPushConstants(cmd, graphics_layout, push_range.stageFlags, 0, 4, &plain);
        draw_count(cmd, counted.buffer, 0, counted.buffer, 224, 3, 16);
        draw_count(cmd, counted.buffer, 64, counted.buffer, 228, 1, 32);
        draw_count(cmd, counted.buffer, 176, counted.buffer, 236, 2, 16);
    }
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

    // Cells drawn: 1 for a plain draw, 2 for an indexed one.
    int drawn[16] = {0};
    drawn[0] = drawn[4] = drawn[5] = drawn[7] = drawn[9] = drawn[12] = 1;
    drawn[6] = drawn[11] = 2;
    if (many) drawn[14] = 1;
    if (counting) drawn[1] = drawn[2] = drawn[8] = 1, drawn[13] = 2;
    int wrong = 0;
    for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
        const int cell = (y / cell_side) * 4 + x / cell_side, cx = x % cell_side, cy = y % cell_side;
        const int inside = drawn[cell] && cx >= 1 && cx < cell_side - 1 && cy >= 1 && cy < cell_side - 1;
        uint8_t want[4] = {0, 0, 0, 0};
        if (inside) want[0] = (uint8_t)((cell + 1) * 15), want[1] = 255, want[2] = drawn[cell] == 2 ? 255 : 0, want[3] = 255;
        const uint8_t *got = readback.mapped + 4 * (y * side + x);
        if (memcmp(got, want, 4) && wrong++ < 12)
            fprintf(stderr, "texel (%d,%d) cell %d: got %u %u %u %u, expected %u %u %u %u\n", x, y, cell, got[0], got[1], got[2],
                got[3], want[0], want[1], want[2], want[3]);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipeline(dev, compute, NULL);
    vkDestroyPipelineLayout(dev, compute_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyPipeline(dev, graphics, NULL);
    vkDestroyPipelineLayout(dev, graphics_layout, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyShaderModule(dev, kernel, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, target, NULL);
    vkFreeMemory(dev, target_memory, NULL);
    Buffer buffers[5] = {commands, indices, readback, lots, counted};
    for (int i = 0; i < 5; ++i) {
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
        fprintf(stderr, "%d texels wrong, %u validation errors\n", wrong, atomic_load(&validation_errors));
        return 1;
    }
    printf("indirect: plain and indexed indirect draws from host, transfer and compute writes, and an indirect dispatch%s\n",
        counting ? ", and draws counted by a buffer" : "");
    return 0;
}
