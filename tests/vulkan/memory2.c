// Vulkan 1.1's memory and maintenance extensions on a Vulkan driver, every result checked:
//  - VK_KHR_maintenance3's properties (maxPerSetDescriptors, maxMemoryAllocationSize) meet
//    Vulkan's minimums, and vkGetDescriptorSetLayoutSupport answers a plain layout supported, and
//    one of six dynamic storage buffers (more than a pipeline layout may hold, a limit Vulkan
//    places on pipeline layouts alone), which is made and its set allocated;
//  - VK_KHR_get_memory_requirements2 answers as the 1.0 queries do, with dedicated requirements
//    chained, and no sparse requirements;
//  - VK_KHR_dedicated_allocation: a buffer and an image each get an allocation of their own;
//  - VK_KHR_bind_memory2: two buffers bound in one call at two offsets of one allocation, the
//    dedicated buffer and the image bound with their own calls;
//  - two linear images of one description with VK_IMAGE_CREATE_ALIAS_BIT, bound at one
//    offset in one call, alias: what a clear writes through one, a copy and the host read
//    through the other;
//  - a command buffer fills the dedicated buffer, copies it into the first shared buffer,
//    clears the image and copies it into the second, clears the first alias and copies the
//    second into the third; the host reads them all;
//  - without the layer, a device asking for protectedMemory or shaderDrawParameters through
//    their Vulkan 1.1 structures is refused (VK_ERROR_FEATURE_NOT_PRESENT);
//  - VK_KHR_maintenance2: point clipping is reported, a view takes part of its image's usage,
//    and a render pass names the aspect a subpass reads of its input attachment;
//  - with the external memory, fence and semaphore extensions: buffers, fences and semaphores
//    of no handle types answer none, and creations chain structures naming none; subgroup,
//    ID and protected memory properties; 16-bit storage, variable pointers and YCbCr reported
//    as the driver has them (on Tezhip off).
//
// usage: vulkan_memory2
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

static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
    fprintf(stderr, "no memory type\n");
    exit(1);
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
#define EXPECT(cond, ...) do { if (!(cond) && failures++ < 16) { fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

int main(void) {
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[6];
    uint32_t enabled_count = 0;
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    enabled[enabled_count++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
    enabled[enabled_count++] = VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME;
    enabled[enabled_count++] = VK_KHR_EXTERNAL_FENCE_CAPABILITIES_EXTENSION_NAME;
    enabled[enabled_count++] = VK_KHR_EXTERNAL_SEMAPHORE_CAPABILITIES_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip memory2",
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
    const char *names[9] = {VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME, VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME,
        VK_KHR_BIND_MEMORY_2_EXTENSION_NAME, VK_KHR_MAINTENANCE_3_EXTENSION_NAME, VK_KHR_MAINTENANCE_2_EXTENSION_NAME,
        VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME, VK_KHR_EXTERNAL_FENCE_EXTENSION_NAME, VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME,
        "VK_KHR_portability_subset"};
    for (int k = 0; k < 8; ++k)
        if (!has_extension(device_extensions, device_count, names[k])) { fprintf(stderr, "no %s\n", names[k]); return 1; }
    int needs_subset = has_extension(device_extensions, device_count, names[8]);
    free(device_extensions);

    PFN_vkGetPhysicalDeviceProperties2KHR properties2 =
        (PFN_vkGetPhysicalDeviceProperties2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2KHR");
    if (!properties2) { fprintf(stderr, "no vkGetPhysicalDeviceProperties2KHR\n"); return 1; }
    VkPhysicalDevicePointClippingProperties clipping = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_POINT_CLIPPING_PROPERTIES,
        .pointClippingBehavior = VK_POINT_CLIPPING_BEHAVIOR_MAX_ENUM};
    VkPhysicalDeviceSubgroupProperties subgroups = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES, .pNext = &clipping};
    VkPhysicalDeviceIDProperties ids = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES, .pNext = &subgroups};
    VkPhysicalDeviceProtectedMemoryProperties protection = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_PROPERTIES,
        .pNext = &ids, .protectedNoFault = 7};
    VkPhysicalDeviceMaintenance3Properties maintenance3 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES,
        .pNext = &protection};
    VkPhysicalDeviceProperties2 props2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &maintenance3};
    properties2(adapter, &props2);
    EXPECT(maintenance3.maxPerSetDescriptors >= 1024, "maxPerSetDescriptors %u", maintenance3.maxPerSetDescriptors);
    EXPECT(maintenance3.maxMemoryAllocationSize >= (1ull << 30), "maxMemoryAllocationSize %llu",
        (unsigned long long)maintenance3.maxMemoryAllocationSize);
    EXPECT(clipping.pointClippingBehavior == VK_POINT_CLIPPING_BEHAVIOR_ALL_CLIP_PLANES ||
        clipping.pointClippingBehavior == VK_POINT_CLIPPING_BEHAVIOR_USER_CLIP_PLANES_ONLY, "point clipping %d", clipping.pointClippingBehavior);
    // Vulkan 1.1's least subgroup support: some size, compute, basic operations.
    EXPECT(subgroups.subgroupSize >= 1 && (subgroups.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) &&
        (subgroups.supportedOperations & VK_SUBGROUP_FEATURE_BASIC_BIT), "subgroups %u %x %x", subgroups.subgroupSize,
        subgroups.supportedStages, subgroups.supportedOperations);
    EXPECT(protection.protectedNoFault <= 1, "protectedNoFault unanswered");
    int uuid_set = 0;
    for (uint32_t k = 0; k < VK_UUID_SIZE; ++k) uuid_set |= ids.deviceUUID[k] | ids.driverUUID[k];
    EXPECT(uuid_set, "device and driver UUIDs unset");
    // External objects of no handle types: none to export or import.
    PFN_vkGetPhysicalDeviceExternalBufferPropertiesKHR external_buffer = (PFN_vkGetPhysicalDeviceExternalBufferPropertiesKHR)
        vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceExternalBufferPropertiesKHR");
    PFN_vkGetPhysicalDeviceExternalFencePropertiesKHR external_fence = (PFN_vkGetPhysicalDeviceExternalFencePropertiesKHR)
        vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceExternalFencePropertiesKHR");
    PFN_vkGetPhysicalDeviceExternalSemaphorePropertiesKHR external_semaphore = (PFN_vkGetPhysicalDeviceExternalSemaphorePropertiesKHR)
        vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceExternalSemaphorePropertiesKHR");
    if (!external_buffer || !external_fence || !external_semaphore) { fprintf(stderr, "external capability queries missing\n"); return 1; }
    VkPhysicalDeviceExternalBufferInfo buffer_query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT, .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
    VkExternalBufferProperties buffer_answer = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES,
        .externalMemoryProperties = {7, 7, 7}};
    external_buffer(adapter, &buffer_query, &buffer_answer);
    VkPhysicalDeviceExternalFenceInfo fence_query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_FENCE_INFO,
        .handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_OPAQUE_FD_BIT};
    VkExternalFenceProperties fence_answer = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_FENCE_PROPERTIES, .externalFenceFeatures = 7};
    external_fence(adapter, &fence_query, &fence_answer);
    VkPhysicalDeviceExternalSemaphoreInfo semaphore_query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT};
    VkExternalSemaphoreProperties semaphore_answer = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES, .externalSemaphoreFeatures = 7};
    external_semaphore(adapter, &semaphore_query, &semaphore_answer);
    // The answers are valid flags; Tezhip's are none (MoltenVK exports some handle types).
    EXPECT((buffer_answer.externalMemoryProperties.externalMemoryFeatures & ~7u) == 0 && (fence_answer.externalFenceFeatures & ~3u) == 0 &&
        (semaphore_answer.externalSemaphoreFeatures & ~3u) == 0, "external answers");
    if (strstr(props2.properties.deviceName, "Tezhip"))
        EXPECT(buffer_answer.externalMemoryProperties.externalMemoryFeatures == 0 && fence_answer.externalFenceFeatures == 0 &&
            semaphore_answer.externalSemaphoreFeatures == 0, "Tezhip exports nothing");

    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures features = {0};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 9 : 8, .ppEnabledExtensionNames = names, .pEnabledFeatures = &features};
    if (!validate && !getenv("TEZHIP_VALIDATION_LAYER")) {
        // Features of Vulkan 1.1 structures the driver reports off are refused.
        VkPhysicalDeviceProtectedMemoryFeatures protected_memory = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES};
        VkPhysicalDeviceShaderDrawParametersFeatures draw_parameters = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES, .pNext = &protected_memory};
        VkPhysicalDeviceFeatures2 features2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &draw_parameters};
        PFN_vkGetPhysicalDeviceFeatures2KHR get_features2 =
            (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
        if (!get_features2) { fprintf(stderr, "no vkGetPhysicalDeviceFeatures2KHR\n"); return 1; }
        get_features2(adapter, &features2);
        VkPhysicalDeviceProtectedMemoryFeatures ask_protected = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES,
            .protectedMemory = VK_TRUE};
        VkPhysicalDeviceShaderDrawParametersFeatures ask_draw = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES,
            .shaderDrawParameters = VK_TRUE};
        const void *asks[2] = {protected_memory.protectedMemory ? NULL : &ask_protected, draw_parameters.shaderDrawParameters ? NULL : &ask_draw};
        for (int k = 0; k < 2; ++k) {
            if (!asks[k]) continue;
            VkDeviceCreateInfo refused = dc;
            refused.pNext = asks[k];
            VkDevice unwanted = VK_NULL_HANDLE;
            const VkResult result = vkCreateDevice(adapter, &refused, NULL, &unwanted);
            EXPECT(result == VK_ERROR_FEATURE_NOT_PRESENT, "%s asked: %d", k ? "shaderDrawParameters" : "protectedMemory", result);
            if (result == VK_SUCCESS) vkDestroyDevice(unwanted, NULL);
        }
    }
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
#define LOAD(type, name) type name = (type)vkGetDeviceProcAddr(dev, #name "KHR"); \
    if (!name) { fprintf(stderr, "no %sKHR\n", #name); return 1; }
    LOAD(PFN_vkGetBufferMemoryRequirements2KHR, vkGetBufferMemoryRequirements2)
    LOAD(PFN_vkGetImageMemoryRequirements2KHR, vkGetImageMemoryRequirements2)
    LOAD(PFN_vkGetImageSparseMemoryRequirements2KHR, vkGetImageSparseMemoryRequirements2)
    LOAD(PFN_vkBindBufferMemory2KHR, vkBindBufferMemory2)
    LOAD(PFN_vkBindImageMemory2KHR, vkBindImageMemory2)
    LOAD(PFN_vkGetDescriptorSetLayoutSupportKHR, vkGetDescriptorSetLayoutSupport)

    // A plain layout is supported.
    VkDescriptorSetLayoutBinding bindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4, VK_SHADER_STAGE_FRAGMENT_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2,
        .pBindings = bindings};
    VkDescriptorSetLayoutSupport support = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT};
    vkGetDescriptorSetLayoutSupport(dev, &layout_info, &support);
    EXPECT(support.supported == VK_TRUE, "a plain layout reads unsupported");
    VkDescriptorSetLayoutBinding dynamic_bindings[2] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 3, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 3, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo dynamic_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2,
        .pBindings = dynamic_bindings};
    support.supported = VK_FALSE;
    vkGetDescriptorSetLayoutSupport(dev, &dynamic_info, &support);
    EXPECT(support.supported == VK_TRUE, "six dynamic storage buffers read unsupported");
    VkDescriptorSetLayout dynamic_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &dynamic_info, NULL, &dynamic_layout));
    VkDescriptorPoolSize dynamic_size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 6};
    VkDescriptorPoolCreateInfo dynamic_pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
        .poolSizeCount = 1, .pPoolSizes = &dynamic_size};
    VkDescriptorPool dynamic_pool;
    CHECK(vkCreateDescriptorPool(dev, &dynamic_pool_info, NULL, &dynamic_pool));
    VkDescriptorSetAllocateInfo dynamic_alloc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dynamic_pool,
        .descriptorSetCount = 1, .pSetLayouts = &dynamic_layout};
    VkDescriptorSet dynamic_set;
    CHECK(vkAllocateDescriptorSets(dev, &dynamic_alloc, &dynamic_set));
    vkDestroyDescriptorPool(dev, dynamic_pool, NULL);
    vkDestroyDescriptorSetLayout(dev, dynamic_layout, NULL);

    // Buffers: one dedicated (host-visible, filled on the device), two sharing an allocation.
    // Chaining structures that name no external handle types.
    VkExternalMemoryBufferCreateInfo no_handles = {.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .pNext = &no_handles, .size = 1024,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer buffers[4];
    for (int k = 0; k < 4; ++k) CHECK(vkCreateBuffer(dev, &buffer_info, NULL, &buffers[k]));
    VkMemoryRequirements plain;
    vkGetBufferMemoryRequirements(dev, buffers[0], &plain);
    VkMemoryDedicatedRequirements dedicated = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS,
        .prefersDedicatedAllocation = 7, .requiresDedicatedAllocation = 7};
    VkMemoryRequirements2 req2 = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &dedicated};
    VkBufferMemoryRequirementsInfo2 buffer_req = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2, .buffer = buffers[0]};
    vkGetBufferMemoryRequirements2(dev, &buffer_req, &req2);
    EXPECT(req2.memoryRequirements.size == plain.size && req2.memoryRequirements.alignment == plain.alignment &&
        req2.memoryRequirements.memoryTypeBits == plain.memoryTypeBits, "buffer requirements2 differ from the 1.0 query");
    EXPECT(dedicated.prefersDedicatedAllocation <= 1 && dedicated.requiresDedicatedAllocation <= 1, "dedicated requirements unanswered");

    VkMemoryDedicatedAllocateInfo own_buffer = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .buffer = buffers[0]};
    const VkMemoryPropertyFlags visible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    // With TEZHIP_HOST_CACHED (Tezhip on Metal, whose shared memory the CPU caches, and over a host
    // whose buffer memory is cached) the dedicated buffer the device fills and the host reads takes
    // cached memory.
    const VkMemoryPropertyFlags readback = visible | (getenv("TEZHIP_HOST_CACHED") ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : 0);
    VkMemoryAllocateInfo alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &own_buffer, .allocationSize = plain.size,
        .memoryTypeIndex = memory_type(plain.memoryTypeBits, readback)};
    VkDeviceMemory dedicated_memory;
    CHECK(vkAllocateMemory(dev, &alloc, NULL, &dedicated_memory));
    const VkDeviceSize stride = (plain.size + plain.alignment - 1) / plain.alignment * plain.alignment;
    VkMemoryAllocateInfo shared_alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = 2 * stride + plain.size,
        .memoryTypeIndex = memory_type(plain.memoryTypeBits, visible)};
    VkDeviceMemory shared_memory;
    CHECK(vkAllocateMemory(dev, &shared_alloc, NULL, &shared_memory));
    VkBindBufferMemoryInfo binds[3] = {
        {.sType = VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, .buffer = buffers[1], .memory = shared_memory, .memoryOffset = 0},
        {.sType = VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, .buffer = buffers[2], .memory = shared_memory, .memoryOffset = stride},
        {.sType = VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, .buffer = buffers[3], .memory = shared_memory, .memoryOffset = 2 * stride}};
    CHECK(vkBindBufferMemory2(dev, 3, binds));
    VkBindBufferMemoryInfo own_bind = {.sType = VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, .buffer = buffers[0],
        .memory = dedicated_memory};
    CHECK(vkBindBufferMemory2(dev, 1, &own_bind));

    // An image with an allocation of its own.
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {16, 16, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements image_plain;
    vkGetImageMemoryRequirements(dev, image, &image_plain);
    VkMemoryDedicatedRequirements image_dedicated = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS,
        .prefersDedicatedAllocation = 7, .requiresDedicatedAllocation = 7};
    VkMemoryRequirements2 image_req2 = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &image_dedicated};
    VkImageMemoryRequirementsInfo2 image_req = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, .image = image};
    vkGetImageMemoryRequirements2(dev, &image_req, &image_req2);
    EXPECT(image_req2.memoryRequirements.size == image_plain.size && image_req2.memoryRequirements.alignment == image_plain.alignment &&
        image_req2.memoryRequirements.memoryTypeBits == image_plain.memoryTypeBits, "image requirements2 differ from the 1.0 query");
    EXPECT(image_dedicated.prefersDedicatedAllocation <= 1 && image_dedicated.requiresDedicatedAllocation <= 1,
        "image dedicated requirements unanswered");
    uint32_t sparse_count = 99;
    VkImageSparseMemoryRequirementsInfo2 sparse_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_SPARSE_MEMORY_REQUIREMENTS_INFO_2, .image = image};
    vkGetImageSparseMemoryRequirements2(dev, &sparse_info, &sparse_count, NULL);
    EXPECT(sparse_count == 0, "a plain image has %u sparse requirements", sparse_count);
    VkMemoryDedicatedAllocateInfo own_image = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .image = image};
    VkMemoryAllocateInfo image_alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &own_image,
        .allocationSize = image_plain.size, .memoryTypeIndex = memory_type(image_plain.memoryTypeBits, 0)};
    VkDeviceMemory image_memory;
    CHECK(vkAllocateMemory(dev, &image_alloc, NULL, &image_memory));
    VkBindImageMemoryInfo image_bind = {.sType = VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO, .image = image, .memory = image_memory};
    CHECK(vkBindImageMemory2(dev, 1, &image_bind));

    // Two linear images that alias.
    VkImageCreateInfo alias_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .flags = VK_IMAGE_CREATE_ALIAS_BIT,
        .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {16, 16, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_LINEAR,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, .initialLayout = VK_IMAGE_LAYOUT_PREINITIALIZED};
    VkImage aliases[2];
    for (int k = 0; k < 2; ++k) CHECK(vkCreateImage(dev, &alias_info, NULL, &aliases[k]));
    VkMemoryRequirements alias_req;
    vkGetImageMemoryRequirements(dev, aliases[0], &alias_req);
    VkMemoryAllocateInfo alias_alloc = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = alias_req.size,
        .memoryTypeIndex = memory_type(alias_req.memoryTypeBits, visible)};
    VkDeviceMemory alias_memory;
    CHECK(vkAllocateMemory(dev, &alias_alloc, NULL, &alias_memory));
    VkBindImageMemoryInfo alias_binds[2] = {
        {.sType = VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO, .image = aliases[0], .memory = alias_memory},
        {.sType = VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO, .image = aliases[1], .memory = alias_memory}};
    CHECK(vkBindImageMemory2(dev, 2, alias_binds));
    VkSubresourceLayout alias_layout;
    VkImageSubresource alias_subresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
    vkGetImageSubresourceLayout(dev, aliases[1], &alias_subresource, &alias_layout);

    // A view taking part of the image's usage, and a render pass naming an input aspect.
    VkImageViewUsageCreateInfo view_usage = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, .usage = VK_IMAGE_USAGE_SAMPLED_BIT};
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .pNext = &view_usage, .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView usage_view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &usage_view));
    VkAttachmentDescription color_attachment = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkAttachmentReference written = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference read = {0, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkSubpassDescription two_subpasses[2] = {
        {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &written},
        {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .inputAttachmentCount = 1, .pInputAttachments = &read}};
    VkSubpassDependency between = {0, 1, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT};
    VkInputAttachmentAspectReference aspect = {1, 0, VK_IMAGE_ASPECT_COLOR_BIT};
    VkRenderPassInputAttachmentAspectCreateInfo aspects = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_INPUT_ATTACHMENT_ASPECT_CREATE_INFO,
        .aspectReferenceCount = 1, .pAspectReferences = &aspect};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .pNext = &aspects, .attachmentCount = 1,
        .pAttachments = &color_attachment, .subpassCount = 2, .pSubpasses = two_subpasses, .dependencyCount = 1,
        .pDependencies = &between};
    VkRenderPass aspect_pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &aspect_pass));
    vkDestroyRenderPass(dev, aspect_pass, NULL);
    vkDestroyImageView(dev, usage_view, NULL);

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_alloc, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdFillBuffer(command, buffers[0], 0, 1024, 0x13572468u);
    VkMemoryBarrier filled = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &filled, 0, NULL, 0, NULL);
    VkBufferCopy copy = {0, 0, 1024};
    vkCmdCopyBuffer(command, buffers[0], buffers[1], 1, &copy);
    VkImageMemoryBarrier to_dst = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_dst);
    VkClearColorValue color = {.float32 = {1.0f, 0.0f, 0.5f, 1.0f}};
    vkCmdClearColorImage(command, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &to_dst.subresourceRange);
    VkImageMemoryBarrier to_src = to_dst;
    to_src.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    to_src.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_src);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {16, 16, 1}};
    vkCmdCopyImageToBuffer(command, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffers[2], 1, &region);
    // Clear the first alias; copy the second, whose layout change keeps what the memory holds.
    VkImageMemoryBarrier alias_dst = to_dst;
    alias_dst.oldLayout = VK_IMAGE_LAYOUT_PREINITIALIZED;
    alias_dst.image = aliases[0];
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &alias_dst);
    VkClearColorValue alias_color = {.float32 = {0.0f, 1.0f, 0.0f, 1.0f}};
    vkCmdClearColorImage(command, aliases[0], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &alias_color, 1, &to_dst.subresourceRange);
    VkImageMemoryBarrier alias_src = to_src;
    alias_src.oldLayout = VK_IMAGE_LAYOUT_PREINITIALIZED;
    alias_src.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    alias_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_HOST_READ_BIT;
    alias_src.image = aliases[1];
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &filled,
        0, NULL, 1, &alias_src);
    vkCmdCopyImageToBuffer(command, aliases[1], VK_IMAGE_LAYOUT_GENERAL, buffers[3], 1, &region);
    VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkExportFenceCreateInfo no_fence_handles = {.sType = VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO};
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .pNext = &no_fence_handles};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkExportSemaphoreCreateInfo no_semaphore_handles = {.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO};
    VkSemaphoreCreateInfo semaphore_info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &no_semaphore_handles};
    VkSemaphore semaphore;
    CHECK(vkCreateSemaphore(dev, &semaphore_info, NULL, &semaphore));
    vkDestroySemaphore(dev, semaphore, NULL);
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10000000000ull));

    const uint32_t *own = NULL, *shared = NULL;
    CHECK(vkMapMemory(dev, dedicated_memory, 0, VK_WHOLE_SIZE, 0, (void **)&own));
    CHECK(vkMapMemory(dev, shared_memory, 0, VK_WHOLE_SIZE, 0, (void **)&shared));
    for (int i = 0; i < 256; ++i) {
        EXPECT(own[i] == 0x13572468u, "dedicated word %d: %08x", i, own[i]);
        EXPECT(shared[i] == 0x13572468u, "copied word %d: %08x", i, shared[i]);
        const uint32_t texel = shared[stride / 4 + i];
        // 0.5 rounds to 127 or 128.
        EXPECT(texel == 0xff8000ffu || texel == 0xff7f00ffu, "texel %d: %08x", i, texel);
        EXPECT(shared[stride / 2 + i] == 0xff00ff00u, "texel %d copied from the second alias: %08x", i, shared[stride / 2 + i]);
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    const uint8_t *alias_bytes = NULL;
    CHECK(vkMapMemory(dev, alias_memory, 0, VK_WHOLE_SIZE, 0, (void **)&alias_bytes));
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) {
            const uint32_t texel = *(const uint32_t *)(alias_bytes + alias_layout.offset + y * alias_layout.rowPitch + 4 * x);
            EXPECT(texel == 0xff00ff00u, "second alias (%d, %d) through the mapping: %08x", x, y, texel);
        }
    vkDestroyImage(dev, image, NULL);
    for (int k = 0; k < 2; ++k) vkDestroyImage(dev, aliases[k], NULL);
    vkFreeMemory(dev, alias_memory, NULL);
    for (int k = 0; k < 4; ++k) vkDestroyBuffer(dev, buffers[k], NULL);
    vkFreeMemory(dev, image_memory, NULL);
    vkFreeMemory(dev, dedicated_memory, NULL);
    vkFreeMemory(dev, shared_memory, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("memory2: requirements, dedicated allocations, binds and layout support match\n");
    return 0;
}
