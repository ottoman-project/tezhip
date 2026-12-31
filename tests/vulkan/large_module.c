// A compute module past Rumi's old limits on a Vulkan driver (more than 16,384 IDs, 4,096 blocks,
// 4,096 variables and 256 KiB of instructions), as shaders whose doubles Mesa computes with
// integers are. The test writes the SPIR-V itself: `steps` (4,500 by default) unrolled steps of
//
//     x = x * 1664525 + 1013904223;
//     if ((x >> 16) & 1) { v[k] = x; acc ^= x; } else { v[k] = ~x; }
//     sum += v[k];
//
// from x = 12345, each v[k] a function variable of its own and each step a selection of three
// blocks, then stores sum and acc to a storage buffer, which must hold what the CPU computes.
//
// With a path after the step count, the module
// is also written there (for spirv-val).
//
// usage: vulkan_large_module [STEPS [MODULE.spv]]
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)

static VkDevice dev;
static VkPhysicalDeviceMemoryProperties memory_properties;

// The module being written, and its next ID.
static uint32_t *code;
static size_t words, capacity;
static uint32_t next_id = 1;

static void put(uint32_t word) {
    if (words == capacity) {
        capacity = capacity ? 2 * capacity : 65536;
        code = realloc(code, capacity * sizeof *code);
        if (!code) exit(1);
    }
    code[words++] = word;
}
// An instruction of opcode `op` and its operands.
static void op(uint32_t opcode, int count, const uint32_t *operands) {
    put((uint32_t)(count + 1) << 16 | opcode);
    for (int i = 0; i < count; ++i) put(operands[i]);
}
#define OP(opcode, ...) do { const uint32_t operands_[] = {__VA_ARGS__}; op(opcode, (int)(sizeof operands_ / 4), operands_); } while (0)
static uint32_t id(void) { return next_id++; }

enum {
    op_capability = 17, op_memory_model = 14, op_entry_point = 15, op_execution_mode = 16, op_decorate = 71, op_member_decorate = 72,
    op_type_void = 19, op_type_bool = 20, op_type_int = 21, op_type_runtime_array = 29, op_type_struct = 30, op_type_pointer = 32,
    op_type_function = 33, op_constant = 43, op_function = 54, op_function_end = 56, op_variable = 59, op_load = 61, op_store = 62,
    op_access_chain = 65, op_iadd = 128, op_imul = 132, op_iequal = 170, op_shift_right_logical = 194, op_bitwise_xor = 198,
    op_bitwise_and = 199, op_not = 200, op_selection_merge = 247, op_label = 248, op_branch = 249, op_branch_conditional = 250,
    op_return = 253,
};
enum { storage_uniform = 2, storage_function = 7 };
static const uint32_t multiplier = 1664525, increment = 1013904223, seed = 12345;

static void write_module(int steps) {
    for (int i = 0; i < 5; ++i) put(0);  // the header, filled in at the end
    const uint32_t main_fn = id(), void_type = id(), fn_type = id(), uint_type = id(), bool_type = id(), array = id(), block = id(),
        block_ptr = id(), uint_ptr = id(), local_ptr = id(), a = id(), c = id(), c16 = id(), c1 = id(), c0 = id(), start = id(),
        out = id();
    OP(op_capability, 1);  // Shader
    OP(op_memory_model, 0, 1);  // Logical, GLSL450
    OP(op_entry_point, 5, main_fn, 0x6e69616d, 0);  // GLCompute, "main"
    OP(op_execution_mode, main_fn, 17, 1, 1, 1);  // LocalSize 1 1 1
    OP(op_decorate, array, 6, 4);  // ArrayStride 4
    OP(op_member_decorate, block, 0, 35, 0);  // Offset 0
    OP(op_decorate, block, 3);  // BufferBlock
    OP(op_decorate, out, 34, 0);  // DescriptorSet 0
    OP(op_decorate, out, 33, 0);  // Binding 0
    OP(op_type_void, void_type);
    OP(op_type_function, fn_type, void_type);
    OP(op_type_int, uint_type, 32, 0);
    OP(op_type_bool, bool_type);
    OP(op_type_runtime_array, array, uint_type);
    OP(op_type_struct, block, array);
    OP(op_type_pointer, block_ptr, storage_uniform, block);
    OP(op_type_pointer, uint_ptr, storage_uniform, uint_type);
    OP(op_type_pointer, local_ptr, storage_function, uint_type);
    OP(op_constant, uint_type, a, multiplier);
    OP(op_constant, uint_type, c, increment);
    OP(op_constant, uint_type, c16, 16);
    OP(op_constant, uint_type, c1, 1);
    OP(op_constant, uint_type, c0, 0);
    OP(op_constant, uint_type, start, seed);
    OP(op_variable, block_ptr, out, storage_uniform);
    OP(op_function, void_type, main_fn, 0, fn_type);
    OP(op_label, id());
    // The function's variables come first in its first block: acc, then v[0] to v[steps - 1].
    const uint32_t acc = id();
    OP(op_variable, local_ptr, acc, storage_function);
    const uint32_t first_value = next_id;
    for (int k = 0; k < steps; ++k) OP(op_variable, local_ptr, id(), storage_function);
    OP(op_store, acc, c0);
    uint32_t x = start, sum = c0;
    for (int k = 0; k < steps; ++k) {
        const uint32_t value = first_value + (uint32_t)k;
        const uint32_t product = id(), next = id(), shifted = id(), bit = id(), odd = id(), then_block = id(), else_block = id(),
            merge = id();
        OP(op_imul, uint_type, product, x, a);
        OP(op_iadd, uint_type, next, product, c);
        OP(op_shift_right_logical, uint_type, shifted, next, c16);
        OP(op_bitwise_and, uint_type, bit, shifted, c1);
        OP(op_iequal, bool_type, odd, bit, c1);
        OP(op_selection_merge, merge, 0);
        OP(op_branch_conditional, odd, then_block, else_block);
        OP(op_label, then_block);
        OP(op_store, value, next);
        const uint32_t old = id(), mixed = id();
        OP(op_load, uint_type, old, acc);
        OP(op_bitwise_xor, uint_type, mixed, old, next);
        OP(op_store, acc, mixed);
        OP(op_branch, merge);
        OP(op_label, else_block);
        const uint32_t inverted = id();
        OP(op_not, uint_type, inverted, next);
        OP(op_store, value, inverted);
        OP(op_branch, merge);
        OP(op_label, merge);
        const uint32_t loaded = id(), total = id();
        OP(op_load, uint_type, loaded, value);
        OP(op_iadd, uint_type, total, sum, loaded);
        x = next;
        sum = total;
    }
    const uint32_t first = id(), second = id(), final_acc = id();
    OP(op_access_chain, uint_ptr, first, out, c0, c0);
    OP(op_store, first, sum);
    OP(op_access_chain, uint_ptr, second, out, c0, c1);
    OP(op_load, uint_type, final_acc, acc);
    OP(op_store, second, final_acc);
    OP(op_return);
    OP(op_function_end);
    code[0] = 0x07230203;
    code[1] = 0x00010000;  // SPIR-V 1.0
    code[2] = 0;
    code[3] = next_id;
    code[4] = 0;
}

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

static int has_extension(const VkExtensionProperties *list, uint32_t count, const char *name) {
    for (uint32_t i = 0; i < count; ++i) if (!strcmp(list[i].extensionName, name)) return 1;
    return 0;
}

int main(int argc, char **argv) {
    const int steps = argc > 1 ? atoi(argv[1]) : 4500;
    if (steps < 1 || steps > 6000) { fprintf(stderr, "usage: %s [STEPS (1 to 6000) [MODULE.spv]]\n", argv[0]); return 2; }
    write_module(steps);
    if (argc > 2) {
        FILE *f = fopen(argv[2], "wb");
        if (!f || fwrite(code, 4, words, f) != words) { perror(argv[2]); return 1; }
        fclose(f);
    }
    uint32_t x = seed, sum = 0, acc = 0;
    for (int k = 0; k < steps; ++k) {
        x = x * multiplier + increment;
        const uint32_t value = (x >> 16) & 1 ? x : ~x;
        if ((x >> 16) & 1) acc ^= x;
        sum += value;
    }

    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *extensions = calloc(count ? count : 1, sizeof *extensions);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, extensions));
    const char *portability = "VK_KHR_portability_enumeration";
    const int portable = has_extension(extensions, count, portability);
    free(extensions);
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0};
    VkInstanceCreateInfo create = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .flags = portable ? VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR : 0, .pApplicationInfo = &app,
        .enabledExtensionCount = portable ? 1 : 0, .ppEnabledExtensionNames = &portability};
    VkInstance instance;
    CHECK(vkCreateInstance(&create, NULL, &instance));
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
    const int needs_subset = has_extension(device_extensions, device_count, subset);
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    VkQueue queue;
    vkGetDeviceQueue(dev, 0, 0, &queue);

    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 256, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
    VkBuffer buffer;
    CHECK(vkCreateBuffer(dev, &buffer_info, NULL, &buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, buffer, &req);
    VkDeviceMemory memory = bind(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(dev, buffer, memory, 0));
    uint32_t *mapped;
    CHECK(vkMapMemory(dev, memory, 0, VK_WHOLE_SIZE, 0, (void **)&mapped));
    mapped[0] = mapped[1] = 0xdeadbeef;

    VkDescriptorSetLayoutBinding binding = {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    VkDescriptorSetLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1,
        .pBindings = &binding};
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &layout_info, NULL, &set_layout));
    VkPipelineLayoutCreateInfo pipeline_layout_info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
        .pSetLayouts = &set_layout};
    VkPipelineLayout pipeline_layout;
    CHECK(vkCreatePipelineLayout(dev, &pipeline_layout_info, NULL, &pipeline_layout));
    VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1,
        .pPoolSizes = &size};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSetAllocateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &set_info, &set));
    VkDescriptorBufferInfo buffer_descriptor = {buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &buffer_descriptor};
    vkUpdateDescriptorSets(dev, 1, &write, 0, NULL);

    VkShaderModuleCreateInfo module_info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = words * 4, .pCode = code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(dev, &module_info, NULL, &module));
    VkComputePipelineCreateInfo pipeline_info = {.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = module,
            .pName = "main"}, .layout = pipeline_layout};
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));

    VkCommandPoolCreateInfo command_pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool command_pool;
    CHECK(vkCreateCommandPool(dev, &command_pool_info, NULL, &command_pool));
    VkCommandBufferAllocateInfo command_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer command;
    CHECK(vkAllocateCommandBuffers(dev, &command_info, &command));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(command, &begin));
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout, 0, 1, &set, 0, NULL);
    vkCmdDispatch(command, 1, 1, 1);
    VkMemoryBarrier to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &to_host, 0, NULL, 0, NULL);
    CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command};
    CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
    CHECK(vkQueueWaitIdle(queue));
    if (mapped[0] != sum || mapped[1] != acc) {
        fprintf(stderr, "sum 0x%08x and acc 0x%08x, wanted 0x%08x and 0x%08x\n", mapped[0], mapped[1], sum, acc);
        return 1;
    }
    printf("large_module: %d steps, %u IDs, %d blocks, %d variables, %zu words\n", steps, next_id, 3 * steps + 1, steps + 1, words);
    vkDestroyDevice(dev, NULL);
    vkDestroyInstance(instance, NULL);
    return 0;
}
