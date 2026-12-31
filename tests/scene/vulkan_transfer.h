#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

// Exercises VkBuffer binding offsets, copy offsets, fence reset, a binary
// semaphore and command-buffer replay through the public loader.
static int check_transfer(VkDevice dev, VkQueue queue, unsigned family,
                          const VkPhysicalDeviceMemoryProperties *props) {
    VkBuffer buffers[3];
    VkDeviceSize offsets[3], total=32;
    uint32_t mask=UINT32_MAX;
    for (unsigned i=0;i<3;++i) {
        VkBufferCreateInfo info={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.size=128,
            .usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        CHECK(vkCreateBuffer(dev,&info,NULL,&buffers[i]));
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(dev,buffers[i],&req);
        offsets[i]=(total+req.alignment-1)&~(req.alignment-1);
        total=offsets[i]+req.size; mask&=req.memoryTypeBits;
    }
    unsigned type=0;
    const uint32_t needed=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    while (type<props->memoryTypeCount && (!(mask&(1u<<type)) || (props->memoryTypes[type].propertyFlags&needed)!=needed)) ++type;
    if (type==props->memoryTypeCount) return 1;
    VkMemoryAllocateInfo alloc={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=total,.memoryTypeIndex=type};
    VkDeviceMemory memory;
    CHECK(vkAllocateMemory(dev,&alloc,NULL,&memory));
    for (unsigned i=0;i<3;++i) CHECK(vkBindBufferMemory(dev,buffers[i],memory,offsets[i]));
    void *mapped; CHECK(vkMapMemory(dev,memory,0,VK_WHOLE_SIZE,0,&mapped));
    uint8_t *bytes=mapped;
    // The image check below begins commands[0] again, which needs the reset flag.
    VkCommandPoolCreateInfo pc={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex=family};
    VkCommandPool pool; CHECK(vkCreateCommandPool(dev,&pc,NULL,&pool));
    VkCommandBufferAllocateInfo ac={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=pool,.commandBufferCount=2};
    VkCommandBuffer commands[2]; CHECK(vkAllocateCommandBuffers(dev,&ac,commands));
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VkBufferCopy regions[2]={{8,20,64},{20,4,64}};
    for (unsigned i=0;i<2;++i) {
        CHECK(vkBeginCommandBuffer(commands[i],&begin));
        vkCmdCopyBuffer(commands[i],buffers[i],buffers[i+1],1,&regions[i]);
        if (i==1) {
            VkMemoryBarrier host={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT};
            vkCmdPipelineBarrier(commands[i],VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,NULL,0,NULL);
        }
        CHECK(vkEndCommandBuffer(commands[i]));
    }
    VkFenceCreateInfo fc={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,.flags=VK_FENCE_CREATE_SIGNALED_BIT};
    VkFence fence; CHECK(vkCreateFence(dev,&fc,NULL,&fence));
    VkSemaphoreCreateInfo sc={.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore semaphore; CHECK(vkCreateSemaphore(dev,&sc,NULL,&semaphore));
    VkPipelineStageFlags transfer=VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo one={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&commands[0],
        .signalSemaphoreCount=1,.pSignalSemaphores=&semaphore};
    VkSubmitInfo two={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&commands[1],
        .waitSemaphoreCount=1,.pWaitSemaphores=&semaphore,.pWaitDstStageMask=&transfer};
    for (unsigned pass=0;pass<3;++pass) {
        CHECK(vkGetFenceStatus(dev,fence)); CHECK(vkResetFences(dev,1,&fence));
        if (vkGetFenceStatus(dev,fence)!=VK_NOT_READY || vkWaitForFences(dev,1,&fence,VK_TRUE,0)!=VK_TIMEOUT) return 1;
        memset(bytes,0xc5,total);
        for (unsigned i=0;i<64;++i) bytes[offsets[0]+8+i]=(uint8_t)(i+71*pass);
        CHECK(vkQueueSubmit(queue,1,&one,VK_NULL_HANDLE));
        CHECK(vkQueueSubmit(queue,1,&two,fence));
        CHECK(vkWaitForFences(dev,1,&fence,VK_TRUE,10000000000ull));
        for (unsigned i=0;i<128;++i) {
            unsigned expected=i>=4 && i<68 ? (uint8_t)(i-4+71*pass):0xc5;
            if (bytes[offsets[2]+i]!=expected) return 1;
        }
    }
    // An image copy: upload a 4x4 pattern to one image, copy a 2x3 region into another
    // at an offset, and read the second back.
    VkImage images[2]; VkDeviceMemory image_memory[2];
    for (unsigned i=0;i<2;++i) {
        VkImageCreateInfo info={.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,.imageType=VK_IMAGE_TYPE_2D,
            .format=VK_FORMAT_R8G8B8A8_UNORM,.extent={4,4,1},.mipLevels=1,.arrayLayers=1,.samples=VK_SAMPLE_COUNT_1_BIT,
            .tiling=VK_IMAGE_TILING_OPTIMAL,.usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT};
        CHECK(vkCreateImage(dev,&info,NULL,&images[i]));
        VkMemoryRequirements req; vkGetImageMemoryRequirements(dev,images[i],&req);
        unsigned kind=0;
        while (kind<props->memoryTypeCount && !(req.memoryTypeBits&(1u<<kind))) ++kind;
        if (kind==props->memoryTypeCount) return 1;
        VkMemoryAllocateInfo info2={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.allocationSize=req.size,.memoryTypeIndex=kind};
        CHECK(vkAllocateMemory(dev,&info2,NULL,&image_memory[i]));
        CHECK(vkBindImageMemory(dev,images[i],image_memory[i],0));
    }
    for (unsigned i=0;i<64;++i) bytes[offsets[0]+i]=(uint8_t)(3*i+1);
    memset(bytes+offsets[2],0,64);
    VkImageSubresourceLayers layers={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    VkImageSubresourceRange range={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    CHECK(vkBeginCommandBuffer(commands[0],&begin));
    for (unsigned i=0;i<2;++i) {
        VkImageMemoryBarrier to_dst={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,
            .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.image=images[i],.subresourceRange=range};
        vkCmdPipelineBarrier(commands[0],VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,NULL,0,NULL,1,&to_dst);
    }
    // Buffer offsets are within each buffer; `offsets` place the buffers in memory.
    VkBufferImageCopy whole={.bufferOffset=0,.imageSubresource=layers,.imageExtent={4,4,1}};
    vkCmdCopyBufferToImage(commands[0],buffers[0],images[0],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&whole);
    // Clear the second image by uploading zeros, so unwritten texels read back as 0.
    VkBufferImageCopy zeros={.bufferOffset=0,.imageSubresource=layers,.imageExtent={4,4,1}};
    vkCmdCopyBufferToImage(commands[0],buffers[2],images[1],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&zeros);
    VkImageMemoryBarrier to_src={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.image=images[0],.subresourceRange=range};
    VkMemoryBarrier written={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT};
    vkCmdPipelineBarrier(commands[0],VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&written,0,NULL,1,&to_src);
    VkImageCopy region={.srcSubresource=layers,.srcOffset={1,0,0},.dstSubresource=layers,.dstOffset={2,1,0},.extent={2,3,1}};
    vkCmdCopyImage(commands[0],images[0],VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,images[1],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region);
    VkImageMemoryBarrier readable={.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.image=images[1],.subresourceRange=range};
    vkCmdPipelineBarrier(commands[0],VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,NULL,0,NULL,1,&readable);
    VkBufferImageCopy back={.bufferOffset=0,.imageSubresource=layers,.imageExtent={4,4,1}};
    vkCmdCopyImageToBuffer(commands[0],images[1],VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,buffers[1],1,&back);
    VkMemoryBarrier host={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(commands[0],VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,NULL,0,NULL);
    CHECK(vkEndCommandBuffer(commands[0]));
    VkSubmitInfo copy_images={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&commands[0]};
    CHECK(vkResetFences(dev,1,&fence));
    CHECK(vkQueueSubmit(queue,1,&copy_images,fence));
    CHECK(vkWaitForFences(dev,1,&fence,VK_TRUE,10000000000ull));
    for (unsigned y=0;y<4;++y) for (unsigned x=0;x<4;++x) for (unsigned c=0;c<4;++c) {
        unsigned inside=x>=2 && x<4 && y>=1 && y<4;
        unsigned source=(y-1)*4+(x-2+1);
        uint8_t expected=inside ? (uint8_t)(3*(source*4+c)+1) : 0;
        if (bytes[offsets[1]+(y*4+x)*4+c]!=expected) {
            fprintf(stderr,"image copy texel (%u,%u) channel %u: %u, expected %u\n",x,y,c,bytes[offsets[1]+(y*4+x)*4+c],expected);
            return 1;
        }
    }
    for (unsigned i=0;i<2;++i) { vkDestroyImage(dev,images[i],NULL); vkFreeMemory(dev,image_memory[i],NULL); }
    CHECK(vkDeviceWaitIdle(dev));
    vkDestroySemaphore(dev,semaphore,NULL); vkDestroyFence(dev,fence,NULL);
    vkFreeCommandBuffers(dev,pool,2,commands); vkDestroyCommandPool(dev,pool,NULL);
    vkUnmapMemory(dev,memory);
    for (unsigned i=0;i<3;++i) vkDestroyBuffer(dev,buffers[i],NULL);
    vkFreeMemory(dev,memory,NULL);
    return 0;
}
