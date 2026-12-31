// Probe: Metal's decode of a BC7 block of reserved mode 8 (first byte 0x00). Apple M2 Pro, macOS 26.3:
// opaque black (0, 0, 0, 1), where D3D decodes such a block as (0, 0, 0, 0).
// Standalone: clang -fobjc-arc -framework Metal -framework Foundation tests/d3d11/bc7_reserved_probe.m -o bc7_reserved_probe
#import <Metal/Metal.h>
#include <stdio.h>
int main(void) {
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBC7_RGBAUnorm width:4 height:4 mipmapped:NO];
    d.usage = MTLTextureUsageShaderRead; d.storageMode = MTLStorageModeShared;
    id<MTLTexture> t = [dev newTextureWithDescriptor:d];
    unsigned char block[16] = {0x00, 0x58, 0x2a, 0x98, 0x83, 0x49, 0xab, 0x9c, 0x79, 0x95, 0xa0, 0xc6, 0xfe, 0x2b, 0x7f, 0x5f};
    [t replaceRegion:MTLRegionMake2D(0, 0, 4, 4) mipmapLevel:0 withBytes:block bytesPerRow:16];
    NSString *src = @"#include <metal_stdlib>\nusing namespace metal;\n"
        "kernel void k(texture2d<float> t [[texture(0)]], device float4 *o [[buffer(0)]]) { o[0] = t.read(uint2(1, 1)); }\n";
    NSError *e = nil;
    id<MTLLibrary> lib = [dev newLibraryWithSource:src options:nil error:&e];
    id<MTLComputePipelineState> p = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
    id<MTLBuffer> out = [dev newBufferWithLength:16 options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> cb = [[dev newCommandQueue] commandBuffer];
    id<MTLComputeCommandEncoder> c = [cb computeCommandEncoder];
    [c setComputePipelineState:p]; [c setTexture:t atIndex:0]; [c setBuffer:out offset:0 atIndex:0];
    [c dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)]; [c endEncoding];
    [cb commit]; [cb waitUntilCompleted];
    float *f = out.contents;
    printf("reserved-mode BC7 texel: %g %g %g %g\n", f[0], f[1], f[2], f[3]);
    return 0;
}
