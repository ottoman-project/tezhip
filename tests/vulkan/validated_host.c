/* A host Vulkan driver for tests that puts the Khronos validation layer in front of
 * the real host driver, so the layer checks every call Tezhip makes on host Vulkan.
 *
 * Tezhip's Vulkan driver opens its host driver without the Vulkan loader
 * (src/conversion/vulkan/direct.yugo), so the loader cannot insert layers there.
 * Named as the host driver (TEZHIP_HOST_VULKAN_DRIVER, through ValidatedHost.json),
 * this library does what the loader does for one layer: it hands the layer a chain
 * whose next link is the real driver.
 *
 * TEZHIP_VALIDATED_DRIVER names the real driver's library and TEZHIP_VALIDATION_LAYER
 * the layer's. The layer reports through its own settings, such as
 * VK_KHRONOS_VALIDATION_DEBUG_ACTION. Host objects keep the real driver's loader
 * magic in their first word, which the layer uses as its key, so this supports one
 * host instance and one host device at a time. Do not also load the layer through
 * the application's loader in the same process: both would share the one library. */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <vulkan/vk_icd.h>
#include <vulkan/vk_layer.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXPORT __attribute__((visibility("default")))

static PFN_vkNegotiateLoaderICDInterfaceVersion driver_negotiate;
static PFN_vkGetInstanceProcAddr driver_lookup, layer_lookup;
static PFN_GetPhysicalDeviceProcAddr driver_physical_lookup;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static int ready;
// The host instance, which device creation needs to find the next links.
static VkInstance current;

static void *open_library(const char *variable) {
    const char *path = getenv(variable);
    if (!path) {
        fprintf(stderr, "validated_host: %s is unset\n", variable);
        return NULL;
    }
    void *library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!library) fprintf(stderr, "validated_host: %s\n", dlerror());
    return library;
}

static void load(void) {
    void *driver = open_library("TEZHIP_VALIDATED_DRIVER");
    void *layer = open_library("TEZHIP_VALIDATION_LAYER");
    if (!driver || !layer) return;
    driver_negotiate = (PFN_vkNegotiateLoaderICDInterfaceVersion)dlsym(driver, "vk_icdNegotiateLoaderICDInterfaceVersion");
    driver_lookup = (PFN_vkGetInstanceProcAddr)dlsym(driver, "vk_icdGetInstanceProcAddr");
    driver_physical_lookup = (PFN_GetPhysicalDeviceProcAddr)dlsym(driver, "vk_icdGetPhysicalDeviceProcAddr");
    layer_lookup = (PFN_vkGetInstanceProcAddr)dlsym(layer, "vkGetInstanceProcAddr");
    ready = driver_negotiate && driver_lookup && layer_lookup;
    if (!ready) fprintf(stderr, "validated_host: the driver or layer lacks its entry points\n");
}

// Dispatchable objects the layer creates keep the driver's loader magic, which is
// the key the layer already uses, so there is nothing to set.
static VKAPI_ATTR VkResult VKAPI_CALL set_instance_data(VkInstance instance, void *object) {
    (void)instance; (void)object;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL set_device_data(VkDevice device, void *object) {
    (void)device; (void)object;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL create_instance(const VkInstanceCreateInfo *info,
        const VkAllocationCallbacks *allocator, VkInstance *instance) {
    if (current) {
        fprintf(stderr, "validated_host: one host instance at a time\n");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkLayerInstanceLink link = {.pfnNextGetInstanceProcAddr = driver_lookup,
        .pfnNextGetPhysicalDeviceProcAddr = driver_physical_lookup};
    VkLayerInstanceCreateInfo data = {.sType = VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO, .pNext = info->pNext,
        .function = VK_LOADER_DATA_CALLBACK};
    data.u.pfnSetInstanceLoaderData = set_instance_data;
    VkLayerInstanceCreateInfo chain = {.sType = VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO, .pNext = &data,
        .function = VK_LAYER_LINK_INFO};
    chain.u.pLayerInfo = &link;
    VkInstanceCreateInfo chained = *info;
    chained.pNext = &chain;
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)layer_lookup(NULL, "vkCreateInstance");
    VkResult result = create(&chained, allocator, instance);
    if (result == VK_SUCCESS) current = *instance;
    return result;
}

static VKAPI_ATTR void VKAPI_CALL destroy_instance(VkInstance instance, const VkAllocationCallbacks *allocator) {
    PFN_vkDestroyInstance destroy = (PFN_vkDestroyInstance)layer_lookup(instance, "vkDestroyInstance");
    destroy(instance, allocator);
    if (instance == current) current = VK_NULL_HANDLE;
}

static VKAPI_ATTR VkResult VKAPI_CALL create_device(VkPhysicalDevice physical, const VkDeviceCreateInfo *info,
        const VkAllocationCallbacks *allocator, VkDevice *device) {
    VkLayerDeviceLink link = {.pfnNextGetInstanceProcAddr = driver_lookup,
        .pfnNextGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)driver_lookup(current, "vkGetDeviceProcAddr")};
    VkLayerDeviceCreateInfo data = {.sType = VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, .pNext = info->pNext,
        .function = VK_LOADER_DATA_CALLBACK};
    data.u.pfnSetDeviceLoaderData = set_device_data;
    VkLayerDeviceCreateInfo chain = {.sType = VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, .pNext = &data,
        .function = VK_LAYER_LINK_INFO};
    chain.u.pLayerInfo = &link;
    VkDeviceCreateInfo chained = *info;
    chained.pNext = &chain;
    PFN_vkCreateDevice create = (PFN_vkCreateDevice)layer_lookup(current, "vkCreateDevice");
    return create(physical, &chained, allocator, device);
}

EXPORT VKAPI_ATTR VkResult VKAPI_CALL vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t *version) {
    pthread_once(&once, load);
    return ready ? driver_negotiate(version) : VK_ERROR_INCOMPATIBLE_DRIVER;
}

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name) {
    pthread_once(&once, load);
    if (!ready) return NULL;
    if (!strcmp(name, "vkCreateInstance")) return (PFN_vkVoidFunction)create_instance;
    if (!strcmp(name, "vkDestroyInstance")) return (PFN_vkVoidFunction)destroy_instance;
    if (!strcmp(name, "vkCreateDevice")) return (PFN_vkVoidFunction)create_device;
    // Without an instance, only the driver's global commands remain, which report the
    // driver's own extensions and version.
    if (!instance) return driver_lookup(NULL, name);
    return layer_lookup(instance, name);
}
