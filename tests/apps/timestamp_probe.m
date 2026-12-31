// Why Tezhip does not report timestamps on Metal (not built by build.yugo). On an M2 Pro with
// macOS 26 (2026-12-06):
//  - counters sample only at stage boundaries (MTLCounterSamplingPointAtStageBoundary), so a
//    timestamp needs an encoder of its own after the work before it; an encoder with no work
//    samples nothing, but an empty render pass samples its vertex stage;
//  - a counter sample buffer holds at most 4,096 samples (32 KiB), and a process at most 32 of
//    them;
//  - a blit's resolveCounters writes only sample 0's value (the others read 0), in the same
//    command buffer or a later one, to any destination offset, from shared or private buffers,
//    while resolveCounterRange on the CPU, once the command buffer completes, reads every sample.
// vkCmdCopyQueryPoolResults must copy timestamps on the GPU, so Tezhip keeps timestampValidBits 0.
// The probe stamps before and after a long dispatch and between two short ones:
//   clang -fobjc-arc -framework Metal -framework Foundation timestamp_probe.m -o timestamp_probe
//   PROBE_SHARED=1 ./timestamp_probe               resolved in place on the GPU, and on the CPU
//   PROBE_SHARED=1 PROBE_LATER=1 ./timestamp_probe resolved by a later command buffer
#import <Metal/Metal.h>
#include <stdio.h>
static const char *src = "kernel void spin(device uint *x [[buffer(0)]], uint i [[thread_position_in_grid]]) {"
    " uint v = x[i]; for (uint k = 0; k < 200000u; ++k) v = v * 1664525u + 1013904223u; x[i] = v; }"
    "kernel void one(device uint *x [[buffer(0)]]) { x[0] = 1u; }";
int main(void) {
    id<MTLDevice> d = MTLCreateSystemDefaultDevice();
    id<MTLCounterSet> ts = nil;
    for (id<MTLCounterSet> s in d.counterSets) if ([s.name isEqualToString:MTLCommonCounterSetTimestamp]) ts = s;
    for (NSUInteger n = 4096; n <= 1u << 20; n *= 2) {
        MTLCounterSampleBufferDescriptor *sd = [MTLCounterSampleBufferDescriptor new];
        sd.counterSet = ts; sd.sampleCount = n; sd.storageMode = MTLStorageModePrivate;
        NSError *err = nil;
        id<MTLCounterSampleBuffer> b = [d newCounterSampleBufferWithDescriptor:sd error:&err];
        printf("sampleCount %lu: %s\n", (unsigned long)n, b ? "ok" : err.localizedDescription.UTF8String);
        if (!b) break;
    }
    MTLCounterSampleBufferDescriptor *sd = [MTLCounterSampleBufferDescriptor new];
    sd.counterSet = ts; sd.sampleCount = 4; sd.storageMode = getenv("PROBE_SHARED") ? MTLStorageModeShared : MTLStorageModePrivate;
    id<MTLCounterSampleBuffer> samples = [d newCounterSampleBufferWithDescriptor:sd error:nil];
    NSError *err = nil;
    id<MTLLibrary> lib = [d newLibraryWithSource:@(src) options:nil error:&err];
    id<MTLComputePipelineState> spin = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"spin"] error:nil];
    id<MTLComputePipelineState> one = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"one"] error:nil];
    id<MTLBuffer> work = [d newBufferWithLength:4 * 4096 options:MTLResourceStorageModeShared];
    id<MTLBuffer> out = [d newBufferWithLength:1024 options:MTLResourceStorageModeShared];
    id<MTLBuffer> scratch = [d newBufferWithLength:16 options:MTLResourceStorageModeShared];
    id<MTLCommandQueue> q = [d newCommandQueue];
    id<MTLEvent> ev = [d newEvent];
    MTLTextureDescriptor *tdesc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm width:1 height:1 mipmapped:NO];
    tdesc.usage = MTLTextureUsageRenderTarget; tdesc.storageMode = MTLStorageModePrivate;
    id<MTLTexture> tiny = [d newTextureWithDescriptor:tdesc];
    id<MTLCommandBuffer> b = [q commandBuffer];
    uint64_t v = 0;
    for (int stamp = 0; stamp < 3; ++stamp) {
        if (stamp == 1) {  // real work between stamps 0 and 1
            id<MTLComputeCommandEncoder> c = [b computeCommandEncoder];
            [c setComputePipelineState:spin]; [c setBuffer:work offset:0 atIndex:0];
            [c dispatchThreads:MTLSizeMake(4096, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
            [c endEncoding];
        }
        [b encodeSignalEvent:ev value:++v]; [b encodeWaitForEvent:ev value:v];
        if (getenv("PROBE_COMPUTE")) {
        MTLComputePassDescriptor *pd = [MTLComputePassDescriptor computePassDescriptor];
        pd.sampleBufferAttachments[0].sampleBuffer = samples;
        pd.sampleBufferAttachments[0].startOfEncoderSampleIndex = stamp;
        pd.sampleBufferAttachments[0].endOfEncoderSampleIndex = MTLCounterDontSample;
        id<MTLComputeCommandEncoder> c = [b computeCommandEncoderWithDescriptor:pd];
        [c setComputePipelineState:one]; [c setBuffer:scratch offset:0 atIndex:0];
        [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        [c endEncoding];
        } else {
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture = tiny;
        rp.colorAttachments[0].loadAction = MTLLoadActionDontCare; rp.colorAttachments[0].storeAction = MTLStoreActionDontCare;
        rp.sampleBufferAttachments[0].sampleBuffer = samples;
        rp.sampleBufferAttachments[0].startOfVertexSampleIndex = stamp;
        rp.sampleBufferAttachments[0].endOfVertexSampleIndex = MTLCounterDontSample;
        rp.sampleBufferAttachments[0].startOfFragmentSampleIndex = MTLCounterDontSample;
        rp.sampleBufferAttachments[0].endOfFragmentSampleIndex = MTLCounterDontSample;
        [[b renderCommandEncoderWithDescriptor:rp] endEncoding];
        }
        if (!getenv("PROBE_LATER")) {
        [b encodeSignalEvent:ev value:++v]; [b encodeWaitForEvent:ev value:v];
        id<MTLBlitCommandEncoder> blit = [b blitCommandEncoder];
        [blit resolveCounters:samples inRange:NSMakeRange(stamp, 1) destinationBuffer:out destinationOffset:8 * stamp];
        [blit endEncoding];
        }
    }
    [b commit];
    if (getenv("PROBE_LATER")) {
        // The resolve in the next command buffer, committed at once.
        id<MTLCommandBuffer> later = [q commandBuffer];
        id<MTLBlitCommandEncoder> blit = [later blitCommandEncoder];
        for (int k = 0; k < 3; ++k) [blit resolveCounters:samples inRange:NSMakeRange(k, 1) destinationBuffer:out destinationOffset:256 * k];
        [blit endEncoding];
        [later commit];
        [later waitUntilCompleted];
    }
    [b waitUntilCompleted];
    const uint64_t *t = out.contents;
    if (getenv("PROBE_SHARED")) {
        NSData *data = [samples resolveCounterRange:NSMakeRange(0, 3)];
        const MTLCounterResultTimestamp *r = data.bytes;
        printf("cpu-resolved %llu %llu %llu\n", r[0].timestamp, r[1].timestamp, r[2].timestamp);
    }
    printf("error: %s\n", b.error ? b.error.localizedDescription.UTF8String : "none");
    printf("out words:"); for (int k = 0; k < 3; ++k) printf(" %llu", t[32 * k]); printf("\n");
    printf("stamps %llu %llu %llu; work %.1f us, gap %.1f us; command buffer %.1f us\n", t[0], t[1], t[2],
        (t[1] - t[0]) / 1000.0, (t[2] - t[1]) / 1000.0, (b.GPUEndTime - b.GPUStartTime) * 1e6);
    return 0;
}
