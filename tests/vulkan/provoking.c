// The last provoking vertex (VK_EXT_provoking_vertex) on a Vulkan driver, through Metal's rotated draws
// (tezhip_mtl_rotate): a 64x64 R32_UINT target, its 16x16 cells each drawn by a case, every primitive writing its
// provoking vertex's flat id (provoking.vert: the vertex index plus 1000 an instance, plus 1). Cases: triangle
// lists and strips and line lists and strips, without indices from a first vertex and with 8-, 16- and 32-bit
// indices from a first index with a vertex offset, strips restarted, a list of 7 vertices (2 triangles), an
// instanced list, and in the same pass a strip by a pipeline asking the first vertex (the control); and indirect draws
// (Pipeline.indirect, mesh functions converted as geometry pipelines' are): two records of strips without indices,
// an indexed list from a first index with a vertex offset, an indexed strip restarted, and an indexed list counted by
// a buffer whose count leaves its second record undrawn (checked clear); and a list drawn indirectly by a pipeline whose
// color write mask commands set to 0, not its own state (its form's variant, Pipeline.indirect_variants): left clear. Each primitive's
// centroid (a line's midpoint) is checked against Vulkan's provoking vertex table, computed here, and every other
// texel must be clear or another primitive's.
//
// usage: vulkan_provoking DIR, DIR holding provoking.vert.spv and provoking.frag.spv
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 64, pixels = side * side, cell = 16 };
static const VkFormat color_format = VK_FORMAT_R32_UINT;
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


// Pipelines: by topology, the last provoking vertex or the first, and primitive restart.
enum { tri_list, tri_strip, tri_strip_restart, line_list, line_strip_restart, tri_strip_first, tri_list_masked, pipeline_kinds };
static const VkPrimitiveTopology kind_topology[pipeline_kinds] = {VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
    VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
    VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};

// The vertex buffer's positions (NDC) and the index data, filled case by case.
static float positions[512][2];
static uint32_t vertex_count;
static uint8_t index_bytes[4096];
static uint32_t index_used;
// The texels each case's primitives must cover with an id, and how many.
typedef struct { int x, y; uint32_t id; } Expect;
static Expect expects[512];
static int expect_count;

static uint32_t add_vertex(float px, float py) {
    positions[vertex_count][0] = px / (side / 2.0f) - 1.0f;
    positions[vertex_count][1] = py / (side / 2.0f) - 1.0f;
    return vertex_count++;
}
// A zigzag of `n` vertices in cell (cx, cy): x 1 + 2k, alternately the cell's top and bottom rows of 12.
static uint32_t zigzag(int cx, int cy, int n) {
    const uint32_t first = vertex_count;
    for (int k = 0; k < n; ++k) add_vertex((float)(cx * cell + 1 + 2 * k), (float)(cy * cell + 2 + (k & 1) * 12));
    return first;
}
// A zigzag of `n` vertices from texel (x, y): x 2k apart, alternately y and y + 12.
static uint32_t zigzag_at(float x, float y, int n) {
    const uint32_t first = vertex_count;
    for (int k = 0; k < n; ++k) add_vertex(x + 2 * k, y + (k & 1) * 12);
    return first;
}
// Expects a triangle of global vertices (a, b, c), its id `id`, at its centroid shifted `dx` texels.
static void expect_triangle(uint32_t a, uint32_t b, uint32_t c, uint32_t id, int dx) {
    const float x = (positions[a][0] + positions[b][0] + positions[c][0]) / 3.0f, y = (positions[a][1] + positions[b][1] + positions[c][1]) / 3.0f;
    expects[expect_count++] = (Expect){(int)floorf((x + 1.0f) * side / 2.0f) + dx, (int)floorf((y + 1.0f) * side / 2.0f), id};
}
static void expect_line(uint32_t a, uint32_t b, uint32_t id) {
    const float x = (positions[a][0] + positions[b][0]) / 2.0f, y = (positions[a][1] + positions[b][1]) / 2.0f;
    expects[expect_count++] = (Expect){(int)floorf((x + 1.0f) * side / 2.0f), (int)floorf((y + 1.0f) * side / 2.0f), id};
}
// Vulkan's primitives of `n` vertices `v` (global vertex indices, all-ones for a restart) drawn as `kind`, each
// expected with its provoking vertex's id (instance `instance`, centroids shifted `dx`): lists' last vertex,
// strips' i + 2 (or i + 1 for lines), and the first vertex for the control.
static void expect_primitives(int kind, const uint32_t *v, uint32_t n, uint32_t instance, int dx) {
    const int strip = kind == tri_strip || kind == tri_strip_restart || kind == line_strip_restart || kind == tri_strip_first;
    const int lines = kind == line_list || kind == line_strip_restart;
    const uint32_t corners = lines ? 2 : 3;
    uint32_t run = 0;
    for (uint32_t k = 0; k < n; ++k) {
        if (v[k] == UINT32_MAX) { run = 0; continue; }
        run += 1;
        if (run < corners || (!strip && (run - 1) % corners != corners - 1)) continue;
        if (lines) {
            expect_line(v[k - 1], v[k], v[k] + 1000 * instance + 1);
            continue;
        }
        // A list's triangle (k - 2, k - 1, k) and a strip's i-th (its vertices i to i + 2) provoked by the last, k (a
        // strip's i + 2), or for the control the first, k - 2 (a strip's i).
        const uint32_t a = v[k - 2], b = v[k - 1], c = v[k];
        const uint32_t provoking = kind == tri_strip_first ? a : c;
        expect_triangle(a, b, c, provoking + 1000 * instance + 1, dx);
    }
}

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: %s DIR\n", argv[0]); return 2; }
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip provoking", .apiVersion = VK_API_VERSION_1_1};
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
    const char *names[5] = {VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME, VK_EXT_INDEX_TYPE_UINT8_EXTENSION_NAME, VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME,
        VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME};
    uint32_t name_count = 4;
    const int offered = has_extension(device_extensions, device_count, names[0]) && has_extension(device_extensions, device_count, names[1]) &&
        has_extension(device_extensions, device_count, names[2]) && has_extension(device_extensions, device_count, names[3]);
    if (has_extension(device_extensions, device_count, "VK_KHR_portability_subset")) names[name_count++] = "VK_KHR_portability_subset";
    free(device_extensions);
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT dynamic3 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT};
    VkPhysicalDeviceIndexTypeUint8FeaturesEXT index8 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES_EXT, .pNext = &dynamic3};
    VkPhysicalDeviceProvokingVertexFeaturesEXT provoking_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT,
        .pNext = &index8};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &provoking_features};
    PFN_vkGetPhysicalDeviceFeatures2KHR get_features =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    if (!get_features) { fprintf(stderr, "no vkGetPhysicalDeviceFeatures2KHR\n"); return 1; }
    get_features(adapter, &features);
    if (!offered || !provoking_features.provokingVertexLast || !index8.indexTypeUint8 || !dynamic3.extendedDynamicState3ColorWriteMask) {
        fprintf(stderr, "%s: VK_EXT_provoking_vertex with provokingVertexLast, 8-bit indices or counted draws not offered\n", props.deviceName);
        return 1;
    }
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT dynamic3_enable = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT,
        .extendedDynamicState3ColorWriteMask = VK_TRUE};
    VkPhysicalDeviceIndexTypeUint8FeaturesEXT index8_enable = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES_EXT,
        .pNext = &dynamic3_enable, .indexTypeUint8 = VK_TRUE};
    VkPhysicalDeviceProvokingVertexFeaturesEXT provoking_enable = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT,
        .pNext = &index8_enable, .provokingVertexLast = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures draw_features = {.multiDrawIndirect = VK_TRUE};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &provoking_enable, .queueCreateInfoCount = 1,
        .pEnabledFeatures = &draw_features,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // The cases' vertices and indices, and what each must draw.
    // An indirect draw's records (`records` from `record`; counted by a buffer holding `counted` where `counted` is
    // not 0).
    typedef struct { int kind; int width; uint32_t first, count, instances, first_instance; int32_t base; uint32_t index_at;
        int indirect; uint32_t record, records, counted; } Draw;
    Draw draws[16];
    uint32_t commands[64];
    uint32_t command_words = 0;
    int draw_count = 0;
    uint32_t v[64];
    // 0: a triangle list of 3 triangles without indices, from a first vertex (cell 0, 0).
    {
        const uint32_t z = zigzag(0, 0, 5);
        const uint32_t first = vertex_count;
        for (uint32_t t = 0; t < 3; ++t) for (uint32_t k = 0; k < 3; ++k) {
            v[3 * t + k] = add_vertex(0, 0);
            positions[v[3 * t + k]][0] = positions[z + t + k][0];
            positions[v[3 * t + k]][1] = positions[z + t + k][1];
        }
        expect_primitives(tri_list, v, 9, 0, 0);
        draws[draw_count++] = (Draw){tri_list, 0, first, 9, 1, 0, 0, 0, 0, 0, 0, 0};
    }
    // 1: a triangle strip of 5 triangles without indices (cell 1, 0).
    {
        const uint32_t z = zigzag(1, 0, 7);
        for (uint32_t k = 0; k < 7; ++k) v[k] = z + k;
        expect_primitives(tri_strip, v, 7, 0, 0);
        draws[draw_count++] = (Draw){tri_strip, 0, z, 7, 1, 0, 0, 0, 0, 0, 0, 0};
    }
    // 2: a triangle list of 7 vertices (2 triangles), 16-bit indices permuted, from a first index with a vertex
    // offset (cell 2, 0).
    {
        const uint32_t z = zigzag(2, 0, 4);
        const int32_t base = -100;
        const uint16_t list[7] = {2, 1, 0, 1, 2, 3, 0};
        const uint32_t at = index_used;
        index_used += 2 * 2;   // two unused indices before the first
        for (int k = 0; k < 7; ++k) { const uint16_t value = (uint16_t)(z + list[k] - base); memcpy(index_bytes + index_used + 2 * k, &value, 2); v[k] = z + list[k]; }
        index_used += 2 * 8;
        expect_primitives(tri_list, v, 7, 0, 0);
        draws[draw_count++] = (Draw){tri_list, 2, 2, 7, 1, 0, base, at, 0, 0, 0, 0};
    }
    // 3: a triangle strip with 32-bit indices restarted after 5 (3 triangles, then 2), from a first index (cell 3, 0
    // and cell 3, 1).
    {
        const uint32_t a = zigzag(3, 0, 5), b = zigzag(3, 1, 4);
        const uint32_t strip[10] = {a, a + 1, a + 2, a + 3, a + 4, UINT32_MAX, b, b + 1, b + 2, b + 3};
        const uint32_t at = index_used;
        memcpy(index_bytes + index_used, strip, sizeof strip);
        index_used += sizeof strip;
        expect_primitives(tri_strip_restart, strip, 10, 0, 0);
        draws[draw_count++] = (Draw){tri_strip_restart, 4, 0, 10, 1, 0, 0, at, 0, 0, 0, 0};
    }
    // 4: a triangle strip of 4 triangles with 8-bit indices, not restarted (cell 0, 1).
    {
        const uint32_t z = zigzag(0, 1, 6);
        const uint32_t at = index_used;
        for (uint32_t k = 0; k < 6; ++k) { index_bytes[index_used + k] = (uint8_t)(z + k); v[k] = z + k; }
        index_used += 8;
        expect_primitives(tri_strip, v, 6, 0, 0);
        draws[draw_count++] = (Draw){tri_strip, 1, 0, 6, 1, 0, 0, at, 0, 0, 0, 0};
    }
    // 5: a line list of 3 lines without indices (cell 1, 1): rows 2, 6, 10.
    {
        const uint32_t first = vertex_count;
        for (int l = 0; l < 3; ++l) {
            v[2 * l] = add_vertex(cell + 1.5f, cell + 2.5f + 4 * l);
            v[2 * l + 1] = add_vertex(cell + 14.5f, cell + 2.5f + 4 * l);
        }
        expect_primitives(line_list, v, 6, 0, 0);
        draws[draw_count++] = (Draw){line_list, 0, first, 6, 1, 0, 0, 0, 0, 0, 0, 0};
    }
    // 6: a line strip with 16-bit indices, an L of 3 lines restarted and then a line (cell 2, 1).
    {
        const float x0 = 2 * cell + 1.5f, x1 = 2 * cell + 13.5f, y0 = cell + 2.5f, y1 = cell + 8.5f, y2 = cell + 12.5f;
        const uint32_t p0 = add_vertex(x0, y0), p1 = add_vertex(x1, y0), p2 = add_vertex(x1, y1), p3 = add_vertex(x0, y1);
        const uint32_t q0 = add_vertex(x0, y2), q1 = add_vertex(x1 - 4, y2);
        const uint32_t strip[7] = {p0, p1, p2, p3, UINT32_MAX, q0, q1};
        const uint32_t at = index_used;
        for (int k = 0; k < 7; ++k) { const uint16_t value = strip[k] == UINT32_MAX ? 0xFFFF : (uint16_t)strip[k]; memcpy(index_bytes + index_used + 2 * k, &value, 2); }
        index_used += 2 * 8;
        expect_primitives(line_strip_restart, strip, 7, 0, 0);
        draws[draw_count++] = (Draw){line_strip_restart, 2, 0, 7, 1, 0, 0, at, 0, 0, 0, 0};
    }
    // 7: an instanced triangle list (instances 1 and 2 of a first instance 1), each a cell to the right (cell 0, 2,
    // drawn in cells 1, 2 and 2, 2).
    {
        const uint32_t z = zigzag(0, 2, 4);
        const uint32_t first = vertex_count;
        for (uint32_t t = 0; t < 2; ++t) for (uint32_t k = 0; k < 3; ++k) {
            v[3 * t + k] = add_vertex(0, 0);
            positions[v[3 * t + k]][0] = positions[z + t + k][0];
            positions[v[3 * t + k]][1] = positions[z + t + k][1];
        }
        expect_primitives(tri_list, v, 6, 1, cell);
        expect_primitives(tri_list, v, 6, 2, 2 * cell);
        draws[draw_count++] = (Draw){tri_list, 0, first, 6, 2, 1, 0, 0, 0, 0, 0, 0};
    }
    // 8: the control, a strip of 4 triangles by a pipeline asking the first vertex, its 16-bit indices (cell 3, 2).
    {
        const uint32_t z = zigzag(3, 2, 6);
        const uint32_t at = index_used;
        for (uint32_t k = 0; k < 6; ++k) { const uint16_t value = (uint16_t)(z + k); memcpy(index_bytes + index_used + 2 * k, &value, 2); v[k] = z + k; }
        index_used += 2 * 6;
        expect_primitives(tri_strip_first, v, 6, 0, 0);
        draws[draw_count++] = (Draw){tri_strip_first, 2, 0, 6, 1, 0, 0, at, 0, 0, 0, 0};
    }

    // 9: two records of triangle strips without indices, of 5 vertices and of 3 (cell 0, 3).
    {
        const uint32_t a = zigzag_at(1, 3 * cell + 2, 5), b = zigzag_at(11, 3 * cell + 2, 3);
        for (uint32_t k = 0; k < 5; ++k) v[k] = a + k;
        expect_primitives(tri_strip, v, 5, 0, 0);
        for (uint32_t k = 0; k < 3; ++k) v[k] = b + k;
        expect_primitives(tri_strip, v, 3, 0, 0);
        const uint32_t record = command_words;
        const uint32_t words[8] = {5, 1, a, 0, 3, 1, b, 0};
        memcpy(commands + command_words, words, sizeof words);
        command_words += 8;
        draws[draw_count++] = (Draw){tri_strip, 0, 0, 0, 0, 0, 0, 0, 1, record, 2, 0};
    }
    // 10: an indexed triangle list of 2 triangles, 16-bit indices from a first index with a vertex offset (cell 1, 3).
    {
        const uint32_t z = zigzag(1, 3, 4);
        const int32_t base = -50;
        const uint16_t list[6] = {0, 1, 2, 3, 2, 1};
        const uint32_t at = index_used;
        for (int k = 0; k < 6; ++k) { const uint16_t value = (uint16_t)(z + list[k] - base); memcpy(index_bytes + index_used + 2 * (k + 3), &value, 2); v[k] = z + list[k]; }
        index_used += 2 * 10;
        expect_primitives(tri_list, v, 6, 0, 0);
        const uint32_t record = command_words;
        const uint32_t words[5] = {6, 1, 3, (uint32_t)base, 0};
        memcpy(commands + command_words, words, sizeof words);
        command_words += 5;
        draws[draw_count++] = (Draw){tri_list, 2, 0, 0, 0, 0, 0, at, 1, record, 1, 0};
    }
    // 11: an indexed triangle strip restarted, 32-bit indices: 2 triangles, then 1 (cell 2, 3).
    {
        const uint32_t a = zigzag(2, 3, 4), b = zigzag_at(2 * cell + 9, 3 * cell + 2, 3);
        const uint32_t strip[8] = {a, a + 1, a + 2, a + 3, UINT32_MAX, b, b + 1, b + 2};
        const uint32_t at = index_used;
        memcpy(index_bytes + index_used, strip, sizeof strip);
        index_used += sizeof strip;
        expect_primitives(tri_strip_restart, strip, 8, 0, 0);
        const uint32_t record = command_words;
        const uint32_t words[5] = {8, 1, 0, 0, 0};
        memcpy(commands + command_words, words, sizeof words);
        command_words += 5;
        draws[draw_count++] = (Draw){tri_strip_restart, 4, 0, 0, 0, 0, 0, at, 1, record, 1, 0};
    }
    // 12: an indexed triangle list counted by a buffer holding 1 of 2 records: the first's triangle drawn, the second's
    // (a triangle beside it) left clear (cell 3, 3).
    {
        const uint32_t z = zigzag(3, 3, 3), y = zigzag_at(3 * cell + 9, 3 * cell + 2, 3);
        const uint32_t at = index_used;
        for (uint32_t k = 0; k < 3; ++k) { const uint16_t first = (uint16_t)(z + k), second = (uint16_t)(y + k); memcpy(index_bytes + index_used + 2 * k, &first, 2); memcpy(index_bytes + index_used + 2 * (3 + k), &second, 2); v[k] = z + k; }
        index_used += 2 * 6;
        expect_primitives(tri_list, v, 3, 0, 0);
        expect_triangle(y, y + 1, y + 2, 0, 0);
        const uint32_t record = command_words;
        const uint32_t words[10] = {3, 1, 0, 0, 0, 3, 1, 3, 0, 0};
        memcpy(commands + command_words, words, sizeof words);
        command_words += 10;
        draws[draw_count++] = (Draw){tri_list, 2, 0, 0, 0, 0, 0, at, 1, record, 2, 1};
    }

    // 13: a triangle list of 3 triangles drawn indirectly by a pipeline whose color write mask commands set to 0, writing
    // nothing (cell 0, 2).
    {
        const uint32_t z = zigzag(0, 2, 5);
        const uint32_t first = vertex_count;
        for (uint32_t t = 0; t < 3; ++t) for (uint32_t k = 0; k < 3; ++k) {
            v[3 * t + k] = add_vertex(0, 0);
            positions[v[3 * t + k]][0] = positions[z + t + k][0];
            positions[v[3 * t + k]][1] = positions[z + t + k][1];
        }
        for (uint32_t t = 0; t < 3; ++t) expect_triangle(v[3 * t], v[3 * t + 1], v[3 * t + 2], 0, 0);
        const uint32_t record = command_words;
        const uint32_t words[4] = {9, 1, first, 0};
        memcpy(commands + command_words, words, sizeof words);
        command_words += 4;
        draws[draw_count++] = (Draw){tri_list_masked, 0, 0, 0, 0, 0, 0, 0, 1, record, 1, 0};
    }

    // The target.
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = color_format,
        .extent = {side, side, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, image, &req);
    VkDeviceMemory image_memory = bind(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    CHECK(vkBindImageMemory(dev, image, image_memory, 0));
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = color_format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &view));
    Buffer back = make_buffer(pixels * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Buffer vertices = make_buffer(sizeof positions, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    memcpy(vertices.mapped, positions, sizeof positions);
    Buffer indices = make_buffer(sizeof index_bytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    memcpy(indices.mapped, index_bytes, sizeof index_bytes);
    // The indirect records, then at byte 1024 the count (1) the counted draw reads.
    Buffer indirect = make_buffer(1028, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    memcpy(indirect.mapped, commands, 4 * command_words);
    const uint32_t one = 1;
    memcpy(indirect.mapped + 1024, &one, 4);
    PFN_vkCmdDrawIndexedIndirectCountKHR draw_counted =
        (PFN_vkCmdDrawIndexedIndirectCountKHR)vkGetDeviceProcAddr(dev, "vkCmdDrawIndexedIndirectCountKHR");
    PFN_vkCmdSetColorWriteMaskEXT set_write_mask = (PFN_vkCmdSetColorWriteMaskEXT)vkGetDeviceProcAddr(dev, "vkCmdSetColorWriteMaskEXT");
    if (!draw_counted || !set_write_mask) { fprintf(stderr, "no vkCmdDrawIndexedIndirectCountKHR or vkCmdSetColorWriteMaskEXT\n"); return 1; }

    VkAttachmentDescription attachment = {.format = color_format, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &color_ref};
    VkSubpassDependency dependency = {.srcSubpass = 0, .dstSubpass = VK_SUBPASS_EXTERNAL, .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &attachment,
        .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &dependency};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
    VkFramebufferCreateInfo fb_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 1,
        .pAttachments = &view, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &fb_info, NULL, &framebuffer));
    VkPushConstantRange range = {VK_SHADER_STAGE_VERTEX_BIT, 0, 4};
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
        .pPushConstantRanges = &range};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));
    char path[1024];
    snprintf(path, sizeof path, "%s/provoking.vert.spv", argv[1]);
    VkShaderModule vert = shader(path);
    snprintf(path, sizeof path, "%s/provoking.frag.spv", argv[1]);
    VkShaderModule frag = shader(path);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vert, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag, .pName = "main"}};
    VkVertexInputBindingDescription binding = {0, 8, VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attribute = {0, 0, VK_FORMAT_R32G32_SFLOAT, 0};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &binding, .vertexAttributeDescriptionCount = 1, .pVertexAttributeDescriptions = &attribute};
    VkViewport viewport = {0, 0, side, side, 0.0f, 1.0f};
    VkRect2D scissor = {{0, 0}, {side, side}};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
        .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend_state = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1,
        .pAttachments = &blend_state};
    VkPipeline pipelines[pipeline_kinds];
    for (int k = 0; k < pipeline_kinds; ++k) {
        VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology = kind_topology[k], .primitiveRestartEnable = k == tri_strip_restart || k == line_strip_restart};
        VkPipelineRasterizationProvokingVertexStateCreateInfoEXT mode = {
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_PROVOKING_VERTEX_STATE_CREATE_INFO_EXT,
            .provokingVertexMode = k == tri_strip_first ? VK_PROVOKING_VERTEX_MODE_FIRST_VERTEX_EXT : VK_PROVOKING_VERTEX_MODE_LAST_VERTEX_EXT};
        VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .pNext = &mode,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
        const VkDynamicState masked = VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT;
        VkPipelineDynamicStateCreateInfo dynamic = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 1,
            .pDynamicStates = &masked};
        VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
            .pStages = stages, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs,
            .pMultisampleState = &ms, .pColorBlendState = &cb, .pDynamicState = k == tri_list_masked ? &dynamic : NULL, .layout = layout,
            .renderPass = pass};
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipelines[k]));
    }

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkClearValue clear = {.color = {.uint32 = {0, 0, 0, 0}}};
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {side, side}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vertices.buffer, &zero);
    const float shift = (float)cell / (side / 2.0f);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 4, &shift);
    for (int d = 0; d < draw_count; ++d) {
        const Draw w = draws[d];
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[w.kind]);
        if (w.kind == tri_list_masked) {
            const VkColorComponentFlags none = 0;
            set_write_mask(cmd, 0, 1, &none);
        }
        if (w.indirect) {
            const VkDeviceSize at = 4ull * w.record;
            if (w.width) {
                const VkIndexType type = w.width == 1 ? VK_INDEX_TYPE_UINT8_EXT : w.width == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
                vkCmdBindIndexBuffer(cmd, indices.buffer, w.index_at, type);
                if (w.counted) draw_counted(cmd, indirect.buffer, at, indirect.buffer, 1024, w.records, 20);
                else vkCmdDrawIndexedIndirect(cmd, indirect.buffer, at, w.records, 20);
            } else {
                vkCmdDrawIndirect(cmd, indirect.buffer, at, w.records, 16);
            }
            continue;
        }
        if (!w.width) {
            vkCmdDraw(cmd, w.count, w.instances, w.first, w.first_instance);
            continue;
        }
        const VkIndexType type = w.width == 1 ? VK_INDEX_TYPE_UINT8_EXT : w.width == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
        vkCmdBindIndexBuffer(cmd, indices.buffer, w.index_at, type);
        vkCmdDrawIndexed(cmd, w.count, w.instances, w.first, w.base, w.first_instance);
    }
    vkCmdEndRenderPass(cmd);
    VkBufferImageCopy copy = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.buffer, 1, &copy);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    // Each primitive's id at its centroid; every texel either clear or some primitive's id.
    int wrong = 0;
    const uint32_t *got = (const uint32_t *)back.mapped;
    for (int e = 0; e < expect_count; ++e) {
        const Expect x = expects[e];
        const uint32_t value = got[x.y * side + x.x];
        if (value != x.id && wrong++ < 12)
            fprintf(stderr, "primitive %d at (%d, %d): id %u, expected %u\n", e, x.x, x.y, value, x.id);
    }
    int strays = 0;
    for (int p = 0; p < pixels; ++p) {
        if (!got[p]) continue;
        const uint32_t id = got[p], instance = (id - 1) / 1000, vertex = (id - 1) % 1000;
        if (vertex >= vertex_count || instance > 2) {
            if (strays++ < 4) fprintf(stderr, "texel (%d, %d): id %u of no vertex\n", p % side, p / side, id);
        }
    }

    vkDestroyCommandPool(dev, command_pool, NULL);
    for (int k = 0; k < pipeline_kinds; ++k) vkDestroyPipeline(dev, pipelines[k], NULL);
    vkDestroyShaderModule(dev, vert, NULL);
    vkDestroyShaderModule(dev, frag, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    drop_buffer(back);
    drop_buffer(vertices);
    drop_buffer(indices);
    drop_buffer(indirect);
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
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (wrong || strays) { fprintf(stderr, "%d primitives wrong, %d stray texels\n", wrong, strays); return 1; }
    printf("provoking vertices: %d primitives of %d draws as Vulkan's table gives them, on %s\n", expect_count, draw_count, props.deviceName);
    return 0;
}
