// Apple's GPU compiler and a loop reading back what it stored (not built by build.yugo):
// a kernel adds b1[0] and b1[1] into b2[0] in a loop whose counter is copied from a variable at
// its top, as SPIR-V loops read theirs (Rumi's MSL keeps that shape), and the same loop with
// the counter used directly. On metal 32023.883 (macOS 26.3.1, M2 Pro) the first stores 100 + 6
// (the load of b2[0] hoisted out of the loop, ignoring the loop's own store) and the second the
// right 100 + 5 + 6; the AIR of both is correct, so the GPU back end drops the dependence. A
// load through a volatile pointer or an atomic_thread_fence(mem_flags::mem_none,
// memory_order_relaxed) after the store keeps it; Rumi writes the fence after buffer stores
// inside loops (rumi_order in kir_to_msl.yugo). A volatile store does not.
//
// clang -fobjc-arc -framework Metal -framework Foundation tests/apps/loop_store_probe.m -o build/loop_store_probe
#import <Metal/Metal.h>
#include <stdio.h>

static const char *source =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "kernel void copied(device uint* b1 [[buffer(0)]], device uint* b2 [[buffer(1)]]) {\n"
    "    int g = 0;\n"
    "    for (;;) { int i = g; if (!(i < 2)) break; b2[0] = b2[0] + b1[i]; g = i + 1; }\n"
    "}\n"
    "kernel void direct(device uint* b1 [[buffer(0)]], device uint* b2 [[buffer(1)]]) {\n"
    "    int g = 0;\n"
    "    for (;;) { if (!(g < 2)) break; b2[0] = b2[0] + b1[g]; g = g + 1; }\n"
    "}\n"
    "kernel void fenced(device uint* b1 [[buffer(0)]], device uint* b2 [[buffer(1)]]) {\n"
    "    int g = 0;\n"
    "    for (;;) { int i = g; if (!(i < 2)) break; b2[0] = b2[0] + b1[i];\n"
    "#if __METAL_VERSION__ >= 320\n"
    "        atomic_thread_fence(mem_flags::mem_none, memory_order_relaxed);\n"
    "#endif\n"
    "        g = i + 1; }\n"
    "}\n";

int main(void) {
    @autoreleasepool {
        id<MTLDevice> gpu = MTLCreateSystemDefaultDevice();
        NSError *error = nil;
        id<MTLLibrary> library = [gpu newLibraryWithSource:@(source) options:nil error:&error];
        if (!library) { NSLog(@"%@", error); return 1; }
        id<MTLCommandQueue> queue = [gpu newCommandQueue];
        int wrong = 0;
        for (NSString *name in @[@"copied", @"direct", @"fenced"]) {
            id<MTLComputePipelineState> state = [gpu newComputePipelineStateWithFunction:[library newFunctionWithName:name] error:&error];
            const uint32_t in[2] = {5, 6}, start = 100;
            id<MTLBuffer> b1 = [gpu newBufferWithBytes:in length:sizeof in options:MTLResourceStorageModeShared];
            id<MTLBuffer> b2 = [gpu newBufferWithBytes:&start length:4 options:MTLResourceStorageModeShared];
            id<MTLCommandBuffer> commands = [queue commandBuffer];
            id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
            [encoder setComputePipelineState:state];
            [encoder setBuffer:b1 offset:0 atIndex:0];
            [encoder setBuffer:b2 offset:0 atIndex:1];
            [encoder dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
            [encoder endEncoding];
            [commands commit];
            [commands waitUntilCompleted];
            const uint32_t got = *(const uint32_t *)b2.contents;
            printf("%-7s %u (expected 111)\n", name.UTF8String, got);
            if (got != 111) ++wrong;
        }
        return wrong ? 1 : 0;
    }
}
