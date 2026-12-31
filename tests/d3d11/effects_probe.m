// Probe: how many times Metal runs a fragment function writing device memory over a 32x32 target
// at 1, 2 and 4 samples, with no [[sample_id]] read. Apple M2 Pro, macOS 26.3: 1024, 2048 and 4096 (once a sample).
// Standalone: clang -fobjc-arc -framework Metal -framework Foundation tests/d3d11/effects_probe.m -o effects_probe
#import <Metal/Metal.h>
#include <stdio.h>
static unsigned run(id<MTLDevice> dev, NSString *body, int samples) {
    NSString *src = [NSString stringWithFormat:@"#include <metal_stdlib>\nusing namespace metal;\n"
        "struct V { float4 p [[position]]; };\n"
        "vertex V vs(uint id [[vertex_id]]) { V v; v.p = float4((id & 1) ? 3.0 : -1.0, (id & 2) ? 3.0 : -1.0, 0, 1); return v; }\n"
        "%@\n", body];
    NSError *e = nil;
    id<MTLLibrary> lib = [dev newLibraryWithSource:src options:nil error:&e];
    if (!lib) { printf("%s\n", e.description.UTF8String); return 0; }
    MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
    pd.vertexFunction = [lib newFunctionWithName:@"vs"]; pd.fragmentFunction = [lib newFunctionWithName:@"fs"];
    pd.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm; pd.rasterSampleCount = samples;
    id<MTLRenderPipelineState> p = [dev newRenderPipelineStateWithDescriptor:pd error:&e];
    if (!p) { printf("%s\n", e.description.UTF8String); return 0; }
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:32 height:32 mipmapped:NO];
    d.textureType = samples > 1 ? MTLTextureType2DMultisample : MTLTextureType2D; d.sampleCount = samples; d.usage = MTLTextureUsageRenderTarget; d.storageMode = MTLStorageModePrivate;
    id<MTLTexture> t = [dev newTextureWithDescriptor:d];
    id<MTLBuffer> counter = [dev newBufferWithLength:16 options:MTLResourceStorageModeShared];
    memset(counter.contents, 0, 16);
    id<MTLCommandQueue> q = [dev newCommandQueue];
    id<MTLCommandBuffer> cb = [q commandBuffer];
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = t; rp.colorAttachments[0].loadAction = MTLLoadActionClear; rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> r = [cb renderCommandEncoderWithDescriptor:rp];
    [r setRenderPipelineState:p]; [r setFragmentBuffer:counter offset:0 atIndex:0];
    [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3]; [r endEncoding];
    [cb commit]; [cb waitUntilCompleted];
    return ((unsigned *)counter.contents)[0];
}
int main(void) {
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    for (int n = 1; n <= 4; n *= 2)
        printf("%d samples: %u\n", n, run(dev, @"fragment float4 fs(device atomic_uint *c [[buffer(0)]]) { atomic_fetch_add_explicit(c, 1u, memory_order_relaxed); return float4(0,1,0,1); }", n));
    return 0;
}
