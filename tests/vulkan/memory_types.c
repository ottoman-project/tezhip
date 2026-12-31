// The memory types the driver reports (instance.yugo's memory_properties): some type is host-visible and coherent, some device-local,
// one whose properties are part of another's comes first, and heaps are named that exist. Then 1 MiB goes from system memory through a
// buffer in each type that holds buffers and back, whole and with the buffer in the memory's second half, every word checked; types the
// host sees are written by it too. A discrete GPU has three such types, others one.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>

#define VK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { fprintf(stderr, "%s:%d: %s: %d\n", __FILE__, __LINE__, #call, r_); exit(1); } } while (0)
#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)
#define BYTES (1u << 20)
#define WORDS (BYTES / 4)

static VkDevice device;
static VkQueue queue;
static VkCommandPool pool;

typedef struct { VkBuffer buffer; VkDeviceMemory memory; uint32_t *words; } Buffer;

// `half`: the buffer starts in the middle of twice the memory it needs.
static Buffer make(uint32_t type, int half, int mapped) {
    Buffer b = {0};
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = BYTES,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT};
    VK(vkCreateBuffer(device, &info, NULL, &b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, b.buffer, &req);
    EXPECT(req.memoryTypeBits >> type & 1);
    VkDeviceSize offset = half ? (req.size + req.alignment - 1) / req.alignment * req.alignment : 0;
    VkMemoryAllocateInfo allocation = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = offset + req.size, .memoryTypeIndex = type};
    VK(vkAllocateMemory(device, &allocation, NULL, &b.memory));
    VK(vkBindBufferMemory(device, b.buffer, b.memory, offset));
    if (mapped) {
        void *start;
        VK(vkMapMemory(device, b.memory, offset, BYTES, 0, &start));
        b.words = start;
    }
    return b;
}
static void drop(Buffer b) { vkDestroyBuffer(device, b.buffer, NULL); vkFreeMemory(device, b.memory, NULL); }

static void copy(VkCommandBuffer commands, Buffer from, Buffer to) {
    VkMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_HOST_READ_BIT};
    vkCmdCopyBuffer(commands, from.buffer, to.buffer, 1, &(VkBufferCopy){0, 0, BYTES});
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, NULL, 0, NULL);
}

int main(void) {
    const char *extension = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    VkApplicationInfo application = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0};
    VkInstanceCreateInfo instance_info = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR,
        .pApplicationInfo = &application, .enabledExtensionCount = 1, .ppEnabledExtensionNames = &extension};
    VkInstance instance;
    VK(vkCreateInstance(&instance_info, NULL, &instance));
    uint32_t count = 1;
    VkPhysicalDevice adapter;
    EXPECT(vkEnumeratePhysicalDevices(instance, &count, &adapter) >= 0 && count == 1);
    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory);
    int visible = -1, local = -1;
    const VkMemoryPropertyFlags mappable = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t t = 0; t < memory.memoryTypeCount; t++) {
        VkMemoryPropertyFlags flags = memory.memoryTypes[t].propertyFlags;
        EXPECT(memory.memoryTypes[t].heapIndex < memory.memoryHeapCount);
        const VkMemoryHeap *heap = &memory.memoryHeaps[memory.memoryTypes[t].heapIndex];
        EXPECT(heap->size && !(flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) == !(heap->flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT));
        if ((flags & mappable) == mappable && visible < 0) visible = (int)t;
        if (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT && local < 0) local = (int)t;
    }
    EXPECT(visible >= 0 && local >= 0);

    float priority = 1;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    const char *subset = "VK_KHR_portability_subset";
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info,
        .enabledExtensionCount = 1, .ppEnabledExtensionNames = &subset};
    VK(vkCreateDevice(adapter, &device_info, NULL, &device));
    vkGetDeviceQueue(device, 0, 0, &queue);
    VK(vkCreateCommandPool(device, &(VkCommandPoolCreateInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}, NULL, &pool));

    VkBuffer probe;
    VkMemoryRequirements req;
    VK(vkCreateBuffer(device, &(VkBufferCreateInfo){.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = BYTES, .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT},
        NULL, &probe));
    vkGetBufferMemoryRequirements(device, probe, &req);
    vkDestroyBuffer(device, probe, NULL);
    EXPECT(req.memoryTypeBits >> visible & 1);
    int held = 0;
    for (uint32_t t = 0; t < memory.memoryTypeCount; t++) {
        VkMemoryPropertyFlags flags = memory.memoryTypes[t].propertyFlags;
        // Of the types for buffers, a program takes the first with what it needs: one with less comes before one with more.
        for (uint32_t u = t + 1; u < memory.memoryTypeCount; u++)
            if (req.memoryTypeBits >> t & req.memoryTypeBits >> u & 1) EXPECT((flags & memory.memoryTypes[u].propertyFlags) != memory.memoryTypes[u].propertyFlags || flags == memory.memoryTypes[u].propertyFlags);
        if (!(req.memoryTypeBits >> t & 1)) continue;
        held++;
        const int seen = (flags & mappable) == mappable;
        for (int half = 0; half < 2; half++) {
            Buffer from = make((uint32_t)visible, 0, 1), through = make(t, half, seen), to = make((uint32_t)visible, 0, 1);
            const uint32_t seed = 7 * t + (uint32_t)half;
            for (uint32_t k = 0; k < WORDS; k++) { from.words[k] = k * 2654435761u + seed; to.words[k] = 0; }
            if (seen) for (uint32_t k = 0; k < WORDS; k++) through.words[k] = ~from.words[k];
            VkCommandBuffer commands;
            VkCommandBufferAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1};
            // Where the host wrote the buffer, what it wrote comes back first.
            for (int pass = seen ? 0 : 1; pass < 2; pass++) {
                VK(vkAllocateCommandBuffers(device, &info, &commands));
                VK(vkBeginCommandBuffer(commands, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}));
                if (pass) copy(commands, from, through);
                copy(commands, through, to);
                VK(vkEndCommandBuffer(commands));
                VK(vkQueueSubmit(queue, 1, &(VkSubmitInfo){.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &commands}, VK_NULL_HANDLE));
                VK(vkQueueWaitIdle(queue));
                for (uint32_t k = 0; k < WORDS; k++) {
                    const uint32_t want = pass ? k * 2654435761u + seed : ~(k * 2654435761u + seed);
                    if (to.words[k] != want) { fprintf(stderr, "type %u, half %d, pass %d: word %u is %08x, expected %08x\n", t, half, pass, k, to.words[k], want); return 1; }
                }
            }
            drop(from);
            drop(through);
            drop(to);
        }
    }
    vkDestroyCommandPool(device, pool, NULL);
    vkDestroyDevice(device, NULL);
    vkDestroyInstance(instance, NULL);
    printf("memory types: %u, %d of them for buffers, in %u heaps\n", memory.memoryTypeCount, held, memory.memoryHeapCount);
    return 0;
}
