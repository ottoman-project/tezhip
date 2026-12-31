// Transform feedback (VK_EXT_transform_feedback) on a Vulkan driver: a vertex stage capturing its position and a
// value to buffer 0 (32-byte records) and its vertex and instance indices to buffer 1 (8-byte records), in one pass:
// a session capturing an instanced triangle list from a first vertex, paused (its counters stored) to bind another
// pipeline and resumed from them for an indexed strip with a vertex offset (appended, in Vulkan's strip order); a session whose buffer 0 holds a third of a strip's records
// (only its first triangle written, the counters stopping there); and a session resumed from counters the host set,
// capturing a line strip after them. Then a geometry stage's (xfb.geom: two invocations a triangle, strips of varying
// length): a session capturing 3 triangles of 2 instances (18 triangles), and one whose buffer 1 holds 7 triangles'
// records (both buffers stopping there). Every captured word and counter is checked against the records computed here,
// and four stream queries over the first two sessions (primitives written and generated: 7 and 7, then 1 and 3) and
// the geometry stage's (18 and 18, then 7 and 18), read back and copied by the GPU. Last, in a second pass, a geometry
// stage on two streams (xfb.streams.geom: interleaved strips, stream 0's to buffer 0 and stream 1's to buffer 1) whose
// pipeline rasterizes stream 1: its records, counters, queries of streams 0, 1 and 2 (4 and 4, 6 and 6, 0 and 0), and
// the pixels (stream 1's left half drawn, stream 0's right half not). And in the first pass, a tessellation pipeline's
// (xfb.tesc, xfb.tese: 3 triangles a patch of 3 around its centre) over 2 patches of 2 instances: all 12 triangles,
// then buffer 1 holding 5 triangles' records, each patch's triangles checked as a set (Vulkan leaves their order in
// the patch to the implementation) and of one winding, with counters and queries (12 and 12, then 5 and 12). And an
// indexed triangle strip with primitive restart (8 indices, a restart among them, from a vertex offset): its 3
// triangles in Vulkan's strip order, each run's own, with its counters and a query (3 and 3). And indirect draws in a
// session: two list draws by one vkCmdDrawIndirect (30 vertices of 3 instances, more records than a threadgroup of the
// capture holds; 6 from first instance 3), the indexed strip by vkCmdDrawIndexedIndirect from a vertex offset, and
// vkCmdDrawIndirectCountKHR whose count of 1 leaves its second draw undrawn: 195 records, their counters and a query
// (65 and 65). And, in the second pass, two draws from a counter (vkCmdDrawIndirectByteCountEXT, the restarted strip's
// buffer 0 counter of 288 bytes at a 32-byte stride: 9 vertices, then 7 past a counter offset of 64 for 2 instances
// from instance 5), captured: 21 records, their counters and a query (7 and 7). And a geometry stage after tessellation
// capturing (xfb.tessgeom.tese, xfb.tessgeom.geom: two invocations a tessellated triangle, the first passing it
// through, the second emitting nothing) over 10 patches of 3 instances (more invocations than a threadgroup of the
// capture holds): their 90 triangles, checked as the tessellation sessions' are, with counters and a query (90 and 90).
// And an indexed triangle fan and line strip with adjacency, each restarting, from a vertex offset of 20: the fan's 3
// triangles (i + 1, i + 2, its run's first), the strip's 3 lines (their middle vertices), with counters and a query (6
// and 6). And, in the second pass, the geometry stage's draw of session 4 again indirectly, by a counted draw and from a
// counter; the tessellation pipeline's of session 7 indirectly and from a counter; and the geometry stage after
// tessellation's of session 12 indirectly: each capture the same bytes as the direct draw's, with counters.
//
// usage: vulkan_xfb DIR, DIR holding xfb.vert.spv, xfb.frag.spv, xfb.geom.vert.spv, xfb.geom.spv, xfb.streams.geom.spv,
// xfb.tesc.spv, xfb.tese.spv, xfb.tessgeom.tese.spv and xfb.tessgeom.geom.spv
// VkPhysicalDevicePortabilitySubsetFeaturesKHR, for triangle fans.
#define VK_ENABLE_BETA_EXTENSIONS
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

enum { side = 4, pixels = side * side };
static const VkFormat color_format = VK_FORMAT_R8G8B8A8_UNORM;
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


// The vertex buffer: 32 vertices, vertex k at (k, 2k, 3k + 1, 1).
enum { vertices_held = 32 };
static float vertex_data[vertices_held][4];

// The records a capture writes for vertex `v` of instance `instance`: buffer 0's position and value, buffer 1's ids.
static void record_of(uint32_t v, uint32_t instance, float out0[8], float out1[2]) {
    const float *p = vertex_data[v];
    out0[0] = p[0] * 0.01f; out0[1] = p[1] * 0.01f; out0[2] = 0.5f; out0[3] = 1.0f;
    for (int c = 0; c < 4; ++c) out0[4 + c] = p[c] * 2.0f + (float)v;
    out1[0] = (float)v; out1[1] = (float)instance;
}

// Checks `count` records from record `first` of buffers `b0` and `b1` against vertices `v` of instances `instance`.
static int check_records(const char *what, const float *b0, const float *b1, uint32_t first, const uint32_t *v, const uint32_t *instance,
    uint32_t count) {
    int wrong = 0;
    for (uint32_t r = 0; r < count; ++r) {
        float want0[8], want1[2];
        record_of(v[r], instance[r], want0, want1);
        const float *got0 = b0 + 8 * (first + r), *got1 = b1 + 2 * (first + r);
        if ((memcmp(got0, want0, sizeof want0) || memcmp(got1, want1, sizeof want1)) && wrong++ < 4)
            fprintf(stderr, "%s record %u: vertex %u instance %u: got (%g %g %g %g | %g %g %g %g) (%g %g)\n", what, first + r, v[r], instance[r],
                got0[0], got0[1], got0[2], got0[3], got0[4], got0[5], got0[6], got0[7], got1[0], got1[1]);
    }
    return wrong;
}

// A geometry session's record (xfb.geom): buffer 0's value, buffer 1's tag.
typedef struct { float value[4]; float tag; } GeometryRecord;
enum { geometry_triangles = 18 };

// The records xfb.geom captures for 3 triangles from vertex 0 of instances 0 and 1: by instance, triangle and invocation,
// each strip's triangles in Vulkan's order (triangle i of (i, i + 1 + i % 2, i + 2 - i % 2)). Returns their count.
static uint32_t geometry_records(GeometryRecord *out) {
    uint32_t r = 0;
    for (uint32_t instance = 0; instance < 2; ++instance)
        for (uint32_t p = 0; p < 3; ++p)
            for (uint32_t invocation = 0; invocation < 2; ++invocation) {
                GeometryRecord strip[4];
                const uint32_t n = 2 + (p + invocation) % 3;
                for (uint32_t k = 0; k < n; ++k)
                    strip[k] = (GeometryRecord){{(float)(3 * p + k % 3), (float)instance, (float)p, (float)(invocation * 100 + k)}, (float)k};
                for (uint32_t i = 0; i + 2 < n; ++i) {
                    out[r++] = strip[i];
                    out[r++] = strip[i + 1 + i % 2];
                    out[r++] = strip[i + 2 - i % 2];
                }
                if (invocation == 1)
                    for (uint32_t k = 0; k < 3; ++k)
                        out[r++] = (GeometryRecord){{(float)(3 * p + k), (float)instance, (float)p, (float)(200 + k)}, (float)(10 + k)};
            }
    return r;
}

// Checks `count` of a geometry session's records in buffers `b0` and `b1` against `want`.
static int check_geometry(const char *what, const float *b0, const float *b1, const GeometryRecord *want, uint32_t count) {
    int wrong = 0;
    for (uint32_t r = 0; r < count; ++r) {
        const float *got = b0 + 4 * r;
        if ((memcmp(got, want[r].value, sizeof want[r].value) || b1[r] != want[r].tag) && wrong++ < 4)
            fprintf(stderr, "%s record %u: got (%g %g %g %g | %g), expected (%g %g %g %g | %g)\n", what, r, got[0], got[1], got[2], got[3],
                b1[r], want[r].value[0], want[r].value[1], want[r].value[2], want[r].value[3], want[r].tag);
    }
    return wrong;
}

// A tessellation session's records (sessions 7 and 8): of patch `patch` (its index in its instance) of instance
// `instance` from vertex 3 * patch, as xfb.tese captures them, at `coords` (16 bytes each) and `sources` (8): 3 triangles
// of a corner pair and the centre, as a set, each of winding `winding` (the sign of its (u, v) area; 0 to take the
// first's). Returns the triangles wrong, setting `winding`.
static int check_tess_patch(const char *what, const float *coords, const float *sources, uint32_t patch, uint32_t instance, int *winding) {
    int wrong = 0, pairs = 0;
    for (uint32_t t = 0; t < 3; ++t) {
        int corners = 0, centre = 0, pair = 0;
        float uv[3][2];
        for (uint32_t k = 0; k < 3; ++k) {
            const float *c = coords + 4 * (3 * t + k), *src = sources + 2 * (3 * t + k);
            uv[k][0] = c[0]; uv[k][1] = c[1];
            const float weighted = 3.0f * patch * (c[0] + c[1] + c[2]) + c[1] + 2.0f * c[2];
            int ok = c[3] == (float)patch && src[1] == (float)instance && fabsf(src[0] - weighted) < 1e-4f && fabsf(c[0] + c[1] + c[2] - 1.0f) < 1e-5f;
            // The centre (Tezhip's tessellator's 16.16 fixed point gives 1/3 within 2e-5).
            if (fabsf(c[0] - c[1]) < 1e-3f && fabsf(c[1] - c[2]) < 1e-3f) centre += 1;
            else {
                int corner = -1;
                for (int a = 0; a < 3; ++a) if (c[a] == 1.0f && c[(a + 1) % 3] == 0.0f && c[(a + 2) % 3] == 0.0f) corner = a;
                if (corner < 0) ok = 0; else { corners += 1; pair |= 1 << corner; }
            }
            if (!ok && wrong++ < 4)
                fprintf(stderr, "%s patch %u instance %u triangle %u vertex %u: (%g %g %g | %g) (%g %g)\n", what, patch, instance, t, k, c[0], c[1], c[2],
                    c[3], src[0], src[1]);
        }
        const float area = (uv[1][0] - uv[0][0]) * (uv[2][1] - uv[0][1]) - (uv[2][0] - uv[0][0]) * (uv[1][1] - uv[0][1]);
        const int sign = area > 0 ? 1 : -1;
        if (*winding == 0) *winding = sign;
        if ((centre != 1 || corners != 2 || sign != *winding || (pairs & (1 << pair))) && wrong++ < 4)
            fprintf(stderr, "%s patch %u instance %u triangle %u: not one of the patch's (winding %d)\n", what, patch, instance, t, sign);
        pairs |= 1 << pair;
    }
    return wrong;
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip transform feedback",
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
    const char *names[3] = {VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME, VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME};
    uint32_t name_count = 2;
    const int offered = has_extension(device_extensions, device_count, names[0]) && has_extension(device_extensions, device_count, names[1]);
    const int subset = has_extension(device_extensions, device_count, "VK_KHR_portability_subset");
    if (subset) names[name_count++] = "VK_KHR_portability_subset";
    free(device_extensions);
    // Triangle fans, where the portability subset may withhold them.
    VkPhysicalDevicePortabilitySubsetFeaturesKHR subset_features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR};
    VkPhysicalDeviceTransformFeedbackFeaturesEXT feedback = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT,
        .pNext = subset ? &subset_features : NULL};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &feedback};
    PFN_vkGetPhysicalDeviceFeatures2KHR get_features =
        (PFN_vkGetPhysicalDeviceFeatures2KHR)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
    if (!get_features) { fprintf(stderr, "no vkGetPhysicalDeviceFeatures2KHR\n"); return 1; }
    get_features(adapter, &features);
    if (subset && !subset_features.triangleFans) { fprintf(stderr, "%s: no triangle fans\n", props.deviceName); return 1; }
    subset_features.pNext = NULL;
    if (!offered || !feedback.transformFeedback || !feedback.geometryStreams) {
        fprintf(stderr, "%s: VK_EXT_transform_feedback with geometry streams not offered\n", props.deviceName);
        return 1;
    }
    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(adapter, &supported);
    if (!supported.geometryShader || !supported.tessellationShader || !supported.multiDrawIndirect) {
        fprintf(stderr, "%s: no geometry or tessellation stages, or multiple indirect draws\n", props.deviceName);
        return 1;
    }
    const VkPhysicalDeviceFeatures wanted = {.geometryShader = VK_TRUE, .tessellationShader = VK_TRUE, .multiDrawIndirect = VK_TRUE};
    VkPhysicalDeviceTransformFeedbackFeaturesEXT feedback_enable = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT,
        .pNext = subset ? &subset_features : NULL, .transformFeedback = VK_TRUE, .geometryStreams = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &feedback_enable, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names, .pEnabledFeatures = &wanted};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    PFN_vkCmdBindTransformFeedbackBuffersEXT bind_feedback =
        (PFN_vkCmdBindTransformFeedbackBuffersEXT)vkGetDeviceProcAddr(dev, "vkCmdBindTransformFeedbackBuffersEXT");
    PFN_vkCmdBeginTransformFeedbackEXT begin_feedback = (PFN_vkCmdBeginTransformFeedbackEXT)vkGetDeviceProcAddr(dev, "vkCmdBeginTransformFeedbackEXT");
    PFN_vkCmdEndTransformFeedbackEXT end_feedback = (PFN_vkCmdEndTransformFeedbackEXT)vkGetDeviceProcAddr(dev, "vkCmdEndTransformFeedbackEXT");
    if (!bind_feedback || !begin_feedback || !end_feedback) { fprintf(stderr, "no transform feedback commands\n"); return 1; }

    for (int k = 0; k < vertices_held; ++k) { vertex_data[k][0] = (float)k; vertex_data[k][1] = 2.0f * k; vertex_data[k][2] = 3.0f * k + 1; vertex_data[k][3] = 1; }
    Buffer vertices = make_buffer(sizeof vertex_data, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    memcpy(vertices.mapped, vertex_data, sizeof vertex_data);
    // A strip's indices, with a vertex offset of 10: vertices 12, 10, 11, 13, 14.
    const uint16_t strip[5] = {2, 0, 1, 3, 4};
    Buffer indices = make_buffer(sizeof strip, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    memcpy(indices.mapped, strip, sizeof strip);
    // A restarted strip's indices, with a vertex offset of 20: (20, 21, 22, 23), restart, (24, 25, 26); then from byte
    // 16 a restarted fan's (the same), and from byte 32 a restarted line strip with adjacency's: (20, 21, 22, 23, 24),
    // restart, (25, 26, 27, 28).
    const uint16_t restarted[18] = {0, 1, 2, 3, 0xffff, 4, 5, 6, 0, 1, 2, 3, 0xffff, 4, 5, 6};
    const uint16_t restarted_adjacent[10] = {0, 1, 2, 3, 4, 0xffff, 5, 6, 7, 8};
    Buffer restart_indices = make_buffer(sizeof restarted + sizeof restarted_adjacent, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    memcpy(restart_indices.mapped, restarted, sizeof restarted);
    memcpy(restart_indices.mapped + 32, restarted_adjacent, sizeof restarted_adjacent);
    const VkBufferUsageFlags captured = VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT;
    // Session 1's buffers (room for 64 records), session 2's (buffer 0 holding 3 records past a 32-byte offset),
    // session 3's, and the counters: session 1's at 0 and 4, session 3's at 16 and 20 (the host's 64 and 16).
    Buffer one0 = make_buffer(64 * 32, captured), one1 = make_buffer(64 * 8, captured);
    Buffer two0 = make_buffer(32 + 3 * 32 + 64, captured), two1 = make_buffer(64 * 8, captured);
    Buffer three0 = make_buffer(64 * 32, captured), three1 = make_buffer(64 * 8, captured);
    // The geometry sessions': roomy (with 64 bytes to spare), and buffer 1 holding 7 triangles' tags.
    Buffer four0 = make_buffer(geometry_triangles * 3 * 16 + 64, captured), four1 = make_buffer(geometry_triangles * 3 * 4 + 64, captured);
    Buffer five0 = make_buffer(geometry_triangles * 3 * 16, captured), five1 = make_buffer(geometry_triangles * 3 * 4, captured);
    // The streams session's: stream 0's 4 triangles (192 bytes) and stream 1's 6 (72), with 64 bytes to spare.
    Buffer six0 = make_buffer(192 + 64, captured), six1 = make_buffer(72 + 64, captured);
    // The tessellation sessions': 12 triangles (36 records of 16 and 8 bytes) with 64 bytes to spare, and buffer 1 holding 5.
    Buffer seven0 = make_buffer(36 * 16 + 64, captured), seven1 = make_buffer(36 * 8 + 64, captured);
    Buffer eight0 = make_buffer(36 * 16, captured), eight1 = make_buffer(36 * 8, captured);
    // The restarted strip's: 9 records, with 64 bytes to spare.
    Buffer nine0 = make_buffer(9 * 32 + 64, captured), nine1 = make_buffer(9 * 8 + 64, captured);
    // The indirect draws' session: 195 records, with 64 bytes to spare; their parameters (two list draws, then the
    // indexed strip's) and a count of 1.
    Buffer ten0 = make_buffer(195 * 32 + 64, captured), ten1 = make_buffer(195 * 8 + 64, captured);
    const VkDrawIndirectCommand list_draws[2] = {{30, 3, 0, 0}, {6, 1, 10, 3}};
    const VkDrawIndexedIndirectCommand strip_draw = {5, 1, 0, 10, 0};
    Buffer draws = make_buffer(sizeof list_draws + sizeof strip_draw, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    memcpy(draws.mapped, list_draws, sizeof list_draws);
    memcpy(draws.mapped + sizeof list_draws, &strip_draw, sizeof strip_draw);
    Buffer draw_count = make_buffer(4, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    *(uint32_t *)draw_count.mapped = 1;
    // The draws from a counter: 21 records, with 64 bytes to spare.
    Buffer eleven0 = make_buffer(21 * 32 + 64, captured), eleven1 = make_buffer(21 * 8 + 64, captured);
    // The geometry stage after tessellation's: 270 records, with 64 bytes to spare.
    Buffer twelve0 = make_buffer(270 * 16 + 64, captured), twelve1 = make_buffer(270 * 8 + 64, captured);
    // The restarted fan and adjacent strip's: 15 records, with 64 bytes to spare.
    Buffer thirteen0 = make_buffer(15 * 32 + 64, captured), thirteen1 = make_buffer(15 * 8 + 64, captured);
    // The second pass's indirect draws of geometry and tessellation pipelines: the geometry stage's three draws (3 x 54
    // records), the tessellation pipeline's two (2 x 36), the geometry stage after tessellation's (270); their parameters
    // (session 4's draw, session 7's, session 12's).
    Buffer fourteen_g0 = make_buffer(3 * 54 * 16, captured), fourteen_g1 = make_buffer(3 * 54 * 4, captured);
    Buffer fourteen_t0 = make_buffer(2 * 36 * 16, captured), fourteen_t1 = make_buffer(2 * 36 * 8, captured);
    Buffer fourteen_tg0 = make_buffer(270 * 16, captured), fourteen_tg1 = make_buffer(270 * 8, captured);
    const VkDrawIndirectCommand redraws[3] = {{9, 2, 0, 0}, {6, 2, 0, 0}, {30, 3, 0, 0}};
    Buffer redraw_args = make_buffer(sizeof redraws, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    memcpy(redraw_args.mapped, redraws, sizeof redraws);
    // Counters: session 4's at 24 and 28, session 5's at 32 and 36, the streams session's at 40 and 44, the tessellation
    // sessions' at 48 and 52, 56 and 60, the restarted strip's at 64 and 68, the indirect draws' at 72 and 76, the draws
    // from a counter's at 80 and 84, the geometry stage after tessellation's at 88 and 92, the restarted fan and adjacent
    // strip's at 96 and 100, the second pass's indirect geometry, tessellation and geometry after tessellation draws' at 104
    // and 108, 112 and 116, 120 and 124.
    // Of indirect usage too: the second pass's draws from a counter read it.
    Buffer counters = make_buffer(128, VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_COUNTER_BUFFER_BIT_EXT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    const uint32_t resumed[2] = {64, 16};
    memcpy(counters.mapped + 16, resumed, sizeof resumed);
    VkQueryPoolCreateInfo query_info = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TRANSFORM_FEEDBACK_STREAM_EXT,
        .queryCount = 14};
    VkQueryPool queries;
    CHECK(vkCreateQueryPool(dev, &query_info, NULL, &queries));
    Buffer copied = make_buffer(14 * 12, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    Buffer drawn = make_buffer(pixels * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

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
    VkAttachmentDescription attachment = {.format = color_format, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &color_ref};
    VkSubpassDependency reuse = {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &attachment,
        .subpassCount = 1, .pSubpasses = &subpass, .dependencyCount = 1, .pDependencies = &reuse};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));
    VkFramebufferCreateInfo fb_info = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 1,
        .pAttachments = &view, .width = side, .height = side, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &fb_info, NULL, &framebuffer));
    VkPipelineLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &layout_info, NULL, &layout));
    char path[1024];
    snprintf(path, sizeof path, "%s/xfb.vert.spv", argv[1]);
    VkShaderModule vert = shader(path);
    snprintf(path, sizeof path, "%s/xfb.frag.spv", argv[1]);
    VkShaderModule frag = shader(path);
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vert, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag, .pName = "main"}};
    VkVertexInputBindingDescription binding = {0, 16, VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attribute = {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &binding, .vertexAttributeDescriptionCount = 1, .pVertexAttributeDescriptions = &attribute};
    VkViewport viewport = {0, 0, side, side, 0.0f, 1.0f};
    VkRect2D scissor = {{0, 0}, {side, side}};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
        .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend_state = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1,
        .pAttachments = &blend_state};
    // Pipelines drawing triangle lists, triangle strips and line strips, and restarting triangle strips, triangle fans and
    // line strips with adjacency.
    const VkPrimitiveTopology topologies[6] = {VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, VK_PRIMITIVE_TOPOLOGY_LINE_STRIP,
        VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN, VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY};
    VkPipeline pipelines[6];
    for (int k = 0; k < 6; ++k) {
        VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = topologies[k],
            .primitiveRestartEnable = k >= 3};
        VkGraphicsPipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages,
            .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms,
            .pColorBlendState = &cb, .layout = layout, .renderPass = pass};
        CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipelines[k]));
    }
    // The geometry stage's pipeline, drawing triangle lists.
    snprintf(path, sizeof path, "%s/xfb.geom.vert.spv", argv[1]);
    VkShaderModule geometry_vert = shader(path);
    snprintf(path, sizeof path, "%s/xfb.geom.spv", argv[1]);
    VkShaderModule geom = shader(path);
    VkPipelineShaderStageCreateInfo geometry_stages[3] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = geometry_vert, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_GEOMETRY_BIT, .module = geom, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag, .pName = "main"}};
    VkPipelineInputAssemblyStateCreateInfo list_ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkGraphicsPipelineCreateInfo geometry_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 3,
        .pStages = geometry_stages, .pVertexInputState = &vi, .pInputAssemblyState = &list_ia, .pViewportState = &vp, .pRasterizationState = &rs,
        .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = layout, .renderPass = pass};
    VkPipeline geometry_pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &geometry_info, NULL, &geometry_pipeline));
    // The streams pipeline: its geometry stage on two streams, stream 1 rasterized.
    snprintf(path, sizeof path, "%s/xfb.streams.geom.spv", argv[1]);
    VkShaderModule streams_geom = shader(path);
    geometry_stages[1].module = streams_geom;
    VkPipelineRasterizationStateStreamCreateInfoEXT raster_stream = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_STREAM_CREATE_INFO_EXT,
        .rasterizationStream = 1};
    VkPipelineRasterizationStateCreateInfo streams_rs = rs;
    streams_rs.pNext = &raster_stream;
    geometry_info.pRasterizationState = &streams_rs;
    VkPipeline streams_pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &geometry_info, NULL, &streams_pipeline));
    // The tessellation pipeline: patches of 3.
    snprintf(path, sizeof path, "%s/xfb.tesc.spv", argv[1]);
    VkShaderModule tesc = shader(path);
    snprintf(path, sizeof path, "%s/xfb.tese.spv", argv[1]);
    VkShaderModule tese = shader(path);
    VkPipelineShaderStageCreateInfo tess_stages[4] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = geometry_vert, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, .module = tesc, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, .module = tese,
            .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag, .pName = "main"}};
    VkPipelineInputAssemblyStateCreateInfo patch_ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST};
    VkPipelineTessellationStateCreateInfo tess_state = {.sType = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO, .patchControlPoints = 3};
    VkGraphicsPipelineCreateInfo tess_info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 4, .pStages = tess_stages,
        .pVertexInputState = &vi, .pInputAssemblyState = &patch_ia, .pTessellationState = &tess_state, .pViewportState = &vp,
        .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = layout, .renderPass = pass};
    VkPipeline tess_pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &tess_info, NULL, &tess_pipeline));
    // The tessellation pipeline with a geometry stage after it capturing.
    snprintf(path, sizeof path, "%s/xfb.tessgeom.tese.spv", argv[1]);
    VkShaderModule tessgeom_tese = shader(path);
    snprintf(path, sizeof path, "%s/xfb.tessgeom.geom.spv", argv[1]);
    VkShaderModule tessgeom_geom = shader(path);
    VkPipelineShaderStageCreateInfo tessgeom_stages[5] = {tess_stages[0], tess_stages[1], tess_stages[2],
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_GEOMETRY_BIT, .module = tessgeom_geom, .pName = "main"},
        tess_stages[3]};
    tessgeom_stages[2].module = tessgeom_tese;
    VkGraphicsPipelineCreateInfo tessgeom_info = tess_info;
    tessgeom_info.stageCount = 5;
    tessgeom_info.pStages = tessgeom_stages;
    VkPipeline tessgeom_pipeline;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &tessgeom_info, NULL, &tessgeom_pipeline));

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vertices.buffer, &zero);
    vkCmdBindIndexBuffer(cmd, indices.buffer, 0, VK_INDEX_TYPE_UINT16);
    // Session 1's buffers bound before the pass.
    VkBuffer bound[2] = {one0.buffer, one1.buffer};
    const VkDeviceSize offsets[2] = {0, 0};
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    vkCmdResetQueryPool(cmd, queries, 0, 14);
    VkClearValue clear = {.color = {.float32 = {0, 0, 0, 1}}};
    VkRenderPassBeginInfo pass_begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {side, side}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    // Session 1: a list of 2 triangles from vertex 2, instances 1 and 2; paused for the strip's pipeline (pipelines bind
    // only while no session is active) and resumed from its counters for the strip of 3 triangles.
    VkBuffer counter_buffers[2] = {counters.buffer, counters.buffer};
    const VkDeviceSize first_counters[2] = {0, 4}, third_counters[2] = {16, 20};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[0]);
    vkCmdBeginQuery(cmd, queries, 0, 0);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDraw(cmd, 6, 2, 2, 1);
    end_feedback(cmd, 0, 2, counter_buffers, first_counters);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[1]);
    begin_feedback(cmd, 0, 2, counter_buffers, first_counters);
    vkCmdDrawIndexed(cmd, 5, 1, 0, 10, 0);
    end_feedback(cmd, 0, 2, counter_buffers, first_counters);
    vkCmdEndQuery(cmd, queries, 0);
    // Session 2: buffer 0 from byte 32, 3 records' bytes: the strip's first triangle alone.
    bound[0] = two0.buffer;
    bound[1] = two1.buffer;
    const VkDeviceSize two_offsets[2] = {32, 0}, two_sizes[2] = {3 * 32, VK_WHOLE_SIZE};
    bind_feedback(cmd, 0, 2, bound, two_offsets, two_sizes);
    PFN_vkCmdBeginQueryIndexedEXT begin_indexed = (PFN_vkCmdBeginQueryIndexedEXT)vkGetDeviceProcAddr(dev, "vkCmdBeginQueryIndexedEXT");
    PFN_vkCmdEndQueryIndexedEXT end_indexed = (PFN_vkCmdEndQueryIndexedEXT)vkGetDeviceProcAddr(dev, "vkCmdEndQueryIndexedEXT");
    if (!begin_indexed || !end_indexed) { fprintf(stderr, "no indexed query commands\n"); return 1; }
    begin_indexed(cmd, queries, 1, 0, 0);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDrawIndexed(cmd, 5, 1, 0, 10, 0);
    end_feedback(cmd, 0, 2, counter_buffers, (const VkDeviceSize[2]){8, 12});
    end_indexed(cmd, queries, 1, 0);
    // Session 3: resumed at the host's counters (64 and 16 bytes): a line strip of 3 lines from vertex 20.
    bound[0] = three0.buffer;
    bound[1] = three1.buffer;
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[2]);
    begin_feedback(cmd, 0, 2, counter_buffers, third_counters);
    vkCmdDraw(cmd, 4, 1, 20, 0);
    end_feedback(cmd, 0, 2, counter_buffers, third_counters);
    // Session 4: the geometry stage over 3 triangles of 2 instances; session 5 the same with buffer 1 holding 7
    // triangles' tags.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, geometry_pipeline);
    bound[0] = four0.buffer;
    bound[1] = four1.buffer;
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    begin_indexed(cmd, queries, 2, 0, 0);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDraw(cmd, 9, 2, 0, 0);
    end_feedback(cmd, 0, 2, counter_buffers, (const VkDeviceSize[2]){24, 28});
    end_indexed(cmd, queries, 2, 0);
    bound[0] = five0.buffer;
    bound[1] = five1.buffer;
    const VkDeviceSize five_sizes[2] = {VK_WHOLE_SIZE, 7 * 3 * 4};
    bind_feedback(cmd, 0, 2, bound, offsets, five_sizes);
    begin_indexed(cmd, queries, 3, 0, 0);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDraw(cmd, 9, 2, 0, 0);
    end_feedback(cmd, 0, 2, counter_buffers, (const VkDeviceSize[2]){32, 36});
    end_indexed(cmd, queries, 3, 0);
    // Sessions 7 and 8: the tessellation pipeline over 2 patches of 2 instances, the second with buffer 1 holding 5
    // triangles' records.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, tess_pipeline);
    bound[0] = seven0.buffer;
    bound[1] = seven1.buffer;
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    begin_indexed(cmd, queries, 7, 0, 0);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDraw(cmd, 6, 2, 0, 0);
    end_feedback(cmd, 0, 2, counter_buffers, (const VkDeviceSize[2]){48, 52});
    end_indexed(cmd, queries, 7, 0);
    bound[0] = eight0.buffer;
    bound[1] = eight1.buffer;
    const VkDeviceSize eight_sizes[2] = {VK_WHOLE_SIZE, 5 * 3 * 8};
    bind_feedback(cmd, 0, 2, bound, offsets, eight_sizes);
    begin_indexed(cmd, queries, 8, 0, 0);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDraw(cmd, 6, 2, 0, 0);
    end_feedback(cmd, 0, 2, counter_buffers, (const VkDeviceSize[2]){56, 60});
    end_indexed(cmd, queries, 8, 0);
    // Session 9: the restarting strip's pipeline over its 8 indices from a vertex offset of 20.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[3]);
    vkCmdBindIndexBuffer(cmd, restart_indices.buffer, 0, VK_INDEX_TYPE_UINT16);
    bound[0] = nine0.buffer;
    bound[1] = nine1.buffer;
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    begin_indexed(cmd, queries, 9, 0, 0);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDrawIndexed(cmd, 8, 1, 0, 20, 0);
    end_feedback(cmd, 0, 2, counter_buffers, (const VkDeviceSize[2]){64, 68});
    end_indexed(cmd, queries, 9, 0);
    // Session 10: the indirect draws, paused for each pipeline change and resumed from its counters.
    PFN_vkCmdDrawIndirectCountKHR draw_indirect_count = (PFN_vkCmdDrawIndirectCountKHR)vkGetDeviceProcAddr(dev, "vkCmdDrawIndirectCountKHR");
    if (!draw_indirect_count) { fprintf(stderr, "no vkCmdDrawIndirectCountKHR\n"); return 1; }
    const VkDeviceSize ten_counters[2] = {72, 76};
    vkCmdBindIndexBuffer(cmd, indices.buffer, 0, VK_INDEX_TYPE_UINT16);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[0]);
    bound[0] = ten0.buffer;
    bound[1] = ten1.buffer;
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    begin_indexed(cmd, queries, 10, 0, 0);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDrawIndirect(cmd, draws.buffer, 0, 2, sizeof list_draws[0]);
    end_feedback(cmd, 0, 2, counter_buffers, ten_counters);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[1]);
    begin_feedback(cmd, 0, 2, counter_buffers, ten_counters);
    vkCmdDrawIndexedIndirect(cmd, draws.buffer, sizeof list_draws, 1, sizeof strip_draw);
    end_feedback(cmd, 0, 2, counter_buffers, ten_counters);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[0]);
    begin_feedback(cmd, 0, 2, counter_buffers, ten_counters);
    draw_indirect_count(cmd, draws.buffer, 0, draw_count.buffer, 0, 2, sizeof list_draws[0]);
    end_feedback(cmd, 0, 2, counter_buffers, ten_counters);
    end_indexed(cmd, queries, 10, 0);
    // Session 12: the geometry stage after tessellation over 10 patches of 3 instances.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, tessgeom_pipeline);
    bound[0] = twelve0.buffer;
    bound[1] = twelve1.buffer;
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    begin_indexed(cmd, queries, 12, 0, 0);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDraw(cmd, 30, 3, 0, 0);
    end_feedback(cmd, 0, 2, counter_buffers, (const VkDeviceSize[2]){88, 92});
    end_indexed(cmd, queries, 12, 0);
    // Session 13: the restarted fan, then (paused for the pipeline) the restarted line strip with adjacency.
    const VkDeviceSize thirteen_counters[2] = {96, 100};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[4]);
    vkCmdBindIndexBuffer(cmd, restart_indices.buffer, 0, VK_INDEX_TYPE_UINT16);
    bound[0] = thirteen0.buffer;
    bound[1] = thirteen1.buffer;
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    begin_indexed(cmd, queries, 13, 0, 0);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDrawIndexed(cmd, 8, 1, 8, 20, 0);
    end_feedback(cmd, 0, 2, counter_buffers, thirteen_counters);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[5]);
    begin_feedback(cmd, 0, 2, counter_buffers, thirteen_counters);
    vkCmdDrawIndexed(cmd, 10, 1, 16, 20, 0);
    end_feedback(cmd, 0, 2, counter_buffers, thirteen_counters);
    end_indexed(cmd, queries, 13, 0);
    vkCmdEndRenderPass(cmd);
    // The counters the first pass's sessions stored, read by the second's draws from a counter.
    VkMemoryBarrier counted = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_WRITE_BIT_EXT,
        .dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFORM_FEEDBACK_BIT_EXT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0, 1, &counted, 0, NULL, 0, NULL);
    // Session 6, in a second pass clearing the target: the streams pipeline over 2 triangles, with queries of streams
    // 0, 1 and 2.
    vkCmdBeginRenderPass(cmd, &pass_begin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, streams_pipeline);
    bound[0] = six0.buffer;
    bound[1] = six1.buffer;
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    for (uint32_t stream = 0; stream < 3; ++stream) begin_indexed(cmd, queries, 4 + stream, 0, stream);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDraw(cmd, 6, 1, 0, 0);
    end_feedback(cmd, 0, 2, counter_buffers, (const VkDeviceSize[2]){40, 44});
    for (uint32_t stream = 0; stream < 3; ++stream) end_indexed(cmd, queries, 4 + stream, stream);
    // Session 11: the list pipeline drawing from the restarted strip's buffer 0 counter (at byte 64): 9 vertices, then
    // 7 past a counter offset of 64 for 2 instances from instance 5. Their triangles have no area (vertex k at (k, 2k)
    // scaled), so the pixels stay stream 1's.
    PFN_vkCmdDrawIndirectByteCountEXT draw_byte_count = (PFN_vkCmdDrawIndirectByteCountEXT)vkGetDeviceProcAddr(dev, "vkCmdDrawIndirectByteCountEXT");
    if (!draw_byte_count) { fprintf(stderr, "no vkCmdDrawIndirectByteCountEXT\n"); return 1; }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[0]);
    bound[0] = eleven0.buffer;
    bound[1] = eleven1.buffer;
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    begin_indexed(cmd, queries, 11, 0, 0);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    draw_byte_count(cmd, 1, 0, counters.buffer, 64, 0, 32);
    draw_byte_count(cmd, 2, 5, counters.buffer, 64, 64, 32);
    end_feedback(cmd, 0, 2, counter_buffers, (const VkDeviceSize[2]){80, 84});
    end_indexed(cmd, queries, 11, 0);
    // Session 14: the geometry stage's draw of session 4 (9 vertices of 2 instances) indirectly, by a counted draw of
    // one and from the restarted strip's counter (288 bytes at a 32-byte stride); the tessellation pipeline's of session 7
    // (6 vertices of 2 instances) indirectly and from that counter at a 48-byte stride; the geometry stage after
    // tessellation's of session 12 (30 vertices of 3 instances) indirectly. Their triangles have no area.
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, geometry_pipeline);
    bound[0] = fourteen_g0.buffer;
    bound[1] = fourteen_g1.buffer;
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDrawIndirect(cmd, redraw_args.buffer, 0, 1, sizeof redraws[0]);
    draw_indirect_count(cmd, redraw_args.buffer, 0, draw_count.buffer, 0, 1, sizeof redraws[0]);
    draw_byte_count(cmd, 2, 0, counters.buffer, 64, 0, 32);
    end_feedback(cmd, 0, 2, counter_buffers, (const VkDeviceSize[2]){104, 108});
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, tess_pipeline);
    bound[0] = fourteen_t0.buffer;
    bound[1] = fourteen_t1.buffer;
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDrawIndirect(cmd, redraw_args.buffer, sizeof redraws[0], 1, sizeof redraws[0]);
    draw_byte_count(cmd, 2, 0, counters.buffer, 64, 0, 48);
    end_feedback(cmd, 0, 2, counter_buffers, (const VkDeviceSize[2]){112, 116});
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, tessgeom_pipeline);
    bound[0] = fourteen_tg0.buffer;
    bound[1] = fourteen_tg1.buffer;
    bind_feedback(cmd, 0, 2, bound, offsets, NULL);
    begin_feedback(cmd, 0, 0, NULL, NULL);
    vkCmdDrawIndirect(cmd, redraw_args.buffer, 2 * sizeof redraws[0], 1, sizeof redraws[0]);
    end_feedback(cmd, 0, 2, counter_buffers, (const VkDeviceSize[2]){120, 124});
    vkCmdEndRenderPass(cmd);
    VkImageMemoryBarrier to_copy = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT, .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_copy);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side, side, 1}};
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, drawn.buffer, 1, &region);
    vkCmdCopyQueryPoolResults(cmd, queries, 0, 14, copied.buffer, 0, 12, VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT |
        VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_WRITE_BIT_EXT | VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFORM_FEEDBACK_BIT_EXT | VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
        &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    int wrong = 0;
    // Session 1: the list's records by instance (1, then 2), each instance's vertices 2 to 7; then the strip's, in
    // Vulkan's order (triangle i: i, i + 1 + i % 2, i + 2 - i % 2) of vertices 12, 10, 11, 13, 14.
    uint32_t v[32], in[32];
    for (uint32_t r = 0; r < 12; ++r) { v[r] = 2 + r % 6; in[r] = 1 + r / 6; }
    wrong += check_records("list", (const float *)one0.mapped, (const float *)one1.mapped, 0, v, in, 12);
    const uint32_t strip_vertices[5] = {12, 10, 11, 13, 14};
    for (uint32_t t = 0; t < 3; ++t) {
        const uint32_t order[3] = {t, t + 1 + t % 2, t + 2 - t % 2};
        for (int k = 0; k < 3; ++k) { v[3 * t + k] = strip_vertices[order[k]]; in[3 * t + k] = 0; }
    }
    wrong += check_records("strip", (const float *)one0.mapped, (const float *)one1.mapped, 12, v, in, 9);
    // Session 2: the strip's first triangle alone, buffer 0 from byte 32, and nothing past it.
    wrong += check_records("cut strip", (const float *)(two0.mapped + 32), (const float *)two1.mapped, 0, v, in, 3);
    for (int b = 32 + 3 * 32; b < 32 + 3 * 32 + 64; ++b)
        if (two0.mapped[b] && wrong++ < 8) fprintf(stderr, "cut strip: byte %d written past the buffer's range\n", b);
    for (int b = 3 * 8; b < 64 * 8; ++b)
        if (two1.mapped[b] && wrong++ < 8) fprintf(stderr, "cut strip: buffer 1 byte %d written past the triangle that fit\n", b);
    // Session 3: the line strip's records (line i: i, i + 1) of vertices 20 to 23 after the host's counters: buffer 0 from
    // record 2 (64 bytes), buffer 1 from record 2 (16 bytes).
    for (uint32_t l = 0; l < 3; ++l) { v[2 * l] = 20 + l; v[2 * l + 1] = 21 + l; in[2 * l] = in[2 * l + 1] = 0; }
    wrong += check_records("resumed lines", (const float *)three0.mapped, (const float *)three1.mapped, 2, v, in, 6);
    // Sessions 4 and 5: the geometry stage's records, all of them, then its first 7 triangles' and nothing past them.
    GeometryRecord geometry[3 * geometry_triangles + 3];
    const uint32_t geometry_count = geometry_records(geometry);
    if (geometry_count != 3 * geometry_triangles) { fprintf(stderr, "geometry records: %u computed\n", geometry_count); return 1; }
    wrong += check_geometry("geometry", (const float *)four0.mapped, (const float *)four1.mapped, geometry, geometry_count);
    for (uint32_t b = geometry_count * 16; b < geometry_count * 16 + 64; ++b)
        if (four0.mapped[b] && wrong++ < 8) fprintf(stderr, "geometry: buffer 0 byte %u written past its records\n", b);
    wrong += check_geometry("cut geometry", (const float *)five0.mapped, (const float *)five1.mapped, geometry, 21);
    for (uint32_t b = 21 * 16; b < geometry_count * 16; ++b)
        if (five0.mapped[b] && wrong++ < 8) fprintf(stderr, "cut geometry: buffer 0 byte %u written past the triangles that fit\n", b);
    for (uint32_t b = 21 * 4; b < geometry_count * 4; ++b)
        if (five1.mapped[b] && wrong++ < 8) fprintf(stderr, "cut geometry: buffer 1 byte %u written past its range\n", b);
    // Session 6: stream 0's 2 strips of 4 vertices (triangles (0, 1, 2) and (1, 3, 2)) and stream 1's of 5 (and (2, 3,
    // 4)), stream 0's values and stream 1's tags, nothing past them; stream 1's left half drawn, the right half clear.
    const uint32_t strip_order[9] = {0, 1, 2, 1, 3, 2, 2, 3, 4};
    const float *values = (const float *)six0.mapped, *tags = (const float *)six1.mapped;
    for (uint32_t r = 0; r < 12; ++r) {
        const uint32_t k = strip_order[r % 6], primitive = r / 6;
        const float want[4] = {(float)k, (float)primitive, 0.0f, 1.0f};
        if (memcmp(values + 4 * r, want, sizeof want) && wrong++ < 12)
            fprintf(stderr, "stream 0 record %u: (%g %g %g %g), expected (%g %g 0 1)\n", r, values[4 * r], values[4 * r + 1], values[4 * r + 2],
                values[4 * r + 3], want[0], want[1]);
    }
    for (uint32_t r = 0; r < 18; ++r) {
        const uint32_t k = strip_order[r % 9];
        if (tags[r] != (float)(10 + k) && wrong++ < 12) fprintf(stderr, "stream 1 record %u: %g, expected %u\n", r, tags[r], 10 + k);
    }
    for (uint32_t b = 192; b < 192 + 64; ++b) if (six0.mapped[b] && wrong++ < 12) fprintf(stderr, "stream 0: byte %u written past its records\n", b);
    for (uint32_t b = 72; b < 72 + 64; ++b) if (six1.mapped[b] && wrong++ < 12) fprintf(stderr, "stream 1: byte %u written past its records\n", b);
    // Sessions 7 and 8: each patch's 3 triangles (patches in order: each instance's two), counter-clockwise with the
    // domain's origin at the upper left (xfb.tese's ccw: v down, so a negative (u, v) area); the second session's first 5
    // triangles alone, nothing past them.
    int winding = -1;
    for (uint32_t q = 0; q < 4; ++q)
        wrong += check_tess_patch("tessellation", (const float *)seven0.mapped + 36 * q, (const float *)seven1.mapped + 18 * q, q % 2, q / 2, &winding);
    for (uint32_t b = 36 * 16; b < 36 * 16 + 64; ++b) if (seven0.mapped[b] && wrong++ < 12) fprintf(stderr, "tessellation: byte %u written past its records\n", b);
    if (memcmp(eight0.mapped, seven0.mapped, 15 * 16) || memcmp(eight1.mapped, seven1.mapped, 15 * 8)) {
        if (wrong++ < 12) fprintf(stderr, "cut tessellation: its 5 triangles differ from the first session's\n");
    }
    for (uint32_t b = 15 * 16; b < 36 * 16; ++b) if (eight0.mapped[b] && wrong++ < 12) fprintf(stderr, "cut tessellation: buffer 0 byte %u written past the triangles that fit\n", b);
    for (uint32_t b = 15 * 8; b < 36 * 8; ++b) if (eight1.mapped[b] && wrong++ < 12) fprintf(stderr, "cut tessellation: buffer 1 byte %u written past its range\n", b);
    // Session 12: as session 7's, through the geometry stage's first invocation (its second emitting nothing).
    for (uint32_t q = 0; q < 30; ++q)
        wrong += check_tess_patch("geometry after tessellation", (const float *)twelve0.mapped + 36 * q, (const float *)twelve1.mapped + 18 * q,
            q % 10, q / 10, &winding);
    for (uint32_t b = 270 * 16; b < 270 * 16 + 64; ++b)
        if (twelve0.mapped[b] && wrong++ < 12) fprintf(stderr, "geometry after tessellation: byte %u written past its records\n", b);
    // Session 9: the first run's triangles (20, 21, 22) and (21, 23, 22), then the second's (24, 25, 26); nothing past.
    const uint32_t restarted_vertices[9] = {20, 21, 22, 21, 23, 22, 24, 25, 26};
    for (uint32_t r = 0; r < 9; ++r) { v[r] = restarted_vertices[r]; in[r] = 0; }
    wrong += check_records("restarted strip", (const float *)nine0.mapped, (const float *)nine1.mapped, 0, v, in, 9);
    for (uint32_t b = 9 * 32; b < 9 * 32 + 64; ++b) if (nine0.mapped[b] && wrong++ < 12) fprintf(stderr, "restarted strip: byte %u written past its records\n", b);
    // Session 14: each draw's records as its direct draw's (sessions 4, 7 and 12).
    for (uint32_t k = 0; k < 3; ++k)
        if ((memcmp(fourteen_g0.mapped + 54 * 16 * k, four0.mapped, 54 * 16) || memcmp(fourteen_g1.mapped + 54 * 4 * k, four1.mapped, 54 * 4)) &&
            wrong++ < 12)
            fprintf(stderr, "indirect geometry: draw %u's records differ from session 4's\n", k);
    for (uint32_t k = 0; k < 2; ++k)
        if ((memcmp(fourteen_t0.mapped + 36 * 16 * k, seven0.mapped, 36 * 16) || memcmp(fourteen_t1.mapped + 36 * 8 * k, seven1.mapped, 36 * 8)) &&
            wrong++ < 12)
            fprintf(stderr, "indirect tessellation: draw %u's records differ from session 7's\n", k);
    if ((memcmp(fourteen_tg0.mapped, twelve0.mapped, 270 * 16) || memcmp(fourteen_tg1.mapped, twelve1.mapped, 270 * 8)) && wrong++ < 12)
        fprintf(stderr, "indirect geometry after tessellation: records differ from session 12's\n");
    // Session 13: the fan's (21, 22, 20), (22, 23, 20), then (25, 26, 24); the adjacent strip's lines (21, 22), (22, 23),
    // then (26, 27); nothing past them.
    const uint32_t restarted_fan_lines[15] = {21, 22, 20, 22, 23, 20, 25, 26, 24, 21, 22, 22, 23, 26, 27};
    uint32_t in13[15] = {0};
    wrong += check_records("restarted fan and adjacent strip", (const float *)thirteen0.mapped, (const float *)thirteen1.mapped, 0,
        restarted_fan_lines, in13, 15);
    for (uint32_t b = 15 * 32; b < 15 * 32 + 64; ++b)
        if (thirteen0.mapped[b] && wrong++ < 12) fprintf(stderr, "restarted fan and adjacent strip: byte %u written past its records\n", b);
    // Session 10: the first draw's vertices 0 to 29 of instances 0 to 2, the second's 10 to 15 of instance 3, the strip's
    // as session 1's, then the counted draw's first draw again.
    uint32_t v10[195], in10[195], r10 = 0;
    for (uint32_t i = 0; i < 3; ++i) for (uint32_t k = 0; k < 30; ++k) { v10[r10] = k; in10[r10++] = i; }
    for (uint32_t k = 0; k < 6; ++k) { v10[r10] = 10 + k; in10[r10++] = 3; }
    for (uint32_t t = 0; t < 3; ++t) {
        const uint32_t order[3] = {t, t + 1 + t % 2, t + 2 - t % 2};
        for (int k = 0; k < 3; ++k) { v10[r10] = strip_vertices[order[k]]; in10[r10++] = 0; }
    }
    for (uint32_t i = 0; i < 3; ++i) for (uint32_t k = 0; k < 30; ++k) { v10[r10] = k; in10[r10++] = i; }
    wrong += check_records("indirect", (const float *)ten0.mapped, (const float *)ten1.mapped, 0, v10, in10, 195);
    for (uint32_t b = 195 * 32; b < 195 * 32 + 64; ++b) if (ten0.mapped[b] && wrong++ < 12) fprintf(stderr, "indirect: byte %u written past its records\n", b);
    // Session 11: vertices 0 to 8 of instance 0, then 0 to 5 of instances 5 and 6 (the seventh vertex completing no
    // triangle); nothing past them.
    uint32_t v11[21], in11[21], r11 = 0;
    for (uint32_t k = 0; k < 9; ++k) { v11[r11] = k; in11[r11++] = 0; }
    for (uint32_t i = 5; i < 7; ++i) for (uint32_t k = 0; k < 6; ++k) { v11[r11] = k; in11[r11++] = i; }
    wrong += check_records("from a counter", (const float *)eleven0.mapped, (const float *)eleven1.mapped, 0, v11, in11, 21);
    for (uint32_t b = 21 * 32; b < 21 * 32 + 64; ++b)
        if (eleven0.mapped[b] && wrong++ < 12) fprintf(stderr, "from a counter: byte %u written past its records\n", b);
    const uint32_t *texels = (const uint32_t *)drawn.mapped;
    for (uint32_t y = 0; y < side; ++y)
        for (uint32_t x = 0; x < side; ++x) {
            const uint32_t want = x < side / 2 ? 0xffffffffu : 0xff000000u;
            if (texels[y * side + x] != want && wrong++ < 12)
                fprintf(stderr, "pixel (%u, %u): %08x, expected %08x (stream 1 rasterized)\n", x, y, texels[y * side + x], want);
        }
    // The stream queries: read (64-bit, with availability) and as the GPU copied them (32-bit, with availability).
    uint64_t results[14][3];
    CHECK(vkGetQueryPoolResults(dev, queries, 0, 14, sizeof results, results, sizeof results[0],
        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT));
    const uint64_t want_queries[14][3] = {{7, 7, 1}, {1, 3, 1}, {geometry_triangles, geometry_triangles, 1}, {7, geometry_triangles, 1},
        {4, 4, 1}, {6, 6, 1}, {0, 0, 1}, {12, 12, 1}, {5, 12, 1}, {3, 3, 1}, {65, 65, 1}, {7, 7, 1}, {90, 90, 1}, {6, 6, 1}};
    for (int q = 0; q < 14; ++q)
        for (int k = 0; k < 3; ++k)
            if (results[q][k] != want_queries[q][k] && wrong++ < 12)
                fprintf(stderr, "query %d word %d: %llu, expected %llu\n", q, k, (unsigned long long)results[q][k], (unsigned long long)want_queries[q][k]);
    const uint32_t *copy_words = (const uint32_t *)copied.mapped;
    for (int q = 0; q < 14; ++q)
        for (int k = 0; k < 3; ++k)
            if (copy_words[3 * q + k] != (uint32_t)want_queries[q][k] && wrong++ < 12)
                fprintf(stderr, "copied query %d word %d: %u, expected %u\n", q, k, copy_words[3 * q + k], (uint32_t)want_queries[q][k]);
    // Counters: session 1's 21 records (672 and 168 bytes), session 2's 3 (96 and 24), session 3's 64 + 192 and 16 + 48,
    // session 4's 54 (864 and 216), session 5's 21 (336 and 84), session 6's 12 and 18 (192 and 72), session 7's 36 (576
    // and 288), session 8's 15 (240 and 120), session 9's 9 (288 and 72), session 10's 195 (6,240 and 1,560), session
    // 11's 21 (672 and 168), session 12's 270 (4,320 and 2,160), session 13's 15 (480 and 120), session 14's 162 (2,592
    // and 648), 72 (1,152 and 576) and 270 (4,320 and 2,160).
    const uint32_t want[32] = {672, 168, 96, 24, 256, 64, 864, 216, 336, 84, 192, 72, 576, 288, 240, 120, 288, 72, 6240, 1560, 672, 168,
        4320, 2160, 480, 120, 2592, 648, 1152, 576, 4320, 2160};
    const uint32_t *got = (const uint32_t *)counters.mapped;
    for (int k = 0; k < 32; ++k)
        if (got[k] != want[k] && wrong++ < 12) fprintf(stderr, "counter %d: %u bytes, expected %u\n", k, got[k], want[k]);

    vkDestroyCommandPool(dev, command_pool, NULL);
    for (int k = 0; k < 6; ++k) vkDestroyPipeline(dev, pipelines[k], NULL);
    vkDestroyPipeline(dev, geometry_pipeline, NULL);
    vkDestroyPipeline(dev, streams_pipeline, NULL);
    vkDestroyPipeline(dev, tess_pipeline, NULL);
    vkDestroyPipeline(dev, tessgeom_pipeline, NULL);
    vkDestroyShaderModule(dev, tessgeom_tese, NULL);
    vkDestroyShaderModule(dev, tessgeom_geom, NULL);
    vkDestroyShaderModule(dev, tesc, NULL);
    vkDestroyShaderModule(dev, tese, NULL);
    vkDestroyShaderModule(dev, streams_geom, NULL);
    vkDestroyShaderModule(dev, geometry_vert, NULL);
    vkDestroyShaderModule(dev, geom, NULL);
    vkDestroyShaderModule(dev, vert, NULL);
    vkDestroyShaderModule(dev, frag, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, image, NULL);
    vkFreeMemory(dev, image_memory, NULL);
    Buffer all[41] = {vertices, indices, restart_indices, one0, one1, two0, two1, three0, three1, four0, four1, five0, five1, six0, six1, seven0,
        seven1, eight0, eight1, nine0, nine1, ten0, ten1, eleven0, eleven1, twelve0, twelve1, thirteen0, thirteen1, fourteen_g0, fourteen_g1,
        fourteen_t0, fourteen_t1, fourteen_tg0, fourteen_tg1, redraw_args, draws, draw_count, counters, copied, drawn};
    for (int k = 0; k < 41; ++k) drop_buffer(all[k]);
    vkDestroyQueryPool(dev, queries, NULL);
    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy) destroy(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (wrong) { fprintf(stderr, "%d wrong\n", wrong); return 1; }
    printf("transform feedback: 273 vertex stage records over 7 sessions (restarted strips and fans, indirect draws and draws from a "
        "counter among them), 75 geometry stage records over 2, 30 over 2 streams and 270 after tessellation, 51 "
        "tessellation evaluation stage records over 2, their counters, 14 stream queries and stream 1's pixels as Vulkan gives them (tessellated "
        "winding %d), on %s\n", winding, props.deviceName);
    return 0;
}
