// Opens a host Vulkan driver the way Tezhip's host Vulkan target does inside the
// Tezhip ICD: from the driver's manifest, without the Vulkan loader. It creates an
// instance, a device and a queue, then waits for an empty submission.
//
// Inside the ICD the application's loader is already running and VK_DRIVER_FILES
// names Tezhip, so the host target cannot call back into that loader.
//
// usage: host_probe DRIVER_MANIFEST
#define VK_NO_PROTOTYPES
#include <dlfcn.h>
#include <libgen.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vk_icd.h>
#include <vulkan/vulkan.h>

#define FAIL(...) do { fprintf(stderr, "host_probe: " __VA_ARGS__); fputc('\n', stderr); return 1; } while (0)

// Reads the manifest's ICD.library_path. Manifests are small and use no escapes in
// this field, so a scan for the key suffices; anything else is refused.
static int library_path(const char *manifest, char *out, size_t size) {
    FILE *file = fopen(manifest, "rb");
    if (!file) return -1;
    char text[16384];
    size_t length = fread(text, 1, sizeof text - 1, file);
    fclose(file);
    text[length] = 0;
    const char *key = strstr(text, "\"library_path\"");
    if (!key) return -1;
    const char *colon = strchr(key + 14, ':');
    if (!colon) return -1;
    const char *start = strchr(colon, '"');
    if (!start) return -1;
    start += 1;
    const char *end = strchr(start, '"');
    if (!end || memchr(start, '\\', (size_t)(end - start))) return -1;
    char path[PATH_MAX];
    size_t n = (size_t)(end - start);
    if (n == 0 || n >= sizeof path) return -1;
    memcpy(path, start, n);
    path[n] = 0;
    // An absolute path or a bare library name is used as written; a relative path
    // is relative to the manifest's directory.
    if (path[0] == '/' || !strchr(path, '/')) return snprintf(out, size, "%s", path) < (int)size ? 0 : -1;
    char directory[PATH_MAX];
    snprintf(directory, sizeof directory, "%s", manifest);
    return snprintf(out, size, "%s/%s", dirname(directory), path) < (int)size ? 0 : -1;
}

int main(int argc, char **argv) {
    if (argc != 2) FAIL("usage: host_probe DRIVER_MANIFEST");
    char path[PATH_MAX];
    if (library_path(argv[1], path, sizeof path)) FAIL("no library_path in %s", argv[1]);
    void *library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!library) FAIL("dlopen %s: %s", path, dlerror());

    PFN_vkNegotiateLoaderICDInterfaceVersion negotiate =
        (PFN_vkNegotiateLoaderICDInterfaceVersion)dlsym(library, "vk_icdNegotiateLoaderICDInterfaceVersion");
    PFN_vkGetInstanceProcAddr lookup = (PFN_vkGetInstanceProcAddr)dlsym(library, "vk_icdGetInstanceProcAddr");
    if (!negotiate || !lookup) FAIL("%s is not a loader interface 5+ driver", path);
    uint32_t version = 7;
    if (negotiate(&version) != VK_SUCCESS || version < 5) FAIL("interface negotiation failed (%u)", version);

#define INSTANCE(name) PFN_##name name = (PFN_##name)lookup(instance, #name); if (!name) FAIL("missing " #name)
    VkInstance instance = VK_NULL_HANDLE;
    INSTANCE(vkCreateInstance);
    VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0 };
    VkInstanceCreateInfo instance_info = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    VkResult result = vkCreateInstance(&instance_info, NULL, &instance);
    if (result != VK_SUCCESS) FAIL("vkCreateInstance: %d", result);
    INSTANCE(vkDestroyInstance);
    INSTANCE(vkEnumeratePhysicalDevices);
    INSTANCE(vkGetPhysicalDeviceProperties);
    INSTANCE(vkGetPhysicalDeviceQueueFamilyProperties);
    INSTANCE(vkEnumerateDeviceExtensionProperties);
    INSTANCE(vkCreateDevice);
    INSTANCE(vkGetDeviceProcAddr);

    uint32_t count = 1;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    result = vkEnumeratePhysicalDevices(instance, &count, &physical);
    if ((result != VK_SUCCESS && result != VK_INCOMPLETE) || count == 0) FAIL("no physical device (%d)", result);
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(physical, &properties);

    uint32_t families = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, NULL);
    VkQueueFamilyProperties family_list[16];
    if (families > 16) families = 16;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, family_list);
    uint32_t family = UINT32_MAX;
    for (uint32_t i = 0; i < families && family == UINT32_MAX; i++) {
        if (family_list[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) family = i;
    }
    if (family == UINT32_MAX) FAIL("no graphics queue family");

    // A portability driver's subset extension must be enabled when offered.
    uint32_t extensions = 0;
    vkEnumerateDeviceExtensionProperties(physical, NULL, &extensions, NULL);
    VkExtensionProperties extension_list[512];
    if (extensions > 512) extensions = 512;
    vkEnumerateDeviceExtensionProperties(physical, NULL, &extensions, extension_list);
    const char *subset = NULL;
    for (uint32_t i = 0; i < extensions; i++) {
        if (!strcmp(extension_list[i].extensionName, "VK_KHR_portability_subset")) subset = "VK_KHR_portability_subset";
    }
    float priority = 1;
    VkDeviceQueueCreateInfo queue_info = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority };
    VkDeviceCreateInfo device_info = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = subset ? 1 : 0, .ppEnabledExtensionNames = &subset };
    VkDevice device = VK_NULL_HANDLE;
    result = vkCreateDevice(physical, &device_info, NULL, &device);
    if (result != VK_SUCCESS) FAIL("vkCreateDevice: %d", result);

#define DEVICE(name) PFN_##name name = (PFN_##name)vkGetDeviceProcAddr(device, #name); if (!name) FAIL("missing " #name)
    DEVICE(vkDestroyDevice);
    DEVICE(vkGetDeviceQueue);
    DEVICE(vkCreateCommandPool);
    DEVICE(vkDestroyCommandPool);
    DEVICE(vkAllocateCommandBuffers);
    DEVICE(vkBeginCommandBuffer);
    DEVICE(vkEndCommandBuffer);
    DEVICE(vkCreateFence);
    DEVICE(vkDestroyFence);
    DEVICE(vkQueueSubmit);
    DEVICE(vkWaitForFences);

    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(device, family, 0, &queue);
    if (!queue) FAIL("no queue");
    VkCommandPoolCreateInfo pool_info = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = family };
    VkCommandPool pool = VK_NULL_HANDLE;
    if (vkCreateCommandPool(device, &pool_info, NULL, &pool) != VK_SUCCESS) FAIL("vkCreateCommandPool");
    VkCommandBufferAllocateInfo allocate = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
    VkCommandBuffer command = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device, &allocate, &command) != VK_SUCCESS) FAIL("vkAllocateCommandBuffers");
    VkCommandBufferBeginInfo begin = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    if (vkBeginCommandBuffer(command, &begin) != VK_SUCCESS || vkEndCommandBuffer(command) != VK_SUCCESS) FAIL("record");
    VkFenceCreateInfo fence_info = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence fence = VK_NULL_HANDLE;
    if (vkCreateFence(device, &fence_info, NULL, &fence) != VK_SUCCESS) FAIL("vkCreateFence");
    VkSubmitInfo submit = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command };
    if (vkQueueSubmit(queue, 1, &submit, fence) != VK_SUCCESS) FAIL("vkQueueSubmit");
    // Five seconds, in nanoseconds.
    result = vkWaitForFences(device, 1, &fence, VK_TRUE, 5000000000ull);
    if (result != VK_SUCCESS) FAIL("vkWaitForFences: %d", result);

    vkDestroyFence(device, fence, NULL);
    vkDestroyCommandPool(device, pool, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroyInstance(instance, NULL);
    printf("host_probe ok interface=%u device=\"%s\" api=%u.%u.%u\n", version, properties.deviceName,
        VK_API_VERSION_MAJOR(properties.apiVersion), VK_API_VERSION_MINOR(properties.apiVersion),
        VK_API_VERSION_PATCH(properties.apiVersion));
    return 0;
}
