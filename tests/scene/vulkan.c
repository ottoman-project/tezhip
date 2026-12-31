#include <vulkan/vulkan.h>
#include "tile.h"
#include <tezhip/session.h>
#include <math.h>
#include <stdlib.h>
#include <time.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <pthread.h>

#define CHECK(call) do { VkResult result_ = (call); if (result_ != VK_SUCCESS) { \
    fprintf(stderr, "%s failed: %d\n", #call, result_); exit(1); } } while (0)

#include "vulkan_transfer.h"

typedef struct { VkBuffer buffer; VkDeviceMemory memory; void *mapped; } Buffer;
typedef struct { VkImage image; VkDeviceMemory memory; VkImageView view; } Image;
typedef struct {
    VkDevice device;
    VkPhysicalDeviceMemoryProperties memory;
} Gpu;

static uint64_t tick(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}
static uint32_t memory_type(const Gpu *gpu, uint32_t bits, VkMemoryPropertyFlags flags) {
    for (unsigned i=0; i<gpu->memory.memoryTypeCount; ++i)
        if ((bits & (1u<<i)) && (gpu->memory.memoryTypes[i].propertyFlags & flags)==flags) return i;
    fprintf(stderr,"no suitable memory type\n"); exit(1);
}
static VkDeviceMemory allocate(const Gpu *gpu, VkMemoryRequirements req, VkMemoryPropertyFlags flags) {
    VkMemoryAllocateInfo info = {.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize=req.size, .memoryTypeIndex=memory_type(gpu,req.memoryTypeBits,flags)};
    VkDeviceMemory memory;
    CHECK(vkAllocateMemory(gpu->device,&info,NULL,&memory));
    return memory;
}
static Buffer buffer(const Gpu *gpu, VkDeviceSize size, VkBufferUsageFlags usage) {
    Buffer b = {0};
    VkBufferCreateInfo info = {.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=size,.usage=usage};
    CHECK(vkCreateBuffer(gpu->device,&info,NULL,&b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(gpu->device,b.buffer,&req);
    b.memory=allocate(gpu,req,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(vkBindBufferMemory(gpu->device,b.buffer,b.memory,0));
    CHECK(vkMapMemory(gpu->device,b.memory,0,size,0,&b.mapped));
    return b;
}
// TEZHIP_TARGET_FORMAT picks the color target's format: bgra8, rgba8_srgb or bgra8_srgb
// (default RGBA8 UNORM). An sRGB target samples sRGB tiles, so decoding and encoding give
// back the tiles' bytes; a BGRA target's readback is swapped to RGBA before the check.
// srgb_decode samples sRGB tiles into an RGBA8 UNORM target, which then holds the tiles
// decoded to linear (check_decoded); the plain tile scene only.
static VkFormat target_format=VK_FORMAT_R8G8B8A8_UNORM, texture_format=VK_FORMAT_R8G8B8A8_UNORM;
static int target_swapped, decoded;
static void choose_formats(void) {
    const char *name=getenv("TEZHIP_TARGET_FORMAT");
    if (!name) return;
    if (!strcmp(name,"bgra8")) target_format=VK_FORMAT_B8G8R8A8_UNORM;
    else if (!strcmp(name,"rgba8_srgb")) target_format=texture_format=VK_FORMAT_R8G8B8A8_SRGB;
    else if (!strcmp(name,"bgra8_srgb")) { target_format=VK_FORMAT_B8G8R8A8_SRGB; texture_format=VK_FORMAT_R8G8B8A8_SRGB; }
    else if (!strcmp(name,"srgb_decode")) { texture_format=VK_FORMAT_R8G8B8A8_SRGB; decoded=1; }
    else { fprintf(stderr,"unknown TEZHIP_TARGET_FORMAT %s\n",name); exit(2); }
    target_swapped=target_format==VK_FORMAT_B8G8R8A8_UNORM || target_format==VK_FORMAT_B8G8R8A8_SRGB;
}
// The plain tile scene's pixels against the sRGB-decoded tiles: color channels within one
// step of the exact decode, alpha (never encoded) exact.
static int check_decoded(const uint8_t *pixels,unsigned long draws) {
    for (unsigned y=0; y<height; ++y) for (unsigned x=0; x<width; ++x) {
        const unsigned right=x>=width/2;
        const uint8_t *tile=tiles[draws==1 ? 0 : right][2*(y>=height/2)+right], *actual=pixels+(y*width+x)*4;
        for (unsigned c=0;c<4;++c) {
            double s=tile[c]/255.0, linear=c==3 ? s : s<=0.04045 ? s/12.92 : pow((s+0.055)/1.055,2.4);
            int want=(int)lround(linear*255), got=actual[c];
            if (got<want-(c<3) || got>want+(c<3)) {
                fprintf(stderr,"pixel (%u,%u) channel %u: got %d, decoded tile %d\n",x,y,c,got,want);
                return 1;
            }
        }
    }
    return 0;
}
static void unswap(uint8_t *pixels,size_t bytes) {
    if (!target_swapped) return;
    for (size_t i=0;i+3<bytes;i+=4) { uint8_t b=pixels[i]; pixels[i]=pixels[i+2]; pixels[i+2]=b; }
}
static Image image_of(const Gpu *gpu, unsigned size, VkImageUsageFlags usage, VkFormat format) {
    Image img={0};
    VkImageCreateInfo info={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,
        .format=format,.extent={size,size,1},.mipLevels=1,.arrayLayers=1,
        .samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_OPTIMAL,.usage=usage};
    CHECK(vkCreateImage(gpu->device,&info,NULL,&img.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(gpu->device,img.image,&req);
    img.memory=allocate(gpu,req,0);
    CHECK(vkBindImageMemory(gpu->device,img.image,img.memory,0));
    VkImageViewCreateInfo view={.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=img.image,
        .viewType=VK_IMAGE_VIEW_TYPE_2D,.format=info.format,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    CHECK(vkCreateImageView(gpu->device,&view,NULL,&img.view));
    return img;
}
static VkShaderModule shader(VkDevice device, const char *path) {
    FILE *file=fopen(path,"rb");
    if (!file || fseek(file,0,SEEK_END)) { perror(path); exit(1); }
    long count=ftell(file);
    if (count < 20 || count > 1048576 || count%4 || fseek(file,0,SEEK_SET)) exit(1);
    uint32_t *code=malloc((size_t)count);
    if (!code || fread(code,1,(size_t)count,file)!=(size_t)count) exit(1);
    fclose(file);
    VkShaderModuleCreateInfo info={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=(size_t)count,.pCode=code};
    VkShaderModule module;
    CHECK(vkCreateShaderModule(device,&info,NULL,&module));
    free(code); return module;
}
static void transition(VkCommandBuffer cmd,VkImage img,VkImageLayout from,VkImageLayout to,
        VkPipelineStageFlags src,VkPipelineStageFlags dst,VkAccessFlags read,VkAccessFlags write) {
    VkImageMemoryBarrier b={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.oldLayout=from,.newLayout=to,
        .srcAccessMask=read,.dstAccessMask=write,.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.image=img,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
    vkCmdPipelineBarrier(cmd,src,dst,0,0,NULL,0,NULL,1,&b);
}
static void submit(VkDevice device,VkQueue queue,VkCommandBuffer cmd,VkFence fence,uint64_t *end) {
    VkSubmitInfo info={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd};
    CHECK(vkQueueSubmit(queue,1,&info,fence));
    *end=tick();
    CHECK(vkWaitForFences(device,1,&fence,VK_TRUE,10000000000ull));
    CHECK(vkResetFences(device,1,&fence));
}
typedef struct {
    VkDevice device;
    VkQueue queue;
    VkCommandBuffer command;
    VkFence fence;
    unsigned commits, observations, releases;
} GuestWork;
static int32_t guest_commit(void *owner) {
    GuestWork *w=owner;
    VkSubmitInfo info={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&w->command};
    ++w->commits;
    return vkQueueSubmit(w->queue,1,&info,w->fence)==VK_SUCCESS ? TEZHIP_COMPLETE : TEZHIP_FAILED;
}
static int32_t guest_observe(void *owner) {
    GuestWork *w=owner;
    ++w->observations;
    VkResult result=vkGetFenceStatus(w->device,w->fence);
    return result==VK_NOT_READY ? TEZHIP_PENDING : result==VK_SUCCESS ? TEZHIP_COMPLETE : TEZHIP_FAILED;
}
static void guest_release(void *owner) { ++((GuestWork *)owner)->releases; }

// The fixture keeps native resource owners alive until release. Only the
// adapter decides whether completed bytes can be delivered to guest memory.
static void guest_submit(tezhip_session *session, VkDevice dev, VkQueue queue,
        VkCommandBuffer cmd, VkFence fence, int cancel, uint64_t *submitted) {
    GuestWork native={.device=dev,.queue=queue,.command=cmd,.fence=fence};
    tezhip_work work={&native,guest_commit,guest_observe,guest_release};
    tezhip_token token;
    if (tezhip_session_submit_v1(session,&work,&token)!=TEZHIP_COMPLETE) exit(1);
    *submitted=tick();
    if (cancel) {
        tezhip_session_reset_v1(session);
        if (tezhip_session_poll_v1(session,&token)!=TEZHIP_INVALID) exit(1);
    } else {
        int first=tezhip_session_poll_v1(session,&token);
        if (first!=TEZHIP_COMPLETE && first!=TEZHIP_PENDING) exit(1);
    }
    CHECK(vkWaitForFences(dev,1,&fence,VK_TRUE,10000000000ull));
    if (cancel) {
        if (tezhip_session_maintain_v1(session)!=TEZHIP_COMPLETE) exit(1);
    } else {
        if (tezhip_session_poll_v1(session,&token)!=TEZHIP_COMPLETE) exit(1);
        unsigned observed=native.observations;
        if (tezhip_session_poll_v1(session,&token)!=TEZHIP_COMPLETE || observed!=native.observations) exit(1);
        if (tezhip_session_release_v1(session,&token)!=TEZHIP_COMPLETE) exit(1);
    }
    if (native.commits!=1 || native.releases!=1) exit(1);
    CHECK(vkResetFences(dev,1,&fence));
}
// threads: TEZHIP_SCENE_THREADS command buffers, each from its own pool and recorded on
// its own thread, draw shares of the grid, repeated draws/256 times with the vertex and
// index buffers set before every draw. One vkQueueSubmit carries them all. Workers stay
// alive across frames, so the timed recording excludes thread creation.
typedef struct {
    VkCommandBuffer command;
    unsigned first, end;
    int status;
} ThreadList;
typedef struct {
    VkRenderPass clear, load;
    VkFramebuffer framebuffer;
    VkPipeline pipeline;
    VkPipelineLayout layout;
    VkBuffer vertices, indices, readback;
    VkImage target;
    VkDescriptorSet (*sets)[2];
    unsigned long draws;
    unsigned frame, lists;
    ThreadList *recorded;
} ThreadScene;
typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t start, done;
    unsigned generation, remaining;
    int quit;
    ThreadScene *scene;
} ThreadCrew;
typedef struct { ThreadCrew *crew; unsigned index; } ThreadWorker;
static int record_list(ThreadScene *s, unsigned index) {
    ThreadList *list = &s->recorded[index];
    VkCommandBuffer cmd = list->command;
    VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    if (vkResetCommandBuffer(cmd, 0) != VK_SUCCESS || vkBeginCommandBuffer(cmd, &begin) != VK_SUCCESS) return 1;
    VkClearValue clear = {0};
    VkRenderPassBeginInfo rp = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = index ? s->load : s->clear,
        .framebuffer = s->framebuffer, .renderArea = {{0, 0}, {width, height}}, .clearValueCount = 1, .pClearValues = &clear};
    vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s->pipeline);
    VkDeviceSize offset = 0;
    for (unsigned long pass = 0; pass < s->draws / 256; ++pass)
    for (unsigned i = list->first; i < list->end; ++i) {
        vkCmdBindVertexBuffers(cmd, 0, 1, &s->vertices, &offset);
        vkCmdBindIndexBuffer(cmd, s->indices, 0, VK_INDEX_TYPE_UINT16);
        SceneBatch batch = scene_batch(Threaded, s->draws, i);
        VkRect2D rect = {{(int)batch.x, (int)batch.y}, {batch.w, batch.h}};
        vkCmdSetScissor(cmd, 0, 1, &rect);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s->layout, 0, 1, s->sets[batch.texture], 0, NULL);
        vkCmdDrawIndexed(cmd, 6, 1, 0, 0, 0);
    }
    vkCmdEndRenderPass(cmd);
    if (s->frame == 11 && index + 1 == s->lists) {
        transition(cmd, s->target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {width, height, 1}};
        vkCmdCopyImageToBuffer(cmd, s->target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->readback, 1, &region);
        VkMemoryBarrier host = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, NULL, 0, NULL);
    }
    return vkEndCommandBuffer(cmd) != VK_SUCCESS;
}
static void *thread_worker(void *context) {
    ThreadWorker *w = context;
    ThreadCrew *c = w->crew;
    unsigned seen = 0;
    for (;;) {
        if (pthread_mutex_lock(&c->mutex)) abort();
        while (c->generation == seen && !c->quit)
            if (pthread_cond_wait(&c->start, &c->mutex)) abort();
        int quit = c->quit;
        seen = c->generation;
        if (pthread_mutex_unlock(&c->mutex)) abort();
        if (quit) return NULL;
        c->scene->recorded[w->index].status = record_list(c->scene, w->index);
        if (pthread_mutex_lock(&c->mutex)) abort();
        if (--c->remaining == 0 && pthread_cond_signal(&c->done)) abort();
        if (pthread_mutex_unlock(&c->mutex)) abort();
    }
}

static atomic_uint validation_errors;
static VKAPI_ATTR VkBool32 VKAPI_CALL validation_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
        VkDebugUtilsMessageTypeFlagsEXT types, const VkDebugUtilsMessengerCallbackDataEXT *data, void *owner) {
    (void)types; (void)owner;
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        fprintf(stderr,"Vulkan validation: %s\n",data->pMessage);
        atomic_fetch_add(&validation_errors,1);
    }
    return VK_FALSE;
}
int main(int argc,char **argv) {
    enum SceneMode scene=scene_mode();
    // materials alternates two pipelines sharing one three-binding set layout: even
    // draws use argv[2] (tile.vert), odd draws argv[5] (transform.vert, which reads the
    // set's binding 2 in the vertex stage), both with argv[3] (material.frag).
    // mixed draws it from one set per texture, the material a dynamic uniform buffer beside
    // the texture, moved to each draw's material.
    int mixed=scene==Mixed;
    int materials=scene==Materials || mixed;
    // dynamic draws the tint scene with one dynamic uniform set, moved every draw.
    int dynamic=scene==Dynamic;
    int tinted=scene==Tinted || dynamic;
    // push draws the tint scene with push.vert and push.frag: the transform is pushed once
    // per frame and each draw's tint just before it.
    // bindless draws it from one update-after-bind set of bindless_count textures (descriptor
    // indexing), the two tiles at bindless_slots and the rest bound in one allocation, as a
    // suballocator would; the set is bound once a frame and each draw pushes its texture's index.
    int bindless=scene==Bindless;
    int pushed=scene==Pushed || bindless;
    if (argc!=(materials ? 6 : 5)) return 2;
    unsigned long draws=strtoul(argv[4],NULL,10);
    if (draws<1 || draws>65536) return 2;
    int guest=!strcmp(argv[1],"guest");
    tezhip_session *session=NULL;
    if (guest && tezhip_session_open_v1(2,&session)!=TEZHIP_COMPLETE) return 1;
    int split=!strcmp(argv[1],"dxbc");
    int transfer_only=!strcmp(argv[1],"transfer");
    // draw: the native scene drawn with vkCmdDraw from the indexed vertices, expanded.
    int unindexed=!strcmp(argv[1],"draw");
    if (!transfer_only && !guest && !split && !unindexed && strcmp(argv[1],"native")) return 2;
    const char *portability=VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    uint32_t ext_count=0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL,&ext_count,NULL));
    VkExtensionProperties *ext=calloc(ext_count ? ext_count : 1,sizeof(*ext));
    if (!ext) return 1;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL,&ext_count,ext));
    const char *wanted[]={portability,VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,VK_EXT_DEBUG_UTILS_EXTENSION_NAME};
    const char *enabled[3];
    unsigned enabled_count=0, portable=0;
    int validate=getenv("TEZHIP_VALIDATE")!=NULL;
    for (unsigned j=0;j<(validate?3u:2u);++j) for (unsigned i=0;i<ext_count;++i) {
        if (!strcmp(wanted[j],ext[i].extensionName)) { enabled[enabled_count++]=wanted[j]; portable|=j==0; break; }
    }
    free(ext);
    if (validate && (enabled_count==0 || strcmp(enabled[enabled_count-1],VK_EXT_DEBUG_UTILS_EXTENSION_NAME))) return 1;
    const char *validation_layer="VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT debug={.sType=VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
        .messageSeverity=VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        .messageType=VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
        .pfnUserCallback=validation_message};
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.pApplicationName="Tezhip tile",.apiVersion=VK_API_VERSION_1_0};
    VkInstanceCreateInfo create={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app,
        .pNext=validate?&debug:NULL,.enabledExtensionCount=enabled_count,.ppEnabledExtensionNames=enabled,
        .enabledLayerCount=validate?1:0,.ppEnabledLayerNames=&validation_layer,.flags=portable?VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR:0};
    VkInstance instance; CHECK(vkCreateInstance(&create,NULL,&instance));
    VkDebugUtilsMessengerEXT messenger=VK_NULL_HANDLE;
    if (validate) {
        PFN_vkCreateDebugUtilsMessengerEXT make=(PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance,"vkCreateDebugUtilsMessengerEXT");
        if (!make) return 1;
        CHECK(make(instance,&debug,NULL,&messenger));
    }
    uint32_t count=0; CHECK(vkEnumeratePhysicalDevices(instance,&count,NULL));
    if (!count) { fprintf(stderr,"no Vulkan device\n"); return 1; }
    VkPhysicalDevice *physical=calloc(count,sizeof(*physical));
    if (!physical) return 1;
    CHECK(vkEnumeratePhysicalDevices(instance,&count,physical));
    VkPhysicalDevice adapter=physical[0];
    const char *filter=getenv("TEZHIP_ADAPTER_CONTAINS");
    if (filter) {
        adapter=VK_NULL_HANDLE;
        for (unsigned i=0;i<count;++i) {
            VkPhysicalDeviceProperties props;
            vkGetPhysicalDeviceProperties(physical[i],&props);
            if (strstr(props.deviceName,filter)) { adapter=physical[i]; break; }
        }
    }
    free(physical);
    if (!adapter) { fprintf(stderr,"requested Vulkan adapter unavailable\n"); return 1; }
    vkGetPhysicalDeviceQueueFamilyProperties(adapter,&count,NULL);
    VkQueueFamilyProperties *families=calloc(count,sizeof(*families));
    if (!families) return 1;
    vkGetPhysicalDeviceQueueFamilyProperties(adapter,&count,families);
    uint32_t family=0;
    while (family<count && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) ++family;
    free(families); if (family==count) return 1;
    float priority=1;
    VkDeviceQueueCreateInfo queues={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=family,.queueCount=1,.pQueuePriorities=&priority};
    const char *subset="VK_KHR_portability_subset";
    CHECK(vkEnumerateDeviceExtensionProperties(adapter,NULL,&count,NULL));
    ext=calloc(count ? count : 1,sizeof(*ext)); if (!ext) return 1;
    CHECK(vkEnumerateDeviceExtensionProperties(adapter,NULL,&count,ext));
    unsigned enable_subset=0;
    for (unsigned i=0;i<count;++i) enable_subset |= !strcmp(ext[i].extensionName,subset);
    // TEZHIP_SCENE_RENDERING=1 renders the frame with dynamic rendering (VK_KHR_dynamic_rendering)
    // in place of the render pass, for the scenes recorded on one thread.
    const int rendering=getenv("TEZHIP_SCENE_RENDERING")!=NULL;
    const char *device_names[6]={subset,"VK_KHR_dynamic_rendering","VK_KHR_depth_stencil_resolve","VK_KHR_create_renderpass2",
        "VK_KHR_multiview","VK_KHR_maintenance2"};
    if (rendering) {
        for (unsigned k=1;k<6;++k) {
            unsigned found=0;
            for (unsigned i=0;i<count;++i) found |= !strcmp(ext[i].extensionName,device_names[k]);
            if (!found) { fprintf(stderr,"%s is not offered\n",device_names[k]); return 1; }
        }
    }
    const char *bindless_names[3]={subset,"VK_EXT_descriptor_indexing","VK_KHR_maintenance3"};
    if (bindless) {
        if (rendering) { fprintf(stderr,"the bindless scene takes a render pass\n"); return 2; }
        for (unsigned k=1;k<3;++k) {
            unsigned found=0;
            for (unsigned i=0;i<count;++i) found |= !strcmp(ext[i].extensionName,bindless_names[k]);
            if (!found) { fprintf(stderr,"%s is not offered\n",bindless_names[k]); return 1; }
        }
    }
    free(ext);
    VkPhysicalDeviceDynamicRenderingFeatures dynamic_rendering={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES,
        .dynamicRendering=VK_TRUE};
    VkPhysicalDeviceDescriptorIndexingFeatures indexing={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES,
        .descriptorBindingSampledImageUpdateAfterBind=VK_TRUE,.runtimeDescriptorArray=VK_TRUE};
    VkDeviceCreateInfo dc={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.pNext=rendering ? (void *)&dynamic_rendering : bindless ? (void *)&indexing : NULL,
        .queueCreateInfoCount=1,.pQueueCreateInfos=&queues,
        .enabledExtensionCount=rendering ? 5+enable_subset : bindless ? 2+enable_subset : enable_subset,
        .ppEnabledExtensionNames=bindless ? bindless_names+(enable_subset ? 0 : 1) : enable_subset || !rendering ? device_names : device_names+1};
    Gpu gpu={0}; CHECK(vkCreateDevice(adapter,&dc,NULL,&gpu.device));
    PFN_vkCmdBeginRenderingKHR begin_rendering=NULL;
    PFN_vkCmdEndRenderingKHR end_rendering=NULL;
    if (rendering) {
        begin_rendering=(PFN_vkCmdBeginRenderingKHR)vkGetDeviceProcAddr(gpu.device,"vkCmdBeginRenderingKHR");
        end_rendering=(PFN_vkCmdEndRenderingKHR)vkGetDeviceProcAddr(gpu.device,"vkCmdEndRenderingKHR");
        if (!begin_rendering || !end_rendering) return 1;
    }
    VkDevice dev=gpu.device;
    vkGetPhysicalDeviceMemoryProperties(adapter,&gpu.memory);
    VkQueue queue; vkGetDeviceQueue(dev,family,0,&queue);
    if (transfer_only) {
        int failure=check_transfer(dev,queue,family,&gpu.memory);
        vkDestroyDevice(dev,NULL);
        if (messenger) {
            PFN_vkDestroyDebugUtilsMessengerEXT drop=(PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance,"vkDestroyDebugUtilsMessengerEXT");
            drop(instance,messenger,NULL);
        }
        vkDestroyInstance(instance,NULL);
        return failure || atomic_load(&validation_errors);
    }
    float expanded[6][2];
    for (unsigned i=0;i<6;++i) memcpy(expanded[i],vertices[indices[i]],sizeof(expanded[i]));
    Buffer vb=buffer(&gpu,unindexed ? sizeof(expanded) : sizeof(vertices),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    Buffer ib=buffer(&gpu,sizeof(indices),VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    Buffer upload=buffer(&gpu,sizeof(tiles),VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    Buffer readback=buffer(&gpu,width*height*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    if (unindexed) memcpy(vb.mapped,expanded,sizeof(expanded)); else memcpy(vb.mapped,vertices,sizeof(vertices));
    memcpy(ib.mapped,indices,sizeof(indices));
    memcpy(upload.mapped,tiles,sizeof(tiles));
    choose_formats();
    Image target=image_of(&gpu,width,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,target_format);
    Image textures[2];
    for (unsigned i=0;i<2;++i) textures[i]=image_of(&gpu,2,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,texture_format);
    VkCommandPoolCreateInfo pc={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.queueFamilyIndex=family,.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VkCommandPool pool; CHECK(vkCreateCommandPool(dev,&pc,NULL,&pool));
    VkCommandBufferAllocateInfo alloc={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=pool,.commandBufferCount=1};
    VkCommandBuffer cmd; CHECK(vkAllocateCommandBuffers(dev,&alloc,&cmd));
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VkFenceCreateInfo fc={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence; CHECK(vkCreateFence(dev,&fc,NULL,&fence));
    CHECK(vkBeginCommandBuffer(cmd,&begin));
    VkBufferImageCopy region={.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1},.imageExtent={2,2,1}};
    for (unsigned i=0;i<2;++i) {
        transition(cmd,textures[i].image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,VK_ACCESS_TRANSFER_WRITE_BIT);
        region.bufferOffset=i*sizeof(tiles[0]);
        vkCmdCopyBufferToImage(cmd,upload.buffer,textures[i].image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region);
        transition(cmd,textures[i].image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
    }
    uint64_t submitted; CHECK(vkEndCommandBuffer(cmd)); submit(dev,queue,cmd,fence,&submitted);
    VkSamplerCreateInfo sc={.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,.addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    VkSampler sampler; CHECK(vkCreateSampler(dev,&sc,NULL,&sampler));
    // The bindless scene's textures past the tiles: images like the tiles, sharing one allocation.
    enum { bindless_count=4096, fillers=bindless_count-2 };
    const uint32_t bindless_slots[2]={1000,3000};
    static VkImage filler_images[fillers];
    static VkImageView filler_views[fillers];
    VkDeviceMemory filler_memory=VK_NULL_HANDLE;
    VkDescriptorPool bindless_pool=VK_NULL_HANDLE;
    VkDescriptorSet bindless_set=VK_NULL_HANDLE;
    if (bindless) {
        VkImageCreateInfo info={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,.format=texture_format,
            .extent={2,2,1},.mipLevels=1,.arrayLayers=1,.samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_OPTIMAL,
            .usage=VK_IMAGE_USAGE_SAMPLED_BIT};
        VkMemoryRequirements req={0};
        for (unsigned k=0;k<fillers;++k) CHECK(vkCreateImage(dev,&info,NULL,&filler_images[k]));
        vkGetImageMemoryRequirements(dev,filler_images[0],&req);
        const VkDeviceSize step=(req.size+req.alignment-1)/req.alignment*req.alignment;
        req.size=step*fillers;
        filler_memory=allocate(&gpu,req,0);
        for (unsigned k=0;k<fillers;++k) {
            CHECK(vkBindImageMemory(dev,filler_images[k],filler_memory,k*step));
            VkImageViewCreateInfo view={.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,.image=filler_images[k],
                .viewType=VK_IMAGE_VIEW_TYPE_2D,.format=texture_format,.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
            CHECK(vkCreateImageView(dev,&view,NULL,&filler_views[k]));
        }
    }
    VkDescriptorSetLayout set_layouts[3];
    VkDescriptorType types[3]={VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,VK_DESCRIPTOR_TYPE_SAMPLER};
    unsigned uniform_set=split ? 0 : 1;
    if (tinted) types[uniform_set]=dynamic ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    uint32_t nlayouts=split ? 3 : tinted ? 2 : 1;
    if (materials) {
        VkDescriptorSetLayoutBinding bindings[3]={
            {.binding=0,.descriptorType=mixed ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                .descriptorCount=1,.stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT},
            {.binding=1,.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,.descriptorCount=1,.stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT},
            {.binding=2,.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.descriptorCount=1,.stageFlags=VK_SHADER_STAGE_VERTEX_BIT}};
        VkDescriptorSetLayoutCreateInfo lc={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.bindingCount=3,.pBindings=bindings};
        CHECK(vkCreateDescriptorSetLayout(dev,&lc,NULL,&set_layouts[0]));
    }
    if (bindless) {
        VkDescriptorSetLayoutBinding bindings[2]={
            {.binding=0,.descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,.descriptorCount=bindless_count,.stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT},
            {.binding=1,.descriptorType=VK_DESCRIPTOR_TYPE_SAMPLER,.descriptorCount=1,.stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT}};
        const VkDescriptorBindingFlags flags[2]={VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT,0};
        VkDescriptorSetLayoutBindingFlagsCreateInfo flags_info={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
            .bindingCount=2,.pBindingFlags=flags};
        VkDescriptorSetLayoutCreateInfo lc={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,.pNext=&flags_info,
            .flags=VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT,.bindingCount=2,.pBindings=bindings};
        CHECK(vkCreateDescriptorSetLayout(dev,&lc,NULL,&set_layouts[0]));
        VkDescriptorPoolSize bindless_sizes[2]={{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,bindless_count},{VK_DESCRIPTOR_TYPE_SAMPLER,1}};
        VkDescriptorPoolCreateInfo pc={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.flags=VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT,
            .maxSets=1,.poolSizeCount=2,.pPoolSizes=bindless_sizes};
        CHECK(vkCreateDescriptorPool(dev,&pc,NULL,&bindless_pool));
        VkDescriptorSetAllocateInfo da={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,.descriptorPool=bindless_pool,
            .descriptorSetCount=1,.pSetLayouts=&set_layouts[0]};
        CHECK(vkAllocateDescriptorSets(dev,&da,&bindless_set));
        VkDescriptorImageInfo *infos=calloc(bindless_count,sizeof *infos);
        if (!infos) return 1;
        for (unsigned k=0,filler=0;k<bindless_count;++k) {
            VkImageView view=k==bindless_slots[0] ? textures[0].view : k==bindless_slots[1] ? textures[1].view : filler_views[filler++];
            infos[k]=(VkDescriptorImageInfo){VK_NULL_HANDLE,view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        }
        VkDescriptorImageInfo sampler_info={sampler,VK_NULL_HANDLE,VK_IMAGE_LAYOUT_UNDEFINED};
        VkWriteDescriptorSet writes[2]={
            {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=bindless_set,.dstBinding=0,.descriptorCount=bindless_count,
                .descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,.pImageInfo=infos},
            {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=bindless_set,.dstBinding=1,.descriptorCount=1,
                .descriptorType=VK_DESCRIPTOR_TYPE_SAMPLER,.pImageInfo=&sampler_info}};
        vkUpdateDescriptorSets(dev,2,writes,0,NULL);
        free(infos);
    }
    for (unsigned i=0; i<(materials || bindless ? 0 : nlayouts); ++i) {
        VkDescriptorSetLayoutBinding binding={.binding=0,.descriptorType=types[i],.descriptorCount=1,.stageFlags=VK_SHADER_STAGE_FRAGMENT_BIT};
        VkDescriptorSetLayoutCreateInfo lc={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount=(split && i==0 && !tinted)?0:1,.pBindings=&binding};
        CHECK(vkCreateDescriptorSetLayout(dev,&lc,NULL,&set_layouts[i]));
    }
    VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,materials ? 256 : 2},{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,2},
        {VK_DESCRIPTOR_TYPE_SAMPLER,2},{dynamic ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,materials ? 512 : 256},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,256}};
    VkDescriptorPoolCreateInfo dp={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,.maxSets=tinted || materials ? 260 : 4,
        .poolSizeCount=mixed ? 5 : tinted || materials ? 4 : 3,.pPoolSizes=sizes};
    VkDescriptorPool descriptor_pool; CHECK(vkCreateDescriptorPool(dev,&dp,NULL,&descriptor_pool));
    VkDescriptorSet sets[2][2];
    for (unsigned side=0; side<(materials || bindless ? 0u : 2u); ++side) {
        VkDescriptorSetAllocateInfo da={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,.descriptorPool=descriptor_pool,
            .descriptorSetCount=split?2:1,.pSetLayouts=&set_layouts[split?1:0]};
        CHECK(vkAllocateDescriptorSets(dev,&da,sets[side]));
        VkDescriptorImageInfo desc={sampler,textures[side].view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        for (unsigned j=0; j<da.descriptorSetCount; ++j) {
            VkWriteDescriptorSet write={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=sets[side][j],.descriptorCount=1,
                .descriptorType=types[j+(split?1:0)],.pImageInfo=&desc};
            vkUpdateDescriptorSets(dev,1,&write,0,NULL);
        }
    }
    Buffer uniforms={0};
    VkDescriptorSet constants[256];
    uint32_t dynamic_offsets[256];
    if (materials) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(adapter,&props);
        VkDeviceSize stride=props.limits.minUniformBufferOffsetAlignment;
        if (stride<sizeof(Material)) stride=sizeof(Material);
        // 256 materials, then the identity transform: scale (1, 1), offset (0, 0).
        uniforms=buffer(&gpu,257*stride,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        float *transform=(float *)((uint8_t *)uniforms.mapped+256*stride);
        transform[0]=transform[1]=1; transform[2]=transform[3]=0;
        for (unsigned i=0;i<256;++i) {
            Material *material=(Material *)((uint8_t *)uniforms.mapped+i*stride);
            // Even draws are untinted: the tile's own colors.
            if (i%2) scene_tint(i,material);
            else { memset(material,0,sizeof(*material)); for (unsigned c=0;c<4;++c) material->rgba[c]=1; }
            // Mixed: one set per texture, its material binding at material 0, moved by offsets.
            dynamic_offsets[i]=(uint32_t)(i*stride);
            unsigned texture_of=scene_batch(scene,draws,i).texture;
            if (mixed && i>=2) { constants[i]=constants[texture_of]; continue; }
            VkDescriptorSetAllocateInfo alloc={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                .descriptorPool=descriptor_pool,.descriptorSetCount=1,.pSetLayouts=&set_layouts[0]};
            CHECK(vkAllocateDescriptorSets(dev,&alloc,&constants[i]));
            VkDescriptorBufferInfo infos[2]={{uniforms.buffer,mixed ? 0 : i*stride,sizeof(Material)},{uniforms.buffer,256*stride,16}};
            VkDescriptorImageInfo texture={sampler,textures[mixed ? i : texture_of].view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet writes[3]={
                {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=constants[i],.dstBinding=0,.descriptorCount=1,
                    .descriptorType=mixed ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.pBufferInfo=&infos[0]},
                {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=constants[i],.dstBinding=1,.descriptorCount=1,
                    .descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,.pImageInfo=&texture},
                {.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=constants[i],.dstBinding=2,.descriptorCount=1,
                    .descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.pBufferInfo=&infos[1]}};
            vkUpdateDescriptorSets(dev,3,writes,0,NULL);
        }
    }
    if (tinted) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(adapter,&props);
        VkDeviceSize stride=props.limits.minUniformBufferOffsetAlignment;
        if (stride<sizeof(Material)) stride=sizeof(Material);
        uniforms=buffer(&gpu,256*stride,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        for (unsigned i=0;i<256;++i) {
            scene_tint(i,(Material *)((uint8_t *)uniforms.mapped+i*stride));
            dynamic_offsets[i]=(uint32_t)(i*stride);
            // The dynamic scene's one set covers the first material; offsets move it.
            if (dynamic && i) { constants[i]=constants[0]; continue; }
            VkDescriptorSetAllocateInfo alloc={.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                .descriptorPool=descriptor_pool,.descriptorSetCount=1,.pSetLayouts=&set_layouts[uniform_set]};
            CHECK(vkAllocateDescriptorSets(dev,&alloc,&constants[i]));
            VkDescriptorBufferInfo info={uniforms.buffer,i*stride,sizeof(Material)};
            VkWriteDescriptorSet write={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=constants[i],
                .descriptorCount=1,.descriptorType=types[uniform_set],.pBufferInfo=&info};
            vkUpdateDescriptorSets(dev,1,&write,0,NULL);
        }
    }
    VkAttachmentDescription attachment={.format=target_format,.samples=VK_SAMPLE_COUNT_1_BIT,
        .loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR,.storeOp=VK_ATTACHMENT_STORE_OP_STORE,.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE,
        .stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE,.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED,.finalLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference color={0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass={.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS,.colorAttachmentCount=1,.pColorAttachments=&color};
    VkRenderPassCreateInfo rc={.sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,.attachmentCount=1,.pAttachments=&attachment,.subpassCount=1,.pSubpasses=&subpass};
    VkRenderPass render; CHECK(vkCreateRenderPass(dev,&rc,NULL,&render));
    VkFramebufferCreateInfo bc={.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,.renderPass=render,.attachmentCount=1,.pAttachments=&target.view,
        .width=width,.height=height,.layers=1};
    VkFramebuffer fb; CHECK(vkCreateFramebuffer(dev,&bc,NULL,&fb));
    // The transform, the tint and (bindless) the texture's index.
    VkPushConstantRange push_range={VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,bindless ? 36 : 32};
    VkPipelineLayoutCreateInfo plc={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.setLayoutCount=nlayouts,.pSetLayouts=set_layouts,
        .pushConstantRangeCount=pushed ? 1 : 0,.pPushConstantRanges=&push_range};
    VkPipelineLayout pl; CHECK(vkCreatePipelineLayout(dev,&plc,NULL,&pl));
    // TEZHIP_SPECIALIZE=1 gives the fragment stage specialized.frag's values: invert false,
    // gain 1 and scale 2, leaving constant 2 at its default.
    struct { VkBool32 invert; float gain; int32_t scale; } specialized_values={VK_FALSE,1.0f,2};
    VkSpecializationMapEntry specialized_entries[3]={{0,0,sizeof(VkBool32)},{1,4,sizeof(float)},{3,8,sizeof(int32_t)}};
    VkSpecializationInfo specialization={3,specialized_entries,sizeof specialized_values,&specialized_values};
    int specialize=getenv("TEZHIP_SPECIALIZE")!=NULL;
    VkPipelineShaderStageCreateInfo stages[2]={
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_VERTEX_BIT,.module=shader(dev,argv[2]),.pName="main"},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_FRAGMENT_BIT,.module=shader(dev,argv[3]),.pName="main",
         .pSpecializationInfo=specialize ? &specialization : NULL}};
    VkVertexInputBindingDescription vertex_binding={0,sizeof(vertices[0]),VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attr={0,0,VK_FORMAT_R32G32_SFLOAT,0};
    VkPipelineVertexInputStateCreateInfo vi={.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,.vertexBindingDescriptionCount=1,
        .pVertexBindingDescriptions=&vertex_binding,.vertexAttributeDescriptionCount=1,.pVertexAttributeDescriptions=&attr};
    VkPipelineInputAssemblyStateCreateInfo ia={.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkViewport viewport={0,0,width,height,0,1};
    VkPipelineViewportStateCreateInfo vp={.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,.viewportCount=1,.pViewports=&viewport,.scissorCount=1};
    VkPipelineRasterizationStateCreateInfo rs={.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,.lineWidth=1};
    VkPipelineMultisampleStateCreateInfo ms={.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState blend={.colorWriteMask=15};
    VkPipelineColorBlendStateCreateInfo cb={.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,.attachmentCount=1,.pAttachments=&blend};
    VkDynamicState state=VK_DYNAMIC_STATE_SCISSOR;
    VkPipelineDynamicStateCreateInfo dyn={.sType=VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,.dynamicStateCount=1,.pDynamicStates=&state};
    VkPipelineRenderingCreateInfo pipeline_rendering={.sType=VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,.colorAttachmentCount=1,
        .pColorAttachmentFormats=&target_format};
    VkGraphicsPipelineCreateInfo gc={.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,.pNext=rendering ? &pipeline_rendering : NULL,
        .stageCount=2,.pStages=stages,.pVertexInputState=&vi,.pInputAssemblyState=&ia,.pViewportState=&vp,.pRasterizationState=&rs,
        .pMultisampleState=&ms,.pColorBlendState=&cb,.pDynamicState=&dyn,.layout=pl,.renderPass=rendering ? VK_NULL_HANDLE : render};
    // The pipeline goes through a pipeline cache, whose data must be at least the header
    // (VkPipelineCacheHeaderVersionOne) naming this device: size, version 1, vendor, device, UUID.
    VkPipelineCacheCreateInfo cache_info={.sType=VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    VkPipelineCache cache; CHECK(vkCreatePipelineCache(dev,&cache_info,NULL,&cache));
    VkPipeline pipeline; CHECK(vkCreateGraphicsPipelines(dev,cache,1,&gc,NULL,&pipeline));
    {
        size_t size=0; CHECK(vkGetPipelineCacheData(dev,cache,&size,NULL));
        size_t short_size=8; uint8_t header[32];
        if (size<32 || vkGetPipelineCacheData(dev,cache,&short_size,header)!=VK_INCOMPLETE) {
            fprintf(stderr,"pipeline cache data: %zu bytes, or a short buffer did not give VK_INCOMPLETE\n",size); return 1;
        }
        uint8_t *data=malloc(size); CHECK(vkGetPipelineCacheData(dev,cache,&size,data));
        uint32_t words[4]; memcpy(words,data,sizeof words);
        VkPhysicalDeviceProperties props; vkGetPhysicalDeviceProperties(adapter,&props);
        if (words[0]!=32 || words[1]!=VK_PIPELINE_CACHE_HEADER_VERSION_ONE || words[2]!=props.vendorID || words[3]!=props.deviceID ||
            memcmp(data+16,props.pipelineCacheUUID,VK_UUID_SIZE)) {
            fprintf(stderr,"pipeline cache header does not name the device\n"); return 1;
        }
        VkPipelineCache merged; CHECK(vkCreatePipelineCache(dev,&cache_info,NULL,&merged));
        CHECK(vkMergePipelineCaches(dev,merged,1,&cache));
        vkDestroyPipelineCache(dev,merged,NULL);
        free(data);
    }
    vkDestroyPipelineCache(dev,cache,NULL);
    VkPipeline transformed=VK_NULL_HANDLE;
    VkPipelineShaderStageCreateInfo transform_stages[2]={stages[0],stages[1]};
    int result;
    if (scene==Threaded) {
        if (rendering) { fprintf(stderr,"TEZHIP_SCENE_RENDERING takes the scenes recorded on one thread\n"); return 2; }
        const char *value=getenv("TEZHIP_SCENE_THREADS");
        unsigned lists=value ? (unsigned)strtoul(value,NULL,10) : 4;
        if (lists<1 || lists>8) { fprintf(stderr,"TEZHIP_SCENE_THREADS must be 1 to 8\n"); return 2; }
        attachment.loadOp=VK_ATTACHMENT_LOAD_OP_LOAD;
        attachment.initialLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkRenderPass load; CHECK(vkCreateRenderPass(dev,&rc,NULL,&load));
        ThreadList recorded[8]={{0}};
        VkCommandPool pools[8];
        for (unsigned k=0;k<lists;++k) {
            CHECK(vkCreateCommandPool(dev,&pc,NULL,&pools[k]));
            VkCommandBufferAllocateInfo info={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=pools[k],.commandBufferCount=1};
            CHECK(vkAllocateCommandBuffers(dev,&info,&recorded[k].command));
            recorded[k].first=k*256/lists; recorded[k].end=(k+1)*256/lists;
        }
        ThreadScene state={render,load,fb,pipeline,pl,vb.buffer,ib.buffer,readback.buffer,target.image,sets,draws,0,lists,recorded};
        ThreadCrew crew={PTHREAD_MUTEX_INITIALIZER,PTHREAD_COND_INITIALIZER,PTHREAD_COND_INITIALIZER,0,0,0,&state};
        ThreadWorker workers[8]; pthread_t threads[8];
        for (unsigned k=1;k<lists;++k) {
            workers[k]=(ThreadWorker){&crew,k};
            if (pthread_create(&threads[k],NULL,thread_worker,&workers[k])) abort();
        }
        for (unsigned frame=0;frame<12;++frame) {
            uint64_t started=tick();
            if (pthread_mutex_lock(&crew.mutex)) abort();
            state.frame=frame; ++crew.generation; crew.remaining=lists-1;
            if (pthread_cond_broadcast(&crew.start) || pthread_mutex_unlock(&crew.mutex)) abort();
            recorded[0].status=record_list(&state,0);
            if (pthread_mutex_lock(&crew.mutex)) abort();
            while (crew.remaining) if (pthread_cond_wait(&crew.done,&crew.mutex)) abort();
            if (pthread_mutex_unlock(&crew.mutex)) abort();
            for (unsigned k=0;k<lists;++k) if (recorded[k].status) { fprintf(stderr,"recording list %u failed\n",k); return 1; }
            VkCommandBuffer commands[8];
            for (unsigned k=0;k<lists;++k) commands[k]=recorded[k].command;
            uint64_t recorded_at=tick();
            VkSubmitInfo info={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=lists,.pCommandBuffers=commands};
            CHECK(vkQueueSubmit(queue,1,&info,fence));
            uint64_t submitted_at=tick();
            CHECK(vkWaitForFences(dev,1,&fence,VK_TRUE,10000000000ull)); CHECK(vkResetFences(dev,1,&fence));
            if (frame>0 && frame<11) printf("%s,%lu,%" PRIu64 ",%" PRIu64 "\n",argv[1],draws,recorded_at-started,submitted_at-recorded_at);
        }
        if (pthread_mutex_lock(&crew.mutex)) abort();
        crew.quit=1;
        if (pthread_cond_broadcast(&crew.start) || pthread_mutex_unlock(&crew.mutex)) abort();
        for (unsigned k=1;k<lists;++k) if (pthread_join(threads[k],NULL)) abort();
        unswap(readback.mapped,(size_t)width*height*4);
        result=check_pixels(readback.mapped,width*4,256,scene);
        for (unsigned k=0;k<lists;++k) vkDestroyCommandPool(dev,pools[k],NULL);
        vkDestroyRenderPass(dev,load,NULL);
        goto teardown;
    }
    if (materials) {
        transform_stages[0].module=shader(dev,argv[5]);
        gc.pStages=transform_stages;
        CHECK(vkCreateGraphicsPipelines(dev,VK_NULL_HANDLE,1,&gc,NULL,&transformed));
    }
    VkClearValue clear={0};
    VkRenderPassBeginInfo rp={.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,.renderPass=render,.framebuffer=fb,
        .renderArea={{0,0},{width,height}},.clearValueCount=1,.pClearValues=&clear};
    VkRenderingAttachmentInfo rendered={.sType=VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,.imageView=target.view,
        .imageLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR,.storeOp=VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue=clear};
    VkRenderingInfo ri={.sType=VK_STRUCTURE_TYPE_RENDERING_INFO,.renderArea={{0,0},{width,height}},.layerCount=1,.colorAttachmentCount=1,
        .pColorAttachments=&rendered};
    VkDeviceSize offset=0;
    for (unsigned frame=0;frame<12;++frame) {
        uint64_t started=tick();
        CHECK(vkResetCommandBuffer(cmd,0)); CHECK(vkBeginCommandBuffer(cmd,&begin));
        if (rendering) {
            // The render pass's own transition from an undefined layout, which dynamic rendering leaves to the application.
            transition(cmd,target.image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,0,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
            begin_rendering(cmd,&ri);
        } else vkCmdBeginRenderPass(cmd,&rp,VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
        vkCmdBindVertexBuffers(cmd,0,1,&vb.buffer,&offset);
        vkCmdBindIndexBuffer(cmd,ib.buffer,0,VK_INDEX_TYPE_UINT16);
        const float identity[4]={1,1,0,0};
        if (pushed) vkCmdPushConstants(cmd,pl,push_range.stageFlags,0,sizeof(identity),identity);
        if (bindless) vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pl,0,1,&bindless_set,0,NULL);
        for (unsigned i=0;i<batch_count(scene,draws);++i) {
            if (pushed) {
                Material material;
                scene_tint(i,&material);
                vkCmdPushConstants(cmd,pl,push_range.stageFlags,16,sizeof(material.rgba),material.rgba);
            }
            if (bindless) {
                const uint32_t slot=bindless_slots[scene_batch(scene,draws,i).texture];
                vkCmdPushConstants(cmd,pl,push_range.stageFlags,32,sizeof slot,&slot);
            }
            if (tinted) vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pl,uniform_set,1,&constants[i],
                dynamic ? 1 : 0,dynamic ? &dynamic_offsets[i] : NULL);
            if (materials) {
                vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,i%2 ? transformed : pipeline);
                vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pl,0,1,&constants[i],mixed ? 1 : 0,
                    mixed ? &dynamic_offsets[i] : NULL);
            }
            SceneBatch batch=scene_batch(scene,draws,i);
            VkRect2D rect={{(int)batch.x,(int)batch.y},{batch.w,batch.h}};
            vkCmdSetScissor(cmd,0,1,&rect);
            if (!materials && !bindless && (!i || scene!=ScissorOnly))
                vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pl,split?1:0,split?2:1,sets[batch.texture],0,NULL);
            for (unsigned long draw=0;draw<batch.repeats;++draw) {
                if (unindexed) vkCmdDraw(cmd,6,1,0,0); else vkCmdDrawIndexed(cmd,6,1,0,0,0);
            }
        }
        if (rendering) end_rendering(cmd); else vkCmdEndRenderPass(cmd);
        if (frame==11) {
            transition(cmd,target.image,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
            region.bufferOffset=0; region.imageExtent=(VkExtent3D){width,height,1};
            vkCmdCopyImageToBuffer(cmd,target.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback.buffer,1,&region);
            VkMemoryBarrier host={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT};
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,NULL,0,NULL);
        }
        CHECK(vkEndCommandBuffer(cmd)); uint64_t recorded=tick();
        if (guest) guest_submit(session,dev,queue,cmd,fence,frame==1,&submitted);
        else submit(dev,queue,cmd,fence,&submitted);
        if (frame>0 && frame<11)
            printf("%s,%lu,%" PRIu64 ",%" PRIu64 "\n",argv[1],draws,recorded-started,submitted-recorded);
    }
    if (guest && tezhip_session_close_v1(session)!=TEZHIP_COMPLETE) return 1;
    unswap(readback.mapped,(size_t)width*height*4);
    if (decoded && scene!=Batched) { fprintf(stderr,"srgb_decode checks the plain tile scene only\n"); return 2; }
    result=decoded ? check_decoded(readback.mapped,draws) : check_pixels(readback.mapped,width*4,draws,scene);
teardown:
    // Vulkan requires every child object destroyed before its device and instance.
    vkDestroyFence(dev,fence,NULL); vkDestroyCommandPool(dev,pool,NULL);
    vkDestroyPipeline(dev,pipeline,NULL); vkDestroyPipelineLayout(dev,pl,NULL);
    for (unsigned i=0;i<2;++i) vkDestroyShaderModule(dev,stages[i].module,NULL);
    if (materials) { vkDestroyPipeline(dev,transformed,NULL); vkDestroyShaderModule(dev,transform_stages[0].module,NULL); }
    vkDestroyFramebuffer(dev,fb,NULL); vkDestroyRenderPass(dev,render,NULL);
    vkDestroyDescriptorPool(dev,descriptor_pool,NULL); for (unsigned i=0;i<nlayouts;++i) vkDestroyDescriptorSetLayout(dev,set_layouts[i],NULL); vkDestroySampler(dev,sampler,NULL);
    if (bindless) {
        vkDestroyDescriptorPool(dev,bindless_pool,NULL);
        for (unsigned k=0;k<fillers;++k) { vkDestroyImageView(dev,filler_views[k],NULL); vkDestroyImage(dev,filler_images[k],NULL); }
        vkFreeMemory(dev,filler_memory,NULL);
    }
    Image images[]={target,textures[0],textures[1]};
    for (unsigned i=0;i<3;++i) {
        vkDestroyImageView(dev,images[i].view,NULL); vkDestroyImage(dev,images[i].image,NULL); vkFreeMemory(dev,images[i].memory,NULL);
    }
    Buffer buffers[]={ib,vb,upload,readback,uniforms};
    for (unsigned i=0;i<(tinted || materials ? 5u : 4u);++i) {
        vkUnmapMemory(dev,buffers[i].memory); vkDestroyBuffer(dev,buffers[i].buffer,NULL); vkFreeMemory(dev,buffers[i].memory,NULL);
    }
    vkDestroyDevice(dev,NULL);
    if (messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT drop=(PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance,"vkDestroyDebugUtilsMessengerEXT");
        drop(instance,messenger,NULL);
    }
    vkDestroyInstance(instance,NULL); return result || atomic_load(&validation_errors);
}
