#import <Metal/Metal.h>
#include <stdio.h>
static const char *src =
"#include <metal_stdlib>\n using namespace metal;\n"
"struct V { float4 p [[position]]; };\n"
"vertex V vs(uint i [[vertex_id]]) { float2 q[3] = {float2(-1,-1), float2(0,-1), float2(0,3)}; V v; v.p = float4(q[i], 0, 1); return v; }\n"
"fragment float4 fs() { return float4(1,0,0,1); }\n"
"kernel void readback(texture2d_ms_array<float> t [[texture(0)]], device uint *o [[buffer(0)]], uint l [[thread_position_in_grid]]) {\n"
"  uint layer = l / 4, s = l % 4; o[l] = t.read(uint2(0,0), layer, s).r > 0.5 ? 1 : 0; o[8 + l] = t.get_num_samples(); o[16 + l] = t.get_array_size(); }\n";
int main(void) {
    @autoreleasepool {
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        NSError *e = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:@(src) options:nil error:&e];
        if (!lib) { printf("lib: %s\n", e.description.UTF8String); return 1; }
        MTLTextureDescriptor *td = [MTLTextureDescriptor new];
        td.textureType = MTLTextureType2DMultisampleArray; td.pixelFormat = MTLPixelFormatRGBA8Unorm; td.width = 1; td.height = 1;
        td.sampleCount = 4; td.arrayLength = 2; td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead; td.storageMode = MTLStorageModePrivate;
        id<MTLTexture> t = [d newTextureWithDescriptor:td];
        printf("2D MS array 4x2: %s\n", t ? "made" : "refused");
        if (!t) return 1;
        MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
        pd.vertexFunction = [lib newFunctionWithName:@"vs"]; pd.fragmentFunction = [lib newFunctionWithName:@"fs"];
        pd.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm; pd.rasterSampleCount = 4; pd.inputPrimitiveTopology = MTLPrimitiveTopologyClassTriangle;
        id<MTLRenderPipelineState> ps = [d newRenderPipelineStateWithDescriptor:pd error:&e];
        if (!ps) { printf("pipeline: %s\n", e.description.UTF8String); return 1; }
        id<MTLCommandQueue> q = [d newCommandQueue];
        id<MTLCommandBuffer> c = [q commandBuffer];
        // D3D's standard 8x pattern, 1/16 pixel offsets from the centre: samples 0-3 and 4-7.
        int pat[8][2] = {{1,-3},{-1,3},{5,1},{-3,-5},{-5,5},{-7,-1},{3,7},{7,-7}};
        for (int layer = 0; layer < 2; ++layer) {
            MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
            rp.colorAttachments[0].texture = t; rp.colorAttachments[0].slice = layer;
            rp.colorAttachments[0].loadAction = MTLLoadActionClear; rp.colorAttachments[0].clearColor = MTLClearColorMake(0,0,0,0);
            rp.colorAttachments[0].storeAction = MTLStoreActionStore; rp.renderTargetArrayLength = 0;
            MTLSamplePosition pos[4];
            for (int k = 0; k < 4; ++k) pos[k] = MTLSamplePositionMake(0.5f + pat[layer*4+k][0]/16.0f, 0.5f + pat[layer*4+k][1]/16.0f);
            [rp setSamplePositions:pos count:4];
            id<MTLRenderCommandEncoder> r = [c renderCommandEncoderWithDescriptor:rp];
            [r setRenderPipelineState:ps];
            [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            [r endEncoding];
        }
        id<MTLComputePipelineState> cp = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"readback"] error:&e];
        id<MTLBuffer> out = [d newBufferWithLength:24*4 options:MTLResourceStorageModeShared];
        id<MTLComputeCommandEncoder> ce = [c computeCommandEncoder];
        [ce setComputePipelineState:cp]; [ce setTexture:t atIndex:0]; [ce setBuffer:out offset:0 atIndex:0];
        [ce dispatchThreads:MTLSizeMake(8,1,1) threadsPerThreadgroup:MTLSizeMake(8,1,1)];
        [ce endEncoding];
        [c commit]; [c waitUntilCompleted];
        if (c.error) { printf("error: %s\n", c.error.description.UTF8String); return 1; }
        uint32_t *o = out.contents;
        printf("covered (x < 0.5 of the pixel): ");
        for (int k = 0; k < 8; ++k) printf("%u", o[k]);
        printf("   expected ");
        for (int k = 0; k < 8; ++k) printf("%d", pat[k][0] < 0 ? 1 : 0);
        printf("\nnum_samples %u, array_size %u\n", o[8], o[16]);
    }
    return 0;
}
