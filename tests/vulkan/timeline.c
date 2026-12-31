// Timeline semaphores on a Vulkan driver, every result checked:
//  - a timeline created at 5 reads 5; the host signals 7;
//  - a submission fills a buffer and signals 10, which the host waits for; a second waits for
//    10 (reached in queue order), copies the buffer and signals 12;
//  - a submission waits for 20, which only the host signals, then fills a buffer and signals
//    21; a plain submission after it fills another. Until the host signals 20 neither runs:
//    their fences stay unsignaled, the buffers unwritten and a wait for 21 times out;
//  - a wait for any of two timelines returns once one reaches its value.
//
// usage: vulkan_timeline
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
static void memory_barrier(VkCommandBuffer command, VkAccessFlags src_access, VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
                           VkPipelineStageFlags dst_stage) {
    VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = src_access, .dstAccessMask = dst_access};
    vkCmdPipelineBarrier(command, src_stage, dst_stage, 0, 1, &barrier, 0, NULL, 0, NULL);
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
static void expect_status(const char *what, VkResult got, VkResult want) {
    if (got != want && failures++ < 16) fprintf(stderr, "%s: %d, expected %d\n", what, got, want);
}

int main(void) {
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip timelines",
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
    const char *subset = "VK_KHR_portability_subset";
    int needs_subset = has_extension(device_extensions, device_count, subset);
    if (!has_extension(device_extensions, device_count, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME)) {
        fprintf(stderr, "no VK_KHR_timeline_semaphore\n");
        return 1;
    }
    free(device_extensions);
    const char *device_names[2] = {VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME, subset};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    (void)supported;
    VkPhysicalDeviceFeatures features = {0};
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES, .timelineSemaphore = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &timeline_features,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 2 : 1, .ppEnabledExtensionNames = device_names, .pEnabledFeatures = &features};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    PFN_vkGetSemaphoreCounterValueKHR counter_value = (PFN_vkGetSemaphoreCounterValueKHR)vkGetDeviceProcAddr(dev, "vkGetSemaphoreCounterValueKHR");
    PFN_vkWaitSemaphoresKHR wait_semaphores = (PFN_vkWaitSemaphoresKHR)vkGetDeviceProcAddr(dev, "vkWaitSemaphoresKHR");
    PFN_vkSignalSemaphoreKHR signal_semaphore = (PFN_vkSignalSemaphoreKHR)vkGetDeviceProcAddr(dev, "vkSignalSemaphoreKHR");
    if (!counter_value || !wait_semaphores || !signal_semaphore) { fprintf(stderr, "timeline commands missing\n"); return 1; }
    VkSemaphoreTypeCreateInfo type = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
        .initialValue = 5};
    VkSemaphoreCreateInfo semaphore_info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &type};
    VkSemaphore timeline, other;
    CHECK(vkCreateSemaphore(dev, &semaphore_info, NULL, &timeline));
    type.initialValue = 0;
    CHECK(vkCreateSemaphore(dev, &semaphore_info, NULL, &other));
    uint64_t value = 0;
    CHECK(counter_value(dev, timeline, &value));
    if (value != 5 && failures++ < 16) fprintf(stderr, "initial value %llu\n", (unsigned long long)value);
    VkSemaphoreSignalInfo signal = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, .semaphore = timeline, .value = 7};
    CHECK(signal_semaphore(dev, &signal));
    CHECK(counter_value(dev, timeline, &value));
    if (value != 7 && failures++ < 16) fprintf(stderr, "host-signaled value %llu\n", (unsigned long long)value);

    Buffer filled = make_buffer(256, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Buffer copied = make_buffer(256, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Buffer late = make_buffer(256, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Buffer after = make_buffer(256, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_alloc = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 4};
    VkCommandBuffer commands[4];
    CHECK(vkAllocateCommandBuffers(dev, &command_alloc, commands));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    const VkBufferCopy copy = {0, 0, 256};
    for (int k = 0; k < 4; ++k) {
        CHECK(vkBeginCommandBuffer(commands[k], &begin));
        if (k == 0) vkCmdFillBuffer(commands[k], filled.buffer, 0, 256, 0x11111111u);
        if (k == 1) vkCmdCopyBuffer(commands[k], filled.buffer, copied.buffer, 1, &copy);
        if (k == 2) vkCmdFillBuffer(commands[k], late.buffer, 0, 256, 0x33333333u);
        if (k == 3) vkCmdFillBuffer(commands[k], after.buffer, 0, 256, 0x44444444u);
        memory_barrier(commands[k], VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT);
        CHECK(vkEndCommandBuffer(commands[k]));
    }
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;

    // Fill and signal 10; copy after 10 and signal 12.
    uint64_t signal_10 = 10, wait_10 = 10, signal_12 = 12;
    VkTimelineSemaphoreSubmitInfo first_values = {.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
        .signalSemaphoreValueCount = 1, .pSignalSemaphoreValues = &signal_10};
    VkTimelineSemaphoreSubmitInfo second_values = {.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
        .waitSemaphoreValueCount = 1, .pWaitSemaphoreValues = &wait_10, .signalSemaphoreValueCount = 1, .pSignalSemaphoreValues = &signal_12};
    VkSubmitInfo submits[2] = {
        {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .pNext = &first_values, .commandBufferCount = 1, .pCommandBuffers = &commands[0],
            .signalSemaphoreCount = 1, .pSignalSemaphores = &timeline},
        {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .pNext = &second_values, .waitSemaphoreCount = 1, .pWaitSemaphores = &timeline,
            .pWaitDstStageMask = &stage, .commandBufferCount = 1, .pCommandBuffers = &commands[1], .signalSemaphoreCount = 1,
            .pSignalSemaphores = &timeline}};
    CHECK(vkQueueSubmit(queue, 2, submits, VK_NULL_HANDLE));
    VkSemaphoreWaitInfo wait = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &timeline,
        .pValues = &signal_12};
    CHECK(wait_semaphores(dev, &wait, 10000000000ull));
    CHECK(counter_value(dev, timeline, &value));
    if (value != 12 && failures++ < 16) fprintf(stderr, "value after two submissions %llu\n", (unsigned long long)value);
    for (int i = 0; i < 64; ++i) {
        const uint32_t word = ((const uint32_t *)copied.mapped)[i];
        if (word != 0x11111111u && failures++ < 16) fprintf(stderr, "copied word %d: %08x\n", i, word);
    }

    // Waiting for the host, with a plain submission behind.
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fences[2];
    for (int k = 0; k < 2; ++k) CHECK(vkCreateFence(dev, &fence_info, NULL, &fences[k]));
    uint64_t wait_20 = 20, signal_21 = 21;
    VkTimelineSemaphoreSubmitInfo late_values = {.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
        .waitSemaphoreValueCount = 1, .pWaitSemaphoreValues = &wait_20, .signalSemaphoreValueCount = 1, .pSignalSemaphoreValues = &signal_21};
    VkSubmitInfo late_submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .pNext = &late_values, .waitSemaphoreCount = 1,
        .pWaitSemaphores = &timeline, .pWaitDstStageMask = &stage, .commandBufferCount = 1, .pCommandBuffers = &commands[2],
        .signalSemaphoreCount = 1, .pSignalSemaphores = &timeline};
    CHECK(vkQueueSubmit(queue, 1, &late_submit, fences[0]));
    VkSubmitInfo after_submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &commands[3]};
    CHECK(vkQueueSubmit(queue, 1, &after_submit, fences[1]));
    wait.pValues = &signal_21;
    expect_status("waiting for 21 before the host signals 20", wait_semaphores(dev, &wait, 100000000ull), VK_TIMEOUT);
    expect_status("the late submission's fence", vkGetFenceStatus(dev, fences[0]), VK_NOT_READY);
    expect_status("the fence behind it", vkGetFenceStatus(dev, fences[1]), VK_NOT_READY);
    if ((((const uint32_t *)late.mapped)[0] != 0 || ((const uint32_t *)after.mapped)[0] != 0) && failures++ < 16)
        fprintf(stderr, "filled before the host signaled 20\n");
    signal.value = 20;
    CHECK(signal_semaphore(dev, &signal));
    CHECK(vkWaitForFences(dev, 2, fences, VK_TRUE, 10000000000ull));
    CHECK(wait_semaphores(dev, &wait, 10000000000ull));
    for (int i = 0; i < 64; ++i) {
        const uint32_t a = ((const uint32_t *)late.mapped)[i], b = ((const uint32_t *)after.mapped)[i];
        if ((a != 0x33333333u || b != 0x44444444u) && failures++ < 16) fprintf(stderr, "word %d: %08x and %08x\n", i, a, b);
    }

    // Any of two: `other` reaches 1 from the host while `timeline` stays below 100.
    VkSemaphore both[2] = {timeline, other};
    uint64_t targets[2] = {100, 1};
    VkSemaphoreWaitInfo any = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .flags = VK_SEMAPHORE_WAIT_ANY_BIT, .semaphoreCount = 2,
        .pSemaphores = both, .pValues = targets};
    expect_status("any, before either", wait_semaphores(dev, &any, 1000000ull), VK_TIMEOUT);
    VkSemaphoreSignalInfo other_signal = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, .semaphore = other, .value = 1};
    CHECK(signal_semaphore(dev, &other_signal));
    expect_status("any, after one", wait_semaphores(dev, &any, 1000000ull), VK_SUCCESS);
    CHECK(vkQueueWaitIdle(queue));

    for (int k = 0; k < 2; ++k) vkDestroyFence(dev, fences[k], NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroySemaphore(dev, timeline, NULL);
    vkDestroySemaphore(dev, other, NULL);
    Buffer buffers[4] = {filled, copied, late, after};
    for (int k = 0; k < 4; ++k) {
        vkDestroyBuffer(dev, buffers[k].buffer, NULL);
        vkFreeMemory(dev, buffers[k].memory, NULL);
    }
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (drop) drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("timeline: values, waits in queue order, a wait the host releases and a wait for any match\n");
    return 0;
}
