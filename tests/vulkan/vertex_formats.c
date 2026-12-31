// Vertex formats, strides and buffer offsets on a Vulkan driver, every fetched value checked: the
// scaled formats (USCALED and SSCALED of R8 to RGBA8, A8B8G8R8 and R16 to RGBA16), RGB8 and RGB16,
// A2R10G10B10, A2B10G10R10 and B10G11R11, and some of the 8- and 16-bit formats every driver reads.
// Each draw of 8 points reads one attribute into a vertex stage (vertex_formats.vert, by the
// format's scalar kind) that stores it; the stored values must be the bytes the test wrote, decoded
// by Vulkan's rules (normalized integers within 1e-6, missing components 0 and alpha 1). Each
// format is read from elements packed tight (stride = its size, which may be odd), and padded by a
// component (an odd stride and attribute offset for 8-bit ones, from a buffer bound at that offset
// too), with strides from the pipeline, from vertex binds (VK_EXT_extended_dynamic_state) and from
// dynamic vertex input (VK_EXT_vertex_input_dynamic_state), where offered; on a device without
// robustBufferAccess and, where offered, one with it. With `bases`, formats are also read from
// elements of whole-word strides in a buffer bound a byte (8-bit components) or halfword (16-bit)
// past a word: on robust devices, and on others with strides from vertex binds or dynamic vertex
// input. Metal's vertex fetch misreads two- and four-byte formats there with strides from its
// vertex descriptor, which Tezhip on Metal takes from the pipeline on devices without robust
// buffer access, so only Tezhip on Metal takes `bases`.
//
// A format the driver does not offer for vertex buffers, or a stride not of its portability
// subset's minVertexInputBindingStrideAlignment, is skipped, unless `require` is given (then every
// format must be offered and any stride taken).
//
// usage: vulkan_vertex_formats FLOAT.vert.spv UINT.vert.spv INT.vert.spv FRAG.spv [require] [bases]
#include <math.h>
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

// Points a draw reads, and the bytes of the vertex buffer each draw's elements lie in.
enum { points = 8, region = 256, max_cases = 1024 };

// A format's numbers, and how its elements are laid out: components of 8 or 16 bits (in red-first
// order, or blue-first for B8G8R8A8), A2R10G10B10 and A2B10G10R10 (three 10-bit fields and a 2-bit
// one from bit 0: blue first, red first), B10G11R11 (11-, 11- and 10-bit floats from bit 0: red first).
enum { unorm, snorm, uscaled, sscaled, uints, sints, sfloat };
enum { c8, c8_bgra, c16, a2r10, a2b10, b10g11r11 };

typedef struct {
    VkFormat format;
    const char *name;
    int numbers, layout, components;
} Format;

static const Format formats[] = {
    {VK_FORMAT_R8_USCALED, "R8_USCALED", uscaled, c8, 1},
    {VK_FORMAT_R8_SSCALED, "R8_SSCALED", sscaled, c8, 1},
    {VK_FORMAT_R8G8_USCALED, "R8G8_USCALED", uscaled, c8, 2},
    {VK_FORMAT_R8G8_SSCALED, "R8G8_SSCALED", sscaled, c8, 2},
    {VK_FORMAT_R8G8B8_UNORM, "R8G8B8_UNORM", unorm, c8, 3},
    {VK_FORMAT_R8G8B8_SNORM, "R8G8B8_SNORM", snorm, c8, 3},
    {VK_FORMAT_R8G8B8_USCALED, "R8G8B8_USCALED", uscaled, c8, 3},
    {VK_FORMAT_R8G8B8_SSCALED, "R8G8B8_SSCALED", sscaled, c8, 3},
    {VK_FORMAT_R8G8B8_UINT, "R8G8B8_UINT", uints, c8, 3},
    {VK_FORMAT_R8G8B8_SINT, "R8G8B8_SINT", sints, c8, 3},
    {VK_FORMAT_R8G8B8A8_USCALED, "R8G8B8A8_USCALED", uscaled, c8, 4},
    {VK_FORMAT_R8G8B8A8_SSCALED, "R8G8B8A8_SSCALED", sscaled, c8, 4},
    {VK_FORMAT_A8B8G8R8_USCALED_PACK32, "A8B8G8R8_USCALED_PACK32", uscaled, c8, 4},
    {VK_FORMAT_A8B8G8R8_SSCALED_PACK32, "A8B8G8R8_SSCALED_PACK32", sscaled, c8, 4},
    {VK_FORMAT_A2R10G10B10_UNORM_PACK32, "A2R10G10B10_UNORM_PACK32", unorm, a2r10, 4},
    {VK_FORMAT_A2R10G10B10_SNORM_PACK32, "A2R10G10B10_SNORM_PACK32", snorm, a2r10, 4},
    {VK_FORMAT_A2R10G10B10_USCALED_PACK32, "A2R10G10B10_USCALED_PACK32", uscaled, a2r10, 4},
    {VK_FORMAT_A2R10G10B10_SSCALED_PACK32, "A2R10G10B10_SSCALED_PACK32", sscaled, a2r10, 4},
    {VK_FORMAT_A2R10G10B10_UINT_PACK32, "A2R10G10B10_UINT_PACK32", uints, a2r10, 4},
    {VK_FORMAT_A2R10G10B10_SINT_PACK32, "A2R10G10B10_SINT_PACK32", sints, a2r10, 4},
    {VK_FORMAT_A2B10G10R10_SNORM_PACK32, "A2B10G10R10_SNORM_PACK32", snorm, a2b10, 4},
    {VK_FORMAT_A2B10G10R10_USCALED_PACK32, "A2B10G10R10_USCALED_PACK32", uscaled, a2b10, 4},
    {VK_FORMAT_A2B10G10R10_SSCALED_PACK32, "A2B10G10R10_SSCALED_PACK32", sscaled, a2b10, 4},
    {VK_FORMAT_A2B10G10R10_UINT_PACK32, "A2B10G10R10_UINT_PACK32", uints, a2b10, 4},
    {VK_FORMAT_A2B10G10R10_SINT_PACK32, "A2B10G10R10_SINT_PACK32", sints, a2b10, 4},
    {VK_FORMAT_R16_USCALED, "R16_USCALED", uscaled, c16, 1},
    {VK_FORMAT_R16_SSCALED, "R16_SSCALED", sscaled, c16, 1},
    {VK_FORMAT_R16G16_USCALED, "R16G16_USCALED", uscaled, c16, 2},
    {VK_FORMAT_R16G16_SSCALED, "R16G16_SSCALED", sscaled, c16, 2},
    {VK_FORMAT_R16G16B16_UNORM, "R16G16B16_UNORM", unorm, c16, 3},
    {VK_FORMAT_R16G16B16_SNORM, "R16G16B16_SNORM", snorm, c16, 3},
    {VK_FORMAT_R16G16B16_USCALED, "R16G16B16_USCALED", uscaled, c16, 3},
    {VK_FORMAT_R16G16B16_SSCALED, "R16G16B16_SSCALED", sscaled, c16, 3},
    {VK_FORMAT_R16G16B16_UINT, "R16G16B16_UINT", uints, c16, 3},
    {VK_FORMAT_R16G16B16_SINT, "R16G16B16_SINT", sints, c16, 3},
    {VK_FORMAT_R16G16B16_SFLOAT, "R16G16B16_SFLOAT", sfloat, c16, 3},
    {VK_FORMAT_R16G16B16A16_USCALED, "R16G16B16A16_USCALED", uscaled, c16, 4},
    {VK_FORMAT_R16G16B16A16_SSCALED, "R16G16B16A16_SSCALED", sscaled, c16, 4},
    {VK_FORMAT_B10G11R11_UFLOAT_PACK32, "B10G11R11_UFLOAT_PACK32", sfloat, b10g11r11, 3},
    // Formats every driver reads, at odd strides and offsets.
    {VK_FORMAT_R8_UNORM, "R8_UNORM", unorm, c8, 1},
    {VK_FORMAT_R8G8_UNORM, "R8G8_UNORM", unorm, c8, 2},
    {VK_FORMAT_R8G8_UINT, "R8G8_UINT", uints, c8, 2},
    {VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM", unorm, c8, 4},
    {VK_FORMAT_R8G8B8A8_SNORM, "R8G8B8A8_SNORM", snorm, c8, 4},
    {VK_FORMAT_R8G8B8A8_SINT, "R8G8B8A8_SINT", sints, c8, 4},
    {VK_FORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM", unorm, c8_bgra, 4},
    {VK_FORMAT_R16_SFLOAT, "R16_SFLOAT", sfloat, c16, 1},
    {VK_FORMAT_R16G16_SFLOAT, "R16G16_SFLOAT", sfloat, c16, 2},
    {VK_FORMAT_R16G16_SINT, "R16G16_SINT", sints, c16, 2},
    {VK_FORMAT_R16G16B16A16_UNORM, "R16G16B16A16_UNORM", unorm, c16, 4},
    {VK_FORMAT_A2B10G10R10_UNORM_PACK32, "A2B10G10R10_UNORM_PACK32", unorm, a2b10, 4},
};
enum { format_count = sizeof formats / sizeof formats[0] };

static int kind_of(const Format *f) { return f->numbers == uints ? 1 : f->numbers == sints ? 2 : 0; }
static uint32_t size_of(const Format *f) {
    return f->layout == c8 || f->layout == c8_bgra ? (uint32_t)f->components : f->layout == c16 ? 2u * (uint32_t)f->components : 4u;
}
// The alignment Vulkan gives an element's address: its components', or a packed format's whole.
static uint32_t align_of(const Format *f) {
    if (f->format == VK_FORMAT_A8B8G8R8_USCALED_PACK32 || f->format == VK_FORMAT_A8B8G8R8_SSCALED_PACK32) return 4;
    return f->layout == c8 || f->layout == c8_bgra ? 1u : f->layout == c16 ? 2u : 4u;
}

static float half_value(uint32_t h) {
    uint32_t exponent = (h >> 10) & 31, mantissa = h & 1023;
    float v = exponent ? ldexpf(1.0f + (float)mantissa / 1024.0f, (int)exponent - 15) : ldexpf((float)mantissa / 1024.0f, -14);
    return (h & 0x8000) ? -v : v;
}
// An unsigned float of 5 exponent bits and `bits` mantissa bits (B10G11R11's).
static float small_float(uint32_t v, int bits) {
    uint32_t exponent = (v >> bits) & 31, mantissa = v & ((1u << bits) - 1);
    float scale = (float)(1u << bits);
    return exponent ? ldexpf(1.0f + (float)mantissa / scale, (int)exponent - 15) : ldexpf((float)mantissa / scale, -14);
}
static uint32_t float_bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float bits_float(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

// Element bytes the formats' floats read as finite normal numbers (exponents of 8 to 15).
static void sanitize(const Format *f, uint8_t *e) {
    if (f->numbers == sfloat && f->layout == c16)
        for (int c = 0; c < f->components; ++c) e[2 * c + 1] = (uint8_t)((e[2 * c + 1] | 0x20) & ~0x40);
    if (f->layout == b10g11r11) {
        uint32_t w = (uint32_t)e[0] | (uint32_t)e[1] << 8 | (uint32_t)e[2] << 16 | (uint32_t)e[3] << 24;
        w = (w | (1u << 9) | (1u << 20) | (1u << 30)) & ~((1u << 10) | (1u << 21) | (1u << 31));
        for (int k = 0; k < 4; ++k) e[k] = (uint8_t)(w >> (8 * k));
    }
}

// An element's value as Vulkan's vertex fetch gives it, four words (floats' bits for float kinds).
static void decode(const Format *f, const uint8_t *e, uint32_t out[4]) {
    double v[4] = {0, 0, 0, 1};
    if (f->layout == b10g11r11) {
        uint32_t w = (uint32_t)e[0] | (uint32_t)e[1] << 8 | (uint32_t)e[2] << 16 | (uint32_t)e[3] << 24;
        out[0] = float_bits(small_float(w & 0x7ff, 6));
        out[1] = float_bits(small_float((w >> 11) & 0x7ff, 6));
        out[2] = float_bits(small_float(w >> 22, 5));
        out[3] = float_bits(1.0f);
        return;
    }
    int widths[4] = {8, 8, 8, 8};
    int64_t raw[4] = {0, 0, 0, 0};
    if (f->layout == a2r10 || f->layout == a2b10) {
        uint32_t w = (uint32_t)e[0] | (uint32_t)e[1] << 8 | (uint32_t)e[2] << 16 | (uint32_t)e[3] << 24;
        int64_t fields[4] = {w & 1023, (w >> 10) & 1023, (w >> 20) & 1023, w >> 30};
        // Red, green, blue, alpha.
        raw[0] = f->layout == a2b10 ? fields[0] : fields[2];
        raw[1] = fields[1];
        raw[2] = f->layout == a2b10 ? fields[2] : fields[0];
        raw[3] = fields[3];
        widths[0] = widths[1] = widths[2] = 10;
        widths[3] = 2;
    } else {
        int width = f->layout == c16 ? 16 : 8;
        for (int c = 0; c < f->components; ++c) {
            raw[c] = width == 16 ? (int64_t)(e[2 * c] | e[2 * c + 1] << 8) : (int64_t)e[c];
            widths[c] = width;
        }
        if (f->layout == c8_bgra) { int64_t t = raw[0]; raw[0] = raw[2]; raw[2] = t; }
    }
    int components = f->components;
    for (int c = 0; c < components; ++c) {
        int64_t top = (int64_t)1 << widths[c];
        int64_t s = raw[c] >= top / 2 ? raw[c] - top : raw[c];
        switch (f->numbers) {
        case unorm: v[c] = (double)raw[c] / (double)(top - 1); break;
        case snorm: v[c] = fmax((double)s / (double)(top / 2 - 1), -1.0); break;
        case uscaled: case uints: v[c] = (double)raw[c]; break;
        case sscaled: case sints: v[c] = (double)s; break;
        case sfloat: v[c] = half_value((uint32_t)raw[c]); break;
        }
    }
    for (int c = 0; c < 4; ++c) {
        if (f->numbers == uints || f->numbers == sints) out[c] = (uint32_t)(int32_t)v[c];
        else out[c] = float_bits((float)v[c]);
    }
}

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
static void drop_buffer(Buffer b) { vkDestroyBuffer(dev, b.buffer, NULL); vkFreeMemory(dev, b.memory, NULL); }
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

// How a draw gives its binding's stride: in the pipeline, at vertex binds, in dynamic vertex input.
enum { from_pipeline, from_binds, from_layout };
static const char *mode_names[] = {"pipeline stride", "bound stride", "dynamic vertex input"};
// Where its elements lie: packed tight, padded by a component (and bound that far in), at
// whole-word strides from a buffer bound a component past a word.
enum { tight, padded, bases };
static const char *placement_names[] = {"tight", "padded", "unaligned base"};

typedef struct {
    const Format *format;
    int mode, placement;
    uint32_t stride, offset, bound;  // the bind offset within the case's region
    VkPipeline pipeline;
} Case;

static uint32_t random_state = 0x2545f491u;
static uint8_t next_byte(void) {
    random_state = random_state * 1664525u + 1013904223u;
    return (uint8_t)(random_state >> 24);
}

// One device's checks; returns the values wrong, counting `draws` and `skipped`.
static int run(VkPhysicalDevice adapter, const char *const *paths, int robust, int require, int with_bases, int *draws, int *skipped) {
    uint32_t count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &count, NULL));
    VkExtensionProperties *extensions = calloc(count ? count : 1, sizeof *extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &count, extensions));
    const char *names[3];
    uint32_t name_count = 0;
    int portable = has_extension(extensions, count, "VK_KHR_portability_subset");
    if (portable) names[name_count++] = "VK_KHR_portability_subset";
    VkPhysicalDeviceExtendedDynamicStateFeaturesEXT extended = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT};
    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT layouts = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT,
        .pNext = &extended};
    VkPhysicalDeviceFeatures2 offered = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &layouts};
    vkGetPhysicalDeviceFeatures2(adapter, &offered);
    int binds = has_extension(extensions, count, VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME) && extended.extendedDynamicState;
    int dynamic_layouts = has_extension(extensions, count, VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME) && layouts.vertexInputDynamicState;
    free(extensions);
    if (robust && !offered.features.robustBufferAccess) return 0;
    if (!offered.features.vertexPipelineStoresAndAtomics) { fprintf(stderr, "vertexPipelineStoresAndAtomics is not reported\n"); exit(1); }
    VkPhysicalDeviceExtendedDynamicStateFeaturesEXT extended_on = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT,
        .extendedDynamicState = VK_TRUE};
    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT layouts_on = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT,
        .vertexInputDynamicState = VK_TRUE};
    void *chain = NULL;
    if (binds) { names[name_count++] = VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME; extended_on.pNext = chain; chain = &extended_on; }
    if (dynamic_layouts) { names[name_count++] = VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME; layouts_on.pNext = chain; chain = &layouts_on; }
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = chain,
        .features = {.vertexPipelineStoresAndAtomics = VK_TRUE, .robustBufferAccess = robust ? VK_TRUE : VK_FALSE}};
    uint32_t alignment = 1;
    if (portable) {
        VkPhysicalDevicePortabilitySubsetPropertiesKHR subset = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_PROPERTIES_KHR};
        VkPhysicalDeviceProperties2 properties = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &subset};
        vkGetPhysicalDeviceProperties2(adapter, &properties);
        alignment = subset.minVertexInputBindingStrideAlignment ? subset.minVertexInputBindingStrideAlignment : 1;
    }
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &features, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queues, .enabledExtensionCount = name_count, .ppEnabledExtensionNames = names};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    PFN_vkCmdBindVertexBuffers2EXT bind_strided = binds ? (PFN_vkCmdBindVertexBuffers2EXT)vkGetDeviceProcAddr(dev, "vkCmdBindVertexBuffers2EXT") : NULL;
    PFN_vkCmdSetVertexInputEXT set_layout = dynamic_layouts ? (PFN_vkCmdSetVertexInputEXT)vkGetDeviceProcAddr(dev, "vkCmdSetVertexInputEXT") : NULL;
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // The 1x1 target the points draw into.
    VkImageCreateInfo ic = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = {1, 1, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT};
    VkImage target;
    CHECK(vkCreateImage(dev, &ic, NULL, &target));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, target, &req);
    VkDeviceMemory target_memory = bind(req, 0);
    CHECK(vkBindImageMemory(dev, target, target_memory, 0));
    VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = target, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &vc, NULL, &view));
    VkAttachmentDescription color = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ref};
    VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &color,
        .subpassCount = 1, .pSubpasses = &sub};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &rc, NULL, &pass));
    VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 1,
        .pAttachments = &view, .width = 1, .height = 1, .layers = 1};
    VkFramebuffer framebuffer;
    CHECK(vkCreateFramebuffer(dev, &fc, NULL, &framebuffer));

    // The draws: each format the driver offers, at each placement, with each way of giving strides.
    static Case cases[max_cases];
    int case_count = 0;
    for (int k = 0; k < format_count; ++k) {
        const Format *f = &formats[k];
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(adapter, f->format, &properties);
        if (!(properties.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT)) {
            if (require) { fprintf(stderr, "%s is not offered for vertex buffers\n", f->name); exit(1); }
            ++*skipped;
            continue;
        }
        uint32_t size = size_of(f), align = align_of(f);
        for (int placement = tight; placement <= bases; ++placement) {
            // Bases a component past a word, for formats Vulkan aligns to less than a word.
            if (placement == bases && (!with_bases || align == 4)) continue;
            uint32_t stride = placement == tight ? size : placement == padded ? size + align : (size + 3) & ~3u;
            uint32_t offset = placement == padded ? align : 0;
            uint32_t bound = placement == tight ? 0 : align;
            for (int mode = from_pipeline; mode <= from_layout; ++mode) {
                if ((mode == from_binds && !binds) || (mode == from_layout && !dynamic_layouts)) continue;
                // Pipeline strides at such bases on robust devices alone (above).
                if (placement == bases && mode == from_pipeline && !robust) continue;
                if (stride % alignment) {
                    if (require) { fprintf(stderr, "stride %u is not of the driver's alignment %u\n", stride, alignment); exit(1); }
                    ++*skipped;
                    continue;
                }
                if (case_count == max_cases) { fprintf(stderr, "too many cases\n"); exit(1); }
                cases[case_count++] = (Case){f, mode, placement, stride, offset, bound, VK_NULL_HANDLE};
            }
        }
    }

    VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo dlc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &binding};
    VkDescriptorSetLayout set_layout_handle;
    CHECK(vkCreateDescriptorSetLayout(dev, &dlc, NULL, &set_layout_handle));
    VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo dpc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &pool_size};
    VkDescriptorPool descriptor_pool;
    CHECK(vkCreateDescriptorPool(dev, &dpc, NULL, &descriptor_pool));
    VkDescriptorSetAllocateInfo dsa = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout_handle};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &dsa, &set));
    Buffer results = make_buffer((VkDeviceSize)(case_count ? case_count : 1) * points * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    Buffer vertices = make_buffer((VkDeviceSize)(case_count ? case_count : 1) * region, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    VkDescriptorBufferInfo bi = {results.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);
    VkPushConstantRange push = {VK_SHADER_STAGE_VERTEX_BIT, 0, 4};
    VkPipelineLayoutCreateInfo lc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &set_layout_handle,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &push};
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(dev, &lc, NULL, &layout));
    VkShaderModule kinds[3] = {shader(paths[0]), shader(paths[1]), shader(paths[2])};
    VkShaderModule fragment = shader(paths[3]);

    // A pipeline per draw, but one per scalar kind for dynamic vertex input.
    VkPipeline layout_pipelines[3] = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE};
    for (int c = 0; c < case_count; ++c) {
        Case *d = &cases[c];
        int kind = kind_of(d->format);
        if (d->mode == from_layout && layout_pipelines[kind]) { d->pipeline = layout_pipelines[kind]; continue; }
        VkPipelineShaderStageCreateInfo stages[2] = {
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = kinds[kind], .pName = "main"},
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment, .pName = "main"}};
        VkVertexInputBindingDescription vb = {0, d->mode == from_pipeline ? d->stride : 0, VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription va = {0, 0, d->format->format, d->offset};
        VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
            .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb, .vertexAttributeDescriptionCount = 1,
            .pVertexAttributeDescriptions = &va};
        VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST};
        VkViewport viewport = {0, 0, 1, 1, 0, 1};
        VkRect2D scissor = {{0, 0}, {1, 1}};
        VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
            .pViewports = &viewport, .scissorCount = 1, .pScissors = &scissor};
        VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1};
        VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
        VkPipelineColorBlendAttachmentState blend = {.colorWriteMask = 0xf};
        VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = 1, .pAttachments = &blend};
        VkDynamicState dynamic_state = d->mode == from_binds ? VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE_EXT : VK_DYNAMIC_STATE_VERTEX_INPUT_EXT;
        VkPipelineDynamicStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 1,
            .pDynamicStates = &dynamic_state};
        VkGraphicsPipelineCreateInfo gpc = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = stages,
            .pVertexInputState = d->mode == from_layout ? NULL : &vi, .pInputAssemblyState = &ia, .pViewportState = &vp,
            .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb,
            .pDynamicState = d->mode == from_pipeline ? NULL : &ds, .layout = layout, .renderPass = pass};
        VkResult made = vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpc, NULL, &d->pipeline);
        if (made != VK_SUCCESS) {
            fprintf(stderr, "%s, %s, %s (stride %u, offset %u, bound at %u): pipeline refused: %d\n", d->format->name,
                placement_names[d->placement], mode_names[d->mode], d->stride, d->offset, d->bound, made);
            exit(1);
        }
        if (d->mode == from_layout) layout_pipelines[kind] = d->pipeline;
    }

    // Each draw's elements in its own region, the rest of the region's bytes random too.
    for (int c = 0; c < case_count; ++c) {
        Case *d = &cases[c];
        uint8_t *bytes = vertices.mapped + (size_t)c * region;
        for (int k = 0; k < region; ++k) bytes[k] = next_byte();
        for (int p = 0; p < points; ++p) sanitize(d->format, bytes + d->bound + d->offset + p * d->stride);
    }

    VkCommandPoolCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(dev, &pc, NULL, &pool));
    VkCommandBufferAllocateInfo ca = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &ca, &cmd));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkClearValue clear = {.color.float32 = {0, 0, 0, 0}};
    VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass, .framebuffer = framebuffer,
        .renderArea = {{0, 0}, {1, 1}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, NULL);
    for (int c = 0; c < case_count; ++c) {
        const Case *d = &cases[c];
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, d->pipeline);
        VkDeviceSize at = (VkDeviceSize)c * region + d->bound;
        if (d->mode == from_layout) {
            VkVertexInputBindingDescription2EXT vb = {.sType = VK_STRUCTURE_TYPE_VERTEX_INPUT_BINDING_DESCRIPTION_2_EXT, .binding = 0,
                .stride = d->stride, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX, .divisor = 1};
            VkVertexInputAttributeDescription2EXT va = {.sType = VK_STRUCTURE_TYPE_VERTEX_INPUT_ATTRIBUTE_DESCRIPTION_2_EXT, .location = 0,
                .binding = 0, .format = d->format->format, .offset = d->offset};
            set_layout(cmd, 1, &vb, 1, &va);
        }
        if (d->mode == from_binds) {
            VkDeviceSize stride = d->stride;
            bind_strided(cmd, 0, 1, &vertices.buffer, &at, NULL, &stride);
        } else {
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertices.buffer, &at);
        }
        uint32_t base = (uint32_t)c * points;
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 4, &base);
        vkCmdDraw(cmd, points, 1, 0, 0);
    }
    vkCmdEndRenderPass(cmd);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));

    int wrong = 0, wrong_cases = 0;
    const uint32_t *got = (const uint32_t *)results.mapped;
    for (int c = 0; c < case_count; ++c) {
        const Case *d = &cases[c];
        const uint8_t *bytes = vertices.mapped + (size_t)c * region;
        int floats = kind_of(d->format) == 0, wrong_before = wrong;
        for (int p = 0; p < points; ++p) {
            uint32_t want[4];
            decode(d->format, bytes + d->bound + d->offset + p * d->stride, want);
            const uint32_t *have = got + 4 * (c * points + p);
            int differs = 0;
            for (int k = 0; k < 4; ++k) {
                if (!floats) { differs |= have[k] != want[k]; continue; }
                float w = bits_float(want[k]), h = bits_float(have[k]);
                differs |= !(fabsf(h - w) <= 1e-6f * fmaxf(1.0f, fabsf(w)));
            }
            if (differs && wrong++ < 12) {
                fprintf(stderr, "%s%s, %s, %s (stride %u, offset %u, bound at %u), vertex %d: got ", robust ? "robust " : "", d->format->name,
                    placement_names[d->placement], mode_names[d->mode], d->stride, d->offset, d->bound, p);
                for (int k = 0; k < 4; ++k) {
                    if (floats) fprintf(stderr, "%g ", bits_float(have[k]));
                    else fprintf(stderr, "%d ", (int32_t)have[k]);
                }
                fprintf(stderr, "expected ");
                for (int k = 0; k < 4; ++k) {
                    if (floats) fprintf(stderr, "%g ", bits_float(want[k]));
                    else fprintf(stderr, "%d ", (int32_t)want[k]);
                }
                fprintf(stderr, "\n");
            }
        }
        // Then each wrong case once, past the first vertices printed.
        if (wrong > wrong_before && wrong > 12 && wrong_cases++ < 64)
            fprintf(stderr, "%s%s, %s, %s (stride %u, offset %u, bound at %u): %d of %d vertices wrong\n", robust ? "robust " : "",
                d->format->name, placement_names[d->placement], mode_names[d->mode], d->stride, d->offset, d->bound, wrong - wrong_before, points);
    }
    *draws += case_count;

    for (int c = 0; c < case_count; ++c) if (cases[c].mode != from_layout) vkDestroyPipeline(dev, cases[c].pipeline, NULL);
    for (int k = 0; k < 3; ++k) if (layout_pipelines[k]) vkDestroyPipeline(dev, layout_pipelines[k], NULL);
    vkDestroyCommandPool(dev, pool, NULL);
    for (int k = 0; k < 3; ++k) vkDestroyShaderModule(dev, kinds[k], NULL);
    vkDestroyShaderModule(dev, fragment, NULL);
    vkDestroyPipelineLayout(dev, layout, NULL);
    vkDestroyDescriptorPool(dev, descriptor_pool, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout_handle, NULL);
    drop_buffer(results);
    drop_buffer(vertices);
    vkDestroyFramebuffer(dev, framebuffer, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, target, NULL);
    vkFreeMemory(dev, target_memory, NULL);
    vkDestroyDevice(dev, NULL);
    return wrong;
}

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "usage: %s FLOAT.vert.spv UINT.vert.spv INT.vert.spv FRAG.spv [require] [bases]\n", argv[0]);
        return 2;
    }
    int require = 0, with_bases = 0;
    for (int k = 5; k < argc; ++k) {
        if (!strcmp(argv[k], "require")) require = 1;
        else if (!strcmp(argv[k], "bases")) with_bases = 1;
        else { fprintf(stderr, "unknown argument %s\n", argv[k]); return 2; }
    }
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip vertex formats",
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
    const char *paths[4] = {argv[1], argv[2], argv[3], argv[4]};
    int draws = 0, skipped = 0, robust_draws = 0;
    int wrong = run(adapter, paths, 0, require, with_bases, &draws, &skipped);
    int plain = draws;
    wrong += run(adapter, paths, 1, require, with_bases, &draws, &skipped);
    robust_draws = draws - plain;
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (wrong) { fprintf(stderr, "%d vertices wrong\n", wrong); return 1; }
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    printf("vertex formats: %d draws of %d formats (%d robust), %d skipped, on %s\n", draws, format_count, robust_draws, skipped, props.deviceName);
    return 0;
}
