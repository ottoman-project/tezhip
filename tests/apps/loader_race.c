// A race inside the Vulkan loader (1.4.341), independent of the driver; not built by build.yugo.
// The loader walks every logical device it lists (loader_get_icd_and_device, from
// vkGetDeviceProcAddr for a name its dispatch table lacks) holding
// loader_global_instance_list_lock, while vkCreateDevice adds devices to the list and
// vkDestroyDevice unlinks and frees them holding loader_lock only. Threads that each create an
// instance and a device, ask for such a name, and destroy both crash in
// loader_get_icd_and_device: with MoltenVK alone 3 runs of 3 under MallocScribble=1 (reading
// 0x5555555555555555, freed memory), and with Tezhip's driver (once reading 0x01CDC0DE, the ICD
// magic of a device listed before the loader set its dispatch). The CTS case
// api.object_management.multithreaded_per_thread_resources.device crashes the same way.
//
// clang -O1 -I/opt/homebrew/opt/vulkan-headers/include tests/apps/loader_race.c \
//     /opt/homebrew/opt/vulkan-loader/lib/libvulkan.dylib -o build/apps/loader_race
// MallocScribble=1 VK_DRIVER_FILES=<driver manifest> build/apps/loader_race
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
static const char *subset = "VK_KHR_portability_subset";
static int rounds = 60;
static void *run(void *arg) {
    (void)arg;
    const char *filter = getenv("TEZHIP_ADAPTER_CONTAINS");
    for (int round = 0; round < rounds; ++round) {
        VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
        const char *ext = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
        VkInstanceCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR,
            .pApplicationInfo = &app, .enabledExtensionCount = 1, .ppEnabledExtensionNames = &ext};
        VkInstance instance;
        if (vkCreateInstance(&ci, NULL, &instance) != VK_SUCCESS) { fprintf(stderr, "instance failed\n"); exit(1); }
        uint32_t n = 8;
        VkPhysicalDevice list[8];
        vkEnumeratePhysicalDevices(instance, &n, list);
        VkPhysicalDevice adapter = VK_NULL_HANDLE;
        for (uint32_t i = 0; i < n && !adapter; ++i) {
            VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(list[i], &p);
            if (!filter || strstr(p.deviceName, filter)) adapter = list[i];
        }
        if (!adapter) { fprintf(stderr, "no adapter\n"); exit(1); }
        float priority = 1;
        VkDeviceQueueCreateInfo q = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
        VkDeviceCreateInfo info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &q,
            .enabledExtensionCount = 1, .ppEnabledExtensionNames = &subset};
        VkDevice dev;
        if (vkCreateDevice(adapter, &info, NULL, &dev) != VK_SUCCESS) { fprintf(stderr, "device failed\n"); exit(1); }
        for (int k = 0; k < 500; ++k) (void)vkGetDeviceProcAddr(dev, "vkCmdNoSuchCommandTEZHIP");
        vkDestroyDevice(dev, NULL);
        vkDestroyInstance(instance, NULL);
    }
    return NULL;
}
int main(void) {
    pthread_t threads[16];
    for (int t = 0; t < 16; ++t) pthread_create(&threads[t], NULL, run, NULL);
    for (int t = 0; t < 16; ++t) pthread_join(threads[t], NULL);
    printf("no crash\n");
    return 0;
}
