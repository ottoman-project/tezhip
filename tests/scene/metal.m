#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "tile.h"
#include <stdlib.h>
#include <time.h>

int main(int argc, char **argv) {
    @autoreleasepool {
        int translated = argc == 5;
        int split = translated && strcmp(argv[2], "spirv") != 0;
        enum SceneMode scene=scene_mode();
        unsigned long draws = argc >= 2 ? strtoul(argv[1], NULL, 10) : 2;
        if (draws < 1 || draws > 65536) return 2;
        id<MTLDevice> gpu = MTLCreateSystemDefaultDevice();
        if (!gpu) { fprintf(stderr, "Metal device unavailable\n"); return 1; }
        NSString *source = @"#include <metal_stdlib>\nusing namespace metal;\n"
            "struct V {float4 p [[position]]; float2 uv;};\n"
            "vertex V vs(uint id [[vertex_id]], device const float2 *v [[buffer(0)]]) {"
            "float2 p=v[id]; return {float4(p.x,-p.y,0,1), p*0.5f+0.5f};}\n"
            "fragment float4 ps(V v [[stage_in]], texture2d<float> tile [[texture(0)]]) {"
            "constexpr sampler s(filter::nearest,address::clamp_to_edge); return tile.sample(s,v.uv);}"
            "fragment float4 tinted(V v [[stage_in]], texture2d<float> tile [[texture(0)]], constant float4 *material [[buffer(0)]]) {"
            "constexpr sampler s(filter::nearest,address::clamp_to_edge); return tile.sample(s,v.uv)*material[1];}";
        NSError *error = nil;
        id<MTLLibrary> library = [gpu newLibraryWithSource:source options:nil error:&error];
        if (!library) { NSLog(@"%@", error); return 1; }
        MTLRenderPipelineDescriptor *pipeline = [MTLRenderPipelineDescriptor new];
        pipeline.vertexFunction = [library newFunctionWithName:@"vs"];
        pipeline.fragmentFunction = [library newFunctionWithName:scene==Tinted ? @"tinted" : @"ps"];
        if (translated) {
            NSString *vertexMSL = [NSString stringWithContentsOfFile:[NSString stringWithUTF8String:argv[3]] encoding:NSUTF8StringEncoding error:&error];
            NSString *fragmentMSL = [NSString stringWithContentsOfFile:[NSString stringWithUTF8String:argv[4]] encoding:NSUTF8StringEncoding error:&error];
            if (!vertexMSL || !fragmentMSL) { NSLog(@"%@",error); return 1; }
            id<MTLLibrary> vert = [gpu newLibraryWithSource:vertexMSL options:nil error:&error];
            if (!vert) { NSLog(@"%@",error); return 1; }
            id<MTLLibrary> frag = [gpu newLibraryWithSource:fragmentMSL options:nil error:&error];
            if (!frag) { NSLog(@"%@",error); return 1; }
            pipeline.vertexFunction = [vert newFunctionWithName:@"main0"];
            pipeline.fragmentFunction = [frag newFunctionWithName:@"main0"];
            MTLVertexDescriptor *attributes = [MTLVertexDescriptor vertexDescriptor];
            attributes.attributes[0].format = MTLVertexFormatFloat2;
            attributes.attributes[0].bufferIndex = 0;
            attributes.layouts[0].stride = sizeof(vertices[0]);
            pipeline.vertexDescriptor = attributes;
        }
        pipeline.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
        id<MTLRenderPipelineState> state = [gpu newRenderPipelineStateWithDescriptor:pipeline error:&error];
        if (!state) { NSLog(@"%@", error); return 1; }
        id<MTLBuffer> vb = [gpu newBufferWithBytes:vertices length:sizeof(vertices) options:MTLResourceStorageModeShared];
        id<MTLBuffer> ib = [gpu newBufferWithBytes:indices length:sizeof(indices) options:MTLResourceStorageModeShared];
        MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:2 height:2 mipmapped:NO];
        desc.storageMode = MTLStorageModeShared;
        desc.usage = MTLTextureUsageShaderRead;
        id<MTLTexture> textures[2];
        for (unsigned side=0; side<2; ++side) {
            textures[side] = [gpu newTextureWithDescriptor:desc];
            [textures[side] replaceRegion:MTLRegionMake2D(0,0,2,2) mipmapLevel:0 withBytes:tiles[side] bytesPerRow:8];
        }
        id<MTLBuffer> arguments[2], samplerArguments = nil;
        id<MTLSamplerState> sampler = nil;
        if (translated) {
            MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
            sd.supportArgumentBuffers = YES;
            sampler = [gpu newSamplerStateWithDescriptor:sd];
            id<MTLArgumentEncoder> textureEncoder = [pipeline.fragmentFunction newArgumentEncoderWithBufferIndex:split ? 27 : 26];
            for (unsigned side=0; side<2; ++side) {
                arguments[side] = [gpu newBufferWithLength:textureEncoder.encodedLength options:MTLResourceStorageModeShared];
                [textureEncoder setArgumentBuffer:arguments[side] offset:0];
                [textureEncoder setTexture:textures[side] atIndex:0];
                if (!split) [textureEncoder setSamplerState:sampler atIndex:1];
            }
            if (split) {
                id<MTLArgumentEncoder> se = [pipeline.fragmentFunction newArgumentEncoderWithBufferIndex:28];
                samplerArguments = [gpu newBufferWithLength:se.encodedLength options:MTLResourceStorageModeShared];
                [se setArgumentBuffer:samplerArguments offset:0]; [se setSamplerState:sampler atIndex:0];
            }
        }
        id<MTLBuffer> materials=nil, constantArgs=nil;
        NSUInteger argumentStride=0;
        unsigned constantIndex=split ? 26 : 27;
        if (scene==Tinted) {
            materials=[gpu newBufferWithLength:256*256 options:MTLResourceStorageModeShared];
            id<MTLArgumentEncoder> encoder=nil;
            if (translated) {
                encoder=[pipeline.fragmentFunction newArgumentEncoderWithBufferIndex:constantIndex];
                argumentStride=(encoder.encodedLength+255)/256*256;
                constantArgs=[gpu newBufferWithLength:256*argumentStride options:MTLResourceStorageModeShared];
            }
            for (unsigned i=0;i<256;++i) {
                scene_tint(i,(Material *)((uint8_t *)materials.contents+i*256));
                if (translated) {
                    [encoder setArgumentBuffer:constantArgs offset:i*argumentStride];
                    [encoder setBuffer:materials offset:i*256 atIndex:0];
                }
            }
        }
        desc.width = width; desc.height = height;
        desc.usage = MTLTextureUsageRenderTarget; desc.storageMode = MTLStorageModePrivate;
        id<MTLTexture> target = [gpu newTextureWithDescriptor:desc];
        id<MTLBuffer> readback = [gpu newBufferWithLength:256*height options:MTLResourceStorageModeShared];
        id<MTLCommandQueue> queue = [gpu newCommandQueue];
        if (!target || !readback || !vb || !ib || !textures[0] || !textures[1] || !queue) return 1;
        MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = target;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        for (int frame=0; frame<12; ++frame) @autoreleasepool {
            uint64_t begin = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
            id<MTLCommandBuffer> cmd = [queue commandBuffer];
            id<MTLRenderCommandEncoder> enc = [cmd renderCommandEncoderWithDescriptor:pass];
            [enc setRenderPipelineState:state]; [enc setVertexBuffer:vb offset:0 atIndex:0];
            for (unsigned i=0; i<batch_count(scene,draws); ++i) {
                if (scene==Tinted) {
                    if (translated) {
                        [enc useResource:materials usage:MTLResourceUsageRead stages:MTLRenderStageFragment];
                        [enc setFragmentBuffer:constantArgs offset:i*argumentStride atIndex:constantIndex];
                    } else [enc setFragmentBuffer:materials offset:i*256 atIndex:0];
                }
                SceneBatch batch=scene_batch(scene,draws,i);
                if (translated) {
                    [enc useResource:textures[batch.texture] usage:MTLResourceUsageRead stages:MTLRenderStageFragment];
                    [enc setFragmentBuffer:arguments[batch.texture] offset:0 atIndex:split ? 27 : 26];
                    if (split) [enc setFragmentBuffer:samplerArguments offset:0 atIndex:28];
                } else [enc setFragmentTexture:textures[batch.texture] atIndex:0];
                [enc setScissorRect:(MTLScissorRect){batch.x,batch.y,batch.w,batch.h}];
                for (unsigned long draw=0; draw<batch.repeats; ++draw)
                    [enc drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:6 indexType:MTLIndexTypeUInt16 indexBuffer:ib indexBufferOffset:0];
            }
            [enc endEncoding];
            if (frame==11) {
                id<MTLBlitCommandEncoder> blit = [cmd blitCommandEncoder];
                [blit copyFromTexture:target sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
                    sourceSize:MTLSizeMake(width,height,1) toBuffer:readback destinationOffset:0
                    destinationBytesPerRow:256 destinationBytesPerImage:256*height];
                [blit endEncoding];
            }
            uint64_t recorded = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
            [cmd commit];
            uint64_t submitted = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
            [cmd waitUntilCompleted];
            if (cmd.status != MTLCommandBufferStatusCompleted) { NSLog(@"%@",cmd.error); return 1; }
            if (frame>0 && frame<11)
                printf("metal,%lu,%llu,%llu\n",draws,recorded-begin,submitted-recorded);
        }
        return check_pixels(readback.contents,256,draws,scene);
    }
}
