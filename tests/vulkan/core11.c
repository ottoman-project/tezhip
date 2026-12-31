// The Vulkan version a driver reports, and on a Vulkan 1.1 device what 1.1 gives without
// enabling any of the extensions it promoted, every result checked:
//  - the instance asks for Vulkan 1.1; the device's apiVersion is at least 1.1, or exactly
//    TEZHIP_EXPECT_VULKAN ("1.0" or "1.1") when set; a 1.0 device ends the test there;
//  - vkGetPhysicalDeviceFeatures2 and vkGetPhysicalDeviceProperties2 by their core names:
//    multiview (which 1.1 requires) and at least 6 views, subgroups of at least one
//    invocation with basic operations in compute, maintenance3's limits;
//  - a device with no extensions but VK_KHR_portability_subset (when offered), multiview
//    enabled through VkPhysicalDeviceMultiviewFeatures, answers 1.1's
//    core commands by their core names, and the names of extensions it did not enable with
//    null (vkTrimCommandPoolKHR, vkGetBufferMemoryRequirements2KHR,
//    vkCreateDescriptorUpdateTemplateKHR, vkCmdPushDescriptorSetKHR,
//    vkCmdPushDescriptorSetWithTemplateKHR, vkCreateRenderPass2KHR);
//  - vkGetDeviceQueue2 returns vkGetDeviceQueue's queue; vkGetBufferMemoryRequirements2 and
//    vkGetImageMemoryRequirements2 answer as the 1.0 queries, with dedicated requirements;
//    vkBindBufferMemory2 binds two buffers in one call; a dedicated allocation; a set layout's
//    support; a descriptor update template fills a set from padded data; a view with
//    VkImageViewUsageCreateInfo; a render pass of two views; vkTrimCommandPool;
//  - a command buffer records a viewport of negative height (VK_KHR_maintenance1's rule);
//  - Vulkan 1.2's and 1.3's aggregate structures (VkPhysicalDeviceVulkan11/12/13Features and
//    Properties) answer as the structures and extensions they gather, field for field: on devices of 1.2
//    or later, and on Tezhip's 1.1 devices without the layer (which takes the 1.2 structures
//    for invalid usage there; TEZHIP_INSTANCE_MINOR=3 lets a 1.3 driver check them too); an
//    instance asking for an apiVersion of an unknown minor
//    version is made (a Vulkan 1.1 instance refuses none);
//  - with an instance of 1.2 or later (TEZHIP_INSTANCE_MINOR) and a device of 1.2 or later, what 1.2
//    gives: the driver's identity (VkPhysicalDeviceDriverProperties as VkPhysicalDeviceVulkan12Properties;
//    on Tezhip, driverID 0x19121957, its placeholder, and the name "Tezhip"), the features 1.2 requires,
//    a device refused a feature it lacks through VkPhysicalDeviceVulkan12Features (samplerFilterMinmax,
//    where off), and a device of no extensions enabling timelines and host query resets through it:
//    1.2's core commands by their core names and the unenabled extensions' names null; a timeline
//    semaphore (VkSemaphoreTypeCreateInfo) read, signaled from the host and waited for; a query pool
//    reset from the host (not ready); a render pass from vkCreateRenderPass2 resolving depth to sample
//    zero; an image whose stencil aspect has a usage of its own; a sampler of weighted-average reduction;
//  - with an instance of 1.3 or later and a device of 1.3 or later, what 1.3 gives: the features and
//    limits 1.3 requires, a device refused a feature it lacks through VkPhysicalDeviceVulkan13Features
//    (textureCompressionASTC_HDR, where off), and a device of no extensions enabling synchronization2,
//    dynamic rendering, maintenance4, private data and pipeline cache control through it: 1.3's core
//    commands by their core names (vkGetPhysicalDeviceToolProperties too) and the unenabled extensions'
//    names null; private data kept on a fence; vkGetDeviceBufferMemoryRequirements answering as the
//    made buffer's requirements; a device-only event and an externally synchronized pipeline cache; and
//    one submission (vkQueueSubmit2) of rendering cleared by vkCmdBeginRendering, its image moved by
//    vkCmdPipelineBarrier2 and by vkCmdSetEvent2/vkCmdWaitEvents2, copied by vkCmdCopyImageToBuffer2
//    and in part again by vkCmdCopyBuffer2: every texel and the copied bytes checked.
//
// usage: vulkan_core11
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define VK_ENABLE_BETA_EXTENSIONS
#include <vulkan/vulkan.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)
#define EXPECT(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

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

static VkPhysicalDeviceMemoryProperties memory_properties;
static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags flags) {
    for (uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memory_properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
    fprintf(stderr, "no memory type\n");
    exit(1);
}

static int has_device_extension(VkPhysicalDevice adapter, const char *name) {
    uint32_t count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &count, NULL));
    VkExtensionProperties *list = calloc(count ? count : 1, sizeof *list);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &count, list));
    int found = has_extension(list, count, name);
    free(list);
    return found;
}

// Vulkan 1.2's aggregate structures against the structures and extensions they gather.
static void check_aggregates(VkPhysicalDevice adapter, PFN_vkGetPhysicalDeviceFeatures2 features2,
    PFN_vkGetPhysicalDeviceProperties2 properties2) {
    VkPhysicalDevice16BitStorageFeatures storage16 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES};
    VkPhysicalDeviceMultiviewFeatures multiview = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES, .pNext = &storage16};
    VkPhysicalDeviceVariablePointersFeatures pointers = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VARIABLE_POINTERS_FEATURES, .pNext = &multiview};
    VkPhysicalDeviceProtectedMemoryFeatures protection = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES, .pNext = &pointers};
    VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcr = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES,
        .pNext = &protection};
    VkPhysicalDeviceShaderDrawParametersFeatures draw = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES, .pNext = &ycbcr};
    VkPhysicalDeviceScalarBlockLayoutFeatures scalar = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES, .pNext = &draw};
    VkPhysicalDeviceImagelessFramebufferFeatures imageless = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGELESS_FRAMEBUFFER_FEATURES,
        .pNext = &scalar};
    VkPhysicalDeviceUniformBufferStandardLayoutFeatures standard = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_UNIFORM_BUFFER_STANDARD_LAYOUT_FEATURES, .pNext = &imageless};
    VkPhysicalDeviceShaderSubgroupExtendedTypesFeatures types = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_EXTENDED_TYPES_FEATURES, .pNext = &standard};
    VkPhysicalDeviceSeparateDepthStencilLayoutsFeatures separate = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES, .pNext = &types};
    VkPhysicalDeviceHostQueryResetFeatures reset = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES, .pNext = &separate};
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES, .pNext = &reset};
    VkPhysicalDevice8BitStorageFeatures storage8 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES, .pNext = &timeline};
    VkPhysicalDeviceShaderAtomicInt64Features atomics = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_INT64_FEATURES, .pNext = &storage8};
    VkPhysicalDeviceShaderFloat16Int8Features small = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES, .pNext = &atomics};
    VkPhysicalDeviceBufferDeviceAddressFeatures addresses = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES,
        .pNext = &small};
    VkPhysicalDeviceVulkanMemoryModelFeatures model = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES, .pNext = &addresses};
    VkPhysicalDeviceFeatures2 parts = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &model};
    features2(adapter, &parts);
    VkPhysicalDeviceVulkan12Features v12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan11Features v11 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, .pNext = &v12};
    VkPhysicalDeviceFeatures2 whole = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &v11};
    features2(adapter, &whole);
    EXPECT(v11.storageBuffer16BitAccess == storage16.storageBuffer16BitAccess &&
        v11.uniformAndStorageBuffer16BitAccess == storage16.uniformAndStorageBuffer16BitAccess &&
        v11.storagePushConstant16 == storage16.storagePushConstant16 && v11.storageInputOutput16 == storage16.storageInputOutput16);
    EXPECT(v11.multiview == multiview.multiview && v11.multiviewGeometryShader == multiview.multiviewGeometryShader &&
        v11.multiviewTessellationShader == multiview.multiviewTessellationShader);
    EXPECT(v11.variablePointersStorageBuffer == pointers.variablePointersStorageBuffer && v11.variablePointers == pointers.variablePointers);
    EXPECT(v11.protectedMemory == protection.protectedMemory && v11.samplerYcbcrConversion == ycbcr.samplerYcbcrConversion &&
        v11.shaderDrawParameters == draw.shaderDrawParameters);
    EXPECT(v12.samplerMirrorClampToEdge == (VkBool32)has_device_extension(adapter, "VK_KHR_sampler_mirror_clamp_to_edge"));
    EXPECT(v12.drawIndirectCount == (VkBool32)has_device_extension(adapter, "VK_KHR_draw_indirect_count"));
    EXPECT(v12.storageBuffer8BitAccess == storage8.storageBuffer8BitAccess &&
        v12.uniformAndStorageBuffer8BitAccess == storage8.uniformAndStorageBuffer8BitAccess &&
        v12.storagePushConstant8 == storage8.storagePushConstant8);
    EXPECT(v12.shaderBufferInt64Atomics == atomics.shaderBufferInt64Atomics && v12.shaderSharedInt64Atomics == atomics.shaderSharedInt64Atomics);
    EXPECT(v12.shaderFloat16 == small.shaderFloat16 && v12.shaderInt8 == small.shaderInt8);
    EXPECT(v12.samplerFilterMinmax == (VkBool32)has_device_extension(adapter, "VK_EXT_sampler_filter_minmax"));
    EXPECT(v12.scalarBlockLayout == scalar.scalarBlockLayout && v12.imagelessFramebuffer == imageless.imagelessFramebuffer &&
        v12.uniformBufferStandardLayout == standard.uniformBufferStandardLayout &&
        v12.shaderSubgroupExtendedTypes == types.shaderSubgroupExtendedTypes &&
        v12.separateDepthStencilLayouts == separate.separateDepthStencilLayouts && v12.hostQueryReset == reset.hostQueryReset &&
        v12.timelineSemaphore == timeline.timelineSemaphore);
    EXPECT(v12.bufferDeviceAddress == addresses.bufferDeviceAddress &&
        v12.bufferDeviceAddressCaptureReplay == addresses.bufferDeviceAddressCaptureReplay &&
        v12.bufferDeviceAddressMultiDevice == addresses.bufferDeviceAddressMultiDevice);
    EXPECT(v12.vulkanMemoryModel == model.vulkanMemoryModel && v12.vulkanMemoryModelDeviceScope == model.vulkanMemoryModelDeviceScope &&
        v12.vulkanMemoryModelAvailabilityVisibilityChains == model.vulkanMemoryModelAvailabilityVisibilityChains);
    const VkBool32 layered = (VkBool32)has_device_extension(adapter, "VK_EXT_shader_viewport_index_layer");
    EXPECT(v12.shaderOutputViewportIndex == layered && v12.shaderOutputLayer == layered);
    // Vulkan 1.2 requires these.
    EXPECT(v12.subgroupBroadcastDynamicId && v12.imagelessFramebuffer && v12.separateDepthStencilLayouts && v12.hostQueryReset &&
        v12.timelineSemaphore && v12.shaderSubgroupExtendedTypes);

    VkPhysicalDeviceIDProperties ids = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceSubgroupProperties groups = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES, .pNext = &ids};
    VkPhysicalDevicePointClippingProperties clipping = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_POINT_CLIPPING_PROPERTIES, .pNext = &groups};
    VkPhysicalDeviceMultiviewProperties views = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_PROPERTIES, .pNext = &clipping};
    VkPhysicalDeviceProtectedMemoryProperties protected_props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_PROPERTIES,
        .pNext = &views};
    VkPhysicalDeviceMaintenance3Properties maintenance3 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES,
        .pNext = &protected_props};
    VkPhysicalDeviceFloatControlsProperties controls = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FLOAT_CONTROLS_PROPERTIES,
        .pNext = &maintenance3};
    VkPhysicalDeviceDepthStencilResolveProperties resolves = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES,
        .pNext = &controls};
    VkPhysicalDeviceTimelineSemaphoreProperties timeline_props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_PROPERTIES,
        .pNext = &resolves};
    VkPhysicalDeviceProperties2 props_parts = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &timeline_props};
    properties2(adapter, &props_parts);
    VkPhysicalDeviceVulkan12Properties p12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES};
    VkPhysicalDeviceVulkan11Properties p11 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES, .pNext = &p12};
    VkPhysicalDeviceProperties2 props_whole = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &p11};
    properties2(adapter, &props_whole);
    EXPECT(!memcmp(p11.deviceUUID, ids.deviceUUID, VK_UUID_SIZE) && !memcmp(p11.driverUUID, ids.driverUUID, VK_UUID_SIZE) &&
        p11.deviceLUIDValid == ids.deviceLUIDValid && p11.deviceNodeMask == ids.deviceNodeMask &&
        (!ids.deviceLUIDValid || !memcmp(p11.deviceLUID, ids.deviceLUID, VK_LUID_SIZE)));
    EXPECT(p11.subgroupSize == groups.subgroupSize && p11.subgroupSupportedStages == groups.supportedStages &&
        p11.subgroupSupportedOperations == groups.supportedOperations &&
        p11.subgroupQuadOperationsInAllStages == groups.quadOperationsInAllStages);
    EXPECT(p11.pointClippingBehavior == clipping.pointClippingBehavior && p11.maxMultiviewViewCount == views.maxMultiviewViewCount &&
        p11.maxMultiviewInstanceIndex == views.maxMultiviewInstanceIndex && p11.protectedNoFault == protected_props.protectedNoFault &&
        p11.maxPerSetDescriptors == maintenance3.maxPerSetDescriptors &&
        p11.maxMemoryAllocationSize == maintenance3.maxMemoryAllocationSize);
    // Float controls: every field after the header in one block, as both structures order them.
    EXPECT(!memcmp(&p12.denormBehaviorIndependence, &controls.denormBehaviorIndependence,
        offsetof(VkPhysicalDeviceFloatControlsProperties, shaderRoundingModeRTZFloat64) + sizeof(VkBool32) -
        offsetof(VkPhysicalDeviceFloatControlsProperties, denormBehaviorIndependence)));
    EXPECT(p12.supportedDepthResolveModes == resolves.supportedDepthResolveModes &&
        p12.supportedStencilResolveModes == resolves.supportedStencilResolveModes &&
        p12.independentResolveNone == resolves.independentResolveNone && p12.independentResolve == resolves.independentResolve);
    EXPECT(p12.maxTimelineSemaphoreValueDifference == timeline_props.maxTimelineSemaphoreValueDifference);
    EXPECT(p12.framebufferIntegerColorSampleCounts & VK_SAMPLE_COUNT_1_BIT);

    // Vulkan 1.3's.
    VkPhysicalDeviceImageRobustnessFeatures image_robustness = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_ROBUSTNESS_FEATURES};
    VkPhysicalDeviceInlineUniformBlockFeatures inline_blocks = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INLINE_UNIFORM_BLOCK_FEATURES,
        .pNext = &image_robustness};
    VkPhysicalDevicePipelineCreationCacheControlFeatures cache_control = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES, .pNext = &inline_blocks};
    VkPhysicalDevicePrivateDataFeatures private_data = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIVATE_DATA_FEATURES, .pNext = &cache_control};
    VkPhysicalDeviceShaderDemoteToHelperInvocationFeatures demote = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DEMOTE_TO_HELPER_INVOCATION_FEATURES, .pNext = &private_data};
    VkPhysicalDeviceShaderTerminateInvocationFeatures terminate = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_TERMINATE_INVOCATION_FEATURES, .pNext = &demote};
    VkPhysicalDeviceSubgroupSizeControlFeatures size_control = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES,
        .pNext = &terminate};
    VkPhysicalDeviceSynchronization2Features sync2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES, .pNext = &size_control};
    VkPhysicalDeviceTextureCompressionASTCHDRFeatures astc_hdr = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TEXTURE_COMPRESSION_ASTC_HDR_FEATURES,
        .pNext = &sync2};
    VkPhysicalDeviceZeroInitializeWorkgroupMemoryFeatures zero_workgroup = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ZERO_INITIALIZE_WORKGROUP_MEMORY_FEATURES, .pNext = &astc_hdr};
    VkPhysicalDeviceDynamicRenderingFeatures rendering = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES,
        .pNext = &zero_workgroup};
    VkPhysicalDeviceShaderIntegerDotProductFeatures dot = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_FEATURES,
        .pNext = &rendering};
    VkPhysicalDeviceMaintenance4Features maintenance4 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_FEATURES, .pNext = &dot};
    // Each part poisoned past its header, as the CTS does, so a structure the driver leaves unanswered
    // fails the comparisons below rather than matching a zeroed aggregate field.
#define POISON(s) memset((char *)&(s) + sizeof(VkBaseOutStructure), 0x5a, sizeof(s) - sizeof(VkBaseOutStructure))
    POISON(image_robustness); POISON(inline_blocks); POISON(cache_control); POISON(private_data); POISON(demote); POISON(terminate);
    POISON(size_control); POISON(sync2); POISON(astc_hdr); POISON(zero_workgroup); POISON(rendering); POISON(dot); POISON(maintenance4);
    VkPhysicalDeviceFeatures2 parts13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &maintenance4};
    features2(adapter, &parts13);
    VkPhysicalDeviceVulkan13Features v13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceFeatures2 whole13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &v13};
    features2(adapter, &whole13);
    EXPECT(v13.robustImageAccess == image_robustness.robustImageAccess);
    EXPECT(v13.inlineUniformBlock == inline_blocks.inlineUniformBlock &&
        v13.descriptorBindingInlineUniformBlockUpdateAfterBind == inline_blocks.descriptorBindingInlineUniformBlockUpdateAfterBind);
    EXPECT(v13.pipelineCreationCacheControl == cache_control.pipelineCreationCacheControl && v13.privateData == private_data.privateData);
    EXPECT(v13.shaderDemoteToHelperInvocation == demote.shaderDemoteToHelperInvocation &&
        v13.shaderTerminateInvocation == terminate.shaderTerminateInvocation);
    EXPECT(v13.subgroupSizeControl == size_control.subgroupSizeControl && v13.computeFullSubgroups == size_control.computeFullSubgroups);
    EXPECT(v13.synchronization2 == sync2.synchronization2 && v13.textureCompressionASTC_HDR == astc_hdr.textureCompressionASTC_HDR);
    EXPECT(v13.shaderZeroInitializeWorkgroupMemory == zero_workgroup.shaderZeroInitializeWorkgroupMemory &&
        v13.dynamicRendering == rendering.dynamicRendering && v13.shaderIntegerDotProduct == dot.shaderIntegerDotProduct &&
        v13.maintenance4 == maintenance4.maintenance4);

    VkPhysicalDeviceSubgroupSizeControlProperties sizes = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES};
    VkPhysicalDeviceInlineUniformBlockProperties block_limits = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INLINE_UNIFORM_BLOCK_PROPERTIES,
        .pNext = &sizes};
    VkPhysicalDeviceShaderIntegerDotProductProperties dot_props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_PROPERTIES, .pNext = &block_limits};
    VkPhysicalDeviceMaintenance4Properties maintenance4_props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_PROPERTIES,
        .pNext = &dot_props};
    VkPhysicalDeviceTexelBufferAlignmentProperties texel_props = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TEXEL_BUFFER_ALIGNMENT_PROPERTIES,
        .pNext = &maintenance4_props};
    POISON(sizes); POISON(block_limits); POISON(dot_props); POISON(maintenance4_props); POISON(texel_props);
#undef POISON
    VkPhysicalDeviceProperties2 props13_parts = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &texel_props};
    properties2(adapter, &props13_parts);
    VkPhysicalDeviceVulkan13Properties p13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES};
    VkPhysicalDeviceProperties2 props13_whole = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &p13};
    properties2(adapter, &props13_whole);
    if (v13.subgroupSizeControl)
        EXPECT(p13.minSubgroupSize == sizes.minSubgroupSize && p13.maxSubgroupSize == sizes.maxSubgroupSize &&
            p13.maxComputeWorkgroupSubgroups == sizes.maxComputeWorkgroupSubgroups &&
            p13.requiredSubgroupSizeStages == sizes.requiredSubgroupSizeStages);
    if (v13.inlineUniformBlock)
        EXPECT(p13.maxInlineUniformBlockSize == block_limits.maxInlineUniformBlockSize &&
            p13.maxPerStageDescriptorInlineUniformBlocks == block_limits.maxPerStageDescriptorInlineUniformBlocks &&
            p13.maxPerStageDescriptorUpdateAfterBindInlineUniformBlocks == block_limits.maxPerStageDescriptorUpdateAfterBindInlineUniformBlocks &&
            p13.maxDescriptorSetInlineUniformBlocks == block_limits.maxDescriptorSetInlineUniformBlocks &&
            p13.maxDescriptorSetUpdateAfterBindInlineUniformBlocks == block_limits.maxDescriptorSetUpdateAfterBindInlineUniformBlocks &&
            p13.maxInlineUniformTotalSize >= p13.maxInlineUniformBlockSize);
    // The dot products' acceleration: every field after the header in one block, as both order them.
    if (v13.shaderIntegerDotProduct)
        EXPECT(!memcmp(&p13.integerDotProduct8BitUnsignedAccelerated, &dot_props.integerDotProduct8BitUnsignedAccelerated,
            sizeof dot_props - offsetof(VkPhysicalDeviceShaderIntegerDotProductProperties, integerDotProduct8BitUnsignedAccelerated)));
    if (v13.maintenance4) EXPECT(p13.maxBufferSize == maintenance4_props.maxBufferSize);
    // Texel buffer offsets: the extension's structure where it is offered or 1.3 gathers it, else within
    // the 1.0 limit.
    VkPhysicalDeviceProperties limits;
    vkGetPhysicalDeviceProperties(adapter, &limits);
    if (has_device_extension(adapter, "VK_EXT_texel_buffer_alignment") || limits.apiVersion >= VK_API_VERSION_1_3)
        EXPECT(p13.storageTexelBufferOffsetAlignmentBytes == texel_props.storageTexelBufferOffsetAlignmentBytes &&
            p13.storageTexelBufferOffsetSingleTexelAlignment == texel_props.storageTexelBufferOffsetSingleTexelAlignment &&
            p13.uniformTexelBufferOffsetAlignmentBytes == texel_props.uniformTexelBufferOffsetAlignmentBytes &&
            p13.uniformTexelBufferOffsetSingleTexelAlignment == texel_props.uniformTexelBufferOffsetSingleTexelAlignment);
    else
        EXPECT(p13.storageTexelBufferOffsetAlignmentBytes != 0 &&
            p13.storageTexelBufferOffsetAlignmentBytes <= limits.limits.minTexelBufferOffsetAlignment &&
            p13.uniformTexelBufferOffsetAlignmentBytes != 0 &&
            p13.uniformTexelBufferOffsetAlignmentBytes <= limits.limits.minTexelBufferOffsetAlignment);
}

int main(void) {
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[2];
    uint32_t enabled_count = 0;
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    if (validate) enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    // TEZHIP_INSTANCE_MINOR asks for a later 1.x (a driver of 1.2 or later then reports its own).
    const char *instance_minor = getenv("TEZHIP_INSTANCE_MINOR");
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip core11",
        .apiVersion = instance_minor ? VK_MAKE_API_VERSION(0, 1, (uint32_t)atoi(instance_minor), 0) : VK_API_VERSION_1_1};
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

    // The version: exactly the expected one when named, else at least 1.1.
    const uint32_t major = VK_API_VERSION_MAJOR(props.apiVersion), minor = VK_API_VERSION_MINOR(props.apiVersion);
    const char *expect = getenv("TEZHIP_EXPECT_VULKAN");
    if (expect) {
        char reported[16];
        snprintf(reported, sizeof reported, "%u.%u", major, minor);
        if (strcmp(reported, expect)) { fprintf(stderr, "reports Vulkan %s, expected %s\n", reported, expect); return 1; }
    } else EXPECT(major > 1 || minor >= 1);
    if (major == 1 && minor == 0) {
        printf("core11: %s reports Vulkan 1.0\n", props.deviceName);
        if (messenger) {
            PFN_vkDestroyDebugUtilsMessengerEXT drop =
                (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
            drop(instance, messenger, NULL);
        }
        vkDestroyInstance(instance, NULL);
        return atomic_load(&validation_errors) ? 1 : 0;
    }

    // Physical-device queries by their core names.
    PFN_vkGetPhysicalDeviceFeatures2 features2 =
        (PFN_vkGetPhysicalDeviceFeatures2)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2");
    PFN_vkGetPhysicalDeviceProperties2 properties2 =
        (PFN_vkGetPhysicalDeviceProperties2)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2");
    EXPECT(features2 && properties2);
    VkPhysicalDeviceMultiviewFeatures multiview = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES};
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &multiview};
    features2(adapter, &features);
    EXPECT(multiview.multiview);
    VkPhysicalDeviceMaintenance3Properties maintenance3 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
    VkPhysicalDeviceMultiviewProperties views = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_PROPERTIES, .pNext = &maintenance3};
    VkPhysicalDeviceSubgroupProperties subgroup = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES, .pNext = &views};
    VkPhysicalDeviceProperties2 properties = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &subgroup};
    properties2(adapter, &properties);
    EXPECT(properties.properties.apiVersion == props.apiVersion);
    EXPECT(views.maxMultiviewViewCount >= 6 && views.maxMultiviewInstanceIndex >= 134217727u);
    EXPECT(subgroup.subgroupSize >= 1 && (subgroup.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) &&
        (subgroup.supportedOperations & VK_SUBGROUP_FEATURE_BASIC_BIT));
    EXPECT(maintenance3.maxPerSetDescriptors >= 1024 && maintenance3.maxMemoryAllocationSize >= (1ull << 30));
    vkGetPhysicalDeviceMemoryProperties(adapter, &memory_properties);
    if (major > 1 || minor >= 2 || (!validate && strstr(props.deviceName, "Tezhip"))) check_aggregates(adapter, features2, properties2);
    if (!validate) {
        // An unknown minor version, as the CTS's invalid-version case asks.
        VkApplicationInfo future = app;
        future.apiVersion = VK_MAKE_API_VERSION(0, 1, 1023, 0);
        VkInstanceCreateInfo later = create;
        later.pApplicationInfo = &future;
        VkInstance other;
        CHECK(vkCreateInstance(&later, NULL, &other));
        vkDestroyInstance(other, NULL);
    }

    // A device with no extensions but the portability subset, which Vulkan asks for when offered.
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
    // Multiview enabled through its 1.1 structure, with no extension.
    VkPhysicalDeviceMultiviewFeatures enable_multiview = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES, .multiview = VK_TRUE};
    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &enable_multiview, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue_info, .enabledExtensionCount = needs_subset ? 1 : 0, .ppEnabledExtensionNames = &subset};
    VkDevice dev;
    CHECK(vkCreateDevice(adapter, &device_info, NULL, &dev));

    // Core names answered, the unenabled extensions' names not.
    static const char *const core[] = {"vkGetDeviceQueue2", "vkTrimCommandPool", "vkGetBufferMemoryRequirements2",
        "vkGetImageMemoryRequirements2", "vkGetImageSparseMemoryRequirements2", "vkBindBufferMemory2", "vkBindImageMemory2",
        "vkGetDescriptorSetLayoutSupport", "vkCreateDescriptorUpdateTemplate", "vkDestroyDescriptorUpdateTemplate",
        "vkUpdateDescriptorSetWithTemplate", "vkGetDeviceGroupPeerMemoryFeatures", "vkCmdSetDeviceMask", "vkCmdDispatchBase",
        "vkCreateSamplerYcbcrConversion", "vkDestroySamplerYcbcrConversion"};
    for (size_t k = 0; k < sizeof core / sizeof *core; ++k)
        if (!vkGetDeviceProcAddr(dev, core[k])) { fprintf(stderr, "no %s on a Vulkan 1.1 device\n", core[k]); return 1; }
    static const char *const unenabled[] = {"vkTrimCommandPoolKHR", "vkGetBufferMemoryRequirements2KHR",
        "vkCreateDescriptorUpdateTemplateKHR", "vkCmdPushDescriptorSetKHR", "vkCmdPushDescriptorSetWithTemplateKHR",
        "vkCreateRenderPass2KHR"};
    for (size_t k = 0; k < sizeof unenabled / sizeof *unenabled; ++k)
        if (vkGetDeviceProcAddr(dev, unenabled[k])) { fprintf(stderr, "%s answered without its extension\n", unenabled[k]); return 1; }
    PFN_vkGetDeviceQueue2 get_queue2 = (PFN_vkGetDeviceQueue2)vkGetDeviceProcAddr(dev, "vkGetDeviceQueue2");
    PFN_vkTrimCommandPool trim = (PFN_vkTrimCommandPool)vkGetDeviceProcAddr(dev, "vkTrimCommandPool");
    PFN_vkGetBufferMemoryRequirements2 buffer_requirements2 =
        (PFN_vkGetBufferMemoryRequirements2)vkGetDeviceProcAddr(dev, "vkGetBufferMemoryRequirements2");
    PFN_vkGetImageMemoryRequirements2 image_requirements2 =
        (PFN_vkGetImageMemoryRequirements2)vkGetDeviceProcAddr(dev, "vkGetImageMemoryRequirements2");
    PFN_vkBindBufferMemory2 bind_buffers2 = (PFN_vkBindBufferMemory2)vkGetDeviceProcAddr(dev, "vkBindBufferMemory2");
    PFN_vkGetDescriptorSetLayoutSupport layout_support =
        (PFN_vkGetDescriptorSetLayoutSupport)vkGetDeviceProcAddr(dev, "vkGetDescriptorSetLayoutSupport");
    PFN_vkCreateDescriptorUpdateTemplate create_template =
        (PFN_vkCreateDescriptorUpdateTemplate)vkGetDeviceProcAddr(dev, "vkCreateDescriptorUpdateTemplate");
    PFN_vkUpdateDescriptorSetWithTemplate update_template =
        (PFN_vkUpdateDescriptorSetWithTemplate)vkGetDeviceProcAddr(dev, "vkUpdateDescriptorSetWithTemplate");
    PFN_vkDestroyDescriptorUpdateTemplate destroy_template =
        (PFN_vkDestroyDescriptorUpdateTemplate)vkGetDeviceProcAddr(dev, "vkDestroyDescriptorUpdateTemplate");

    VkQueue queue, queue2 = VK_NULL_HANDLE;
    vkGetDeviceQueue(dev, 0, 0, &queue);
    VkDeviceQueueInfo2 queue_info2 = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_INFO_2, .queueFamilyIndex = 0, .queueIndex = 0};
    get_queue2(dev, &queue_info2, &queue2);
    EXPECT(queue2 == queue);

    // Requirements2 against 1.0, two buffers bound in one call, a dedicated buffer.
    VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 256,
        .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkBuffer buffers[3];
    for (int k = 0; k < 3; ++k) CHECK(vkCreateBuffer(dev, &buffer_info, NULL, &buffers[k]));
    VkMemoryRequirements plain;
    vkGetBufferMemoryRequirements(dev, buffers[0], &plain);
    VkMemoryDedicatedRequirements dedicated = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 requirements = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, .pNext = &dedicated};
    VkBufferMemoryRequirementsInfo2 buffer_query = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2, .buffer = buffers[0]};
    buffer_requirements2(dev, &buffer_query, &requirements);
    EXPECT(requirements.memoryRequirements.size == plain.size && requirements.memoryRequirements.alignment == plain.alignment &&
        requirements.memoryRequirements.memoryTypeBits == plain.memoryTypeBits);
    const VkDeviceSize stride = (plain.size + plain.alignment - 1) / plain.alignment * plain.alignment;
    VkMemoryAllocateInfo allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = 2 * stride,
        .memoryTypeIndex = memory_type(plain.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)};
    VkDeviceMemory shared, own;
    CHECK(vkAllocateMemory(dev, &allocate, NULL, &shared));
    VkBindBufferMemoryInfo binds[2] = {
        {.sType = VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, .buffer = buffers[0], .memory = shared, .memoryOffset = 0},
        {.sType = VK_STRUCTURE_TYPE_BIND_BUFFER_MEMORY_INFO, .buffer = buffers[1], .memory = shared, .memoryOffset = stride}};
    CHECK(bind_buffers2(dev, 2, binds));
    VkMemoryDedicatedAllocateInfo dedicated_info = {.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .buffer = buffers[2]};
    VkMemoryAllocateInfo allocate_own = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &dedicated_info,
        .allocationSize = plain.size, .memoryTypeIndex = allocate.memoryTypeIndex};
    CHECK(vkAllocateMemory(dev, &allocate_own, NULL, &own));
    CHECK(vkBindBufferMemory(dev, buffers[2], own, 0));

    // An image's requirements2, a view of part of its usage, and a render pass of two views.
    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {16, 16, 1}, .mipLevels = 1, .arrayLayers = 2,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VkImage image;
    CHECK(vkCreateImage(dev, &image_info, NULL, &image));
    VkMemoryRequirements image_plain;
    vkGetImageMemoryRequirements(dev, image, &image_plain);
    VkImageMemoryRequirementsInfo2 image_query = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, .image = image};
    image_requirements2(dev, &image_query, &requirements);
    EXPECT(requirements.memoryRequirements.size == image_plain.size &&
        requirements.memoryRequirements.memoryTypeBits == image_plain.memoryTypeBits);
    VkMemoryAllocateInfo image_allocate = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = image_plain.size,
        .memoryTypeIndex = memory_type(image_plain.memoryTypeBits, 0)};
    VkDeviceMemory image_memory;
    CHECK(vkAllocateMemory(dev, &image_allocate, NULL, &image_memory));
    CHECK(vkBindImageMemory(dev, image, image_memory, 0));
    VkImageViewUsageCreateInfo view_usage = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, .usage = VK_IMAGE_USAGE_SAMPLED_BIT};
    VkImageViewCreateInfo view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .pNext = &view_usage, .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY, .format = VK_FORMAT_R8G8B8A8_UNORM,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2}};
    VkImageView view;
    CHECK(vkCreateImageView(dev, &view_info, NULL, &view));
    VkAttachmentDescription attachment = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkAttachmentReference color = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &color};
    const uint32_t mask = 3;
    VkRenderPassMultiviewCreateInfo pass_views = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO,
        .subpassCount = 1, .pViewMasks = &mask};
    VkRenderPassCreateInfo pass_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .pNext = &pass_views,
        .attachmentCount = 1, .pAttachments = &attachment, .subpassCount = 1, .pSubpasses = &subpass};
    VkRenderPass pass;
    CHECK(vkCreateRenderPass(dev, &pass_info, NULL, &pass));

    // A layout's support, then a set filled by a template from padded data.
    VkDescriptorSetLayoutBinding bindings[2] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_ALL},
        {.binding = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_ALL}};
    VkDescriptorSetLayoutCreateInfo layout_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2, .pBindings = bindings};
    VkDescriptorSetLayoutSupport support = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT};
    layout_support(dev, &layout_info, &support);
    EXPECT(support.supported);
    VkDescriptorSetLayout layout;
    CHECK(vkCreateDescriptorSetLayout(dev, &layout_info, NULL, &layout));
    VkDescriptorPoolSize pool_size = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2};
    VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
        .poolSizeCount = 1, .pPoolSizes = &pool_size};
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(dev, &pool_info, NULL, &pool));
    VkDescriptorSetAllocateInfo set_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = pool,
        .descriptorSetCount = 1, .pSetLayouts = &layout};
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(dev, &set_info, &set));
    struct { VkDescriptorBufferInfo info; uint64_t padding; } data[2] = {
        {{buffers[0], 0, 256}, 0}, {{buffers[1], 0, VK_WHOLE_SIZE}, 0}};
    VkDescriptorUpdateTemplateEntry entry = {.dstBinding = 0, .dstArrayElement = 0, .descriptorCount = 2,
        .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .offset = 0, .stride = sizeof data[0]};
    VkDescriptorUpdateTemplateCreateInfo template_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO,
        .descriptorUpdateEntryCount = 1, .pDescriptorUpdateEntries = &entry,
        .templateType = VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET, .descriptorSetLayout = layout};
    VkDescriptorUpdateTemplate update;
    CHECK(create_template(dev, &template_info, NULL, &update));
    update_template(dev, set, update, data);

    // A command buffer records a viewport of negative height, then the pool is trimmed.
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
    VkViewport flipped = {0, 16, 16, -16, 0, 1};
    vkCmdSetViewport(command, 0, 1, &flipped);
    CHECK(vkEndCommandBuffer(command));
    vkFreeCommandBuffers(dev, command_pool, 1, &command);
    trim(dev, command_pool, 0);

    vkDestroyCommandPool(dev, command_pool, NULL);
    destroy_template(dev, update, NULL);
    vkDestroyDescriptorPool(dev, pool, NULL);
    vkDestroyDescriptorSetLayout(dev, layout, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyImageView(dev, view, NULL);
    vkDestroyImage(dev, image, NULL);
    vkFreeMemory(dev, image_memory, NULL);
    for (int k = 0; k < 3; ++k) vkDestroyBuffer(dev, buffers[k], NULL);
    vkFreeMemory(dev, shared, NULL);
    vkFreeMemory(dev, own, NULL);
    vkDestroyDevice(dev, NULL);

    // Private data (VK_EXT_private_data): a device asking for a slot at creation, values per
    // object in two slots, 0 where none was set, and overwritten.
    if (!has_device_extension(adapter, VK_EXT_PRIVATE_DATA_EXTENSION_NAME)) {
        fprintf(stderr, "no VK_EXT_private_data\n");
        return 1;
    }
    VkPhysicalDevicePrivateDataFeaturesEXT private_offered = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIVATE_DATA_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 private_query = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &private_offered};
    PFN_vkGetPhysicalDeviceFeatures2 private_features =
        (PFN_vkGetPhysicalDeviceFeatures2)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2");
    if (!private_features) return 1;
    private_features(adapter, &private_query);
    if (!private_offered.privateData) { fprintf(stderr, "privateData not offered\n"); return 1; }
    VkDevicePrivateDataCreateInfoEXT reserved = {.sType = VK_STRUCTURE_TYPE_DEVICE_PRIVATE_DATA_CREATE_INFO_EXT,
        .privateDataSlotRequestCount = 1};
    VkPhysicalDevicePrivateDataFeaturesEXT private_enable = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIVATE_DATA_FEATURES_EXT,
        .pNext = &reserved, .privateData = VK_TRUE};
    const char *private_names[2] = {VK_EXT_PRIVATE_DATA_EXTENSION_NAME, subset};
    VkDeviceCreateInfo private_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &private_enable,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info, .enabledExtensionCount = needs_subset ? 2 : 1,
        .ppEnabledExtensionNames = private_names};
    VkDevice keeper;
    CHECK(vkCreateDevice(adapter, &private_info, NULL, &keeper));
    PFN_vkCreatePrivateDataSlotEXT make_slot = (PFN_vkCreatePrivateDataSlotEXT)vkGetDeviceProcAddr(keeper, "vkCreatePrivateDataSlotEXT");
    PFN_vkDestroyPrivateDataSlotEXT drop_slot = (PFN_vkDestroyPrivateDataSlotEXT)vkGetDeviceProcAddr(keeper, "vkDestroyPrivateDataSlotEXT");
    PFN_vkSetPrivateDataEXT set_data = (PFN_vkSetPrivateDataEXT)vkGetDeviceProcAddr(keeper, "vkSetPrivateDataEXT");
    PFN_vkGetPrivateDataEXT get_data = (PFN_vkGetPrivateDataEXT)vkGetDeviceProcAddr(keeper, "vkGetPrivateDataEXT");
    if (!make_slot || !drop_slot || !set_data || !get_data) { fprintf(stderr, "private data commands missing\n"); return 1; }
    VkQueue keeper_queue;
    vkGetDeviceQueue(keeper, 0, 0, &keeper_queue);
    VkBufferCreateInfo kept_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 256, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
    VkBuffer kept;
    CHECK(vkCreateBuffer(keeper, &kept_info, NULL, &kept));
    VkPrivateDataSlotCreateInfoEXT slot_info = {.sType = VK_STRUCTURE_TYPE_PRIVATE_DATA_SLOT_CREATE_INFO_EXT};
    VkPrivateDataSlotEXT slots[2];
    CHECK(make_slot(keeper, &slot_info, NULL, &slots[0]));
    CHECK(make_slot(keeper, &slot_info, NULL, &slots[1]));
    CHECK(set_data(keeper, VK_OBJECT_TYPE_DEVICE, (uint64_t)(uintptr_t)keeper, slots[0], 0x1122334455667788ull));
    CHECK(set_data(keeper, VK_OBJECT_TYPE_QUEUE, (uint64_t)(uintptr_t)keeper_queue, slots[0], 7));
    CHECK(set_data(keeper, VK_OBJECT_TYPE_BUFFER, (uint64_t)kept, slots[1], 42));
    CHECK(set_data(keeper, VK_OBJECT_TYPE_BUFFER, (uint64_t)kept, slots[1], 43));
    struct { VkObjectType type; uint64_t object; int slot; uint64_t want; } reads[5] = {
        {VK_OBJECT_TYPE_DEVICE, (uint64_t)(uintptr_t)keeper, 0, 0x1122334455667788ull},
        {VK_OBJECT_TYPE_QUEUE, (uint64_t)(uintptr_t)keeper_queue, 0, 7},
        {VK_OBJECT_TYPE_BUFFER, (uint64_t)kept, 1, 43},
        {VK_OBJECT_TYPE_BUFFER, (uint64_t)kept, 0, 0},
        {VK_OBJECT_TYPE_DEVICE, (uint64_t)(uintptr_t)keeper, 1, 0}};
    for (int k = 0; k < 5; ++k) {
        uint64_t got = 99;
        get_data(keeper, reads[k].type, reads[k].object, slots[reads[k].slot], &got);
        if (got != reads[k].want) {
            fprintf(stderr, "private data read %d: %llu, expected %llu\n", k, (unsigned long long)got, (unsigned long long)reads[k].want);
            return 1;
        }
    }
    drop_slot(keeper, slots[0], NULL);
    drop_slot(keeper, slots[1], NULL);
    vkDestroyBuffer(keeper, kept, NULL);
    vkDestroyDevice(keeper, NULL);

    // Vulkan 1.2, with an instance and a device of it.
    if ((major > 1 || minor >= 2) && instance_minor && atoi(instance_minor) >= 2) {
        VkPhysicalDeviceDriverProperties driver = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceVulkan12Properties p12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES, .pNext = &driver};
        VkPhysicalDeviceProperties2 p2 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &p12};
        properties2(adapter, &p2);
        EXPECT(driver.driverID != 0 && driver.driverID == p12.driverID && !strcmp(driver.driverName, p12.driverName) &&
            !strcmp(driver.driverInfo, p12.driverInfo));
        if (strstr(props.deviceName, "Tezhip")) EXPECT(driver.driverID == 0x19121957u && !strcmp(driver.driverName, "Tezhip"));
        EXPECT(p12.supportedDepthResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT);
        VkPhysicalDeviceVulkan12Features f12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 q12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f12};
        features2(adapter, &q12);
        EXPECT(f12.uniformBufferStandardLayout && f12.imagelessFramebuffer && f12.separateDepthStencilLayouts && f12.hostQueryReset &&
            f12.timelineSemaphore && f12.shaderSubgroupExtendedTypes && f12.subgroupBroadcastDynamicId);
        VkDeviceCreateInfo info12 = device_info;
        VkDevice dev12;
        if (!f12.samplerFilterMinmax && !validate) {
            VkPhysicalDeviceVulkan12Features too_much = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
                .samplerFilterMinmax = VK_TRUE};
            info12.pNext = &too_much;
            EXPECT(vkCreateDevice(adapter, &info12, NULL, &dev12) == VK_ERROR_FEATURE_NOT_PRESENT);
        }
        VkPhysicalDeviceVulkan12Features enable12 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
            .timelineSemaphore = VK_TRUE, .hostQueryReset = VK_TRUE};
        info12.pNext = &enable12;
        CHECK(vkCreateDevice(adapter, &info12, NULL, &dev12));
        static const char *const core12[] = {"vkCmdDrawIndirectCount", "vkCmdDrawIndexedIndirectCount", "vkCreateRenderPass2",
            "vkCmdBeginRenderPass2", "vkCmdNextSubpass2", "vkCmdEndRenderPass2", "vkResetQueryPool", "vkGetSemaphoreCounterValue",
            "vkWaitSemaphores", "vkSignalSemaphore", "vkGetBufferDeviceAddress", "vkGetBufferOpaqueCaptureAddress",
            "vkGetDeviceMemoryOpaqueCaptureAddress"};
        for (size_t k = 0; k < sizeof core12 / sizeof *core12; ++k)
            if (!vkGetDeviceProcAddr(dev12, core12[k])) { fprintf(stderr, "no %s on a Vulkan 1.2 device\n", core12[k]); return 1; }
        static const char *const unenabled12[] = {"vkCmdDrawIndirectCountKHR", "vkCreateRenderPass2KHR", "vkResetQueryPoolEXT",
            "vkWaitSemaphoresKHR", "vkGetBufferDeviceAddressKHR"};
        for (size_t k = 0; k < sizeof unenabled12 / sizeof *unenabled12; ++k)
            if (vkGetDeviceProcAddr(dev12, unenabled12[k])) { fprintf(stderr, "%s answered without its extension\n", unenabled12[k]); return 1; }
        // A timeline: 2 as made, 5 once the host signals it, and 5 reached.
        PFN_vkGetSemaphoreCounterValue counter = (PFN_vkGetSemaphoreCounterValue)vkGetDeviceProcAddr(dev12, "vkGetSemaphoreCounterValue");
        PFN_vkSignalSemaphore signal = (PFN_vkSignalSemaphore)vkGetDeviceProcAddr(dev12, "vkSignalSemaphore");
        PFN_vkWaitSemaphores wait = (PFN_vkWaitSemaphores)vkGetDeviceProcAddr(dev12, "vkWaitSemaphores");
        VkSemaphoreTypeCreateInfo timeline_type = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
            .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE, .initialValue = 2};
        VkSemaphoreCreateInfo semaphore_info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &timeline_type};
        VkSemaphore timeline;
        CHECK(vkCreateSemaphore(dev12, &semaphore_info, NULL, &timeline));
        uint64_t value = 0;
        CHECK(counter(dev12, timeline, &value));
        EXPECT(value == 2);
        VkSemaphoreSignalInfo signal_info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, .semaphore = timeline, .value = 5};
        CHECK(signal(dev12, &signal_info));
        CHECK(counter(dev12, timeline, &value));
        EXPECT(value == 5);
        const uint64_t reached = 5;
        VkSemaphoreWaitInfo wait_info = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, .semaphoreCount = 1, .pSemaphores = &timeline,
            .pValues = &reached};
        CHECK(wait(dev12, &wait_info, 0));
        vkDestroySemaphore(dev12, timeline, NULL);
        // A query pool reset from the host: its queries not ready.
        PFN_vkResetQueryPool reset_pool = (PFN_vkResetQueryPool)vkGetDeviceProcAddr(dev12, "vkResetQueryPool");
        VkQueryPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_OCCLUSION,
            .queryCount = 4};
        VkQueryPool pool;
        CHECK(vkCreateQueryPool(dev12, &pool_info, NULL, &pool));
        reset_pool(dev12, pool, 0, 4);
        uint32_t results[4];
        EXPECT(vkGetQueryPoolResults(dev12, pool, 0, 4, sizeof results, results, sizeof results[0], 0) == VK_NOT_READY);
        vkDestroyQueryPool(dev12, pool, NULL);
        // vkCreateRenderPass2: a 4-sample depth attachment resolved to sample zero of a single-sample one.
        PFN_vkCreateRenderPass2 create_pass2 = (PFN_vkCreateRenderPass2)vkGetDeviceProcAddr(dev12, "vkCreateRenderPass2");
        const VkAttachmentDescription2 depths[2] = {
            {.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, .format = VK_FORMAT_D32_SFLOAT, .samples = VK_SAMPLE_COUNT_4_BIT,
             .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
             .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
             .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL},
            {.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, .format = VK_FORMAT_D32_SFLOAT, .samples = VK_SAMPLE_COUNT_1_BIT,
             .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
             .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
             .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
        const VkAttachmentReference2 depth_reference = {.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, .attachment = 0,
            .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT};
        const VkAttachmentReference2 resolve_reference = {.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, .attachment = 1,
            .layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, .aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT};
        const VkSubpassDescriptionDepthStencilResolve depth_resolve = {.sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE,
            .depthResolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, .stencilResolveMode = VK_RESOLVE_MODE_NONE,
            .pDepthStencilResolveAttachment = &resolve_reference};
        const VkSubpassDescription2 resolving = {.sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2, .pNext = &depth_resolve,
            .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .pDepthStencilAttachment = &depth_reference};
        const VkRenderPassCreateInfo2 pass2_info = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2, .attachmentCount = 2,
            .pAttachments = depths, .subpassCount = 1, .pSubpasses = &resolving};
        VkRenderPass pass2;
        CHECK(create_pass2(dev12, &pass2_info, NULL, &pass2));
        vkDestroyRenderPass(dev12, pass2, NULL);
        // An image whose stencil aspect is an attachment alone while the image is sampled too, and a
        // sampler of weighted-average reduction (the filtering every sampler does).
        const VkImageStencilUsageCreateInfo stencil_usage = {.sType = VK_STRUCTURE_TYPE_IMAGE_STENCIL_USAGE_CREATE_INFO,
            .stencilUsage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT};
        const VkImageCreateInfo stencil_image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = &stencil_usage,
            .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_D32_SFLOAT_S8_UINT, .extent = {16, 16, 1}, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT};
        VkImage stencil_image;
        CHECK(vkCreateImage(dev12, &stencil_image_info, NULL, &stencil_image));
        vkDestroyImage(dev12, stencil_image, NULL);
        const VkSamplerReductionModeCreateInfo reduction = {.sType = VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO,
            .reductionMode = VK_SAMPLER_REDUCTION_MODE_WEIGHTED_AVERAGE};
        const VkSamplerCreateInfo sampler_info = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .pNext = &reduction,
            .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR, .maxLod = 1.0f};
        VkSampler sampler;
        CHECK(vkCreateSampler(dev12, &sampler_info, NULL, &sampler));
        vkDestroySampler(dev12, sampler, NULL);
        vkDestroyDevice(dev12, NULL);
        printf("core12: %s, driver %s (0x%x): 1.2's features, core commands, timelines, host query resets, render pass 2, "
            "stencil usage, reduction modes\n", props.deviceName, driver.driverName, driver.driverID);
    }
    // Vulkan 1.3, with an instance and a device of it.
    if ((major > 1 || minor >= 3) && instance_minor && atoi(instance_minor) >= 3) {
        VkPhysicalDeviceVulkan13Properties p13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES};
        VkPhysicalDeviceProperties2 p2_13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &p13};
        properties2(adapter, &p2_13);
        VkPhysicalDeviceVulkan12Features f12_13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceVulkan13Features f13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .pNext = &f12_13};
        VkPhysicalDeviceFeatures2 q13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f13};
        features2(adapter, &q13);
        // The features and limits Vulkan 1.3 requires.
        EXPECT(f13.robustImageAccess && f13.inlineUniformBlock && f13.pipelineCreationCacheControl && f13.privateData &&
            f13.shaderDemoteToHelperInvocation && f13.shaderTerminateInvocation && f13.subgroupSizeControl && f13.computeFullSubgroups &&
            f13.synchronization2 && f13.shaderZeroInitializeWorkgroupMemory && f13.dynamicRendering && f13.shaderIntegerDotProduct &&
            f13.maintenance4);
        EXPECT(f12_13.vulkanMemoryModel && f12_13.vulkanMemoryModelDeviceScope && f12_13.bufferDeviceAddress);
        if (f12_13.descriptorIndexing) EXPECT(f13.descriptorBindingInlineUniformBlockUpdateAfterBind);
        EXPECT(p13.minSubgroupSize >= 1 && p13.minSubgroupSize <= p13.maxSubgroupSize && p13.maxComputeWorkgroupSubgroups >= 1);
        EXPECT(p13.maxInlineUniformBlockSize >= 256 && p13.maxPerStageDescriptorInlineUniformBlocks >= 4 &&
            p13.maxDescriptorSetInlineUniformBlocks >= 4 && p13.maxInlineUniformTotalSize >= 256);
        EXPECT(p13.maxBufferSize >= (VkDeviceSize)1 << 30);
        VkDeviceCreateInfo info13 = device_info;
        VkDevice dev13;
        if (!f13.textureCompressionASTC_HDR && !validate) {
            VkPhysicalDeviceVulkan13Features too_much13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                .textureCompressionASTC_HDR = VK_TRUE};
            info13.pNext = &too_much13;
            EXPECT(vkCreateDevice(adapter, &info13, NULL, &dev13) == VK_ERROR_FEATURE_NOT_PRESENT);
        }
        // With VK_KHR_portability_subset, its `events` too.
        VkPhysicalDevicePortabilitySubsetFeaturesKHR subset_events = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR, .events = VK_TRUE};
        VkPhysicalDeviceVulkan13Features enable13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
            .pNext = needs_subset ? &subset_events : NULL, .synchronization2 = VK_TRUE, .dynamicRendering = VK_TRUE,
            .maintenance4 = VK_TRUE, .privateData = VK_TRUE, .pipelineCreationCacheControl = VK_TRUE};
        info13.pNext = &enable13;
        CHECK(vkCreateDevice(adapter, &info13, NULL, &dev13));
        static const char *const core13[] = {"vkCmdPipelineBarrier2", "vkCmdSetEvent2", "vkCmdResetEvent2", "vkCmdWaitEvents2",
            "vkCmdWriteTimestamp2", "vkQueueSubmit2", "vkCmdCopyBuffer2", "vkCmdCopyImage2", "vkCmdCopyBufferToImage2",
            "vkCmdCopyImageToBuffer2", "vkCmdBlitImage2", "vkCmdResolveImage2", "vkCmdBeginRendering", "vkCmdEndRendering",
            "vkCmdSetCullMode", "vkCmdSetFrontFace", "vkCmdSetPrimitiveTopology", "vkCmdSetViewportWithCount",
            "vkCmdSetScissorWithCount", "vkCmdBindVertexBuffers2", "vkCmdSetDepthTestEnable", "vkCmdSetDepthWriteEnable",
            "vkCmdSetDepthCompareOp", "vkCmdSetDepthBoundsTestEnable", "vkCmdSetStencilTestEnable", "vkCmdSetStencilOp",
            "vkCmdSetRasterizerDiscardEnable", "vkCmdSetDepthBiasEnable", "vkCmdSetPrimitiveRestartEnable",
            "vkCreatePrivateDataSlot", "vkDestroyPrivateDataSlot", "vkSetPrivateData", "vkGetPrivateData",
            "vkGetDeviceBufferMemoryRequirements", "vkGetDeviceImageMemoryRequirements", "vkGetDeviceImageSparseMemoryRequirements"};
        for (size_t k = 0; k < sizeof core13 / sizeof *core13; ++k)
            if (!vkGetDeviceProcAddr(dev13, core13[k])) { fprintf(stderr, "no %s on a Vulkan 1.3 device\n", core13[k]); return 1; }
        static const char *const unenabled13[] = {"vkCmdPipelineBarrier2KHR", "vkQueueSubmit2KHR", "vkCmdCopyBuffer2KHR",
            "vkCmdBeginRenderingKHR", "vkCmdSetCullModeEXT", "vkCmdSetDepthBiasEnableEXT", "vkCmdSetLogicOpEXT",
            "vkCreatePrivateDataSlotEXT", "vkGetDeviceBufferMemoryRequirementsKHR"};
        for (size_t k = 0; k < sizeof unenabled13 / sizeof *unenabled13; ++k)
            if (vkGetDeviceProcAddr(dev13, unenabled13[k])) { fprintf(stderr, "%s answered without its extension\n", unenabled13[k]); return 1; }
        PFN_vkGetPhysicalDeviceToolProperties tools =
            (PFN_vkGetPhysicalDeviceToolProperties)vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceToolProperties");
        EXPECT(tools != NULL);
        uint32_t tool_count = 0;
        CHECK(tools(adapter, &tool_count, NULL));
#define DEVICE13(type, name) PFN_##name name##_ = (PFN_##name)vkGetDeviceProcAddr(dev13, #name)
        DEVICE13(vkCmdPipelineBarrier2, vkCmdPipelineBarrier2);
        DEVICE13(vkCmdSetEvent2, vkCmdSetEvent2);
        DEVICE13(vkCmdWaitEvents2, vkCmdWaitEvents2);
        DEVICE13(vkQueueSubmit2, vkQueueSubmit2);
        DEVICE13(vkCmdCopyBuffer2, vkCmdCopyBuffer2);
        DEVICE13(vkCmdCopyImageToBuffer2, vkCmdCopyImageToBuffer2);
        DEVICE13(vkCmdBeginRendering, vkCmdBeginRendering);
        DEVICE13(vkCmdEndRendering, vkCmdEndRendering);
        DEVICE13(vkCreatePrivateDataSlot, vkCreatePrivateDataSlot);
        DEVICE13(vkDestroyPrivateDataSlot, vkDestroyPrivateDataSlot);
        DEVICE13(vkSetPrivateData, vkSetPrivateData);
        DEVICE13(vkGetPrivateData, vkGetPrivateData);
        DEVICE13(vkGetDeviceBufferMemoryRequirements, vkGetDeviceBufferMemoryRequirements);
#undef DEVICE13
        VkQueue queue13;
        vkGetDeviceQueue(dev13, 0, 0, &queue13);
        const VkFenceCreateInfo fence_info13 = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence fence13;
        CHECK(vkCreateFence(dev13, &fence_info13, NULL, &fence13));
        // Private data kept on the fence.
        const VkPrivateDataSlotCreateInfo slot_info = {.sType = VK_STRUCTURE_TYPE_PRIVATE_DATA_SLOT_CREATE_INFO};
        VkPrivateDataSlot slot;
        CHECK(vkCreatePrivateDataSlot_(dev13, &slot_info, NULL, &slot));
        CHECK(vkSetPrivateData_(dev13, VK_OBJECT_TYPE_FENCE, (uint64_t)fence13, slot, 0x19121957u));
        uint64_t kept13 = 0;
        vkGetPrivateData_(dev13, VK_OBJECT_TYPE_FENCE, (uint64_t)fence13, slot, &kept13);
        EXPECT(kept13 == 0x19121957u);
        vkDestroyPrivateDataSlot_(dev13, slot, NULL);
        // A device-only event and an externally synchronized pipeline cache.
        const VkEventCreateInfo event_info13 = {.sType = VK_STRUCTURE_TYPE_EVENT_CREATE_INFO, .flags = VK_EVENT_CREATE_DEVICE_ONLY_BIT};
        VkEvent event13;
        CHECK(vkCreateEvent(dev13, &event_info13, NULL, &event13));
        const VkPipelineCacheCreateInfo cache_info13 = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
            .flags = VK_PIPELINE_CACHE_CREATE_EXTERNALLY_SYNCHRONIZED_BIT};
        VkPipelineCache cache13;
        CHECK(vkCreatePipelineCache(dev13, &cache_info13, NULL, &cache13));
        vkDestroyPipelineCache(dev13, cache13, NULL);
        // A readback buffer whose requirements maintenance4 gives before it is made: 16x16 texels and 64
        // bytes copied after them.
        enum { side13 = 16, texels13 = side13 * side13 * 4, copied13 = 64 };
        const VkBufferCreateInfo readback_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = texels13 + copied13,
            .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
        const VkDeviceBufferMemoryRequirements ask13 = {.sType = VK_STRUCTURE_TYPE_DEVICE_BUFFER_MEMORY_REQUIREMENTS,
            .pCreateInfo = &readback_info};
        VkMemoryRequirements2 told13 = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
        vkGetDeviceBufferMemoryRequirements_(dev13, &ask13, &told13);
        VkBuffer readback;
        CHECK(vkCreateBuffer(dev13, &readback_info, NULL, &readback));
        VkMemoryRequirements made13;
        vkGetBufferMemoryRequirements(dev13, readback, &made13);
        EXPECT(told13.memoryRequirements.size == made13.size && told13.memoryRequirements.alignment == made13.alignment &&
            told13.memoryRequirements.memoryTypeBits == made13.memoryTypeBits);
        const VkMemoryAllocateInfo readback_memory_info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = made13.size,
            .memoryTypeIndex = memory_type(made13.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
        VkDeviceMemory readback_memory;
        CHECK(vkAllocateMemory(dev13, &readback_memory_info, NULL, &readback_memory));
        CHECK(vkBindBufferMemory(dev13, readback, readback_memory, 0));
        const VkImageCreateInfo target_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
            .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {side13, side13, 1}, .mipLevels = 1, .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
        VkImage target13;
        CHECK(vkCreateImage(dev13, &target_info, NULL, &target13));
        VkMemoryRequirements target_needs;
        vkGetImageMemoryRequirements(dev13, target13, &target_needs);
        const VkMemoryAllocateInfo target_memory_info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = target_needs.size, .memoryTypeIndex = memory_type(target_needs.memoryTypeBits, 0)};
        VkDeviceMemory target_memory;
        CHECK(vkAllocateMemory(dev13, &target_memory_info, NULL, &target_memory));
        CHECK(vkBindImageMemory(dev13, target13, target_memory, 0));
        const VkImageViewCreateInfo target_view_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = target13,
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        VkImageView target_view;
        CHECK(vkCreateImageView(dev13, &target_view_info, NULL, &target_view));
        const VkCommandPoolCreateInfo pool_info13 = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = 0};
        VkCommandPool pool13;
        CHECK(vkCreateCommandPool(dev13, &pool_info13, NULL, &pool13));
        const VkCommandBufferAllocateInfo buffer_info13 = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool13,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
        VkCommandBuffer cmd13;
        CHECK(vkAllocateCommandBuffers(dev13, &buffer_info13, &cmd13));
        const VkCommandBufferBeginInfo begin13 = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
            .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        CHECK(vkBeginCommandBuffer(cmd13, &begin13));
        // Undefined to a color attachment, cleared to (51, 102, 204, 255) by the rendering's load.
        const VkImageMemoryBarrier2 to_attachment = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_NONE, .dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            .dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = target13, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        const VkDependencyInfo attaching = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
            .pImageMemoryBarriers = &to_attachment};
        vkCmdPipelineBarrier2_(cmd13, &attaching);
        const VkRenderingAttachmentInfo color13 = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = target_view,
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue = {.color = {{51.0f / 255.0f, 102.0f / 255.0f, 204.0f / 255.0f, 1.0f}}}};
        const VkRenderingInfo rendering13 = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {side13, side13}},
            .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &color13};
        vkCmdBeginRendering_(cmd13, &rendering13);
        vkCmdEndRendering_(cmd13);
        // To a transfer source through an event set and waited for.
        const VkImageMemoryBarrier2 to_source = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, .srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = target13,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        const VkDependencyInfo sourcing = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1,
            .pImageMemoryBarriers = &to_source};
        vkCmdSetEvent2_(cmd13, event13, &sourcing);
        vkCmdWaitEvents2_(cmd13, 1, &event13, &sourcing);
        const VkBufferImageCopy2 texels_region = {.sType = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2,
            .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {side13, side13, 1}};
        const VkCopyImageToBufferInfo2 to_buffer = {.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_BUFFER_INFO_2, .srcImage = target13,
            .srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, .dstBuffer = readback, .regionCount = 1, .pRegions = &texels_region};
        vkCmdCopyImageToBuffer2_(cmd13, &to_buffer);
        // The first 64 bytes again after the texels.
        const VkMemoryBarrier2 copied_once = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT};
        const VkDependencyInfo recopying = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1,
            .pMemoryBarriers = &copied_once};
        vkCmdPipelineBarrier2_(cmd13, &recopying);
        const VkBufferCopy2 bytes_region = {.sType = VK_STRUCTURE_TYPE_BUFFER_COPY_2, .srcOffset = 0, .dstOffset = texels13,
            .size = copied13};
        const VkCopyBufferInfo2 within = {.sType = VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2, .srcBuffer = readback, .dstBuffer = readback,
            .regionCount = 1, .pRegions = &bytes_region};
        vkCmdCopyBuffer2_(cmd13, &within);
        const VkMemoryBarrier2 to_host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT, .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
            .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
        const VkDependencyInfo reading = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &to_host};
        vkCmdPipelineBarrier2_(cmd13, &reading);
        CHECK(vkEndCommandBuffer(cmd13));
        const VkCommandBufferSubmitInfo submitted13 = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cmd13};
        const VkSubmitInfo2 submit13 = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount = 1,
            .pCommandBufferInfos = &submitted13};
        CHECK(vkQueueSubmit2_(queue13, 1, &submit13, fence13));
        CHECK(vkWaitForFences(dev13, 1, &fence13, VK_TRUE, 10ull * 1000 * 1000 * 1000));
        uint8_t *bytes13;
        CHECK(vkMapMemory(dev13, readback_memory, 0, VK_WHOLE_SIZE, 0, (void **)&bytes13));
        for (int t = 0; t < side13 * side13; ++t) {
            const uint8_t *texel = bytes13 + 4 * t;
            if (texel[0] != 51 || texel[1] != 102 || texel[2] != 204 || texel[3] != 255) {
                fprintf(stderr, "texel %d: %u %u %u %u, not 51 102 204 255\n", t, texel[0], texel[1], texel[2], texel[3]);
                return 1;
            }
        }
        EXPECT(memcmp(bytes13 + texels13, bytes13, copied13) == 0);
        vkUnmapMemory(dev13, readback_memory);
        vkDestroyCommandPool(dev13, pool13, NULL);
        vkDestroyImageView(dev13, target_view, NULL);
        vkDestroyImage(dev13, target13, NULL);
        vkFreeMemory(dev13, target_memory, NULL);
        vkDestroyBuffer(dev13, readback, NULL);
        vkFreeMemory(dev13, readback_memory, NULL);
        vkDestroyEvent(dev13, event13, NULL);
        vkDestroyFence(dev13, fence13, NULL);
        vkDestroyDevice(dev13, NULL);
        printf("core13: %s: 1.3's features and limits, core commands, private data, maintenance4's requirements, device-only "
            "events, cache control, rendering, barriers, events, copies and a submission by their core names\n", props.deviceName);
    }
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        drop(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    if (atomic_load(&validation_errors)) { fprintf(stderr, "%u validation errors\n", atomic_load(&validation_errors)); return 1; }
    printf("core11: %s reports Vulkan %u.%u; core commands and promoted rules hold\n", props.deviceName, major, minor);
    return 0;
}
