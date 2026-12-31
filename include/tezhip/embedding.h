#ifndef GPU_EMBEDDING_H
#define GPU_EMBEDDING_H
#include <vulkan/vulkan_core.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Private host ABI of libtezhip_vulkan, for a host that links the library
 * directly rather than through the Vulkan loader. Pass direct ICD devices from
 * this same library and serialize with device destruction. No Vulkan external
 * handles are exposed. Metal target only: on the host Vulkan target the granule
 * is zero and allocation returns VK_ERROR_FEATURE_NOT_PRESENT. */
typedef struct gpu_embed_lease gpu_embed_lease;
typedef struct {
    VkDeviceMemory memory;
    void *address;
    gpu_embed_lease *lease;
} gpu_embed_allocation;

/* Dedicated device-local BGRA8 image. Pass an unbound optimal 2D color
 * attachment from this device, then bind memory at offset zero. The budget
 * covers both Vulkan requirements and IOSurface row and allocation padding.
 * The IOSurfaceRef is borrowed from lease. Wait for the producer fence
 * and prevent reuse until all consumers retire. Free the Vulkan memory
 * and call gpu_embed_release_v1 on the lease independently. */
typedef struct {
    VkDeviceMemory memory;
    void *surface;
    gpu_embed_lease *lease;
    uint64_t row_bytes;
} gpu_embed_surface;
/* Return BGRA8 storage in bytes, including native pitch and tail padding,
 * or zero for an invalid layout. Also satisfy the VkImage requirements. */
uint64_t gpu_embed_surface_layout_v1(uint32_t width, uint32_t height, uint64_t *pitch);
VkResult gpu_embed_allocate_surface_v1(VkDevice device, VkImage image, uint64_t bytes, gpu_embed_surface *out);
/* Discard a bound display attachment after all producer work retires.
 * Only for whole, identical-format attachment views with no descriptors.
 * Preserve the image, memory and framebuffer handles. The returned memory
 * is the same allocation (free once). Release each frame's independent
 * lease separately. Old consumers keep their original immutable pixels.
 * The next use must fully initialize the new attachment. */
VkResult gpu_embed_renew_surface_v1(VkDevice device, VkImage image, VkDeviceMemory memory, gpu_embed_surface *out);
/* Same discard contract, with one spare texture per binding. Every user
 * must keep the lease or hold a native IOSurface use count until finished.
 * Passing reused opts into recycling and reports 1 for a recycled backing,
 * 0 for a fresh allocation. Passing NULL retains the v1 behavior. */
VkResult gpu_embed_renew_surface_v2(VkDevice device, VkImage image, VkDeviceMemory memory,
                                   gpu_embed_surface *out, uint32_t *reused);

/* Zero for unsupported devices, otherwise the size and alignment unit in bytes. */
uint64_t gpu_embed_granule_v1(VkDevice device);
/* Dedicated zeroed HOST_VISIBLE | HOST_COHERENT pages (memory type 0).
 * Success transfers two independent owners. Free the Vulkan allocation
 * with vkFreeMemory and release the lease after removing all CPU aliases,
 * in either order. A lease survives device destruction. The caller must
 * synchronize CPU/GPU access and keep the library loaded until release. */
VkResult gpu_embed_allocate_v1(VkDevice device, uint64_t bytes, gpu_embed_allocation *out);
/* Drop the Vulkan owner, equivalent to vkFreeMemory(device, memory, NULL). */
void gpu_embed_free_v1(VkDevice device, VkDeviceMemory memory);
void gpu_embed_release_v1(gpu_embed_lease *lease);

#ifdef __cplusplus
}
#endif
#endif
