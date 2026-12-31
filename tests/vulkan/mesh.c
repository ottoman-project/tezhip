// Mesh shading (VK_EXT_mesh_shader's meshShader) on a Vulkan driver, every texel of a 16x16
// R32G32B32A32_UINT target checked: mesh.mesh drawn by vkCmdDrawMeshTasksEXT(2, 1, 1), each
// workgroup a quad over its half of the target, through a uniform buffer and a push constant of
// the mesh stage; mesh.frag writes each fragment's vertex tag (flat), primitive tag
// (perprimitiveEXT) and primitive id. A quad's top-left triangle (where 2x + y < 15 within its
// half) is primitive 0, its other primitive 1; primitive 2, over the lower-left half and drawn
// last, is culled (CullPrimitiveEXT).
//
// TEZHIP_MESH_SILENT=1 draws without a fragment stage into a color and a D32_SFLOAT depth
// attachment, depth tested and written: the colors keep their clear value (Vulkan leaves them
// undefined; Tezhip writes none), and the depth is each quad's (0.25 left, 0.5 right).
//
// TEZHIP_MESH_GRID=1 draws MESH.mesh.spv as mesh_grid.mesh: vkCmdDrawMeshTasksEXT(64, 256, 256),
// 2^22 workgroups, each marking its bit in the storage buffer at binding 1 when its ids fit the
// grid; every bit must be set, and no workgroup may find its ids wrong. It draws without a fragment
// stage (the grid stage writes no primitive, nor mesh.frag's inputs).
//
// TEZHIP_MESH_INDIRECT=1 draws vkCmdDrawMeshTasksIndirectEXT instead: one command of two draws of
// one workgroup each, from byte 16 of the buffer, 20 bytes apart (gl_DrawID places the quads; the
// vertex tags then lack the 100000 gl_NumWorkGroups.x of 2 adds). With TEZHIP_MESH_GRID too, the
// grid (either one below) is one indirect draw, its counts in the buffer, checked as the grid is.
// With TEZHIP_MESH_COUNT=1 too (VK_KHR_draw_indirect_count), the two draws are
// vkCmdDrawMeshTasksIndirectCountEXT's, counted 2 of at most 3 by the buffer (the third, past the
// count, would draw quads 2 and 3, off the target), and a second command's draw of two workgroups,
// counted 0 after another push constant, must draw nothing (it would overwrite the quads' tags).
//
// With a task stage first (TASK.task.spv, taskShader): mesh_task.task's two task workgroups fill
// their payloads across invocations from the push constant and the uniform buffer, each launching
// two mesh workgroups (its first invocation's count; the others ask for three), and mesh_task.mesh
// draws quad 2 t + g of four, its vertex tags from the payload; every texel checked, direct and
// indirect (TEZHIP_MESH_INDIRECT: two draws, gl_DrawID placing the second). With TEZHIP_MESH_GRID,
// mesh_task_grid's (64, 64, 1) task workgroups, past the 2,048 Tezhip draws in one Metal draw, each
// launch one mesh workgroup marking its task's bit, and task workgroup 0 launches 40 x 40, past
// Metal's 1,024 a task workgroup: the first 25 rows of 40 draw (Tezhip's documented limit), with
// gl_NumWorkGroups (40, 25, 1). With TEZHIP_MESH_FLOOD (and mesh_task_flood's stages), each of the
// (64, 64, 1) task workgroups launches 32 x 32 mesh workgroups, 2^22 in all, past the 2^21 Metal
// runs in one draw, each marking its bit; every bit must be set (direct, or indirect too).
//
// usage: vulkan_mesh [TASK.task.spv] MESH.mesh.spv FRAGMENT.frag.spv
#define VK_ENABLE_BETA_EXTENSIONS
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
static void drop_buffer(Buffer b) {
    vkDestroyBuffer(dev, b.buffer, NULL);
    vkFreeMemory(dev, b.memory, NULL);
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
static void fail(int x, int y, int c, uint32_t got, uint32_t want) {
    if (failures++ < 16) fprintf(stderr, "texel (%d, %d) channel %d: %u, expected %u\n", x, y, c, got, want);
}

enum { side = 16 };

int main(int argc, char **argv) {
    if (argc != 3 && argc != 4) return 2;
    const int tasked = argc == 4;
    const char *mesh_path = argv[argc - 2], *fragment_path = argv[argc - 1];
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip mesh",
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
    VkPhysicalDeviceMeshShaderFeaturesEXT mesh_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 features2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &mesh_features};
    vkGetPhysicalDeviceFeatures2(adapter, &features2);
    if (!mesh_features.meshShader) { fprintf(stderr, "no meshShader feature\n"); return 1; }
    // mesh.frag reads PrimitiveId (the Geometry capability); the indirect mode draws two draws.
    if (!features2.features.geometryShader || !features2.features.multiDrawIndirect) {
        fprintf(stderr, "no geometryShader or multiDrawIndirect feature\n");
        return 1;
    }
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    // Mesh shaders are SPIR-V 1.4 (VK_KHR_spirv_1_4, which needs VK_KHR_shader_float_controls).
    const char *device_names[5] = {VK_EXT_MESH_SHADER_EXTENSION_NAME, VK_KHR_SPIRV_1_4_EXTENSION_NAME, VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME};
    uint32_t name_count = 3;
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) device_names[name_count++] = "VK_KHR_portability_subset";
    const int counted = getenv("TEZHIP_MESH_COUNT") != NULL;
    if (counted && !has_extension(device_extensions, device_count, VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME)) {
        fprintf(stderr, "no %s\n", VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME);
        return 1;
    }
    if (counted) device_names[name_count++] = VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME;
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    // gl_DrawID: shaderDrawParameters.
    VkPhysicalDeviceShaderDrawParametersFeatures draw_parameters = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES,
        .shaderDrawParameters = VK_TRUE};
    if (tasked && !mesh_features.taskShader) { fprintf(stderr, "no taskShader feature\n"); return 1; }
    VkPhysicalDeviceMeshShaderFeaturesEXT enable_mesh = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT,
        .pNext = &draw_parameters, .taskShader = tasked ? VK_TRUE : VK_FALSE, .meshShader = VK_TRUE};
    VkPhysicalDeviceFeatures enable_core = {.geometryShader = VK_TRUE, .multiDrawIndirect = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &enable_mesh, .queueCreateInfoCount = 1,
        .pEnabledFeatures = &enable_core,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = device_names};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    PFN_vkCmdDrawMeshTasksEXT draw_mesh_tasks = (PFN_vkCmdDrawMeshTasksEXT)vkGetDeviceProcAddr(dev, "vkCmdDrawMeshTasksEXT");
    PFN_vkCmdDrawMeshTasksIndirectEXT draw_mesh_tasks_indirect =
        (PFN_vkCmdDrawMeshTasksIndirectEXT)vkGetDeviceProcAddr(dev, "vkCmdDrawMeshTasksIndirectEXT");
    if (!draw_mesh_tasks || !draw_mesh_tasks_indirect) { fprintf(stderr, "no vkCmdDrawMeshTasksEXT or vkCmdDrawMeshTasksIndirectEXT\n"); return 1; }
    const int indirect = getenv("TEZHIP_MESH_INDIRECT") != NULL;
    PFN_vkCmdDrawMeshTasksIndirectCountEXT draw_mesh_tasks_count = counted ?
        (PFN_vkCmdDrawMeshTasksIndirectCountEXT)vkGetDeviceProcAddr(dev, "vkCmdDrawMeshTasksIndirectCountEXT") : NULL;
    if (counted && (!draw_mesh_tasks_count || !indirect)) { fprintf(stderr, "no vkCmdDrawMeshTasksIndirectCountEXT, or no TEZHIP_MESH_INDIRECT\n"); return 1; }
    const int silent = getenv("TEZHIP_MESH_SILENT") != NULL;
    const int gridded = getenv("TEZHIP_MESH_GRID") != NULL || getenv("TEZHIP_MESH_FLOOD") != NULL;
    const int flood = getenv("TEZHIP_MESH_FLOOD") != NULL;

    const VkFormat format = VK_FORMAT_R32G32B32A32_UINT;
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = format, .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, image, &req);
    VkDeviceMemory image_memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, image, image_memory, 0));
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &view));
    Buffer readback = make_buffer(side * side * 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    // The silent draw's depth attachment and its readback.
    VkImageCreateInfo depth_info = image_info;
    depth_info.format = VK_FORMAT_D32_SFLOAT;
    depth_info.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkImage depth_image;
    CHECK(vkCreateImage(dev, &depth_info, NULL, &depth_image));
    vkGetImageMemoryRequirements(dev, depth_image, &req);
    VkDeviceMemory depth_memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, depth_image, depth_memory, 0));
    VkImageViewCreateInfo depth_view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = depth_image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_D32_SFLOAT, .subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1}};
    VkImageView depth_view;
    CHECK(vkCreateImageView(dev, &depth_view_info, NULL, &depth_view));
    Buffer depth_readback = make_buffer(side * side * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkAttachmentDescription attachments[2] = {
        {0, format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
         VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL},
        {0, VK_FORMAT_D32_SFLOAT, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
         VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL}};
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_ref = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref, .pDepthStencilAttachment = silent ? &depth_ref : NULL};
    VkSubpassDependency dependency = {0, VK_SUBPASS_EXTERNAL,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = silent ? 2 : 1,
        .pAttachments = attachments, .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &dependency};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
    const VkImageView views[2] = {view, depth_view};
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
        .attachmentCount = silent ? 2 : 1, .pAttachments = views, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));

    // Set 0: the mesh stage's uniform buffer (extent.x 1.0), and the grid mode's marks.
    const VkShaderStageFlags stage_flags = VK_SHADER_STAGE_MESH_BIT_EXT | (tasked ? VK_SHADER_STAGE_TASK_BIT_EXT : 0);
    VkDescriptorSetLayoutBinding bindings[2] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, stage_flags, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stage_flags, NULL}};
    VkDescriptorSetLayoutCreateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &set_info, NULL, &set_layout));
    VkPushConstantRange push_range = {stage_flags, 0, 4};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout, .pushConstantRangeCount = 1, .pPushConstantRanges = &push_range};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &pipeline_layout));
    Buffer uniform = make_buffer(256, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    const float extent[4] = {1.0f, 1.0f, 0.0f, 0.0f};
    memcpy(uniform.mapped, extent, sizeof extent);
    // The grid mode's marks: a word of wrong ids, then a bit a workgroup.
    enum { grid_workgroups = 64 * 256 * 256 };
    Buffer marks = make_buffer(8 + grid_workgroups / 8, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memset(marks.mapped, 0, 8 + grid_workgroups / 8);
    VkDescriptorPoolSize pool_sizes[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2,
        .pPoolSizes = pool_sizes};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo set_alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &set_alloc, &set));
    VkDescriptorBufferInfo buffer_infos[2] = {{uniform.buffer, 0, 16}, {marks.buffer, 0, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet writes[2] = {{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &buffer_infos[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &buffer_infos[1]}};
    vkUpdateDescriptorSets(dev, 2, writes, 0, NULL);

    // The task stage (when given), the mesh stage and the fragment stage.
    VkShaderModule modules[3] = {shader(mesh_path), shader(fragment_path), tasked ? shader(argv[1]) : VK_NULL_HANDLE};
    VkPipelineShaderStageCreateInfo stages[3] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_TASK_BIT_EXT, .module = modules[2], .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_MESH_BIT_EXT, .module = modules[0], .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = modules[1], .pName = "main"}};
    VkViewport viewport = {0, 0, side, side, 0, 1};
    VkRect2D whole = {{0, 0}, {side, side}};
    VkPipelineViewportStateCreateInfo viewport_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &whole};
    VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .frontFace = VK_FRONT_FACE_CLOCKWISE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo multisample = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blend_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    // No vertex input or input assembly: a mesh pipeline takes neither.
    VkPipelineDepthStencilStateCreateInfo depth_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_LESS};
    VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = (silent || gridded ? 1 : 2) + (tasked ? 1 : 0), .pStages = tasked ? stages : stages + 1, .pViewportState = &viewport_state, .pRasterizationState = &raster, .pMultisampleState = &multisample,
        .pDepthStencilState = silent ? &depth_state : NULL, .pColorBlendState = &blend_state, .layout = pipeline_layout, .renderPass = pass};
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_alloc, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(command, &begin));
    // The silent draw's colors keep their clear value, 0x5555 each.
    const uint32_t cleared = silent ? 0x5555 : 0;
    VkClearValue clears[2] = {{.color = {.uint32 = {cleared, cleared, cleared, cleared}}}, {.depthStencil = {1.0f, 0}}};
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
        .framebuffer = framebuffer, .renderArea = whole, .clearValueCount = silent ? 2 : 1, .pClearValues = clears};
    vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_layout, 0, 1, &set, 0, NULL);
    const uint32_t base = 1000;
    vkCmdPushConstants(command, pipeline_layout, stage_flags, 0, 4, &base);
    // The indirect draws' workgroup counts: two draws of one workgroup, from byte 16, 20 bytes apart;
    // counted, a third past their count at 56 and another command's at 80, and the counts (2 and 0)
    // at 96 and 100.
    Buffer arguments = make_buffer(128, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    const uint32_t words[13] = {1, 1, 1, 0xdead, 0xdead, 1, 1, 1, 0xdead, 0xdead, 1, 1, 1};
    memcpy(arguments.mapped + 16, words, 9 * sizeof words[0]);
    if (counted) {
        memcpy(arguments.mapped + 16, words, sizeof words);
        const uint32_t again[3] = {2, 1, 1}, counts[2] = {2, 0};
        memcpy(arguments.mapped + 80, again, sizeof again);
        memcpy(arguments.mapped + 96, counts, sizeof counts);
    }
    if (gridded && indirect) {
        const uint32_t grid[3] = {64, tasked ? 64u : 256u, tasked ? 1u : 256u};
        memcpy(arguments.mapped, grid, sizeof grid);
        draw_mesh_tasks_indirect(command, arguments.buffer, 0, 1, 12);
    } else if (gridded && tasked) draw_mesh_tasks(command, 64, 64, 1);
    else if (gridded) draw_mesh_tasks(command, 64, 256, 256);
    else if (counted) {
        draw_mesh_tasks_count(command, arguments.buffer, 16, arguments.buffer, 96, 3, 20);
        // Another push constant, which the draws counted 0 would put in every tag.
        const uint32_t other = 5000;
        vkCmdPushConstants(command, pipeline_layout, stage_flags, 0, 4, &other);
        draw_mesh_tasks_count(command, arguments.buffer, 80, arguments.buffer, 100, 1, 12);
    }
    else if (indirect) draw_mesh_tasks_indirect(command, arguments.buffer, 16, 2, 20);
    else draw_mesh_tasks(command, 2, 1, 1);
    vkCmdEndRenderPass(command);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    if (silent) {
        VkBufferImageCopy depth_region = {.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
        vkCmdCopyImageToBuffer(command, depth_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, depth_readback.buffer, 1, &depth_region);
    }
    VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_MESH_SHADER_BIT_EXT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host,
        0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    if (flood) {
        // Every task workgroup's 1,024 mesh workgroups' bits, from word 2.
        const uint32_t *words = (const uint32_t *)marks.mapped;
        if (words[0]) { fprintf(stderr, "%u workgroups found their ids wrong\n", words[0]); ++failures; }
        uint32_t missing = 0, first = 0;
        for (uint32_t i = 0; i < 4096u * 1024u; ++i)
            if (!((words[2 + i / 32] >> (i % 32)) & 1) && missing++ == 0) first = i;
        if (missing) { fprintf(stderr, "%u mesh workgroups did not run, the first %u\n", missing, first); ++failures; }
    } else if (gridded && tasked) {
        // Task workgroups 1 to 4,095 mark bits 1 to 4,095; workgroup 0's 1,000 mesh workgroups
        // bits 4,096 to 5,095.
        const uint32_t *words = (const uint32_t *)marks.mapped;
        if (words[0]) { fprintf(stderr, "%u workgroups found their ids wrong\n", words[0]); ++failures; }
        if (words[1] != 1000) { fprintf(stderr, "task workgroup 0 launched %u mesh workgroups, expected 1000\n", words[1]); ++failures; }
        uint32_t missing = 0, first = 0;
        for (uint32_t i = 1; i < 4096 + 1000; ++i)
            if (!((words[2 + i / 32] >> (i % 32)) & 1) && missing++ == 0) first = i;
        if (missing) { fprintf(stderr, "%u marks missing, the first %u\n", missing, first); ++failures; }
    } else if (gridded) {
        const uint32_t *words = (const uint32_t *)marks.mapped;
        if (words[0]) { fprintf(stderr, "%u workgroups found their ids wrong\n", words[0]); ++failures; }
        uint32_t missing = 0, first = 0;
        for (uint32_t i = 0; i < grid_workgroups; ++i)
            if (!((words[1 + i / 32] >> (i % 32)) & 1) && missing++ == 0) first = i;
        if (missing) { fprintf(stderr, "%u workgroups did not run, the first %u\n", missing, first); ++failures; }
    }
    for (int y = 0; y < side && !gridded; ++y)
        for (int x = 0; x < side; ++x) {
            const uint32_t *t = (const uint32_t *)(readback.mapped + ((size_t)y * side + (size_t)x) * 16);
            if (tasked) {
                // Quad q = x / 4 of task t = q / 2 and mesh workgroup g = q % 2; primitive 0 left of
                // the diagonal from (4 q + 4, 0) to (4 q, 16), its first vertex 0; primitive 1 right
                // of it, its first vertex 1.
                const uint32_t q = (uint32_t)x / 4, lx = (uint32_t)x % 4, task = q / 2, mesh = q % 2;
                const uint32_t p = 4 * lx + (uint32_t)y < 14 ? 0 : 1;
                const uint32_t want[4] = {base + 1000 * task + p + 10 * mesh, 100 + 10 * q + p, 10 * q + p, 7};
                for (int c = 0; c < 4; ++c) if (t[c] != want[c]) fail(x, y, c, t[c], want[c]);
                continue;
            }
            const uint32_t g = x >= side / 2, local = (uint32_t)x - g * side / 2;
            // Primitive 0 (vertices 0, 1, 2) left of the diagonal from (8, 0) to (0, 16), its first
            // vertex 0; primitive 1 (vertices 1, 3, 2) right of it, its first vertex 1.
            const uint32_t p = 2 * local + (uint32_t)y < 15 ? 0 : 1;
            const uint32_t want[4] = {base + 4 * g + p + (indirect ? 0 : 100000), 100 + 10 * g + p, 10 * g + p, 7};
            for (int c = 0; c < 4; ++c) {
                const uint32_t expected = silent ? cleared : want[c];
                if (t[c] != expected) fail(x, y, c, t[c], expected);
            }
            if (silent) {
                float depth;
                memcpy(&depth, depth_readback.mapped + ((size_t)y * side + (size_t)x) * 4, sizeof depth);
                if (depth != 0.25f * (float)(g + 1)) {
                    if (failures++ < 8) fprintf(stderr, "texel (%d, %d) depth: %g, expected %g\n", x, y, depth, 0.25 * (g + 1));
                }
            }
        }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    for (int i = 0; i < 3; ++i) if (modules[i]) vkDestroyShaderModule(dev, modules[i], NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, image, NULL);
    vkFreeMemory(dev, image_memory, NULL);
    vkDestroyImageView(dev, depth_view, NULL);
    vkDestroyImage(dev, depth_image, NULL);
    vkFreeMemory(dev, depth_memory, NULL);
    drop_buffer(depth_readback);
    drop_buffer(readback);
    drop_buffer(uniform);
    drop_buffer(arguments);
    drop_buffer(marks);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    if (flood) {
        printf("task flood%s: 4,096 task workgroups launching 1,024 mesh workgroups each, 2^22, all run\n", indirect ? " (indirect)" : "");
        return 0;
    }
    if (gridded && tasked) {
        printf("task grid: 4,096 task workgroups in parts, each launching its mesh workgroups; 1,600 drawn as the first 1,000\n");
        return 0;
    }
    if (gridded) {
        printf("mesh grid: 2^22 workgroups ran once each with their ids\n");
        return 0;
    }
    if (silent) {
        printf("mesh (no fragment stage): colors kept, depth tested and written\n");
        return 0;
    }
    if (tasked) {
        printf("task%s: payloads across invocations, the first invocation's launch, quads from both task workgroups match\n",
               counted ? " (indirect, counted by a buffer)" : indirect ? " (indirect)" : "");
        return 0;
    }
    printf("mesh%s: workgroups, shared memory, outputs written across invocations, culled primitives, primitive tags and ids match\n",
        counted ? " (indirect, counted by a buffer)" : indirect ? " (indirect)" : "");
    return 0;
}
