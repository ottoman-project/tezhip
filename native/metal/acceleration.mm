// Vulkan's acceleration structures on Metal (VK_KHR_acceleration_structure): each a Metal
// acceleration structure of the size the frontend asks, at a Vulkan device address that is its
// buffer's address plus its offset (as D3D12's are), registered with its device's TzAddressed so
// every encoder makes it resident (an instance structure reaches its primitive structures
// indirectly, through indirect instance descriptors naming them by resource id).
//
// Builds take Vulkan's inputs by device address: vertices, indices, transforms and boxes resolve
// to their memory's buffer (TzAddressed::find) for Metal's descriptors; instances convert on the
// GPU first (tezhip_instances), from Vulkan's 64-byte records to Metal's indirect descriptors in
// the command's scratch, each naming its structure by the resource id the registry pairs with its
// address. Instance flags are Metal's options bit for bit (culling off, counterclockwise front
// faces, opaque, non-opaque), and the custom index is the user id queries read.
//
// Metal reports a box to a query as a candidate whether or not the ray crosses it (every ray, a
// lone box: build/tools/probe/rt_box.mm, M2 Pro, macOS 26), where Vulkan reports the boxes a ray
// crosses, so queries test boxes themselves (Rumi's rumi_rq_box) from side data each build
// writes at the structure's Vulkan address, in its buffer's memory, which the structure's Metal
// object leaves unused: an instance structure's, each instance's structure address (0 for an
// inactive or unknown one) and shader binding table offset, which Metal's queries do not report
// (16 bytes an instance); a box structure's, each geometry's first box as a float index from the
// address (4 bytes a geometry), then the boxes (min xyz, max xyz floats). Sizes cover the side
// data, and copies carry it.
#import "renderer.h"
#include "../target.h"
#include <deque>

namespace {

// Vulkan's vertex formats that Metal's triangle geometry takes.
bool vertex_format(uint32_t format, MTLAttributeFormat &out) {
    switch (format) {
        case 106: out = MTLAttributeFormatFloat3; return true;        // R32G32B32_SFLOAT
        case 103: out = MTLAttributeFormatFloat2; return true;        // R32G32_SFLOAT
        case 109: out = MTLAttributeFormatFloat4; return true;        // R32G32B32A32_SFLOAT (xyz read)
        case 83: out = MTLAttributeFormatHalf2; return true;          // R16G16_SFLOAT
        case 90: out = MTLAttributeFormatHalf3; return true;          // R16G16B16_SFLOAT
        case 97: out = MTLAttributeFormatHalf4; return true;          // R16G16B16A16_SFLOAT
        case 78: out = MTLAttributeFormatShort2Normalized; return true;   // R16G16_SNORM
        case 85: out = MTLAttributeFormatShort3Normalized; return true;   // R16G16B16_SNORM
        case 92: out = MTLAttributeFormatShort4Normalized; return true;   // R16G16B16A16_SNORM
        case 77: out = MTLAttributeFormatUShort2Normalized; return true;  // R16G16_UNORM
        case 91: out = MTLAttributeFormatUShort4Normalized; return true;  // R16G16B16A16_UNORM
        case 17: out = MTLAttributeFormatChar2Normalized; return true;    // R8G8_SNORM
        case 24: out = MTLAttributeFormatChar3Normalized; return true;    // R8G8B8_SNORM
        case 38: out = MTLAttributeFormatChar4Normalized; return true;    // R8G8B8A8_SNORM
        case 16: out = MTLAttributeFormatUChar2Normalized; return true;   // R8G8_UNORM
        case 37: out = MTLAttributeFormatUChar4Normalized; return true;   // R8G8B8A8_UNORM
        case 64: out = MTLAttributeFormatUInt1010102Normalized; return true;  // A2B10G10R10_UNORM_PACK32
        default: return false;
    }
}

// A buffer and offset for `address` (none for 0), from the registry (its lock held).
bool resolve(const TzAddressed *registry, uint64_t address, id<MTLBuffer> __strong &buffer, uint64_t &offset) {
    if (!address) {
        buffer = nil;
        offset = 0;
        return true;
    }
    buffer = registry ? registry->find(address, offset) : nil;
    return buffer != nil;
}

// A geometry's buffer for `address` (resolve), or, for an empty geometry (`count` 0) with no memory
// there, `fallback` (describe).
bool resolve_or_empty(const TzAddressed *registry, uint64_t address, uint32_t count, id<MTLBuffer> fallback,
                      id<MTLBuffer> __strong &buffer, uint64_t &offset) {
    if (resolve(registry, address, buffer, offset) && buffer)
        return true;
    if (count != 0 || !fallback)
        return false;
    buffer = fallback;
    offset = 0;
    return true;
}

// Metal's usage for Vulkan's build flags: updates (ALLOW_UPDATE) refit; fast builds; extended
// limits for counts past Metal's default ones (2^24 here, below which every Metal GPU's hold).
MTLAccelerationStructureUsage usage_for(uint32_t flags, uint64_t largest) {
    MTLAccelerationStructureUsage usage = MTLAccelerationStructureUsageNone;
    if (flags & 1) usage |= MTLAccelerationStructureUsageRefit;
    if (flags & 8) usage |= MTLAccelerationStructureUsagePreferFastBuild;
    if (largest >= (uint64_t(1) << 24)) usage |= MTLAccelerationStructureUsageExtendedLimits;
    return usage;
}

// Metal's descriptor for a build (tz::BuildHeader and its geometries). With `registry`, its
// buffers from their addresses (false when one is missing); without, counts alone, for sizes.
// An instance build reads `instances` (Metal's indirect descriptors) when given; geometries with
// transforms read theirs from `transforms`, converted to Metal's layout (tezhip_transforms), 48
// bytes each in the order the geometries name them.
//
// Metal refuses a primitive structure of no geometries (its refit asserts under validation and
// hangs the GPU without: ray_query.misc.update_empty_bottom) and a geometry of no buffer, so an
// empty structure is one geometry of no triangles, and an empty geometry with no memory at its
// addresses reads `fallback` (any buffer: the build's scratch; build/tools/probe/rt_empty.mm).
MTLAccelerationStructureDescriptor *describe(const tz::BuildHeader *header, const TzAddressed *registry, id<MTLBuffer> instances,
                                             uint64_t instances_offset, id<MTLBuffer> transforms = nil, id<MTLBuffer> fallback = nil) {
    uint64_t transformed = 0;
    const auto *geometries = reinterpret_cast<const tz::BuildGeometry *>(header + 1);
    uint64_t largest = header->count;
    for (uint32_t g = 0; g < header->count; ++g) largest = std::max<uint64_t>(largest, geometries[g].count);
    if (header->type == 0) {
        if (header->count != 1 || geometries[0].kind != 2)
            return nil;
        auto desc = [MTLInstanceAccelerationStructureDescriptor descriptor];
        desc.instanceDescriptorType = MTLAccelerationStructureInstanceDescriptorTypeIndirect;
        desc.instanceCount = geometries[0].count;
        desc.instanceDescriptorBuffer = instances;
        desc.instanceDescriptorBufferOffset = instances_offset;
        desc.instanceDescriptorStride = sizeof(MTLIndirectAccelerationStructureInstanceDescriptor);
        desc.usage = usage_for(header->flags, largest);
        return desc;
    }
    NSMutableArray<MTLAccelerationStructureGeometryDescriptor *> *list = [NSMutableArray arrayWithCapacity:header->count];
    for (uint32_t g = 0; g < header->count; ++g) {
        const tz::BuildGeometry &geometry = geometries[g];
        // Vulkan's geometries of a primitive structure share one kind, as Metal's must.
        if (geometry.kind != geometries[0].kind || geometry.kind > 1)
            return nil;
        MTLAccelerationStructureGeometryDescriptor *item = nil;
        if (geometry.kind == 0) {
            auto triangles = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
            MTLAttributeFormat format;
            if (!vertex_format(geometry.format, format) || geometry.index_type > 2)
                return nil;
            triangles.vertexFormat = format;
            triangles.vertexStride = geometry.stride;
            triangles.triangleCount = geometry.count;
            triangles.indexType = geometry.index_type == 0 ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32;
            if (registry) {
                id<MTLBuffer> buffer = nil;
                uint64_t offset = 0;
                if (!resolve_or_empty(registry, geometry.data, geometry.count, fallback, buffer, offset))
                    return nil;
                triangles.vertexBuffer = buffer;
                triangles.vertexBufferOffset = offset;
                if (geometry.index_type != 2) {
                    if (!resolve_or_empty(registry, geometry.index, geometry.count, fallback, buffer, offset))
                        return nil;
                    triangles.indexBuffer = buffer;
                    triangles.indexBufferOffset = offset;
                }
                // Vulkan's transform is 3x4 row-major; Metal's row-major layout (macOS 15) is not
                // every GPU's (the M2 Pro asserts), so the build reads a converted copy.
                if (geometry.transform) {
                    if (!transforms)
                        return nil;
                    triangles.transformationMatrixBuffer = transforms;
                    triangles.transformationMatrixBufferOffset = 48 * transformed++;
                }
            }
            item = triangles;
        } else {
            auto boxes = [MTLAccelerationStructureBoundingBoxGeometryDescriptor descriptor];
            boxes.boundingBoxCount = geometry.count;
            boxes.boundingBoxStride = geometry.stride;
            if (registry) {
                id<MTLBuffer> buffer = nil;
                uint64_t offset = 0;
                if (!resolve_or_empty(registry, geometry.data, geometry.count, fallback, buffer, offset))
                    return nil;
                boxes.boundingBoxBuffer = buffer;
                boxes.boundingBoxBufferOffset = offset;
            }
            item = boxes;
        }
        item.opaque = (geometry.flags & 1) != 0;
        item.allowDuplicateIntersectionFunctionInvocation = (geometry.flags & 2) == 0;
        [list addObject:item];
    }
    if (header->count == 0) {
        auto none = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
        none.vertexFormat = MTLAttributeFormatFloat3;
        none.vertexStride = 12;
        none.triangleCount = 0;
        none.opaque = YES;
        if (registry) {
            if (!fallback)
                return nil;
            none.vertexBuffer = fallback;
        }
        [list addObject:none];
    }
    auto desc = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
    desc.geometryDescriptors = list;
    desc.usage = usage_for(header->flags, largest);
    return desc;
}

// Vulkan's instances (VkAccelerationStructureInstanceKHR, 64 bytes: a 3x4 row-major transform,
// the custom index and mask, the shader binding table offset and flags, the structure's
// address), or their addresses, into Metal's indirect descriptors. The registry's pairs of
// address and resource id, sorted, find each structure; an instance whose structure is 0
// (inactive) or unknown is masked out of every ray, naming the first structure listed.
const char *instance_source = R"(#include <metal_stdlib>
using namespace metal;
struct VulkanInstance { float m[12]; uint index_mask; uint offset_flags; ulong reference; };
struct MetalInstance { float m[12]; uint options; uint mask; uint table_offset; uint user_id; ulong structure; };
kernel void tezhip_transforms(device const ulong *sources [[buffer(0)]], device float *out [[buffer(1)]], constant uint &count [[buffer(2)]],
                             uint i [[thread_position_in_grid]]) {
    if (i >= count) return;
    device const float *m = (device const float *)sources[i];
    for (uint c = 0; c < 4; ++c)
        for (uint r = 0; r < 3; ++r) out[12 * i + 3 * c + r] = m[4 * r + c];
}
kernel void tezhip_instances(constant ulong &instances [[buffer(0)]], device MetalInstance *out [[buffer(1)]],
                            device const ulong2 *table [[buffer(2)]], constant uint4 &p [[buffer(3)]], device ulong *side [[buffer(4)]],
                            uint i [[thread_position_in_grid]]) {
    if (i >= p.x) return;
    device const VulkanInstance &v = p.z != 0 ? *(device const VulkanInstance *)(((device const ulong *)instances)[i])
                                              : ((device const VulkanInstance *)instances)[i];
    MetalInstance o;
    for (uint c = 0; c < 4; ++c)
        for (uint r = 0; r < 3; ++r) o.m[3 * c + r] = v.m[4 * r + c];
    o.options = v.offset_flags >> 24;
    o.mask = v.index_mask >> 24;
    o.table_offset = v.offset_flags & 0xffffffu;
    o.user_id = v.index_mask & 0xffffffu;
    uint lo = 0, hi = p.y;
    while (lo < hi) {
        uint mid = (lo + hi) / 2;
        if (table[mid].x < v.reference) lo = mid + 1; else hi = mid;
    }
    const bool found = v.reference != 0 && lo < p.y && table[lo].x == v.reference;
    // The structure its header names: itself, or a deserialized one's hidden copy.
    o.structure = found ? *(device const ulong *)v.reference : (p.y != 0 ? table[0].y : 0ul);
    if (!found) o.mask = 0;
    out[i] = o;
    side[2 * i] = found ? v.reference + 16ul : 0ul;
    side[2 * i + 1] = o.table_offset;
}
// Geometry p.w's boxes (p.y of them, p.x bytes apart) into a box structure's side data from float
// p.z, the geometry's first box there (which thread 0 writes, an empty geometry's too).
kernel void tezhip_boxes(device const uchar *boxes [[buffer(0)]], device float *side [[buffer(1)]], constant uint4 &p [[buffer(2)]],
                        uint i [[thread_position_in_grid]]) {
    if (i == 0) ((device uint *)side)[p.w] = p.z;
    if (i >= p.y) return;
    device const float *box = (device const float *)(boxes + ulong(p.x) * i);
    for (uint k = 0; k < 6; ++k) side[p.z + 6 * i + k] = box[k];
}
// A compacted size at least a structure's side data.
kernel void tezhip_at_least(device ulong &size [[buffer(0)]], constant ulong &least [[buffer(1)]]) {
    size = max(size, least);
}
// A vertex of VkFormat `format` (vertex_format's formats) at `v`: its position, a missing z 0, SNORM
// and UNORM as Vulkan converts them.
float3 tezhip_vertex(device const uchar *v, uint format) {
    switch (format) {
        case 106: case 109: { device const float *f = (device const float *)v; return float3(f[0], f[1], f[2]); }
        case 103: { device const float *f = (device const float *)v; return float3(f[0], f[1], 0.0f); }
        case 90: case 97: { device const half *h = (device const half *)v; return float3(h[0], h[1], h[2]); }
        case 83: { device const half *h = (device const half *)v; return float3(h[0], h[1], 0.0f); }
        case 85: case 92: { device const short *c = (device const short *)v; return max(float3(c[0], c[1], c[2]) / 32767.0f, -1.0f); }
        case 78: { device const short *c = (device const short *)v; return float3(max(float2(c[0], c[1]) / 32767.0f, -1.0f), 0.0f); }
        case 91: { device const ushort *c = (device const ushort *)v; return float3(c[0], c[1], c[2]) / 65535.0f; }
        case 77: { device const ushort *c = (device const ushort *)v; return float3(float2(c[0], c[1]) / 65535.0f, 0.0f); }
        case 24: case 38: { device const char *c = (device const char *)v; return max(float3(c[0], c[1], c[2]) / 127.0f, -1.0f); }
        case 17: { device const char *c = (device const char *)v; return float3(max(float2(c[0], c[1]) / 127.0f, -1.0f), 0.0f); }
        case 37: return float3(v[0], v[1], v[2]) / 255.0f;
        case 16: return float3(float2(v[0], v[1]) / 255.0f, 0.0f);
        case 64: { uint w = *(device const uint *)v; return float3(w & 1023u, (w >> 10) & 1023u, (w >> 20) & 1023u) / 1023.0f; }
        default: return float3(0.0f);
    }
}
// Geometry p.w's triangles' vertex positions (VK_KHR_ray_tracing_position_fetch, a build allowing
// data access), each triangle's three into its side data from float p.z, its geometry's transform
// applied (Vulkan's 3x4 row-major, when q.z): p.x triangles of VkFormat p.y, q.x bytes apart,
// indexed by q.y's indices (0 16-bit, 1 32-bit, 2 none). Thread 0 writes the geometry's first float.
kernel void tezhip_positions(device const uchar *vertices [[buffer(0)]], device float *side [[buffer(1)]], constant uint4 &p [[buffer(2)]],
                            device const uchar *indices [[buffer(3)]], device const float *m [[buffer(4)]], constant uint4 &q [[buffer(5)]],
                            uint i [[thread_position_in_grid]]) {
    if (i == 0) ((device uint *)side)[p.w] = p.z;
    if (i >= p.x) return;
    for (uint k = 0; k < 3; ++k) {
        const uint n = 3 * i + k;
        const uint index = q.y == 2 ? n : (q.y == 0 ? uint(((device const ushort *)indices)[n]) : ((device const uint *)indices)[n]);
        float3 v = tezhip_vertex(vertices + ulong(q.x) * index, p.y);
        if (q.z != 0) {
            const float4 h = float4(v, 1.0f);
            v = float3(dot(float4(m[0], m[1], m[2], m[3]), h), dot(float4(m[4], m[5], m[6], m[7]), h), dot(float4(m[8], m[9], m[10], m[11]), h));
        }
        side[p.z + 9 * i + 3 * k] = v.x;
        side[p.z + 9 * i + 3 * k + 1] = v.y;
        side[p.z + 9 * i + 3 * k + 2] = v.z;
    }
}
// Serialization (tezhip_acceleration_serialize): words given as bytes into the blob; an instance
// structure's handles, its instances' primitive structures' addresses (their side data entries,
// past the header: 16 back), 0 for none.
kernel void tezhip_put(device ulong *out [[buffer(0)]], constant ulong *words [[buffer(1)]], uint i [[thread_position_in_grid]]) {
    out[i] = words[i];
}
kernel void tezhip_handles(device ulong *out [[buffer(0)]], device const ulong *side [[buffer(1)]], uint i [[thread_position_in_grid]]) {
    const ulong s = side[2 * i];
    out[i] = s != 0 ? s - 16 : 0ul;
}
// Deserialization: a primitive structure's blob (Tezhip's words at `tezhip`: kind, side data bytes,
// copy id; its side data after them) into its header and side data (at most p bytes), a word a thread.
kernel void tezhip_unpack(device const uint *tezhip [[buffer(0)]], device uint *side [[buffer(1)]], constant uint &p [[buffer(2)]],
                         uint i [[thread_position_in_grid]]) {
    device const ulong *words = (device const ulong *)tezhip;
    if (i == 0) ((device ulong *)side)[0] = words[2];
    if (ulong(4) * i < min(words[1], ulong(p))) side[4 + i] = tezhip[6 + i];
}
// An instance structure's blob (its handles from byte 56, the count at word 6; its descriptors after
// Tezhip's three words) into p.x descriptors (those past its count masked out) and their side data
// entries, each instance's primitive structure found by its handle as tezhip_instances finds them.
kernel void tezhip_relink(device const uchar *blob [[buffer(0)]], device MetalInstance *out [[buffer(1)]], device const ulong2 *table [[buffer(2)]],
                         constant uint2 &p [[buffer(3)]], device ulong *side [[buffer(4)]], uint i [[thread_position_in_grid]]) {
    if (i >= p.x) return;
    const ulong n = ((device const ulong *)blob)[6];
    MetalInstance o = {};
    ulong handle = 0;
    if (i < n) {
        handle = ((device const ulong *)(blob + 56))[i];
        o = ((device const MetalInstance *)(blob + 56 + 8 * n + 24))[i];
    }
    uint lo = 0, hi = p.y;
    while (lo < hi) {
        uint mid = (lo + hi) / 2;
        if (table[mid].x < handle) lo = mid + 1; else hi = mid;
    }
    const bool found = handle != 0 && lo < p.y && table[lo].x == handle;
    o.structure = found ? *(device const ulong *)handle : (p.y != 0 ? table[0].y : 0ul);
    if (!found) o.mask = 0;
    out[i] = o;
    // Past its count nothing is written: Direct3D's destination may be smaller than `p.x` says.
    if (i >= n) return;
    side[2 * i] = found ? handle + 16 : 0ul;
    side[2 * i + 1] = o.table_offset;
}
// A blob kept (a structure deserialized without a level) over a structure's header and side data, as tezhip_unpack, when it is a
// primitive structure's: such a one has no instances, and its kind follows them.
kernel void tezhip_unpack_kind(device const uint *blob [[buffer(0)]], device uint *side [[buffer(1)]], constant uint &p [[buffer(2)]],
                              uint i [[thread_position_in_grid]]) {
    device const ulong *head = (device const ulong *)blob;
    if (head[6] != 0 || head[7] != 1) return;
    if (i == 0) ((device ulong *)side)[0] = head[9];
    if (ulong(4) * i < min(head[8], ulong(p))) side[4 + i] = blob[20 + i];
}
// A kept blob written out again: the words its size says (its fifth).
kernel void tezhip_reblob(device const uint *kept [[buffer(0)]], device uint *out [[buffer(1)]], uint i [[thread_position_in_grid]]) {
    if (ulong(4) * i < ((device const ulong *)kept)[4]) out[i] = kept[i];
}
// A word: a structure's side data's header (its resource id), or a query's value.
kernel void tezhip_store(device ulong &out [[buffer(0)]], constant ulong &value [[buffer(1)]]) {
    out = value;
}
)";
struct InstanceKernel { id<MTLDevice> device; id<MTLComputePipelineState> instances, transforms, boxes, at_least, store, positions, put, handles, unpack, relink, unpack_kind, reblob; };
std::mutex instance_mutex;
std::deque<InstanceKernel> instance_kernels;
const InstanceKernel *conversion_kernels(id<MTLDevice> device) {
    std::lock_guard<std::mutex> held(instance_mutex);
    for (const auto &k : instance_kernels)
        if (k.device == device) return &k;
    @autoreleasepool {
        NSError *error = nil;
        id<MTLLibrary> library = [device newLibraryWithSource:@(instance_source) options:nil error:&error];
        id<MTLComputePipelineState> instances = library ?
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_instances"] error:&error] : nil;
        id<MTLComputePipelineState> transforms = library ?
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_transforms"] error:&error] : nil;
        id<MTLComputePipelineState> boxes = library ?
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_boxes"] error:&error] : nil;
        id<MTLComputePipelineState> at_least = library ?
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_at_least"] error:&error] : nil;
        id<MTLComputePipelineState> store = library ?
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_store"] error:&error] : nil;
        id<MTLComputePipelineState> positions = library ?
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_positions"] error:&error] : nil;
        id<MTLComputePipelineState> put = library ?
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_put"] error:&error] : nil;
        id<MTLComputePipelineState> handles = library ?
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_handles"] error:&error] : nil;
        id<MTLComputePipelineState> unpack = library ?
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_unpack"] error:&error] : nil;
        id<MTLComputePipelineState> relink = library ?
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_relink"] error:&error] : nil;
        id<MTLComputePipelineState> unpack_kind = library ?
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_unpack_kind"] error:&error] : nil;
        id<MTLComputePipelineState> reblob = library ?
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_reblob"] error:&error] : nil;
        if (!instances || !transforms || !boxes || !at_least || !store || !positions || !put || !handles || !unpack || !relink || !unpack_kind || !reblob) {
            NSLog(@"Tezhip Metal acceleration structure conversions: %@", error);
            return nullptr;
        }
        instance_kernels.push_back({device, instances, transforms, boxes, at_least, store, positions, put, handles, unpack, relink, unpack_kind, reblob});
        return &instance_kernels.back();
    }
}

// VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DATA_ACCESS_BIT_KHR: a triangle structure keeps its
// triangles' vertex positions (VK_KHR_ray_tracing_position_fetch) in its side data.
constexpr uint32_t data_access_flag = 0x800;

// The bytes of a build's side data (above): its header (tezhip_side_header), then 16 an instance, or
// 4 a geometry and 24 a box, or (allowing data access) 4 a geometry and 36 a triangle.
uint64_t side_bytes(const tz::BuildHeader *header) {
    const auto *geometries = reinterpret_cast<const tz::BuildGeometry *>(header + 1);
    if (header->type == 0)
        return tezhip_side_header + (header->count == 1 ? 16ull * geometries[0].count : 0);
    if (header->count == 0 || (geometries[0].kind == 0 && !(header->flags & data_access_flag)))
        return tezhip_side_header;
    const uint64_t each = geometries[0].kind == 1 ? 24 : 36;
    uint64_t bytes = 4ull * header->count;
    for (uint32_t g = 0; g < header->count; ++g) bytes += each * geometries[g].count;
    return tezhip_side_header + bytes;
}

// Writes a word at `offset` of `buffer` in a compute encoder of its own.
bool store_word(const TzWork &work, id<MTLBuffer> buffer, uint64_t offset, uint64_t value) {
    const InstanceKernel *kernels = conversion_kernels(work.command.device);
    if (!kernels)
        return false;
    id<MTLComputeCommandEncoder> c = work.compute();
    [c setComputePipelineState:kernels->store];
    [c setBuffer:buffer offset:offset atIndex:0];
    [c setBytes:&value length:sizeof value atIndex:1];
    [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
    work.end(c);
    return true;
}

// A triangle structure's vertex positions into its side data at `offset` of `side` (tezhip_positions),
// each geometry's vertices, indices and transform bound buffers (as boxes are, tezhip_boxes).
bool write_positions(const TzWork &work, TzAddressed *registry, const tz::BuildHeader *header, id<MTLBuffer> side,
                     uint64_t offset) {
    const auto *geometries = reinterpret_cast<const tz::BuildGeometry *>(header + 1);
    const InstanceKernel *kernels = conversion_kernels(work.command.device);
    if (!kernels)
        return false;
    id<MTLComputeCommandEncoder> c = work.compute();
    [c setComputePipelineState:kernels->positions];
    [c setBuffer:side offset:offset atIndex:1];
    uint32_t first = header->count;
    bool resolved = true;
    for (uint32_t g = 0; g < header->count && resolved; ++g) {
        const tz::BuildGeometry &geometry = geometries[g];
        id<MTLBuffer> vertices = nil, indices = nil, transform = nil;
        uint64_t vertices_at = 0, indices_at = 0, transform_at = 0;
        {
            std::lock_guard<std::mutex> held(registry->lock);
            resolved = geometry.index_type <= 2 && resolve(registry, geometry.data, vertices, vertices_at) && (vertices || !geometry.count) &&
                (geometry.index_type == 2 || (resolve(registry, geometry.index, indices, indices_at) && (indices || !geometry.count))) &&
                resolve(registry, geometry.transform, transform, transform_at) && (transform || !geometry.transform);
        }
        if (!resolved) break;
        const uint32_t n = std::max(geometry.count, 1u);
        const uint32_t p[4] = {geometry.count, geometry.format, first, g};
        const uint32_t q[4] = {uint32_t(geometry.stride), geometry.index_type, geometry.transform ? 1u : 0u, 0};
        [c setBuffer:vertices ? vertices : side offset:vertices ? vertices_at : offset atIndex:0];
        [c setBuffer:indices ? indices : side offset:indices ? indices_at : offset atIndex:3];
        [c setBuffer:transform ? transform : side offset:transform ? transform_at : offset atIndex:4];
        [c setBytes:p length:sizeof p atIndex:2];
        [c setBytes:q length:sizeof q atIndex:5];
        [c dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(n, 64u), 1, 1)];
        first += 9 * geometry.count;
    }
    work.end(c);
    return resolved;
}

// Writes a structure's side data's header at `offset` of `buffer`: its resource id (the second word
// unused).
bool write_side_header(const TzWork &work, const TzAcceleration *structure, id<MTLBuffer> buffer, uint64_t offset) {
    return store_word(work, buffer, offset, structure->structure.gpuResourceID._impl);
}

} // namespace

static_assert(sizeof(MTLIndirectAccelerationStructureInstanceDescriptor) == 72, "tezhip_instances' MetalInstance");
static_assert(sizeof(MTLAxisAlignedBoundingBox) == 24, "tezhip_boxes' boxes");

// Sizes for a build (tz::BuildHeader with its geometries' counts): the structure's (covering its
// side data), and the scratch a build and an update take; false for a build Metal cannot describe.
bool tezhip_acceleration_sizes(id<MTLDevice> device, const void *build, uint64_t *sizes) {
    @autoreleasepool {
        const auto *header = static_cast<const tz::BuildHeader *>(build);
        MTLAccelerationStructureDescriptor *desc = describe(header, nullptr, nil, 0);
        if (!desc)
            return false;
        const MTLAccelerationStructureSizes s = [device accelerationStructureSizesWithDescriptor:desc];
        sizes[0] = std::max<uint64_t>(s.accelerationStructureSize, side_bytes(header));
        sizes[1] = s.buildScratchBufferSize;
        sizes[2] = s.refitScratchBufferSize;
        return true;
    }
}

// A structure of `size` bytes, registered with `registry` (resident), its address unknown.
TzAcceleration *tezhip_acceleration_create(id<MTLDevice> device, const std::shared_ptr<TzAddressed> &registry, uint64_t size, uint32_t level) {
    @autoreleasepool {
        auto result = std::unique_ptr<TzAcceleration>(new (std::nothrow) TzAcceleration);
        if (!result || !registry || size == 0)
            return nullptr;
        result->structure = [device newAccelerationStructureWithSize:size];
        if (!result->structure)
            return nullptr;
        result->registry = registry;
        result->size = size;
        result->level = std::min(level, 2u);
        registry->add_structure(result->structure);
        return result.release();
    }
}

// The structure's Vulkan address: `address` the first time (registered, so instances naming it
// find it), the one set before after.
uint64_t tezhip_acceleration_resolve(TzAcceleration *structure, uint64_t address) {
    std::lock_guard<std::mutex> held(structure->registry->lock);
    if (!structure->address && address) {
        structure->address = address;
        structure->registry->add_address(structure->structure, address);
    }
    return structure->address;
}

bool tezhip_acceleration_build(const TzWork &work, TzAddressed *registry, const void *build,
                              const __unsafe_unretained id<MTLResource> *addressed, uint32_t addressedCount) {
    @autoreleasepool {
        const auto *header = static_cast<const tz::BuildHeader *>(build);
        auto *destination = static_cast<TzAcceleration *>(header->destination);
        auto *source = static_cast<TzAcceleration *>(header->source);
        if (!registry || !destination || (header->update && !source))
            return false;
        id<MTLDevice> device = work.command.device;
        // The destination's side data: its Vulkan buffer's memory at its address, its header (the
        // structure's resource id, by which a shader converts its address) and then the rest.
        const uint64_t side = side_bytes(header);
        id<MTLBuffer> side_buffer = nil;
        uint64_t header_offset = 0;
        {
            std::lock_guard<std::mutex> held(registry->lock);
            if (!resolve(registry, destination->address, side_buffer, header_offset) || !side_buffer || header_offset + side > side_buffer.length)
                return false;
        }
        if (!write_side_header(work, destination, side_buffer, header_offset))
            return false;
        const uint64_t side_offset = header_offset + tezhip_side_header;
        id<MTLBuffer> instances = nil;
        if (header->type == 0) {
            // The instances' conversion, in a compute encoder of its own.
            const auto *geometry = reinterpret_cast<const tz::BuildGeometry *>(header + 1);
            if (header->count != 1 || geometry->kind != 2)
                return false;
            const uint32_t count = geometry->count;
            const InstanceKernel *kernels = conversion_kernels(device);
            id<MTLComputePipelineState> kernel = kernels ? kernels->instances : nil;
            instances = [device newBufferWithLength:std::max<uint64_t>(72ull * count, 72) options:MTLResourceStorageModePrivate];
            std::vector<std::pair<uint64_t, uint64_t>> table;
            {
                std::lock_guard<std::mutex> held(registry->lock);
                table = registry->addresses;
            }
            id<MTLBuffer> pairs = [device newBufferWithBytes:table.empty() ? (const void *)&table : table.data()
                                                      length:std::max<size_t>(16 * table.size(), 16) options:MTLResourceStorageModeShared];
            if (!kernel || !instances || !pairs)
                return false;
            if (count) {
                id<MTLComputeCommandEncoder> c = work.compute();
                if (addressedCount)
                    [c useResources:addressed count:addressedCount usage:MTLResourceUsageRead];
                [c setComputePipelineState:kernel];
                [c setBytes:&geometry->data length:8 atIndex:0];
                [c setBuffer:instances offset:0 atIndex:1];
                [c setBuffer:pairs offset:0 atIndex:2];
                const uint32_t p[4] = {count, uint32_t(table.size()), geometry->format == 1 ? 1u : 0u, 0};
                [c setBytes:p length:sizeof p atIndex:3];
                [c setBuffer:side_buffer offset:side_offset atIndex:4];
                [c dispatchThreads:MTLSizeMake(count, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(count, 64u), 1, 1)];
                work.end(c);
            }
        }
        // A triangle structure's vertex positions, when it allows data access.
        if (header->type != 0 && header->count && reinterpret_cast<const tz::BuildGeometry *>(header + 1)[0].kind == 0 &&
            (header->flags & data_access_flag) && !write_positions(work, registry, header, side_buffer, side_offset))
            return false;
        // A box structure's boxes, copied to its side data in a compute encoder of their own.
        if (header->type != 0 && side > tezhip_side_header && reinterpret_cast<const tz::BuildGeometry *>(header + 1)[0].kind == 1) {
            const auto *geometries = reinterpret_cast<const tz::BuildGeometry *>(header + 1);
            const InstanceKernel *kernels = conversion_kernels(device);
            if (!kernels)
                return false;
            // The boxes and the side data are bound buffers, resident as such: declaring every
            // addressed resource for each of thousands of box builds runs the GPU out of memory
            // (CTS ray_tracing_pipeline.build.gpu.level_instances.aabbs_4096_*).
            id<MTLComputeCommandEncoder> c = work.compute();
            [c setComputePipelineState:kernels->boxes];
            [c setBuffer:side_buffer offset:side_offset atIndex:1];
            uint32_t first = header->count;
            bool resolved = true;
            for (uint32_t g = 0; g < header->count && resolved; ++g) {
                id<MTLBuffer> boxes = nil;
                uint64_t offset = 0;
                {
                    std::lock_guard<std::mutex> held(registry->lock);
                    resolved = resolve(registry, geometries[g].data, boxes, offset) && (boxes || !geometries[g].count);
                }
                if (!resolved) break;
                // An empty geometry's one thread writes its first box alone.
                const uint32_t n = std::max(geometries[g].count, 1u);
                const uint32_t p[4] = {uint32_t(geometries[g].stride), geometries[g].count, first, g};
                [c setBuffer:boxes ? boxes : side_buffer offset:boxes ? offset : side_offset atIndex:0];
                [c setBytes:p length:sizeof p atIndex:2];
                [c dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(n, 64u), 1, 1)];
                first += 6 * geometries[g].count;
            }
            work.end(c);
            if (!resolved)
                return false;
        }
        // Geometries' transforms, converted to Metal's layout in a compute encoder of their own.
        id<MTLBuffer> transforms = nil;
        if (header->type != 0) {
            const auto *geometries = reinterpret_cast<const tz::BuildGeometry *>(header + 1);
            std::vector<uint64_t> sources;
            for (uint32_t g = 0; g < header->count; ++g)
                if (geometries[g].kind == 0 && geometries[g].transform) sources.push_back(geometries[g].transform);
            if (!sources.empty()) {
                const InstanceKernel *kernels = conversion_kernels(device);
                transforms = [device newBufferWithLength:48 * sources.size() options:MTLResourceStorageModePrivate];
                id<MTLBuffer> list = [device newBufferWithBytes:sources.data() length:8 * sources.size() options:MTLResourceStorageModeShared];
                if (!kernels || !transforms || !list)
                    return false;
                const uint32_t n = uint32_t(sources.size());
                id<MTLComputeCommandEncoder> c = work.compute();
                if (addressedCount)
                    [c useResources:addressed count:addressedCount usage:MTLResourceUsageRead];
                [c setComputePipelineState:kernels->transforms];
                [c setBuffer:list offset:0 atIndex:0];
                [c setBuffer:transforms offset:0 atIndex:1];
                [c setBytes:&n length:4 atIndex:2];
                [c dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(n, 64u), 1, 1)];
                work.end(c);
            }
        }
        id<MTLBuffer> scratch = nil;
        uint64_t scratch_offset = 0;
        MTLAccelerationStructureDescriptor *desc = nil;
        {
            std::lock_guard<std::mutex> held(registry->lock);
            if (!resolve(registry, header->scratch, scratch, scratch_offset) || !scratch)
                return false;
            desc = describe(header, registry, instances, 0, transforms, scratch);
        }
        if (!desc)
            return false;
        id<MTLAccelerationStructureCommandEncoder> a = work.acceleration();
        // An instance structure reaches its primitive structures by resource id: declared (with the
        // rest of the addressed memory), so they are resident and their builds come first.
        if (header->type == 0 && addressedCount)
            [a useResources:addressed count:addressedCount usage:MTLResourceUsageRead];
        if (header->update)
            [a refitAccelerationStructure:source->structure descriptor:desc destination:destination->structure
                            scratchBuffer:scratch scratchBufferOffset:scratch_offset];
        else
            [a buildAccelerationStructure:destination->structure descriptor:desc scratchBuffer:scratch scratchBufferOffset:scratch_offset];
        work.end(a);
        destination->side = side;
        destination->instances = header->type == 0 && header->count == 1 ? reinterpret_cast<const tz::BuildGeometry *>(header + 1)[0].count : 0;
        destination->level = header->type == 0 ? 0 : 1;
        destination->placeholder = false;
        destination->descriptors = header->type == 0 ? instances : nil;
        destination->blob = nil;
        return true;
    }
}

namespace {
bool deserialize(const TzWork &work, TzAddressed *registry, TzAcceleration *structure, id<MTLBuffer> blob, uint64_t blob_at,
                 const __unsafe_unretained id<MTLResource> *addressed, uint32_t addressedCount);
}

// A copy carries the source's side data to the destination's address, in a blit encoder of its own.
bool tezhip_acceleration_copy(const TzWork &work, TzAcceleration *destination, TzAcceleration *source, uint32_t mode) {
    if (!destination || !source || mode > 1 || !destination->registry)
        return false;
    // Of no known level: its blob again.
    if (source->blob) {
        destination->level = 2;
        return deserialize(work, destination->registry.get(), destination, source->blob, 0, nullptr, 0);
    }
    id<MTLBuffer> from = nil, to = nil;
    uint64_t from_offset = 0, to_offset = 0;
    {
        std::lock_guard<std::mutex> held(destination->registry->lock);
        if (!resolve(destination->registry.get(), destination->address, to, to_offset) || !to ||
            to_offset + std::max(source->side, tezhip_side_header) > to.length)
            return false;
        if (source->side && (!resolve(destination->registry.get(), source->address, from, from_offset) || !from ||
            from_offset + source->side > from.length))
            return false;
    }
    id<MTLAccelerationStructureCommandEncoder> a = work.acceleration();
    if (mode == 1)
        [a copyAndCompactAccelerationStructure:source->structure toAccelerationStructure:destination->structure];
    else
        [a copyAccelerationStructure:source->structure toAccelerationStructure:destination->structure];
    work.end(a);
    if (source->side) {
        id<MTLBlitCommandEncoder> b = work.blit();
        [b copyFromBuffer:from sourceOffset:from_offset toBuffer:to destinationOffset:to_offset size:source->side];
        work.end(b);
    }
    // Its own header after the source's, but a placeholder's copy is one too, naming the same copy.
    if (!source->placeholder && !write_side_header(work, destination, to, to_offset))
        return false;
    destination->side = std::max(source->side, tezhip_side_header);
    destination->instances = source->instances;
    destination->level = source->level;
    destination->placeholder = source->placeholder;
    destination->descriptors = source->descriptors;
    destination->blob = nil;
    return true;
}

uint64_t serialized_size(const TzAcceleration *structure);

// A compacted size, raised to the structure's side data when it has some.
bool tezhip_acceleration_property(const TzWork &work, TzAcceleration *structure, id<MTLBuffer> pool, uint64_t offset, uint32_t kind) {
    if (!structure || !pool || kind > 3)
        return false;
    const InstanceKernel *kernels = conversion_kernels(work.command.device);
    if (!kernels)
        return false;
    // Of no known level: its blob's header has every size (serialized, the structure's and its bottom levels, words 4 to 6).
    if (structure->blob) {
        id<MTLBlitCommandEncoder> b = work.blit();
        [b copyFromBuffer:structure->blob sourceOffset:kind == 3 ? 32 : kind == 2 ? 48 : 40 toBuffer:pool destinationOffset:offset size:8];
        work.end(b);
        return true;
    }
    uint64_t least = structure->side;
    if (kind == 0) {
        id<MTLAccelerationStructureCommandEncoder> a = work.acceleration();
        [a writeCompactedAccelerationStructureSize:structure->structure toBuffer:pool offset:offset sizeDataType:MTLDataTypeULong];
        work.end(a);
    } else {
        // A value known as the work is encoded.
        least = 0;
        if (!store_word(work, pool, offset, kind == 1 ? structure->size : kind == 2 ? structure->instances : serialized_size(structure)))
            return false;
    }
    if (least) {
        id<MTLComputeCommandEncoder> c = work.compute();
        [c setComputePipelineState:kernels->at_least];
        [c setBuffer:pool offset:offset atIndex:0];
        [c setBytes:&least length:8 atIndex:1];
        [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        work.end(c);
    }
    return true;
}

// Serialization. Metal's structures show no contents, so a blob holds Vulkan's header (the driver
// and compatibility UUIDs, the serialized and deserialized sizes, an instance structure's handle
// count, then its handles: each instance's primitive structure's address) and then Tezhip's three
// words (kind: 0 instance, 1 primitive; the instances or the side data's bytes; a primitive
// structure's copy) and a payload. A primitive structure's copy is a hidden Metal structure,
// copied from it as it serializes, which the device's registry keeps (resident wherever addressed
// memory is) until the device ends; its payload is its side data. An instance structure's payload
// is its instances' Metal descriptors, which deserializing relinks to the handles the blob holds
// then (an application may rewrite them) and rebuilds from. The compatibility UUID is this
// process's: another's blobs are incompatible.
namespace {
// Vulkan's driver UUID (src/vulkan/pipeline.yugo's pipeline_cache_uuid, which Tezhip reports).
const uint8_t tezhip_driver_uuid[16] = {0x6b, 0x65, 0x6e, 0x74, 0x65, 0x32, 0x2d, 0x70, 0x69, 0x70, 0x65, 0x6c, 0x69, 0x6e, 0x65, 0x31};
const uint8_t *compatibility_uuid() {
    static uint8_t uuid[16];
    static std::once_flag once;
    std::call_once(once, [] { arc4random_buf(uuid, sizeof uuid); });
    return uuid;
}
// Words into `buffer` at `offset` (tezhip_put).
bool put_words(const TzWork &work, const InstanceKernel *kernels, id<MTLBuffer> buffer, uint64_t offset, const uint64_t *words,
               uint32_t count) {
    id<MTLComputeCommandEncoder> c = work.compute();
    [c setComputePipelineState:kernels->put];
    [c setBuffer:buffer offset:offset atIndex:0];
    [c setBytes:words length:8ull * count atIndex:1];
    [c dispatchThreads:MTLSizeMake(count, 1, 1) threadsPerThreadgroup:MTLSizeMake(count, 1, 1)];
    work.end(c);
    return true;
}
} // namespace

void tezhip_acceleration_uuids(uint8_t out[32]) {
    memcpy(out, tezhip_driver_uuid, 16);
    memcpy(out + 16, compatibility_uuid(), 16);
}

// The bytes a structure's blob takes (its instances and side data as encoded: an upper bound for a
// deserialized one), and at least Vulkan's header and the structure's own size, as other drivers'
// blobs hold their structures (applications create structures of this size to copy into: CTS
// copy_within_pipeline).
uint64_t serialized_size(const TzAcceleration *structure) {
    const uint64_t n = structure->level == 0 ? structure->instances : 0;
    const uint64_t payload = structure->level == 0 ? 72 * n : (structure->side > tezhip_side_header ? structure->side - tezhip_side_header : 0);
    return (std::max(56 + 8 * n + 24 + payload, 56 + 8 * n + structure->size) + 7) & ~uint64_t(7);
}

// The most any blob of this process holds: instances, bytes. A blob names structures only this process has (compatibility_uuid), so
// one whose level or size is unknown as its copy is encoded holds no more.
static std::atomic<uint64_t> largest_instances{0}, largest_blob{0};
static void at_least(std::atomic<uint64_t> &most, uint64_t value) {
    for (uint64_t now = most.load(); now < value && !most.compare_exchange_weak(now, value);) {}
}

bool tezhip_acceleration_serialize(const TzWork &work, TzAddressed *registry, TzAcceleration *structure, uint64_t address,
                                  const __unsafe_unretained id<MTLResource> *addressed, uint32_t addressedCount) {
    // Every buffer it reads or writes is bound (the blob, the side data, the descriptors).
    (void)addressed;
    (void)addressedCount;
    @autoreleasepool {
        if (!registry || !structure || !structure->address || (structure->level > 1 && !structure->blob))
            return false;
        const InstanceKernel *kernels = conversion_kernels(work.command.device);
        if (!kernels)
            return false;
        if (structure->blob) {
            id<MTLBuffer> out = nil;
            uint64_t at = 0;
            {
                std::lock_guard<std::mutex> held(registry->lock);
                if (!resolve(registry, address, out, at) || !out)
                    return false;
            }
            const uint64_t words = std::min<uint64_t>(structure->blob.length, out.length - at) / 4;
            id<MTLComputeCommandEncoder> c = work.compute();
            [c setComputePipelineState:kernels->reblob];
            [c setBuffer:structure->blob offset:0 atIndex:0];
            [c setBuffer:out offset:at atIndex:1];
            [c dispatchThreads:MTLSizeMake(words, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min<uint64_t>(words, 64), 1, 1)];
            work.end(c);
            return true;
        }
        const bool top = structure->level == 0;
        const uint64_t n = top ? structure->instances : 0;
        const uint64_t size = serialized_size(structure);
        at_least(largest_instances, n);
        at_least(largest_blob, size);
        const uint64_t payload = top ? 72 * n : (structure->side > tezhip_side_header ? structure->side - tezhip_side_header : 0);
        id<MTLBuffer> blob = nil, side = nil;
        uint64_t blob_at = 0, side_at = 0;
        {
            std::lock_guard<std::mutex> held(registry->lock);
            if (!resolve(registry, address, blob, blob_at) || !blob || blob_at + size > blob.length ||
                !resolve(registry, structure->address, side, side_at) || !side)
                return false;
        }
        if (top && n && (!structure->descriptors || structure->descriptors.length < 72 * n))
            return false;
        // A primitive structure's hidden copy (a placeholder names its own already).
        uint64_t copy_id = 0;
        if (!top && !structure->placeholder) {
            id<MTLAccelerationStructure> copy = [work.command.device newAccelerationStructureWithSize:structure->structure.size];
            if (!copy)
                return false;
            id<MTLAccelerationStructureCommandEncoder> a = work.acceleration();
            [a copyAccelerationStructure:structure->structure toAccelerationStructure:copy];
            work.end(a);
            registry->add_structure(copy);
            copy_id = copy.gpuResourceID._impl;
        }
        uint64_t head[7];
        tezhip_acceleration_uuids(reinterpret_cast<uint8_t *>(head));
        head[4] = size;
        head[5] = structure->size;
        head[6] = n;
        const uint64_t tezhip[3] = {top ? 0ull : 1ull, top ? n : payload, copy_id};
        if (!put_words(work, kernels, blob, blob_at, head, 7) || !put_words(work, kernels, blob, blob_at + 56 + 8 * n, tezhip, 3))
            return false;
        if (top && n) {
            id<MTLComputeCommandEncoder> c = work.compute();
            [c setComputePipelineState:kernels->handles];
            [c setBuffer:blob offset:blob_at + 56 atIndex:0];
            [c setBuffer:side offset:side_at + tezhip_side_header atIndex:1];
            [c dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min<uint64_t>(n, 64), 1, 1)];
            work.end(c);
        }
        id<MTLBlitCommandEncoder> b = work.blit();
        if (!top && structure->placeholder)
            [b copyFromBuffer:side sourceOffset:side_at toBuffer:blob destinationOffset:blob_at + 56 + 16 size:8];
        if (top && n)
            [b copyFromBuffer:structure->descriptors sourceOffset:0 toBuffer:blob destinationOffset:blob_at + 56 + 8 * n + 24 size:72 * n];
        else if (!top && payload)
            [b copyFromBuffer:side sourceOffset:side_at + tezhip_side_header toBuffer:blob destinationOffset:blob_at + 56 + 24
                         size:std::min(payload, structure->side - tezhip_side_header)];
        work.end(b);
        return true;
    }
}

bool tezhip_acceleration_deserialize(const TzWork &work, TzAddressed *registry, TzAcceleration *structure, uint64_t address,
                                    const __unsafe_unretained id<MTLResource> *addressed, uint32_t addressedCount) {
    id<MTLBuffer> blob = nil;
    uint64_t blob_at = 0;
    if (!registry || !structure)
        return false;
    {
        std::lock_guard<std::mutex> held(registry->lock);
        if (!resolve(registry, address, blob, blob_at) || !blob)
            return false;
    }
    return deserialize(work, registry, structure, blob, blob_at, addressed, addressedCount);
}
namespace {
// The blob at `blob_at` of `blob` into `structure`; into one of no level, whichever kind it is: an instance structure of no instances
// but the blob's, then a primitive structure's header and side data where the blob is one's.
bool deserialize(const TzWork &work, TzAddressed *registry, TzAcceleration *structure, id<MTLBuffer> blob, uint64_t blob_at,
                 const __unsafe_unretained id<MTLResource> *addressed, uint32_t addressedCount) {
    @autoreleasepool {
        if (!registry || !structure || !structure->address || structure->size < tezhip_side_header)
            return false;
        const bool either = structure->level > 1;
        id<MTLDevice> device = work.command.device;
        const InstanceKernel *kernels = conversion_kernels(device);
        if (!kernels)
            return false;
        id<MTLBuffer> side = nil;
        uint64_t side_at = 0;
        {
            std::lock_guard<std::mutex> held(registry->lock);
            if (blob_at + 56 + 24 > blob.length || !resolve(registry, structure->address, side, side_at) || !side || side_at + structure->size > side.length)
                return false;
        }
        if (structure->level == 1) {
            // A placeholder: its header names the blob's copy, its side data the blob's.
            const uint32_t room = uint32_t(std::min<uint64_t>(structure->size - tezhip_side_header, blob.length - blob_at - 56 - 24));
            const uint32_t words = std::max(room / 4, 1u);
            id<MTLComputeCommandEncoder> c = work.compute();
            [c setComputePipelineState:kernels->unpack];
            [c setBuffer:blob offset:blob_at + 56 atIndex:0];
            [c setBuffer:side offset:side_at atIndex:1];
            [c setBytes:&room length:4 atIndex:2];
            [c dispatchThreads:MTLSizeMake(words, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(words, 64u), 1, 1)];
            work.end(c);
            structure->side = structure->size;
            structure->instances = 0;
            structure->placeholder = true;
            structure->descriptors = nil;
            structure->blob = nil;
            return true;
        }
        id<MTLBuffer> kept = nil;
        if (either) {
            const uint64_t bytes = std::max<uint64_t>(std::min<uint64_t>(largest_blob.load(), blob.length - blob_at), 80) & ~3ull;
            kept = [device newBufferWithLength:bytes options:MTLResourceStorageModePrivate];
            if (!kept)
                return false;
            id<MTLBlitCommandEncoder> b = work.blit();
            [b copyFromBuffer:blob sourceOffset:blob_at toBuffer:kept destinationOffset:0 size:bytes];
            work.end(b);
        }
        // An instance structure: as many instances as its size holds (Metal's structure for them and
        // their side data), those past the blob's count masked out.
        uint64_t most = (structure->size - tezhip_side_header) / 16;
        if (either)
            most = std::min<uint64_t>(most, largest_instances.load());
        auto sized = [&](uint64_t count) {
            auto d = [MTLInstanceAccelerationStructureDescriptor descriptor];
            d.instanceDescriptorType = MTLAccelerationStructureInstanceDescriptorTypeIndirect;
            d.instanceCount = count;
            return [device accelerationStructureSizesWithDescriptor:d];
        };
        uint64_t lo = 1, hi = std::max<uint64_t>(most, 1);
        while (lo < hi) {
            const uint64_t mid = (lo + hi + 1) / 2;
            if (sized(mid).accelerationStructureSize <= structure->structure.size) lo = mid; else hi = mid - 1;
        }
        most = lo;
        id<MTLBuffer> descriptors = [device newBufferWithLength:72 * most options:MTLResourceStorageModePrivate];
        std::vector<std::pair<uint64_t, uint64_t>> table;
        {
            std::lock_guard<std::mutex> held(registry->lock);
            table = registry->addresses;
        }
        id<MTLBuffer> pairs = [device newBufferWithBytes:table.empty() ? (const void *)&table : table.data()
                                                  length:std::max<size_t>(16 * table.size(), 16) options:MTLResourceStorageModeShared];
        id<MTLBuffer> scratch = [device newBufferWithLength:std::max<uint64_t>(sized(most).buildScratchBufferSize, 16)
                                                    options:MTLResourceStorageModePrivate];
        if (!descriptors || !pairs || !scratch || !write_side_header(work, structure, side, side_at))
            return false;
        id<MTLComputeCommandEncoder> c = work.compute();
        if (addressedCount)
            [c useResources:addressed count:addressedCount usage:MTLResourceUsageRead];
        [c setComputePipelineState:kernels->relink];
        [c setBuffer:blob offset:blob_at atIndex:0];
        [c setBuffer:descriptors offset:0 atIndex:1];
        [c setBuffer:pairs offset:0 atIndex:2];
        const uint32_t p[2] = {uint32_t(most), uint32_t(table.size())};
        [c setBytes:p length:sizeof p atIndex:3];
        [c setBuffer:side offset:side_at + tezhip_side_header atIndex:4];
        [c dispatchThreads:MTLSizeMake(most, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min<uint64_t>(most, 64), 1, 1)];
        work.end(c);
        auto desc = [MTLInstanceAccelerationStructureDescriptor descriptor];
        desc.instanceDescriptorType = MTLAccelerationStructureInstanceDescriptorTypeIndirect;
        desc.instanceCount = most;
        desc.instanceDescriptorBuffer = descriptors;
        desc.instanceDescriptorStride = sizeof(MTLIndirectAccelerationStructureInstanceDescriptor);
        id<MTLAccelerationStructureCommandEncoder> a = work.acceleration();
        if (addressedCount)
            [a useResources:addressed count:addressedCount usage:MTLResourceUsageRead];
        [a buildAccelerationStructure:structure->structure descriptor:desc scratchBuffer:scratch scratchBufferOffset:0];
        work.end(a);
        structure->side = tezhip_side_header + 16 * most;
        structure->instances = most;
        structure->placeholder = false;
        structure->descriptors = descriptors;
        structure->blob = kept;
        if (either) {
            const uint32_t room = uint32_t(std::min<uint64_t>({structure->size - tezhip_side_header, kept.length - 80, 0xffff'fffcull}));
            const uint32_t words = std::max(room / 4, 1u);
            id<MTLComputeCommandEncoder> u = work.compute();
            [u setComputePipelineState:kernels->unpack_kind];
            [u setBuffer:kept offset:0 atIndex:0];
            [u setBuffer:side offset:side_at atIndex:1];
            [u setBytes:&room length:4 atIndex:2];
            [u dispatchThreads:MTLSizeMake(words, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(words, 64u), 1, 1)];
            work.end(u);
        }
        return true;
    }
}
} // namespace
