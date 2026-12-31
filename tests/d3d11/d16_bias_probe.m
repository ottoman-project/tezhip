// Probe: Metal's depth bias on Depth16Unorm at z 0.5 against D3D's rule. Apple M2 Pro, macOS 26.3:
// zero and positive biases match; a negative bias lands 2 units below (-1: 32765 for D3D's 32767; -1000: 31766 for 31768).
// Standalone: clang -fobjc-arc -framework Metal -framework Foundation tests/d3d11/d16_bias_probe.m -o d16_bias_probe
#import <Metal/Metal.h>
#include <stdio.h>
int main(void) {
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    NSString *src = @"#include <metal_stdlib>\nusing namespace metal;\n"
        "vertex float4 vs(uint id [[vertex_id]]) { return float4((id & 1) ? 1.0 : -1.0, (id & 2) ? 1.0 : -1.0, 0.5, 1); }\n";
    NSError *e = nil;
    id<MTLLibrary> lib = [dev newLibraryWithSource:src options:nil error:&e];
    MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
    pd.vertexFunction = [lib newFunctionWithName:@"vs"]; pd.depthAttachmentPixelFormat = MTLPixelFormatDepth16Unorm;
    id<MTLRenderPipelineState> p = [dev newRenderPipelineStateWithDescriptor:pd error:&e];
    MTLDepthStencilDescriptor *dd = [MTLDepthStencilDescriptor new]; dd.depthCompareFunction = MTLCompareFunctionAlways; dd.depthWriteEnabled = YES;
    id<MTLDepthStencilState> ds = [dev newDepthStencilStateWithDescriptor:dd];
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth16Unorm width:4 height:4 mipmapped:NO];
    td.usage = MTLTextureUsageRenderTarget; td.storageMode = MTLStorageModePrivate;
    id<MTLTexture> t = [dev newTextureWithDescriptor:td];
    id<MTLBuffer> out = [dev newBufferWithLength:4 * 4 * 2 options:MTLResourceStorageModeShared];
    id<MTLCommandQueue> q = [dev newCommandQueue];
    float biases[] = {0, -1, -10, -1000, 1, 10};
    for (int k = 0; k < 6; k++) {
        id<MTLCommandBuffer> cb = [q commandBuffer];
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.depthAttachment.texture = t; rp.depthAttachment.loadAction = MTLLoadActionClear; rp.depthAttachment.clearDepth = 1; rp.depthAttachment.storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> r = [cb renderCommandEncoderWithDescriptor:rp];
        [r setRenderPipelineState:p]; [r setDepthStencilState:ds]; [r setDepthBias:biases[k] slopeScale:0 clamp:0];
        [r drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4]; [r endEncoding];
        id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
        [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(4,4,1) toBuffer:out destinationOffset:0 destinationBytesPerRow:8 destinationBytesPerImage:32];
        [b endEncoding]; [cb commit]; [cb waitUntilCompleted];
        unsigned v = ((unsigned short *)out.contents)[5];
        printf("bias %g: %u (D3D %u)\n", biases[k], v, (unsigned)((0.5f + biases[k] / 65535.0f) * 65535.0f + 0.5f));
    }
    return 0;
}
