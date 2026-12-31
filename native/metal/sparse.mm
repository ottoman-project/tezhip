#include "renderer.h"
#include "../target.h"
#include <mutex>
#include <new>

// D3D12's tiled resources on Metal 4's placement-sparse resources: reserved
// buffers and textures whose 64 KiB tiles map to tiles of placement heaps. Only an
// MTL4CommandQueue updates mappings, so a device's sparse state keeps one beside its classic queue,
// and each update runs between two points of that queue through a shared event: the classic queue
// signals once the work before the update completes, the Metal 4 queue waits for it, updates and
// signals, and the classic queue's later work waits for that.

static constexpr NSUInteger tile_bytes = 65536;

struct TzSparse {
    id queue = nil;   // id<MTL4CommandQueue>
    id<MTLSharedEvent> event = nil;
    uint64_t value = 0;
    std::mutex mutex;
    // The self-test's result (tezhip_sparse_support): -1 before it runs.
    int32_t support = -1;
};

TzSparse *tezhip_sparse_create(id<MTLDevice> device) {
    if (@available(macOS 26.0, *)) {
        @autoreleasepool {
            auto sparse = new (std::nothrow) TzSparse;
            if (!sparse)
                return nullptr;
            sparse->queue = [device newMTL4CommandQueue];
            sparse->event = [device newSharedEvent];
            if (!sparse->queue || !sparse->event) {
                delete sparse;
                return nullptr;
            }
            return sparse;
        }
    }
    return nullptr;
}

void tezhip_sparse_destroy(TzSparse *sparse) { delete sparse; }

// Runs `body` on the Metal 4 queue between two points of `queue` (the caller holds the mutex).
template <typename Body> static bool between(TzSparse *sparse, id<MTLCommandQueue> queue, Body body) API_AVAILABLE(macos(26.0)) {
    id<MTLCommandBuffer> before = [queue commandBuffer];
    if (!before)
        return false;
    const uint64_t ready = ++sparse->value;
    [before encodeSignalEvent:sparse->event value:ready];
    [before commit];
    id<MTL4CommandQueue> q4 = sparse->queue;
    [q4 waitForEvent:sparse->event value:ready];
    body(q4);
    const uint64_t done = ++sparse->value;
    [q4 signalEvent:sparse->event value:done];
    id<MTLCommandBuffer> after = [queue commandBuffer];
    if (!after)
        return false;
    [after encodeWaitForEvent:sparse->event value:done];
    [after commit];
    return true;
}

bool tezhip_sparse_update(TzSparse *sparse, id<MTLCommandQueue> queue, id resource, bool texture, id<MTLHeap> heap,
                         const tz::TileOperation *ops, uint32_t count) {
    if (!sparse || !resource || count == 0 || !ops)
        return sparse && count == 0;
    if (@available(macOS 26.0, *)) {
        @autoreleasepool {
            std::lock_guard<std::mutex> lock(sparse->mutex);
            bool mapping = false;
            for (uint32_t k = 0; k < count; ++k)
                if (ops[k].memory_tile != tz::no_tile) mapping = true;
            if (mapping && !heap)
                return false;
            if (texture) {
                auto list = std::unique_ptr<MTL4UpdateSparseTextureMappingOperation[]>(new (std::nothrow)
                                                                                        MTL4UpdateSparseTextureMappingOperation[count]);
                if (!list)
                    return false;
                for (uint32_t k = 0; k < count; ++k) {
                    const tz::TileOperation &o = ops[k];
                    const bool unmap = o.memory_tile == tz::no_tile;
                    list[k].mode = unmap ? MTLSparseTextureMappingModeUnmap : MTLSparseTextureMappingModeMap;
                    list[k].textureRegion = MTLRegionMake3D(o.x, o.y, o.z, o.width, o.height, o.depth);
                    list[k].textureLevel = o.level;
                    list[k].textureSlice = o.slice;
                    list[k].heapOffset = unmap ? 0 : (NSUInteger)o.memory_tile;
                }
                return between(sparse, queue, [&](id<MTL4CommandQueue> q4) {
                    [q4 updateTextureMappings:(id<MTLTexture>)resource heap:mapping ? heap : nil operations:list.get() count:count];
                });
            }
            auto list = std::unique_ptr<MTL4UpdateSparseBufferMappingOperation[]>(new (std::nothrow)
                                                                                   MTL4UpdateSparseBufferMappingOperation[count]);
            if (!list)
                return false;
            for (uint32_t k = 0; k < count; ++k) {
                const tz::TileOperation &o = ops[k];
                const bool unmap = o.memory_tile == tz::no_tile;
                list[k].mode = unmap ? MTLSparseTextureMappingModeUnmap : MTLSparseTextureMappingModeMap;
                list[k].bufferRange = NSMakeRange(o.x, o.width);
                list[k].heapOffset = unmap ? 0 : (NSUInteger)o.memory_tile;
            }
            return between(sparse, queue, [&](id<MTL4CommandQueue> q4) {
                [q4 updateBufferMappings:(id<MTLBuffer>)resource heap:mapping ? heap : nil operations:list.get() count:count];
            });
        }
    }
    return false;
}

bool tezhip_sparse_copy(TzSparse *sparse, id<MTLCommandQueue> queue, id destination, id source, bool texture,
                       const tz::TileCopy *ops, uint32_t count) {
    if (!sparse || !destination || !source || !ops || count == 0)
        return sparse && count == 0;
    if (@available(macOS 26.0, *)) {
        @autoreleasepool {
            std::lock_guard<std::mutex> lock(sparse->mutex);
            if (texture) {
                auto list = std::unique_ptr<MTL4CopySparseTextureMappingOperation[]>(new (std::nothrow)
                                                                                      MTL4CopySparseTextureMappingOperation[count]);
                if (!list)
                    return false;
                for (uint32_t k = 0; k < count; ++k) {
                    const tz::TileCopy &o = ops[k];
                    list[k].sourceRegion = MTLRegionMake3D(o.x, o.y, o.z, o.width, o.height, o.depth);
                    list[k].sourceLevel = o.level;
                    list[k].sourceSlice = o.slice;
                    list[k].destinationOrigin = MTLOriginMake(o.to_x, o.to_y, o.to_z);
                    list[k].destinationLevel = o.to_level;
                    list[k].destinationSlice = o.to_slice;
                }
                return between(sparse, queue, [&](id<MTL4CommandQueue> q4) {
                    [q4 copyTextureMappingsFromTexture:(id<MTLTexture>)source toTexture:(id<MTLTexture>)destination
                                            operations:list.get() count:count];
                });
            }
            auto list = std::unique_ptr<MTL4CopySparseBufferMappingOperation[]>(new (std::nothrow)
                                                                                 MTL4CopySparseBufferMappingOperation[count]);
            if (!list)
                return false;
            for (uint32_t k = 0; k < count; ++k) {
                list[k].sourceRange = NSMakeRange(ops[k].x, ops[k].width);
                list[k].destinationOffset = ops[k].to_x;
            }
            return between(sparse, queue, [&](id<MTL4CommandQueue> q4) {
                [q4 copyBufferMappingsFromBuffer:(id<MTLBuffer>)source toBuffer:(id<MTLBuffer>)destination operations:list.get()
                                           count:count];
            });
        }
    }
    return false;
}

// The self-test, with the resources Tezhip makes (tezhip_mtl_host_memory's kinds 3 and 4, reserved
// textures as image_descriptor makes them with render-target usage, reserved buffers private): a
// texture of two tiles with tile 0 mapped and tile 1 not; buffer A of two tiles with tile 0 mapped
// to memory tile 0, buffer B with tile 1 mapped to the same memory tile. A kernel writes every texel
// of the texture and every word of A, then reads all back: textures pass (bit 0) when tile 0 keeps
// its writes and tile 1 reads zero; buffers pass (bit 1) when A's tile 0 keeps its writes, A's
// tile 1 reads zero, and B's tile 1 reads A's tile 0. Samplers' minimum and maximum reduction,
// which Direct3D's tiled resources tier 2 comes with, passes (bit 2) when they reduce.
static const char *self_test_source =
    "#include <metal_stdlib>\n using namespace metal;\n"
    "kernel void w(texture2d<float, access::write> t [[texture(0)]], device uint *a [[buffer(0)]], uint2 p [[thread_position_in_grid]]) {\n"
    "  t.write(float4(1.0, 0.0, 1.0, 1.0), p);\n"
    "  uint i = p.y * 256 + p.x;\n"
    "  if (i < 32768) a[i] = 0x51000000u + i;\n"
    "}\n"
    "kernel void r(texture2d<float, access::read> t [[texture(0)]], device const uint *a [[buffer(0)]], device const uint *b [[buffer(1)]],\n"
    "              device atomic_uint *bad [[buffer(2)]], uint2 p [[thread_position_in_grid]]) {\n"
    "  uint i = p.y * 256 + p.x;\n"
    "  float4 c = t.read(p);\n"
    "  bool texel = p.x < 128 ? all(c == float4(1.0, 0.0, 1.0, 1.0)) : all(c == float4(0.0));\n"
    "  if (!texel) atomic_fetch_or_explicit(bad, 1u, memory_order_relaxed);\n"
    "  if (i < 16384) {\n"
    "    if (a[i] != 0x51000000u + i || b[16384 + i] != 0x51000000u + i || b[i] != 0) atomic_fetch_or_explicit(bad, 2u, memory_order_relaxed);\n"
    "  } else if (i < 32768) {\n"
    "    if (a[i] != 0) atomic_fetch_or_explicit(bad, 2u, memory_order_relaxed);\n"
    "  }\n"
    "}\n"
    // Minimum and maximum filtering: a 2x2 texture (0, 0.25 / 0.5, 1) sampled linearly at its
    // centre reads 0 and 1 through samplers reducing to the minimum and the maximum.
    "kernel void reduce(texture2d<float> t [[texture(0)]], sampler low [[sampler(0)]], sampler high [[sampler(1)]],\n"
    "                   device atomic_uint *bad [[buffer(0)]]) {\n"
    "  float a = t.sample(low, float2(0.5)).x, b = t.sample(high, float2(0.5)).x;\n"
    "  if (a != 0.0 || b != 1.0) atomic_fetch_or_explicit(bad, 4u, memory_order_relaxed);\n"
    "}\n";

uint32_t tezhip_sparse_support(TzSparse *sparse, id<MTLDevice> device, id<MTLCommandQueue> queue, MTLTextureDescriptor *texture_desc) {
    if (!sparse)
        return 0;
    {
        std::lock_guard<std::mutex> lock(sparse->mutex);
        if (sparse->support >= 0)
            return (uint32_t)sparse->support;
    }
    uint32_t result = 0;
    if (@available(macOS 26.0, *)) {
        @autoreleasepool {
            // macOS 26.4's answer, where the driver gives it.
            bool refused = false;
            if (@available(macOS 26.4, *)) refused = ![device supportsPlacementSparse];
            if (refused) {
                std::lock_guard<std::mutex> lock(sparse->mutex);
                sparse->support = 0;
                return 0;
            }
            MTLHeapDescriptor *hd = [MTLHeapDescriptor new];
            hd.type = MTLHeapTypePlacement;
            hd.hazardTrackingMode = MTLHazardTrackingModeTracked;
            hd.maxCompatiblePlacementSparsePageSize = MTLSparsePageSize64;
            hd.size = 2 * tile_bytes;
            hd.storageMode = MTLStorageModePrivate;
            id<MTLHeap> images = [device newHeapWithDescriptor:hd];
            id<MTLHeap> buffers = [device newHeapWithDescriptor:hd];
            texture_desc.placementSparsePageSize = MTLSparsePageSize64;
            id<MTLTexture> texture = [device newTextureWithDescriptor:texture_desc];
            id<MTLBuffer> a = [device newBufferWithLength:2 * tile_bytes options:MTLResourceStorageModePrivate
                                  placementSparsePageSize:MTLSparsePageSize64];
            id<MTLBuffer> b = [device newBufferWithLength:2 * tile_bytes options:MTLResourceStorageModePrivate
                                  placementSparsePageSize:MTLSparsePageSize64];
            NSError *error = nil;
            id<MTLLibrary> library = [device newLibraryWithSource:@(self_test_source) options:nil error:&error];
            id<MTLComputePipelineState> write =
                library ? [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"w"] error:&error] : nil;
            id<MTLComputePipelineState> read =
                library ? [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"r"] error:&error] : nil;
            id<MTLBuffer> bad = [device newBufferWithLength:4 options:MTLResourceStorageModeShared];
            id<MTLComputePipelineState> reduce =
                library ? [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"reduce"] error:&error] : nil;
            MTLTextureDescriptor *small = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR32Float width:2 height:2
                                                                                        mipmapped:NO];
            small.storageMode = MTLStorageModeShared;
            id<MTLTexture> square = [device newTextureWithDescriptor:small];
            const float corners[4] = {0.0f, 0.25f, 0.5f, 1.0f};
            [square replaceRegion:MTLRegionMake2D(0, 0, 2, 2) mipmapLevel:0 withBytes:corners bytesPerRow:8];
            // Metal refuses reducing samplers on devices without them (an Apple8 GPU has none) and
            // ignores their reduction unless every filter is linear.
            const bool reduces = [device supportsFamily:MTLGPUFamilyApple9];
            id<MTLSamplerState> reducing[2] = {nil, nil};
            for (int k = 0; k < 2 && reduces; ++k) {
                MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
                sd.minFilter = MTLSamplerMinMagFilterLinear;
                sd.magFilter = MTLSamplerMinMagFilterLinear;
                sd.mipFilter = MTLSamplerMipFilterLinear;
                sd.supportArgumentBuffers = YES;
                sd.reductionMode = k == 0 ? MTLSamplerReductionModeMinimum : MTLSamplerReductionModeMaximum;
                reducing[k] = [device newSamplerStateWithDescriptor:sd];
            }
            if (images && buffers && texture && a && b && write && read && bad && reduce && square) {
                const tz::TileOperation texture_op = {0, 0, 0, 0, 0, 1, 1, 1, 0};
                const tz::TileOperation a_op = {0, 0, 0, 0, 0, 1, 1, 1, 0};
                const tz::TileOperation b_op = {0, 0, 1, 0, 0, 1, 1, 1, 0};
                bool updated = tezhip_sparse_update(sparse, queue, texture, true, images, &texture_op, 1) &&
                               tezhip_sparse_update(sparse, queue, a, false, buffers, &a_op, 1) &&
                               tezhip_sparse_update(sparse, queue, b, false, buffers, &b_op, 1);
                id<MTLCommandBuffer> command = updated ? [queue commandBuffer] : nil;
                if (command) {
                    *(uint32_t *)bad.contents = 0;
                    id<MTLComputeCommandEncoder> e = [command computeCommandEncoder];
                    [e useHeap:images];
                    [e useHeap:buffers];
                    [e useResource:texture usage:MTLResourceUsageRead | MTLResourceUsageWrite];
                    [e useResource:a usage:MTLResourceUsageRead | MTLResourceUsageWrite];
                    [e useResource:b usage:MTLResourceUsageRead];
                    [e setComputePipelineState:write];
                    [e setTexture:texture atIndex:0];
                    [e setBuffer:a offset:0 atIndex:0];
                    [e dispatchThreads:MTLSizeMake(256, 128, 1) threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
                    [e memoryBarrierWithScope:MTLBarrierScopeTextures | MTLBarrierScopeBuffers];
                    [e setComputePipelineState:read];
                    [e setBuffer:b offset:0 atIndex:1];
                    [e setBuffer:bad offset:0 atIndex:2];
                    [e dispatchThreads:MTLSizeMake(256, 128, 1) threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
                    if (reducing[0] && reducing[1]) {
                        [e setComputePipelineState:reduce];
                        [e setTexture:square atIndex:0];
                        [e setSamplerState:reducing[0] atIndex:0];
                        [e setSamplerState:reducing[1] atIndex:1];
                        [e setBuffer:bad offset:0 atIndex:0];
                        [e dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
                    } else {
                        *(uint32_t *)bad.contents = 4;
                    }
                    [e endEncoding];
                    [command commit];
                    [command waitUntilCompleted];
                    if (command.status == MTLCommandBufferStatusCompleted) {
                        const uint32_t failed = *(const uint32_t *)bad.contents;
                        result = (failed & 1 ? 0 : 1) | (failed & 2 ? 0 : 2) | (failed & 4 ? 0 : 4);
                    }
                }
            }
        }
    }
    std::lock_guard<std::mutex> lock(sparse->mutex);
    sparse->support = (int32_t)result;
    return result;
}
