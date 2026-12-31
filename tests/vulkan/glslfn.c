// GLSL.std.450 functions and OuterProduct on a Vulkan driver (glslfn.comp), for each of six
// input vectors (negatives, fractions, zeros, large values, a subnormal), in two modules:
// glslang's (ModfStruct, FrexpStruct) and one rewritten with Modf and Frexp, which write
// through a pointer (split_glslfn.py). Against the C library:
//  - atan(y, x) within 1e-5 relative (1e-6 absolute);
//  - modf's fraction and whole part, frexp's significand and exponent, ldexp, faceforward
//    and the outer product exactly, or as with subnormal inputs and results flushed to zero
//    (Apple GPUs flush them; MoltenVK reads the same);
//  - sinh, cosh, tanh, asinh, acosh and atanh between the exact value rounded to float
//    (overflowing to infinity) and GLSL's defining formula evaluated in float, whose
//    precision GLSL lets them inherit (asinh(-100.25) cancels), within 1e-5 relative (1e-6
//    absolute).
//
// usage: vulkan_glslfn GLSLFN.comp.spv GLSLFN_SPLIT.comp.spv
#include <math.h>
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
static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
    fprintf(stderr, "no memory type\n");
    exit(1);
}
static int failures;

// The shader's Result, as std430 lays it out (224 bytes).
typedef struct {
    float fraction[4], whole[4], significand[4];
    int32_t exponent[4];
    float scaled[4], faced[4];
    float sinh_[4], cosh_[4], tanh_[4], asinh_[4], acosh_[4], atanh_[4];
    float atan2_[4];
    float outer[6];
    float padding[2];
} Result;
_Static_assert(sizeof(Result) == 240, "Result must match glslfn.comp's std430 layout");

enum { inputs_count = 6 };
static const float inputs[inputs_count][4] = {
    {1.5f, -1.5f, 0.0f, 3.0f}, {0.25f, -0.75f, 7.5f, -100.25f}, {1e-40f, -2.5f, 65536.5f, -0.0f},
    {0.1f, 0.9f, -0.9f, 2.0f}, {10.0f, -10.0f, 0.5f, 4.0f}, {123456.789f, -3.0f, 1.0f, 0.375f}};

typedef struct { VkBuffer buffer; VkDeviceMemory memory; uint8_t *mapped; } Buffer;
static Buffer make_buffer(VkDeviceSize size) {
    VkBufferCreateInfo info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    Buffer result;
    CHECK(vkCreateBuffer(dev, &info, NULL, &result.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, result.buffer, &req);
    VkMemoryAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
        .memoryTypeIndex = memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    CHECK(vkAllocateMemory(dev, &allocate, NULL, &result.memory));
    CHECK(vkBindBufferMemory(dev, result.buffer, result.memory, 0));
    CHECK(vkMapMemory(dev, result.memory, 0, VK_WHOLE_SIZE, 0, (void **)&result.mapped));
    return result;
}
static uint32_t *read_file(const char *path, size_t *size) {
    FILE *file = fopen(path, "rb");
    if (!file) { fprintf(stderr, "cannot open %s\n", path); exit(1); }
    fseek(file, 0, SEEK_END);
    *size = (size_t)ftell(file);
    fseek(file, 0, SEEK_SET);
    uint32_t *code = malloc(*size);
    if (fread(code, 1, *size, file) != *size) exit(1);
    fclose(file);
    return code;
}
static uint32_t bits(float value) { uint32_t word; memcpy(&word, &value, 4); return word; }
static void exact(const char *module, const char *what, int input, int lane, float got, float want) {
    if (bits(got) == bits(want) || (got == 0.0f && want == 0.0f)) return;
    if (failures++ < 24) fprintf(stderr, "%s %s, input %d lane %d: %.9g, expected %.9g\n", module, what, input, lane, got, want);
}
// A value flushed to zero when subnormal, as Apple GPUs flush.
static float flush(float value) { return fpclassify(value) == FP_SUBNORMAL ? copysignf(0.0f, value) : value; }
// Exact, or exact with subnormal inputs and result flushed (`flushed`).
static void exact_or_flushed(const char *module, const char *what, int input, int lane, float got, float want, float flushed) {
    if (bits(got) == bits(flushed) || (got == 0.0f && flushed == 0.0f)) return;
    exact(module, what, input, lane, got, want);
}
static int close_to(float got, float want) {
    if (isinf(want) || isinf(got)) return got == want;
    return fabsf(got - want) <= 1e-6f + 1e-5f * fabsf(want);
}
// Within tolerance of the interval between the exact value as a float and GLSL's formula
// evaluated in float.
static void near(const char *module, const char *what, int input, int lane, float got, double exact_value, float formula) {
    const float low = fminf((float)exact_value, formula), high = fmaxf((float)exact_value, formula);
    if (close_to(got, (float)exact_value) || close_to(got, formula) || (got >= low && got <= high)) return;
    if (failures++ < 24) fprintf(stderr, "%s %s, input %d lane %d: %.9g, expected %.9g (formula %.9g)\n", module, what, input, lane, got,
        exact_value, formula);
}

// Runs `code` over the inputs and checks every result.
static void run(const char *module, const uint32_t *code, size_t code_size, VkQueue queue) {
    Buffer in = make_buffer(sizeof inputs), out = make_buffer(sizeof(Result) * inputs_count);
    memcpy(in.mapped, inputs, sizeof inputs);
    memset(out.mapped, 0xee, sizeof(Result) * inputs_count);
    VkShaderModuleCreateInfo module_info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = code_size, .pCode = code};
    VkShaderModule shader;
    CHECK(vkCreateShaderModule(dev, &module_info, NULL, &shader));
    VkDescriptorSetLayoutBinding bindings[2] = {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2,
        .pBindings = bindings};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &layout_info, NULL, &set_layout));
    VkPipelineLayoutCreateInfo pipeline_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &pipeline_layout_info, NULL, &pipeline_layout));
    VkComputePipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
            .module = shader, .pName = "main"},
        .layout = pipeline_layout};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
        .pPoolSizes = &size};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSetAllocateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &set_info, &set));
    VkDescriptorBufferInfo buffers[2] = {{in.buffer, 0, VK_WHOLE_SIZE}, {out.buffer, 0, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 2,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = buffers};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);
    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = command_pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &set, 0, NULL);
    vkCmdDispatch(command, inputs_count, 1, 1);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fence_info, NULL, &fence));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10ull * 1000 * 1000 * 1000));

    const Result *results = (const Result *)out.mapped;
    static const int exponents[4] = {3, -2, 0, 7};
    for (int n = 0; n < inputs_count; ++n) {
        const float *x = inputs[n];
        const Result *r = &results[n];
        // faceforward(x, 1, x.yzwx): -x when the sum of x (summed y, z, w, x as the shader
        // sums the dot) is not negative.
        const float sum = ((x[1] + x[2]) + x[3]) + x[0];
        for (int k = 0; k < 4; ++k) {
            float whole, flushed_whole;
            const float fraction = modff(x[k], &whole), flushed_fraction = modff(flush(x[k]), &flushed_whole);
            exact_or_flushed(module, "modf fraction", n, k, r->fraction[k], fraction, flushed_fraction);
            exact_or_flushed(module, "modf whole part", n, k, r->whole[k], whole, flushed_whole);
            int exponent;
            const float significand = frexpf(x[k], &exponent);
            // A subnormal may be flushed to zero, whose frexp is (0, 0).
            const int flushed = fpclassify(x[k]) == FP_SUBNORMAL && r->significand[k] == 0.0f && r->exponent[k] == 0;
            if (!flushed) {
                exact(module, "frexp significand", n, k, r->significand[k], significand);
                if (r->exponent[k] != exponent && failures++ < 24)
                    fprintf(stderr, "%s frexp exponent, input %d lane %d: %d, expected %d\n", module, n, k, r->exponent[k], exponent);
            }
            if (fpclassify(x[k]) != FP_SUBNORMAL) exact(module, "ldexp", n, k, r->scaled[k], ldexpf(x[k], exponents[k]));
            exact(module, "faceforward", n, k, r->faced[k], sum < 0.0f ? x[k] : -x[k]);
            const float v = flush(x[k]), up = expf(v), down = expf(-v);
            near(module, "sinh", n, k, r->sinh_[k], sinh((double)v), (up - down) * 0.5f);
            near(module, "cosh", n, k, r->cosh_[k], cosh((double)v), (up + down) * 0.5f);
            near(module, "tanh", n, k, r->tanh_[k], tanh((double)v), (up - down) / (up + down));
            near(module, "asinh", n, k, r->asinh_[k], asinh((double)v), logf(v + sqrtf(v * v + 1.0f)));
            const float above = fabsf(v) + 1.0f;
            near(module, "acosh", n, k, r->acosh_[k], acosh((double)above), logf(above + sqrtf(above * above - 1.0f)));
            float scaled = v * 0.1f;
            scaled = scaled < -0.9f ? -0.9f : scaled > 0.9f ? 0.9f : scaled;
            near(module, "atanh", n, k, r->atanh_[k], atanh((double)scaled), 0.5f * logf((1.0f + scaled) / (1.0f - scaled)));
            // atan(y, x) of lane k and lane 3 - k (Metal's fast atan2 misses GLSL's precision).
            const float other = flush(x[3 - k]);
            if (v != 0.0f || other != 0.0f) {
                const double angle = atan2((double)v, (double)other);
                near(module, "atan2", n, k, r->atan2_[k], angle, (float)angle);
            }
        }
        // outerProduct(x.xy, x.zwx): column c is x.xy times lane c of (z, w, x).
        const float second[3] = {x[2], x[3], x[0]};
        for (int c = 0; c < 3; ++c)
            for (int row = 0; row < 2; ++row)
                exact_or_flushed(module, "outer product", n, c * 2 + row, r->outer[c * 2 + row], x[row] * second[c],
                    flush(flush(x[row]) * flush(second[c])));
    }

    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroyPipeline(dev, pipeline, NULL);
    vkDestroyPipelineLayout(dev, pipeline_layout, NULL);
    vkDestroyDescriptorSetLayout(dev, set_layout, NULL);
    vkDestroyShaderModule(dev, shader, NULL);
    Buffer both[2] = {in, out};
    for (int k = 0; k < 2; ++k) { vkDestroyBuffer(dev, both[k].buffer, NULL); vkFreeMemory(dev, both[k].memory, NULL); }
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    size_t struct_size, split_size;
    uint32_t *struct_code = read_file(argv[1], &struct_size), *split_code = read_file(argv[2], &split_size);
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
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip glslfn",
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
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *subset = "VK_KHR_portability_subset";
    int needs_subset = has_extension(device_extensions, device_count, subset);
    free(device_extensions);
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
        .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset};
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    run("struct", struct_code, struct_size, queue);
    run("split", split_code, split_size, queue);

    vkDestroyDevice(dev, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    free(struct_code);
    free(split_code);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    if (failures) { fprintf(stderr, "%d failures\n", failures); return 1; }
    printf("glslfn: modf, frexp (both forms), ldexp, faceforward, hyperbolics and outerProduct match on %d inputs\n", inputs_count);
    return 0;
}
