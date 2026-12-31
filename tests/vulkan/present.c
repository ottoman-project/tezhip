// Presentation through the loader on windowless CAMetalLayers (tests/vulkan/layer.m):
//  - surface queries: support, capabilities of a 64x48 layer, both formats and FIFO,
//    their incomplete forms, and a plain CALayer refused;
//  - a swapchain of three B8G8R8A8 images, and eight frames paced as vkcube paces them:
//    acquire with a semaphore, a pass clearing the image to the frame's color and ending
//    in PRESENT_SRC_KHR, a submit waiting on the acquisition and signaling a render
//    semaphore, and a present waiting on that. After each frame the queue is waited on
//    and the drawable the layer last vended is read back; every texel must be the
//    frame's color;
//  - with every image held, acquisition is VK_NOT_READY at timeout 0 and VK_TIMEOUT at a
//    finite one, and fences signal acquisition;
//  - a layer resized to 80x40 makes acquisition VK_ERROR_OUT_OF_DATE_KHR; a swapchain
//    replacing the old one presents at the new size;
//  - where the surface offers VK_PRESENT_MODE_IMMEDIATE_KHR (required of Tezhip on Metal), a
//    swapchain in that mode replacing that one presents two more frames, read back alike.
#define VK_USE_PLATFORM_METAL_EXT
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>

#ifdef __linux__                         /* tests/linux_layer.c's windows are X11's */
#define WINDOW_EXTENSION "VK_KHR_xcb_surface"
#else
#define WINDOW_EXTENSION VK_EXT_METAL_SURFACE_EXTENSION_NAME
#endif
void *layer_metal(double width, double height);
void layer_resize(void *layer, double width, double height);
void *layer_plain(void);
void layer_release(void *layer);
unsigned long layer_vended(void *layer);
int layer_presented(void *layer, uint8_t *out, uint32_t width, uint32_t height);

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s:%d %s failed: %d\n", __FILE__, __LINE__, #call, result_); exit(1); } } while (0)
#define EXPECT(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d expected %s\n", __FILE__, __LINE__, #condition); exit(1); } } while (0)

static VkDevice dev;
static VkQueue queue;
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

// A swapchain with a view, framebuffer, and per-image render semaphore for each image.
enum { max_images = 3 };
typedef struct {
    VkSwapchainKHR handle;
    uint32_t count, width, height;
    VkImage images[max_images];
    VkImageView views[max_images];
    VkFramebuffer framebuffers[max_images];
    VkSemaphore rendered[max_images];
} Swapchain;

static VkRenderPass pass;
static VkCommandPool command_pool;

static Swapchain make_swapchain(VkSurfaceKHR surface, VkSwapchainKHR old, uint32_t width, uint32_t height, VkPresentModeKHR mode) {
    Swapchain s = {.width = width, .height = height};
    VkSwapchainCreateInfoKHR info = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = surface,
        .minImageCount = 3, .imageFormat = VK_FORMAT_B8G8R8A8_UNORM, .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
        .imageExtent = {width, height}, .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, .presentMode = mode, .clipped = VK_TRUE,
        .oldSwapchain = old};
    CHECK(vkCreateSwapchainKHR(dev, &info, NULL, &s.handle));
    uint32_t count = 0;
    CHECK(vkGetSwapchainImagesKHR(dev, s.handle, &count, NULL));
    EXPECT(count >= 3 && count <= max_images);
    // The count protocol: one image is VK_INCOMPLETE.
    uint32_t one = 1;
    EXPECT(vkGetSwapchainImagesKHR(dev, s.handle, &one, s.images) == VK_INCOMPLETE && one == 1);
    CHECK(vkGetSwapchainImagesKHR(dev, s.handle, &count, s.images));
    s.count = count;
    for (uint32_t i = 0; i < count; ++i) {
        VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = s.images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_B8G8R8A8_UNORM,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        CHECK(vkCreateImageView(dev, &view, NULL, &s.views[i]));
        VkFramebufferCreateInfo fb = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = pass, .attachmentCount = 1,
            .pAttachments = &s.views[i], .width = width, .height = height, .layers = 1};
        CHECK(vkCreateFramebuffer(dev, &fb, NULL, &s.framebuffers[i]));
        VkSemaphoreCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        CHECK(vkCreateSemaphore(dev, &sc, NULL, &s.rendered[i]));
    }
    return s;
}
static void free_swapchain(Swapchain *s) {
    for (uint32_t i = 0; i < s->count; ++i) {
        vkDestroyFramebuffer(dev, s->framebuffers[i], NULL);
        vkDestroyImageView(dev, s->views[i], NULL);
        vkDestroySemaphore(dev, s->rendered[i], NULL);
    }
    vkDestroySwapchainKHR(dev, s->handle, NULL);
}

// One frame: acquire, clear to `rgba`, present; then wait and read the drawable back.
static int frame(Swapchain *s, void *layer, const float rgba[4], VkSemaphore acquired, VkCommandBuffer cmd, VkFence fence) {
    uint32_t index = 0;
    CHECK(vkAcquireNextImageKHR(dev, s->handle, UINT64_MAX, acquired, VK_NULL_HANDLE, &index));
    EXPECT(index < s->count);
    CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX));
    CHECK(vkResetFences(dev, 1, &fence));
    CHECK(vkResetCommandBuffer(cmd, 0));
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(cmd, &begin));
    VkClearValue clear = {.color = {{rgba[0], rgba[1], rgba[2], rgba[3]}}};
    VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = pass,
        .framebuffer = s->framebuffers[index], .renderArea = {{0, 0}, {s->width, s->height}}, .clearValueCount = 1,
        .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdEndRenderPass(cmd);
    CHECK(vkEndCommandBuffer(cmd));
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &acquired,
        .pWaitDstStageMask = &stage, .commandBufferCount = 1, .pCommandBuffers = &cmd, .signalSemaphoreCount = 1,
        .pSignalSemaphores = &s->rendered[index]};
    CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    VkResult result = VK_ERROR_UNKNOWN;
    VkPresentInfoKHR present = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1,
        .pWaitSemaphores = &s->rendered[index], .swapchainCount = 1, .pSwapchains = &s->handle, .pImageIndices = &index,
        .pResults = &result};
    CHECK(vkQueuePresentKHR(queue, &present));
    EXPECT(result == VK_SUCCESS);
    CHECK(vkQueueWaitIdle(queue));
    size_t bytes = (size_t)s->width * s->height * 4;
    uint8_t *texels = malloc(bytes);
    if (!texels || layer_presented(layer, texels, s->width, s->height) != 0) {
        fprintf(stderr, "no %ux%u drawable was presented\n", s->width, s->height);
        exit(1);
    }
    // B8G8R8A8 UNORM.
    const uint8_t want[4] = {(uint8_t)(rgba[2] * 255), (uint8_t)(rgba[1] * 255), (uint8_t)(rgba[0] * 255), (uint8_t)(rgba[3] * 255)};
    int wrong = 0;
    for (size_t t = 0; t < bytes / 4; ++t)
        if (memcmp(texels + 4 * t, want, 4) && wrong++ < 4)
            fprintf(stderr, "texel %zu: %u %u %u %u, expected %u %u %u %u\n", t, texels[4 * t], texels[4 * t + 1],
                texels[4 * t + 2], texels[4 * t + 3], want[0], want[1], want[2], want[3]);
    free(texels);
    return wrong;
}

int main(void) {
    int validate = getenv("TEZHIP_VALIDATE") != NULL;
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    VkExtensionProperties *available = calloc(count ? count : 1, sizeof *available);
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, available));
    const char *enabled[6] = {VK_KHR_SURFACE_EXTENSION_NAME, WINDOW_EXTENSION};
    uint32_t enabled_count = 2;
    EXPECT(has_extension(available, count, VK_KHR_SURFACE_EXTENSION_NAME));
    EXPECT(has_extension(available, count, WINDOW_EXTENSION));
    int portable = has_extension(available, count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    if (portable) {
        enabled[enabled_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
        enabled[enabled_count++] = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
    }
    if (validate) {
        EXPECT(has_extension(available, count, VK_EXT_DEBUG_UTILS_EXTENSION_NAME));
        enabled[enabled_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    }
    free(available);
    const char *layer_name = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug = {.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback = validation_message};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "Tezhip present",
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
        EXPECT(make != NULL);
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

    // Surfaces: a Metal layer is taken, and its queries answer.
    void *layer = layer_metal(64, 48);
    VkMetalSurfaceCreateInfoEXT si = {.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT, .pLayer = layer};
    VkSurfaceKHR surface;
    CHECK(vkCreateMetalSurfaceEXT(instance, &si, NULL, &surface));
    VkBool32 supported = VK_FALSE;
    CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(adapter, 0, surface, &supported));
    EXPECT(supported == VK_TRUE);
    VkSurfaceCapabilitiesKHR caps;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(adapter, surface, &caps));
    EXPECT(caps.currentExtent.width == 64 && caps.currentExtent.height == 48);
    EXPECT(caps.minImageCount <= 3 && (caps.maxImageCount == 0 || caps.maxImageCount >= 3));
    EXPECT(caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    EXPECT(caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR);
    EXPECT(caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR);
    uint32_t formats = 0;
    CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(adapter, surface, &formats, NULL));
    VkSurfaceFormatKHR format_list[256];
    EXPECT(formats >= 1 && formats <= 256);
    if (formats > 1) {
        uint32_t one = 1;
        EXPECT(vkGetPhysicalDeviceSurfaceFormatsKHR(adapter, surface, &one, format_list) == VK_INCOMPLETE && one == 1);
    }
    CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(adapter, surface, &formats, format_list));
    int unorm = 0;
    for (uint32_t i = 0; i < formats; ++i)
        unorm |= format_list[i].format == VK_FORMAT_B8G8R8A8_UNORM && format_list[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    EXPECT(unorm);
    uint32_t modes = 0;
    CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(adapter, surface, &modes, NULL));
    VkPresentModeKHR mode_list[16];
    EXPECT(modes >= 1 && modes <= 16);
    CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(adapter, surface, &modes, mode_list));
    int fifo = 0, immediate = 0;
    for (uint32_t i = 0; i < modes; ++i) {
        fifo |= mode_list[i] == VK_PRESENT_MODE_FIFO_KHR;
        immediate |= mode_list[i] == VK_PRESENT_MODE_IMMEDIATE_KHR;
    }
    EXPECT(fifo);
    const char *named = getenv("TEZHIP_ADAPTER_CONTAINS");
    if (named && strstr(named, "Tezhip Metal")) EXPECT(immediate);
    // A layer that is not a CAMetalLayer is refused (not under the layer, which would
    // report the invalid use itself). The loader creates a driver's surface when it is
    // first used, so the refusal may come at the first query instead.
    if (!validate && getenv("TEZHIP_ADAPTER_CONTAINS")) {
        void *plain = layer_plain();
        VkMetalSurfaceCreateInfoEXT bad = {.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT, .pLayer = plain};
        VkSurfaceKHR refused = VK_NULL_HANDLE;
        if (vkCreateMetalSurfaceEXT(instance, &bad, NULL, &refused) == VK_SUCCESS) {
            VkBool32 plain_supported = VK_TRUE;
            VkResult status = vkGetPhysicalDeviceSurfaceSupportKHR(adapter, 0, refused, &plain_supported);
            EXPECT(status != VK_SUCCESS || plain_supported == VK_FALSE);
            vkDestroySurfaceKHR(instance, refused, NULL);
        }
        layer_release(plain);
    }

    // The device, with VK_KHR_swapchain.
    uint32_t device_count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, NULL));
    VkExtensionProperties *device_extensions = calloc(device_count ? device_count : 1, sizeof *device_extensions);
    CHECK(vkEnumerateDeviceExtensionProperties(adapter, NULL, &device_count, device_extensions));
    const char *device_names[2] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, "VK_KHR_portability_subset"};
    EXPECT(has_extension(device_extensions, device_count, VK_KHR_SWAPCHAIN_EXTENSION_NAME));
    uint32_t device_enabled = has_extension(device_extensions, device_count, "VK_KHR_portability_subset") ? 2 : 1;
    free(device_extensions);
    float priority = 1;
    VkDeviceQueueCreateInfo queues = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &priority};
    VkDeviceCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &queues,
        .enabledExtensionCount = device_enabled, .ppEnabledExtensionNames = device_names};
    CHECK(vkCreateDevice(adapter, &dc, NULL, &dev));
    vkGetDeviceQueue(dev, 0, 0, &queue);

    // A pass clearing the image, from UNDEFINED to PRESENT_SRC_KHR, ordered after the
    // acquisition by its semaphore wait at the color attachment stage.
    VkAttachmentDescription color = {.format = VK_FORMAT_B8G8R8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
    VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
        .pColorAttachments = &ref};
    VkSubpassDependency dependency = {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
    VkRenderPassCreateInfo rc = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &color,
        .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 1, .pDependencies = &dependency};
    CHECK(vkCreateRenderPass(dev, &rc, NULL, &pass));
    VkCommandPoolCreateInfo cpc = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    CHECK(vkCreateCommandPool(dev, &cpc, NULL, &command_pool));
    VkCommandBufferAllocateInfo cba = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &cba, &cmd));
    VkFenceCreateInfo signaled = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
    VkFence fence;
    CHECK(vkCreateFence(dev, &signaled, NULL, &fence));
    VkSemaphoreCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore acquired;
    CHECK(vkCreateSemaphore(dev, &sc, NULL, &acquired));

    Swapchain s = make_swapchain(surface, VK_NULL_HANDLE, 64, 48, VK_PRESENT_MODE_FIFO_KHR);
    static const float colors[8][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 0, 1},
        {0, 1, 1, 1}, {1, 0, 1, 1}, {1, 1, 1, 1}, {0, 0, 0, 1}};
    int wrong = 0;
    for (int f = 0; f < 8; ++f) wrong += frame(&s, layer, colors[f], acquired, cmd, fence);
    EXPECT(layer_vended(layer) >= 8);

    // Every image held: acquisition cannot complete. Holding more than one image (their
    // count less the surface's minimum, plus one) needs a finite timeout.
    VkFence held[max_images];
    uint32_t indices[max_images];
    VkFenceCreateInfo unsignaled = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    for (uint32_t i = 0; i < s.count; ++i) {
        CHECK(vkCreateFence(dev, &unsignaled, NULL, &held[i]));
        CHECK(vkAcquireNextImageKHR(dev, s.handle, 1000000000, VK_NULL_HANDLE, held[i], &indices[i]));
        CHECK(vkWaitForFences(dev, 1, &held[i], VK_TRUE, UINT64_MAX));
    }
    // Tezhip's answers; the reference driver may wait for an image the presentation
    // engine still holds.
    if (!validate && getenv("TEZHIP_ADAPTER_CONTAINS")) {
        VkFence extra;
        uint32_t index;
        CHECK(vkCreateFence(dev, &unsignaled, NULL, &extra));
        EXPECT(vkAcquireNextImageKHR(dev, s.handle, 0, VK_NULL_HANDLE, extra, &index) == VK_NOT_READY);
        EXPECT(vkAcquireNextImageKHR(dev, s.handle, 1000000, VK_NULL_HANDLE, extra, &index) == VK_TIMEOUT);
        vkDestroyFence(dev, extra, NULL);
    }
    // Give them back: presenting an image Tezhip never rendered into shows its last frame.
    for (uint32_t i = 0; i < s.count; ++i) {
        VkPresentInfoKHR present = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .swapchainCount = 1, .pSwapchains = &s.handle,
            .pImageIndices = &indices[i]};
        CHECK(vkQueuePresentKHR(queue, &present));
        vkDestroyFence(dev, held[i], NULL);
    }
    CHECK(vkQueueWaitIdle(queue));

    // A resize makes Tezhip's swapchain out of date (the reference driver may keep
    // presenting, as Vulkan allows); its replacement presents at the new size.
#ifdef __linux__
    // Let the three frames above show first: NVIDIA's driver under XWayland loses the first frame after a resize
    // that comes right behind them, without Tezhip too.
    nanosleep(&(struct timespec){0, 80000000}, NULL);
#endif
    layer_resize(layer, 80, 40);
    if (getenv("TEZHIP_ADAPTER_CONTAINS")) {
        uint32_t index;
        EXPECT(vkAcquireNextImageKHR(dev, s.handle, UINT64_MAX, acquired, VK_NULL_HANDLE, &index) == VK_ERROR_OUT_OF_DATE_KHR);
    }
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(adapter, surface, &caps));
    EXPECT(caps.currentExtent.width == 80 && caps.currentExtent.height == 40);
    Swapchain resized = make_swapchain(surface, s.handle, 80, 40, VK_PRESENT_MODE_FIFO_KHR);
    free_swapchain(&s);
    for (int f = 0; f < 2; ++f) wrong += frame(&resized, layer, colors[f + 2], acquired, cmd, fence);
    int presented = 10;
    // Immediate presentation, where offered: the layer no longer waits for vertical sync.
    if (immediate) {
        CHECK(vkQueueWaitIdle(queue));
        Swapchain unsynced = make_swapchain(surface, resized.handle, 80, 40, VK_PRESENT_MODE_IMMEDIATE_KHR);
        free_swapchain(&resized);
        resized = unsynced;
        for (int f = 0; f < 2; ++f) wrong += frame(&resized, layer, colors[f], acquired, cmd, fence);
        presented += 2;
    }

    CHECK(vkDeviceWaitIdle(dev));
    free_swapchain(&resized);
    vkDestroySemaphore(dev, acquired, NULL);
    vkDestroyFence(dev, fence, NULL);
    vkDestroyCommandPool(dev, command_pool, NULL);
    vkDestroyRenderPass(dev, pass, NULL);
    vkDestroyDevice(dev, NULL);
    vkDestroySurfaceKHR(instance, surface, NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy) destroy(instance, messenger, NULL);
    }
    vkDestroyInstance(instance, NULL);
    layer_release(layer);
    if (wrong || atomic_load(&validation_errors)) {
        fprintf(stderr, "%d texels wrong, %u validation errors\n", wrong, atomic_load(&validation_errors));
        return 1;
    }
    printf("present: %d frames presented and read back\n", presented);
    return 0;
}
