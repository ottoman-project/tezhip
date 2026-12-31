// VK_KHR_maintenance7 on a Vulkan driver, every result checked. The feature and its properties: totals of dynamic buffers
// at least the per-set limits (and update-after-bind ones where descriptor indexing is offered). The layered implementations
// (VkPhysicalDeviceLayeredApiPropertiesListKHR) by both calls, each with VkPhysicalDeviceLayeredApiVulkanPropertiesKHR and
// its driver and ID properties chained: a Vulkan one's vendor and device match its properties, whose limits and sparse
// properties are zeroed; another's Vulkan properties are left as they were (filled with 0xFF); an array of none takes none.
// Tezhip Metal must report the Metal device alone, under the name Tezhip shows; Tezhip over host Vulkan the host last, as the
// adapter Tezhip names, with its device's UUID. A timestamp read as 32 and 64 bits, by vkGetQueryPoolResults and by
// vkCmdCopyQueryPoolResults: the 32-bit results must be the 64-bit ones' low bits (maintenance7's rule). Pixels: a render
// pass whose subpass takes inline commands and secondaries (VK_SUBPASS_CONTENTS_INLINE_AND_SECONDARY_COMMAND_BUFFERS_KHR)
// draws a quad inline, one from a secondary and one inline again, and where dynamic rendering is offered a pass begun with
// VK_RENDERING_CONTENTS_INLINE_BIT_KHR and secondaries does the same below them (quad.vert, quad.frag); every texel checked.
//
// A device without the extension is skipped unless `require` is given.
//
// usage: vulkan_maintenance7 QUAD.vert.spv QUAD.frag.spv [require]
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
// VK_KHR_portability_subset is among Vulkan's provisional extensions.
#define VK_ENABLE_BETA_EXTENSIONS
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

// The image's side; each pass draws three quads in its half (render pass: top, dynamic rendering: bottom).
enum { side = 32 };

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties memory_properties;
static int failures;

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
typedef struct { VkBuffer buffer; VkDeviceMemory memory; void *mapped; } Buffer;
static Buffer make_buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    Buffer b;
    CHECK(vkCreateBuffer(dev, &info, NULL, &b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, b.buffer, &req);
    b.memory = bind(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, b.buffer, b.memory, 0));
    CHECK(vkMapMemory(dev, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped));
    memset(b.mapped, 0, (size_t)size);
    return b;
}
static void drop_buffer(Buffer b) {
    vkDestroyBuffer(dev, b.buffer, NULL);
    vkFreeMemory(dev, b.memory, NULL);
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
static int all_bytes(const void *data, size_t size, uint8_t value) {
    for (size_t i = 0; i < size; ++i) if (((const uint8_t *)data)[i] != value) return 0;
    return 1;
}
#define EXPECT(condition, ...) do { if (!(condition)) { fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); ++failures; } } while (0)

// The push constants of tests/vulkan/quad.vert and quad.frag: a rectangle in clip space (x0, y0, x1, y1), color, depth.
typedef struct { float rect[4]; float color[4]; float depth; } Quad;
static VkPipelineLayout quad_layout;
// Quads: three in each half, a texel apart; the colors their texels must take.
enum { quads = 6 };
static const int quad_x[quads] = {2, 12, 22, 2, 12, 22}, quad_y[quads] = {4, 4, 4, 20, 20, 20};
enum { quad_side = 8 };
static const uint8_t quad_colors[quads][4] = {{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255},
    {255, 255, 0, 255}, {0, 255, 255, 255}, {255, 0, 255, 255}};
static void draw_quad(VkCommandBuffer command, VkPipeline pipeline, int k) {
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    Quad q = {{-1 + 2.0f * quad_x[k] / side, -1 + 2.0f * quad_y[k] / side, -1 + 2.0f * (quad_x[k] + quad_side) / side,
        -1 + 2.0f * (quad_y[k] + quad_side) / side}, {quad_colors[k][0] / 255.0f, quad_colors[k][1] / 255.0f,
        quad_colors[k][2] / 255.0f, 1}, 0.5f};
    vkCmdPushConstants(command, quad_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof q, &q);
    vkCmdDraw(command, 6, 1, 0, 0);
}

int main(int argc, char **argv) {
    if (argc != 3 && argc != 4) return 2;
    const int require = argc == 4 && !strcmp(argv[3], "require");
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[3];
    uint32_t enabled_count = 0;
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip maintenance7",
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
    VkPhysicalDeviceProperties props;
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
    const int offered = has_extension(device_extensions, device_count, VK_KHR_MAINTENANCE_7_EXTENSION_NAME);
    // Dynamic rendering, with the extensions it needs on a Vulkan 1.1 device.
    const int dynamic = has_extension(device_extensions, device_count, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME) &&
        has_extension(device_extensions, device_count, VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME) &&
        has_extension(device_extensions, device_count, VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME);
    const int indexing = has_extension(device_extensions, device_count, VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);
    const int needs_subset = has_extension(device_extensions, device_count, "VK_KHR_portability_subset");
    free(device_extensions);
    if (!offered || props.apiVersion < VK_API_VERSION_1_1) {
        printf("maintenance7: %s offers no VK_KHR_maintenance7%s\n", props.deviceName, require ? "" : ", skipped");
        vkDestroyInstance(instance, NULL);
        return require ? 1 : 0;
    }
    const int tezhip_metal = !strncmp(props.deviceName, "Tezhip Metal (", 14);
    const int tezhip_vulkan = !strncmp(props.deviceName, "Tezhip Vulkan (", 15);

    // The feature and the properties.
    VkPhysicalDeviceDynamicRenderingFeatures dynamic_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
    VkPhysicalDeviceMaintenance7FeaturesKHR maintenance7 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_7_FEATURES_KHR,
        .pNext = dynamic ? &dynamic_features : NULL};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &maintenance7};
    vkGetPhysicalDeviceFeatures2(adapter, &features);
    if (!maintenance7.maintenance7) { fprintf(stderr, "VK_KHR_maintenance7 offered without its feature\n"); return 1; }
    const int rendering = dynamic && dynamic_features.dynamicRendering;
    VkPhysicalDeviceDescriptorIndexingProperties indexing_properties = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES};
    VkPhysicalDeviceMaintenance7PropertiesKHR properties7 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_7_PROPERTIES_KHR,
        .pNext = indexing ? &indexing_properties : NULL};
    VkPhysicalDeviceProperties2 properties = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &properties7};
    vkGetPhysicalDeviceProperties2(adapter, &properties);
    const VkPhysicalDeviceLimits *limits = &properties.properties.limits;
    EXPECT(properties7.maxDescriptorSetTotalUniformBuffersDynamic >= limits->maxDescriptorSetUniformBuffersDynamic,
        "maxDescriptorSetTotalUniformBuffersDynamic %u < %u", properties7.maxDescriptorSetTotalUniformBuffersDynamic,
        limits->maxDescriptorSetUniformBuffersDynamic);
    EXPECT(properties7.maxDescriptorSetTotalStorageBuffersDynamic >= limits->maxDescriptorSetStorageBuffersDynamic,
        "maxDescriptorSetTotalStorageBuffersDynamic %u < %u", properties7.maxDescriptorSetTotalStorageBuffersDynamic,
        limits->maxDescriptorSetStorageBuffersDynamic);
    EXPECT(properties7.maxDescriptorSetTotalBuffersDynamic >= limits->maxDescriptorSetUniformBuffersDynamic +
        limits->maxDescriptorSetStorageBuffersDynamic, "maxDescriptorSetTotalBuffersDynamic %u", properties7.maxDescriptorSetTotalBuffersDynamic);
    if (indexing) {
        EXPECT(properties7.maxDescriptorSetUpdateAfterBindTotalUniformBuffersDynamic >=
            indexing_properties.maxDescriptorSetUpdateAfterBindUniformBuffersDynamic, "update-after-bind uniform total");
        EXPECT(properties7.maxDescriptorSetUpdateAfterBindTotalStorageBuffersDynamic >=
            indexing_properties.maxDescriptorSetUpdateAfterBindStorageBuffersDynamic, "update-after-bind storage total");
        EXPECT(properties7.maxDescriptorSetUpdateAfterBindTotalBuffersDynamic >=
            indexing_properties.maxDescriptorSetUpdateAfterBindUniformBuffersDynamic +
            indexing_properties.maxDescriptorSetUpdateAfterBindStorageBuffersDynamic, "update-after-bind total");
    }
    if (tezhip_metal || tezhip_vulkan) {
        // Tezhip offers no shading rates, and makes no promise of separate depth and stencil access.
        EXPECT(!properties7.robustFragmentShadingRateAttachmentAccess && !properties7.separateDepthStencilAttachmentAccess,
            "Tezhip reports access it does not promise (%u, %u)", properties7.robustFragmentShadingRateAttachmentAccess,
            properties7.separateDepthStencilAttachmentAccess);
    }

    // The layered implementations, by both calls.
    VkPhysicalDeviceLayeredApiPropertiesListKHR list = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LAYERED_API_PROPERTIES_LIST_KHR};
    VkPhysicalDeviceProperties2 listing = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &list};
    vkGetPhysicalDeviceProperties2(adapter, &listing);
    const uint32_t layered = list.layeredApiCount;
    if (tezhip_metal || tezhip_vulkan) EXPECT(layered >= 1, "Tezhip reports no implementation under it");
    if (tezhip_metal) EXPECT(layered == 1, "Tezhip Metal reports %u implementations under it", layered);
    char below[512] = "";
    if (layered > 0) {
        VkPhysicalDeviceLayeredApiPropertiesKHR *layers = calloc(layered, sizeof *layers);
        VkPhysicalDeviceLayeredApiVulkanPropertiesKHR *vulkans = calloc(layered, sizeof *vulkans);
        VkPhysicalDeviceDriverProperties *drivers = calloc(layered, sizeof *drivers);
        VkPhysicalDeviceIDProperties *ids = calloc(layered, sizeof *ids);
        if (!layers || !vulkans || !drivers || !ids) return 1;
        for (uint32_t k = 0; k < layered; ++k) {
            drivers[k].sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
            ids[k].sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
            ids[k].pNext = &drivers[k];
            vulkans[k].sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LAYERED_API_VULKAN_PROPERTIES_KHR;
            vulkans[k].properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            vulkans[k].properties.pNext = &ids[k];
            memset(&vulkans[k].properties.properties.limits, 0xff, sizeof vulkans[k].properties.properties.limits);
            memset(&vulkans[k].properties.properties.sparseProperties, 0xff, sizeof vulkans[k].properties.properties.sparseProperties);
            layers[k].sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LAYERED_API_PROPERTIES_KHR;
            layers[k].pNext = &vulkans[k];
        }
        // An array of none takes none.
        list.layeredApiCount = 0;
        list.pLayeredApis = layers;
        vkGetPhysicalDeviceProperties2(adapter, &listing);
        EXPECT(list.layeredApiCount == 0 && layers[0].vendorID == 0, "an array of none took %u", list.layeredApiCount);
        list.layeredApiCount = layered;
        vkGetPhysicalDeviceProperties2(adapter, &listing);
        EXPECT(list.layeredApiCount == layered, "%u implementations written of %u", list.layeredApiCount, layered);
        for (uint32_t k = 0; k < layered; ++k) {
            const VkPhysicalDeviceProperties *p = &vulkans[k].properties.properties;
            size_t length = strlen(below);
            snprintf(below + length, sizeof below - length, "%s%s: %s", k ? ", " : "",
                layers[k].layeredAPI == VK_PHYSICAL_DEVICE_LAYERED_API_VULKAN_KHR ? "Vulkan" :
                layers[k].layeredAPI == VK_PHYSICAL_DEVICE_LAYERED_API_METAL_KHR ? "Metal" : "other", layers[k].deviceName);
            EXPECT(layers[k].deviceName[0] != 0, "implementation %u has no name", k);
            if (layers[k].layeredAPI == VK_PHYSICAL_DEVICE_LAYERED_API_VULKAN_KHR) {
                EXPECT(layers[k].vendorID == p->vendorID && layers[k].deviceID == p->deviceID,
                    "implementation %u: vendor and device %x %x, its Vulkan properties' %x %x", k, layers[k].vendorID,
                    layers[k].deviceID, p->vendorID, p->deviceID);
                EXPECT(all_bytes(&p->limits, sizeof p->limits, 0) && all_bytes(&p->sparseProperties, sizeof p->sparseProperties, 0),
                    "implementation %u: limits or sparse properties not zeroed", k);
                EXPECT(p->apiVersion >= VK_API_VERSION_1_0 && !strcmp(p->deviceName, layers[k].deviceName),
                    "implementation %u: Vulkan properties of version %x and name %s", k, p->apiVersion, p->deviceName);
            } else {
                EXPECT(all_bytes(&p->limits, sizeof p->limits, 0xff) && all_bytes(&p->sparseProperties, sizeof p->sparseProperties, 0xff),
                    "implementation %u is not Vulkan, but its Vulkan properties were written", k);
            }
        }
        const VkPhysicalDeviceLayeredApiPropertiesKHR *last = &layers[layered - 1];
        if (tezhip_metal) {
            // The Metal device, as Tezhip names it.
            EXPECT(last->layeredAPI == VK_PHYSICAL_DEVICE_LAYERED_API_METAL_KHR && last->vendorID == 0x106b,
                "Tezhip Metal reports implementation %u of vendor %x", last->layeredAPI, last->vendorID);
            EXPECT(strstr(props.deviceName, last->deviceName) != NULL, "Tezhip Metal's adapter %s is not %s", last->deviceName,
                props.deviceName);
        }
        if (tezhip_vulkan) {
            // The host, as Tezhip names it, with its device's identity.
            const VkPhysicalDeviceProperties *p = &vulkans[layered - 1].properties.properties;
            EXPECT(last->layeredAPI == VK_PHYSICAL_DEVICE_LAYERED_API_VULKAN_KHR, "Tezhip Vulkan's host is implementation %u",
                last->layeredAPI);
            EXPECT(last->vendorID == props.vendorID && last->deviceID == props.deviceID && strstr(props.deviceName, p->deviceName),
                "Tezhip Vulkan's host %s (%x %x) is not its adapter %s (%x %x)", p->deviceName, last->vendorID, last->deviceID,
                props.deviceName, props.vendorID, props.deviceID);
            EXPECT(!all_bytes(ids[layered - 1].deviceUUID, VK_UUID_SIZE, 0), "Tezhip Vulkan's host has no device UUID");
        }
        free(layers);
        free(vulkans);
        free(drivers);
        free(ids);
    }

    const char *device_names[5];
    uint32_t device_name_count = 0;
    device_names[device_name_count++] = VK_KHR_MAINTENANCE_7_EXTENSION_NAME;
    if (rendering) {
        device_names[device_name_count++] = VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME;
        device_names[device_name_count++] = VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME;
        device_names[device_name_count++] = VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME;
    }
    if (needs_subset) device_names[device_name_count++] = "VK_KHR_portability_subset";
    maintenance7.pNext = rendering ? &dynamic_features : NULL;
    VkPhysicalDeviceFeatures2 enable = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &maintenance7};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &enable, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = device_name_count, .ppEnabledExtensionNames = device_names};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    uint32_t family_count = 1;
    VkQueueFamilyProperties family;
    vkGetPhysicalDeviceQueueFamilyProperties(adapter, &family_count, &family);
    PFN_vkCmdBeginRenderingKHR begin_rendering = rendering ? (PFN_vkCmdBeginRenderingKHR)vkGetDeviceProcAddr(dev, "vkCmdBeginRenderingKHR") : NULL;
    PFN_vkCmdEndRenderingKHR end_rendering = rendering ? (PFN_vkCmdEndRenderingKHR)vkGetDeviceProcAddr(dev, "vkCmdEndRenderingKHR") : NULL;
    if (rendering && (!begin_rendering || !end_rendering)) { fprintf(stderr, "no dynamic rendering commands\n"); return 1; }

    // The image, its render pass, and pipelines for the pass and for dynamic rendering.
    const VkFormat rgba = VK_FORMAT_R8G8B8A8_UNORM;
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = rgba,
        .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements image_req;
    vkGetImageMemoryRequirements(dev, image, &image_req);
    VkDeviceMemory image_memory = bind(image_req, 0);
    CHECK(vkBindImageMemory(dev, image, image_memory, 0));
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = rgba, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &view));
    VkAttachmentDescription attachment = {0, rgba, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
        VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ref};
    VkSubpassDependency dependency = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &attachment,
        .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &dependency};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
    VkFramebufferCreateInfo framebuffer_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass,
        .attachmentCount = 1, .pAttachments = &view, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &framebuffer_info, NULL, &framebuffer));
    VkShaderModule vertex = shader(argv[1]), fragment = shader(argv[2]);
    VkPushConstantRange push = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Quad)};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push};
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &quad_layout));
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"}};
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
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo blend_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &blend};
    VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
        .pStages = stages, .pVertexInputState = &vertex_input, .pInputAssemblyState = &assembly, .pViewportState = &viewport_state,
        .pRasterizationState = &raster, .pMultisampleState = &multisample, .pColorBlendState = &blend_state, .layout = quad_layout,
        .renderPass = pass};
    VkPipeline pipeline, dynamic_pipeline = VK_NULL_HANDLE;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));
    VkPipelineRenderingCreateInfo rendering_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &rgba};
    if (rendering) {
        pipeline_info.pNext = &rendering_info;
        pipeline_info.renderPass = VK_NULL_HANDLE;
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &dynamic_pipeline));
    }

    // Commands: the timestamp, and its copies as 32 and 64 bits; the passes, each with a secondary between inline draws.
    VkQueryPoolCreateInfo query_info = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP,
        .queryCount = 1};
    const int timed = family.timestampValidBits != 0;
    VkQueryPool queries = VK_NULL_HANDLE;
    if (timed) CHECK(vkCreateQueryPool(dev, &query_info, NULL, &queries));
    Buffer copies = make_buffer(16, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Buffer readback = make_buffer(side * side * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(dev, &pool_info, NULL, &pool));
    VkCommandBuffer command, secondaries[2];
    VkCommandBufferAllocateInfo primary_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    CHECK(vkAllocateCommandBuffers(dev, &primary_info, &command));
    VkCommandBufferAllocateInfo secondary_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_SECONDARY, .commandBufferCount = rendering ? 2 : 1};
    CHECK(vkAllocateCommandBuffers(dev, &secondary_info, secondaries));
    // The render pass's secondary draws quad 1.
    VkCommandBufferInheritanceInfo inherit_pass = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, .renderPass = pass,
        .subpass = 0, .framebuffer = framebuffer};
    VkCommandBufferBeginInfo continuing = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT, .pInheritanceInfo = &inherit_pass};
    CHECK(vkBeginCommandBuffer(secondaries[0], &continuing));
    draw_quad(secondaries[0], pipeline, 1);
    CHECK(vkEndCommandBuffer(secondaries[0]));
    // Dynamic rendering's draws quad 4.
    VkCommandBufferInheritanceRenderingInfo inherit_rendering = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO,
        .colorAttachmentCount = 1, .pColorAttachmentFormats = &rgba, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkCommandBufferInheritanceInfo inherit_dynamic = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, .pNext = &inherit_rendering};
    if (rendering) {
        continuing.pInheritanceInfo = &inherit_dynamic;
        CHECK(vkBeginCommandBuffer(secondaries[1], &continuing));
        draw_quad(secondaries[1], dynamic_pipeline, 4);
        CHECK(vkEndCommandBuffer(secondaries[1]));
    }

    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    if (timed) {
        vkCmdResetQueryPool(command, queries, 0, 1);
        vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queries, 0);
    }
    VkClearValue black = {.color = {{0, 0, 0, 0}}};
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = whole, .clearValueCount = 1, .pClearValues = &black};
    vkCmdBeginRenderPass(command, &pass_begin, VK_SUBPASS_CONTENTS_INLINE_AND_SECONDARY_COMMAND_BUFFERS_KHR);
    draw_quad(command, pipeline, 0);
    vkCmdExecuteCommands(command, 1, &secondaries[0]);
    draw_quad(command, pipeline, 2);
    vkCmdEndRenderPass(command);
    if (rendering) {
        VkRenderingAttachmentInfo color = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view,
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
        VkRenderingInfo rendering_begin = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .flags = VK_RENDERING_CONTENTS_INLINE_BIT_KHR | VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT, .renderArea = whole,
            .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &color};
        begin_rendering(command, &rendering_begin);
        draw_quad(command, dynamic_pipeline, 3);
        vkCmdExecuteCommands(command, 1, &secondaries[1]);
        draw_quad(command, dynamic_pipeline, 5);
        end_rendering(command);
    }
    VkImageMemoryBarrier to_copy = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_copy);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &region);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
    // The copies, once the timestamp is written (MoltenVK 1.4.1 copies zeros from the command buffer that writes it).
    if (timed) {
        CHECK(vkResetCommandBuffer(command, 0));
        CHECK(vkBeginCommandBuffer(command, &begin));
        vkCmdCopyQueryPoolResults(command, queries, 0, 1, copies.buffer, 0, 4, VK_QUERY_RESULT_WAIT_BIT);
        vkCmdCopyQueryPoolResults(command, queries, 0, 1, copies.buffer, 8, 8, VK_QUERY_RESULT_WAIT_BIT | VK_QUERY_RESULT_64_BIT);
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
        CHECK(vkEndCommandBuffer(command));
        CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(queue));
    }

    // The timestamp's 32-bit results are its 64-bit ones' low bits.
    char timing[128] = "no timestamps";
    if (timed) {
        uint32_t got32 = 0;
        uint64_t got64 = 0;
        CHECK(vkGetQueryPoolResults(dev, queries, 0, 1, 4, &got32, 4, VK_QUERY_RESULT_WAIT_BIT));
        CHECK(vkGetQueryPoolResults(dev, queries, 0, 1, 8, &got64, 8, VK_QUERY_RESULT_WAIT_BIT | VK_QUERY_RESULT_64_BIT));
        uint32_t copied32;
        uint64_t copied64;
        memcpy(&copied32, copies.mapped, 4);
        memcpy(&copied64, (const uint8_t *)copies.mapped + 8, 8);
        EXPECT(got32 == (uint32_t)got64, "vkGetQueryPoolResults: 32-bit %08x, 64-bit %016llx", got32, (unsigned long long)got64);
        EXPECT(copied64 == got64 && copied32 == (uint32_t)copied64, "vkCmdCopyQueryPoolResults: 32-bit %08x, 64-bit %016llx (read %016llx)",
            copied32, (unsigned long long)copied64, (unsigned long long)got64);
        snprintf(timing, sizeof timing, "a timestamp's 32 bits its 64's low ones (%s 2^32)", got64 >> 32 ? "past" : "below");
    }

    // Every texel: each quad its color, the rest black (the bottom half's quads only with dynamic rendering).
    const uint8_t *texels = readback.mapped;
    int wrong = 0;
    for (int y = 0; y < side; ++y)
        for (int x = 0; x < side; ++x) {
            uint8_t want[4] = {0, 0, 0, 0};
            for (int k = 0; k < quads; ++k)
                if ((k < 3 || rendering) && x >= quad_x[k] && x < quad_x[k] + quad_side && y >= quad_y[k] && y < quad_y[k] + quad_side)
                    memcpy(want, quad_colors[k], 4);
            const uint8_t *got = texels + 4 * (y * side + x);
            if (memcmp(got, want, 4)) {
                if (wrong++ < 8) fprintf(stderr, "texel (%d, %d): (%u, %u, %u, %u), expected (%u, %u, %u, %u)\n", x, y, got[0], got[1],
                    got[2], got[3], want[0], want[1], want[2], want[3]);
            }
        }
    if (wrong) { fprintf(stderr, "%d texels wrong\n", wrong); ++failures; }

    vkDestroyCommandPool(dev, pool, NULL);
    if (queries) vkDestroyQueryPool(dev, queries, NULL);
    drop_buffer(copies);
    drop_buffer(readback);
    vkDestroyPipeline(dev, pipeline, NULL);
    if (dynamic_pipeline) vkDestroyPipeline(dev, dynamic_pipeline, NULL);
    vkDestroyPipelineLayout(dev, quad_layout, NULL);
    vkDestroyShaderModule(dev, vertex, NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, image, NULL);
    vkFreeMemory(dev, image_memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy) destroy(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "validation reported %u errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("maintenance7: properties, %u implementations under the device (%s), %s, every texel matches%s\n", layered,
        layered ? below : "none", timing, rendering ? "" : " (no dynamic rendering)");
    return 0;
}
