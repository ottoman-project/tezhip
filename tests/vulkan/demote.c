// Demotion and termination of fragment invocations (VK_EXT_shader_demote_to_helper_invocation,
// VK_KHR_shader_terminate_invocation) on a Vulkan driver, every result checked: a full-target
// triangle over a 16x16 RGBA32_SFLOAT target whose odd columns demote (demote.frag) or terminate
// (terminate.frag). Even columns must hold (2x + 2, 1, 0, 1) — demote.frag's fine x derivative of
// x squared, which needs the demoted neighbours to go on as helpers — and store 1 (neither helper
// read true); odd columns keep the clear and store nothing; no helper counts itself. With
// TEZHIP_SAMPLES=4 the pass renders at 4 samples and resolves; Metal then runs a discarded
// fragment's stores and atomics unless Tezhip stops them. The count of invocations is 128 at one
// sample, and at 4 samples between 128 and 512 (Metal runs fragment functions that write memory
// per sample).
//
// discard.frag compiled for Vulkan 1.3 (discard_spirv16.frag.spv) demotes through GLSL's discard,
// which SPIR-V 1.6 makes OpDemoteToHelperInvocation: the demote expectations hold for it, with
// TEZHIP_INSTANCE_MINOR=3 asking for the Vulkan 1.3 instance such a module needs.
//
// usage: vulkan_demote VERT.spv FRAG.spv demote|terminate
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 16, pixels = side * side };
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
    if (argc != 4 || (strcmp(argv[3], "demote") && strcmp(argv[3], "terminate"))) {
        fprintf(stderr, "usage: %s VERT.spv FRAG.spv demote|terminate\n", argv[0]); return 2;
    }
    const int demoting = !strcmp(argv[3], "demote");
    const char *samples_env = getenv("TEZHIP_SAMPLES");
    const VkSampleCountFlagBits samples = samples_env && atoi(samples_env) == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[3] = {VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME};
    uint32_t enabled_count = 1;
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    const char *instance_minor = getenv("TEZHIP_INSTANCE_MINOR");
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip demote",
        .apiVersion = instance_minor ? VK_MAKE_API_VERSION(0, 1, (uint32_t)atoi(instance_minor), 0) : VK_API_VERSION_1_0};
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
    const char *wanted = demoting ? "VK_EXT_shader_demote_to_helper_invocation" : "VK_KHR_shader_terminate_invocation";
    if (!has_extension(device_extensions, device_count, wanted)) { fprintf(stderr, "no %s\n", wanted); return 1; }
    const char *names[2] = {wanted, "VK_KHR_portability_subset"};
    uint32_t name_count = has_extension(device_extensions, device_count, names[1]) ? 2 : 1;
    free(device_extensions);
    // The extensions' features, through the extension's query (Tezhip over host Vulkan is a 1.0 device).
    VkPhysicalDeviceShaderDemoteToHelperInvocationFeatures demote = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DEMOTE_TO_HELPER_INVOCATION_FEATURES};
    VkPhysicalDeviceShaderTerminateInvocationFeatures terminate = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_TERMINATE_INVOCATION_FEATURES, .pNext = &demote};
    PFN_vkGetPhysicalDeviceFeatures2KHR features2 =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    if (!features2) { fprintf(stderr, "no vkGetPhysicalDeviceFeatures2KHR\n"); return 1; }
    VkPhysicalDeviceFeatures2 query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &terminate};
    features2(adapter, &query);
    if (demoting ? !demote.shaderDemoteToHelperInvocation : !terminate.shaderTerminateInvocation) {
        fprintf(stderr, "the %s feature is not reported\n", argv[3]); return 1;
    }
    VkPhysicalDeviceShaderDemoteToHelperInvocationFeatures enable_demote = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DEMOTE_TO_HELPER_INVOCATION_FEATURES, .shaderDemoteToHelperInvocation = VK_TRUE};
    VkPhysicalDeviceShaderTerminateInvocationFeatures enable_terminate = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_TERMINATE_INVOCATION_FEATURES, .shaderTerminateInvocation = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures offered;
    vkGetPhysicalDeviceFeatures(adapter, &offered);
    if (!offered.fragmentStoresAndAtomics) { fprintf(stderr, "fragmentStoresAndAtomics is not reported\n"); return 1; }
    VkPhysicalDeviceFeatures features = {.fragmentStoresAndAtomics = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = demoting ? (void *)&enable_demote : (void *)&enable_terminate,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    Buffer readback = make_buffer(pixels * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    // count, helpers, stores[256].
    Buffer results = make_buffer(4 * 258, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memset(results.mapped, 0, 4 * 258);
    VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R32G32B32A32_SFLOAT, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage target;
    CHECK(vkCreateImage(dev, &ic, NULL, &target));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, target, &req);
    VkDeviceMemory target_memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, target, target_memory, 0));
    VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = target, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R32G32B32A32_SFLOAT, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &vc, NULL, &view));
    // At 4 samples, a multisampled attachment resolved into the target.
    const int multisampled = samples != VK_SAMPLE_COUNT_1_BIT;
    VkImage ms_image = VK_NULL_HANDLE;
    VkDeviceMemory ms_memory = VK_NULL_HANDLE;
    VkImageView ms_view = VK_NULL_HANDLE;
    if (multisampled) {
        VkImageCreateInfo mic = ic;
        mic.samples = samples; mic.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        CHECK(vkCreateImage(dev, &mic, NULL, &ms_image));
        VkMemoryRequirements ms_req;
        vkGetImageMemoryRequirements(dev, ms_image, &ms_req);
        ms_memory = bind(ms_req, 0);
        CHECK(vkBindImageMemory(dev, ms_image, ms_memory, 0));
        VkImageViewCreateInfo mvc = vc;
        mvc.image = ms_image;
        CHECK(vkCreateImageView(dev, &mvc, NULL, &ms_view));
    }
    VkAttachmentDescription attachments[2] = {
        {.format = VK_FORMAT_R32G32B32A32_SFLOAT, .samples = samples,
         .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = multisampled ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE,
         .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
         .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
         .finalLayout = multisampled ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        {.format = VK_FORMAT_R32G32B32A32_SFLOAT, .samples = VK_SAMPLE_COUNT_1_BIT,
         .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
         .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
         .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL}};
    VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference resolve_ref = {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &ref, .pResolveAttachments = multisampled ? &resolve_ref : NULL};
    VkSubpassDependency dependencies[2] = {
        {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT},
        {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT}};
    VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = multisampled ? 2 : 1,
        .pAttachments = attachments,
        .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 2, .pDependencies = dependencies};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &rc, NULL, &pass));
    VkImageView views[2] = {multisampled ? ms_view : view, view};
    VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
        .attachmentCount = multisampled ? 2 : 1, .pAttachments = views, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &fc, NULL, &framebuffer));
    VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo dlc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
        .pBindings = &binding};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &dlc, NULL, &set_layout));
    VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo dpc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
        .pPoolSizes = &pool_size};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &dpc, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo dsa = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &dsa, &set));
    VkDescriptorBufferInfo bi = {results.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);
    VkPipelineLayoutCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &set_layout};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &lc, NULL, &layout));
    VkShaderModule vertex = shader(argv[1]), fragment = shader(argv[2]);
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
        .rasterizationSamples = samples};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkGraphicsPipelineCreateInfo gpc = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages,
        .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
        .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = layout, .renderPass = pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpc, NULL, &pipeline));
    VkCommandPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(dev, &pc, NULL, &pool));
    VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &ca, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkClearValue clear = {.color.float32 = {-1, -1, -1, -1}};
    VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {side, side}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, NULL);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy back = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &back);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT |
        VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
        &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
    int wrong = 0;
    const float *got = (const float *)readback.mapped;
    const uint32_t *r = (const uint32_t *)results.mapped;
    for (int p = 0; p < pixels; ++p) {
        const int x = p % side;
        const float even[4] = {2.0f * (float)x + 2.0f, 1, 0, 1}, clear[4] = {-1, -1, -1, -1};
        const float *want = x % 2 == 0 ? even : clear;
        if (memcmp(got + 4 * p, want, 4 * sizeof(float)) && wrong++ < 8)
            fprintf(stderr, "texel %d: got %g %g %g %g, expected %g %g %g %g\n", p, got[4 * p], got[4 * p + 1], got[4 * p + 2], got[4 * p + 3],
                want[0], want[1], want[2], want[3]);
        const uint32_t store = x % 2 == 0 ? 1u : 0u;
        if (r[2 + p] != store && wrong++ < 8) fprintf(stderr, "store %d: got %u, expected %u\n", p, r[2 + p], store);
    }
    const uint32_t most = 128u * (uint32_t)samples;
    if ((r[0] < 128u || r[0] > most || (!multisampled && r[0] != 128u)) && wrong++ < 8)
        fprintf(stderr, "count: got %u, expected %s\n", r[0], multisampled ? "128 to 512" : "128");
    if (r[1] != 0 && wrong++ < 8) fprintf(stderr, "helpers counted: %u\n", r[1]);
    // The count outlives the buffer's memory, freed below.
    const uint32_t invocations = r[0];
    vkDestroyCommandPool(dev, pool, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyBuffer(dev, results.buffer, NULL);
    vkFreeMemory(dev, results.memory, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    if (multisampled) {
        vkDestroyImageView(dev, ms_view, NULL);
        vkDestroyImage(dev, ms_image, NULL);
        vkFreeMemory(dev, ms_memory, NULL);
    }
    vkDestroyImage(dev, target, NULL);
    vkFreeMemory(dev, target_memory, NULL);
    vkDestroyBuffer(dev, readback.buffer, NULL);
    vkFreeMemory(dev, readback.memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (wrong) { fprintf(stderr, "%d results wrong\n", wrong); return 1; }
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    printf("%s at %d samples: odd columns without effect, helpers kept derivatives (%u invocations) on %s\n", argv[3], (int)samples, invocations, props.deviceName);
    return 0;
}
