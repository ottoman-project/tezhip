// Render passes through VK_KHR_create_renderpass2 for the Vulkan tests: with
// TEZHIP_RENDERPASS2 set, a test's 1.0 render pass descriptions are converted into the
// extensible structures and created by vkCreateRenderPass2KHR (input attachment aspects from
// a chained VkRenderPassInputAttachmentAspectCreateInfo, else from the attachment's format;
// view masks, view offsets and correlation masks from a chained
// VkRenderPassMultiviewCreateInfo), and passes are begun, advanced and ended by the
// version-2 commands. Without it, the 1.0 commands run. A test includes this after
// <vulkan/vulkan.h>, enables renderpass2_extensions on its device when use_renderpass2 is
// set (with VK_KHR_multiview and VK_KHR_maintenance2, which the extension requires), and
// calls renderpass2_load once the device exists.
#ifndef TEZHIP_TESTS_RENDERPASS2_H
#define TEZHIP_TESTS_RENDERPASS2_H
#include <stdlib.h>
#include <vulkan/vulkan.h>
#include <string.h>

static const char *const renderpass2_extensions[3] = {"VK_KHR_create_renderpass2", "VK_KHR_multiview", "VK_KHR_maintenance2"};
static int use_renderpass2;
static PFN_vkCreateRenderPass2KHR create_render_pass2;
static PFN_vkCmdBeginRenderPass2KHR begin_render_pass2;
static PFN_vkCmdNextSubpass2KHR next_subpass2;
static PFN_vkCmdEndRenderPass2KHR end_render_pass2;

static void renderpass2_choose(void) { use_renderpass2 = getenv("TEZHIP_RENDERPASS2") != NULL; }

static int renderpass2_load(VkDevice dev) {
    if (!use_renderpass2) return 1;
    create_render_pass2 = (PFN_vkCreateRenderPass2KHR)vkGetDeviceProcAddr(dev, "vkCreateRenderPass2KHR");
    begin_render_pass2 = (PFN_vkCmdBeginRenderPass2KHR)vkGetDeviceProcAddr(dev, "vkCmdBeginRenderPass2KHR");
    next_subpass2 = (PFN_vkCmdNextSubpass2KHR)vkGetDeviceProcAddr(dev, "vkCmdNextSubpass2KHR");
    end_render_pass2 = (PFN_vkCmdEndRenderPass2KHR)vkGetDeviceProcAddr(dev, "vkCmdEndRenderPass2KHR");
    return create_render_pass2 && begin_render_pass2 && next_subpass2 && end_render_pass2;
}

static VkImageAspectFlags renderpass2_format_aspects(VkFormat format) {
    switch (format) {
    case VK_FORMAT_D16_UNORM: case VK_FORMAT_D32_SFLOAT: return VK_IMAGE_ASPECT_DEPTH_BIT;
    case VK_FORMAT_D32_SFLOAT_S8_UINT: case VK_FORMAT_D24_UNORM_S8_UINT: return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    case VK_FORMAT_S8_UINT: return VK_IMAGE_ASPECT_STENCIL_BIT;
    default: return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}

static VkAttachmentReference2 renderpass2_reference(VkAttachmentReference r, VkImageAspectFlags aspects) {
    return (VkAttachmentReference2){.sType = VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2, .attachment = r.attachment, .layout = r.layout,
        .aspectMask = aspects};
}

static VkResult create_pass(VkDevice dev, const VkRenderPassCreateInfo *info, VkRenderPass *pass) {
    if (!use_renderpass2) return vkCreateRenderPass(dev, info, NULL, pass);
    const VkRenderPassMultiviewCreateInfo *views = NULL;
    const VkRenderPassInputAttachmentAspectCreateInfo *input_aspects = NULL;
    for (const VkBaseInStructure *s = info->pNext; s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO) views = (const VkRenderPassMultiviewCreateInfo *)s;
        else if (s->sType == VK_STRUCTURE_TYPE_RENDER_PASS_INPUT_ATTACHMENT_ASPECT_CREATE_INFO)
            input_aspects = (const VkRenderPassInputAttachmentAspectCreateInfo *)s;
        else return VK_ERROR_FEATURE_NOT_PRESENT;
    }
    VkAttachmentDescription2 *attachments = calloc(info->attachmentCount + 1, sizeof *attachments);
    VkSubpassDescription2 *subpasses = calloc(info->subpassCount, sizeof *subpasses);
    VkSubpassDependency2 *dependencies = calloc(info->dependencyCount + 1, sizeof *dependencies);
    size_t references = 0;
    for (uint32_t k = 0; k < info->subpassCount; ++k) {
        const VkSubpassDescription *sub = &info->pSubpasses[k];
        references += sub->inputAttachmentCount + 2 * sub->colorAttachmentCount + 1;
    }
    VkAttachmentReference2 *refs = calloc(references + 1, sizeof *refs);
    for (uint32_t a = 0; a < info->attachmentCount; ++a) {
        const VkAttachmentDescription *d = &info->pAttachments[a];
        attachments[a] = (VkAttachmentDescription2){.sType = VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2, .flags = d->flags,
            .format = d->format, .samples = d->samples, .loadOp = d->loadOp, .storeOp = d->storeOp, .stencilLoadOp = d->stencilLoadOp,
            .stencilStoreOp = d->stencilStoreOp, .initialLayout = d->initialLayout, .finalLayout = d->finalLayout};
    }
    size_t used = 0;
    for (uint32_t k = 0; k < info->subpassCount; ++k) {
        const VkSubpassDescription *sub = &info->pSubpasses[k];
        VkAttachmentReference2 *inputs = &refs[used];
        for (uint32_t i = 0; i < sub->inputAttachmentCount; ++i) {
            const VkAttachmentReference r = sub->pInputAttachments[i];
            VkImageAspectFlags aspects = r.attachment == VK_ATTACHMENT_UNUSED ? 0 : renderpass2_format_aspects(info->pAttachments[r.attachment].format);
            for (uint32_t j = 0; input_aspects && j < input_aspects->aspectReferenceCount; ++j)
                if (input_aspects->pAspectReferences[j].subpass == k && input_aspects->pAspectReferences[j].inputAttachmentIndex == i)
                    aspects = input_aspects->pAspectReferences[j].aspectMask;
            refs[used++] = renderpass2_reference(r, aspects);
        }
        VkAttachmentReference2 *colors = &refs[used];
        for (uint32_t i = 0; i < sub->colorAttachmentCount; ++i) refs[used++] = renderpass2_reference(sub->pColorAttachments[i], 0);
        VkAttachmentReference2 *resolves = NULL;
        if (sub->pResolveAttachments) {
            resolves = &refs[used];
            for (uint32_t i = 0; i < sub->colorAttachmentCount; ++i) refs[used++] = renderpass2_reference(sub->pResolveAttachments[i], 0);
        }
        VkAttachmentReference2 *depth = NULL;
        if (sub->pDepthStencilAttachment) {
            depth = &refs[used];
            refs[used++] = renderpass2_reference(*sub->pDepthStencilAttachment, 0);
        }
        subpasses[k] = (VkSubpassDescription2){.sType = VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2, .flags = sub->flags,
            .pipelineBindPoint = sub->pipelineBindPoint, .viewMask = views ? views->pViewMasks[k] : 0,
            .inputAttachmentCount = sub->inputAttachmentCount, .pInputAttachments = inputs,
            .colorAttachmentCount = sub->colorAttachmentCount, .pColorAttachments = colors, .pResolveAttachments = resolves,
            .pDepthStencilAttachment = depth, .preserveAttachmentCount = sub->preserveAttachmentCount,
            .pPreserveAttachments = sub->pPreserveAttachments};
    }
    for (uint32_t d = 0; d < info->dependencyCount; ++d) {
        const VkSubpassDependency *dep = &info->pDependencies[d];
        dependencies[d] = (VkSubpassDependency2){.sType = VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2, .srcSubpass = dep->srcSubpass,
            .dstSubpass = dep->dstSubpass, .srcStageMask = dep->srcStageMask, .dstStageMask = dep->dstStageMask,
            .srcAccessMask = dep->srcAccessMask, .dstAccessMask = dep->dstAccessMask, .dependencyFlags = dep->dependencyFlags,
            .viewOffset = views && views->dependencyCount ? views->pViewOffsets[d] : 0};
    }
    VkRenderPassCreateInfo2 info2 = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2, .flags = info->flags,
        .attachmentCount = info->attachmentCount, .pAttachments = attachments, .subpassCount = info->subpassCount,
        .pSubpasses = subpasses, .dependencyCount = info->dependencyCount, .pDependencies = dependencies,
        .correlatedViewMaskCount = views ? views->correlationMaskCount : 0, .pCorrelatedViewMasks = views ? views->pCorrelationMasks : NULL};
    const VkResult result = create_render_pass2(dev, &info2, NULL, pass);
    free(attachments);
    free(subpasses);
    free(dependencies);
    free(refs);
    return result;
}

static void begin_pass(VkCommandBuffer command, const VkRenderPassBeginInfo *begin, VkSubpassContents contents) {
    if (!use_renderpass2) { vkCmdBeginRenderPass(command, begin, contents); return; }
    const VkSubpassBeginInfo subpass = {.sType = VK_STRUCTURE_TYPE_SUBPASS_BEGIN_INFO, .contents = contents};
    begin_render_pass2(command, begin, &subpass);
}

static void next_subpass(VkCommandBuffer command, VkSubpassContents contents) {
    if (!use_renderpass2) { vkCmdNextSubpass(command, contents); return; }
    const VkSubpassBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_SUBPASS_BEGIN_INFO, .contents = contents};
    const VkSubpassEndInfo end = {.sType = VK_STRUCTURE_TYPE_SUBPASS_END_INFO};
    next_subpass2(command, &begin, &end);
}

static void end_pass(VkCommandBuffer command) {
    if (!use_renderpass2) { vkCmdEndRenderPass(command); return; }
    const VkSubpassEndInfo end = {.sType = VK_STRUCTURE_TYPE_SUBPASS_END_INFO};
    end_render_pass2(command, &end);
}
#endif
