// Tezhip's tessellator (native/metal/tessellator_msl.h) on Metal over the sweep (make_sweep.py),
// against Microsoft's D3D11 reference tessellator's output over it (oracle.cpp): each case's point
// count, its points' u and v bits, its index count and its indices, word for word. Cases run in
// batches of one domain, spacing and output (the sweep's cases grouped so, up to 64 a batch),
// through the kernels as the renderer runs them (count, scan, emit). With a capacity of points
// and of primitives (CAPACITY), the scan drops the first patch past either and every patch after
// it, and the kept ones must still match; with REPEAT, each case runs alone as a batch of that many
// identical patches (the scan's threads then take runs of several).
//   metal_check SWEEP REFERENCE [safe|fast [CAPACITY [REPEAT]]]
#import <Metal/Metal.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>
#include "tessellator_msl.h"

struct Params { uint32_t domain, spacing, output, stride, patch_cap, capacity_points, capacity_primitives, group, invocations, reserved; };
struct Draw { uint32_t first, count; int32_t base_vertex; uint32_t first_instance, instances, patches, index_width, index_bytes,
              points_offset, patches_offset, factors_offset, totals_offset, places_offset, coords_offset, primitives_offset, reserved; };

static std::vector<uint32_t> load(const char *path) {
    std::vector<uint32_t> v; FILE *f = fopen(path, "rb"); uint32_t w;
    while (f && fread(&w, 4, 1, f) == 1) v.push_back(w);
    if (f) fclose(f);
    return v;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc < 3) { fprintf(stderr, "usage: metal_check SWEEP REFERENCE [safe|fast [CAPACITY [REPEAT]]]\n"); return 2; }
        const bool fast = argc > 3 && !strcmp(argv[3], "fast");
        const uint32_t max_points = 4225, max_primitives = 8192;
        const uint32_t repeat = argc > 5 ? uint32_t(atoi(argv[5])) : 1;
        const uint32_t batch = repeat > 1 ? repeat : 64;
        const uint32_t capacity = argc > 4 ? uint32_t(atoi(argv[4])) : 0;
        const uint32_t cap_points = capacity ? capacity : batch * max_points, cap_primitives = capacity ? capacity : batch * max_primitives;
        std::vector<uint32_t> sweep = load(argv[1]), ref = load(argv[2]);
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        MTLCompileOptions *options = [MTLCompileOptions new];
        options.mathMode = fast ? MTLMathModeFast : MTLMathModeSafe;
        NSError *error = nil;
        id<MTLLibrary> library = [device newLibraryWithSource:@(tezhip_tessellator_msl) options:options error:&error];
        if (!library) { fprintf(stderr, "%s\n", error.localizedDescription.UTF8String); return 1; }
        id<MTLComputePipelineState> count = [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_tess_count"] error:&error];
        id<MTLComputePipelineState> scan = [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_tess_scan"] error:&error];
        id<MTLComputePipelineState> emit = [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_tess_emit"] error:&error];
        if (!count || !scan || !emit) { fprintf(stderr, "pipeline: %s\n", error.localizedDescription.UTF8String); return 1; }
        id<MTLCommandQueue> queue = [device newCommandQueue];
        // The reference's cases, each's offset in `ref`.
        const size_t cases = sweep.size() / 9;
        std::vector<size_t> at(cases);
        size_t r = 0;
        for (size_t c = 0; c < cases; ++c) { at[c] = r; uint32_t pts = ref[r]; r += 1 + 2 * pts; uint32_t idx = ref[r]; r += 1 + idx; }
        // The batches: each case alone, repeated; or the cases of each domain, spacing and output,
        // in sweep order, up to `batch` at a time.
        std::vector<std::vector<size_t>> batches;
        if (repeat > 1) {
            for (size_t c = 0; c < cases; ++c) batches.push_back(std::vector<size_t>(repeat, c));
        } else {
            for (uint32_t key = 0; key < 3 * 4 * 4; ++key) {
                std::vector<size_t> group;
                for (size_t c = 0; c < cases; ++c)
                    if (sweep[c * 9] * 16 + sweep[c * 9 + 1] * 4 + sweep[c * 9 + 2] == key) {
                        group.push_back(c);
                        if (group.size() == batch) { batches.push_back(group); group.clear(); }
                    }
                if (!group.empty()) batches.push_back(group);
            }
        }
        // One buffer: patch records (two words: outer, inner), totals, places, points, primitives.
        const uint64_t records = uint64_t(batch) * 32, totals_at = records, places_at = totals_at + 32, coords_at = places_at + uint64_t(batch) * 8,
                       prims_at = coords_at + uint64_t(cap_points) * 8, bytes = prims_at + uint64_t(cap_primitives) * 8;
        id<MTLBuffer> out = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        size_t failed = 0, checked = 0, dropped = 0;
        for (const auto &cases_in : batches) {
            const uint32_t n = uint32_t(cases_in.size());
            const size_t c = cases_in[0];
            Params p = {sweep[c * 9], sweep[c * 9 + 1], sweep[c * 9 + 2], 8, n, cap_points, cap_primitives, 32, 1, 0};
            Draw draw = {0, 0, 0, 0, 1, n, 0, 0, 0, 0, 0, uint32_t(totals_at), uint32_t(places_at), uint32_t(coords_at), uint32_t(prims_at), 0};
            uint32_t *f = (uint32_t *)out.contents;
            for (uint32_t k = 0; k < n; ++k) {
                const uint32_t *w = &sweep[cases_in[k] * 9 + 3];
                uint32_t *o = f + k * 8;
                for (int q = 0; q < 8; ++q) o[q] = 0x3f800000;
                if (p.domain == 0) { o[0] = w[0]; o[1] = w[1]; o[2] = w[2]; o[4] = w[3]; }
                else if (p.domain == 1) { for (int q = 0; q < 6; ++q) o[q] = w[q]; }
                else { o[0] = w[0]; o[1] = w[1]; }
            }
            id<MTLCommandBuffer> cb = [queue commandBuffer];
            id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
            [e setBytes:&p length:sizeof p atIndex:0];
            [e setBytes:&draw length:sizeof draw atIndex:1];
            [e setBuffer:out offset:0 atIndex:2];
            [e setComputePipelineState:count];
            [e dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
            [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
            [e setComputePipelineState:scan];
            [e dispatchThreadgroups:MTLSizeMake(1, 1, 1)
                threadsPerThreadgroup:MTLSizeMake(std::min<NSUInteger>(tezhip_tess_scan_threads, scan.maxTotalThreadsPerThreadgroup), 1, 1)];
            [e memoryBarrierWithScope:MTLBarrierScopeBuffers];
            [e setComputePipelineState:emit];
            [e dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
            [e endEncoding];
            [cb commit];
            [cb waitUntilCompleted];
            if (cb.error) { fprintf(stderr, "GPU: %s\n", cb.error.localizedDescription.UTF8String); return 1; }
            const uint8_t *base = (const uint8_t *)out.contents;
            const uint32_t *offs = (const uint32_t *)(base + places_at);
            const uint32_t *tot = (const uint32_t *)(base + totals_at);
            const uint32_t *pt = (const uint32_t *)(base + coords_at);
            const uint32_t *pr = (const uint32_t *)(base + prims_at);
            const uint32_t arity = p.output == 0 ? 1 : p.output == 1 ? 2 : 3;
            bool dropping = false;
            for (uint32_t k = 0; k < n; ++k) {
                const size_t q = at[cases_in[k]];
                const uint32_t rp = ref[q];
                const uint32_t *ruv = &ref[q + 1];
                const uint32_t ri = ref[q + 1 + 2 * rp];
                const uint32_t *rix = &ref[q + 2 + 2 * rp];
                const uint32_t pb = offs[2 * k], qb = offs[2 * k + 1];
                ++checked;
                // Dropped patches are a suffix of the batch.
                if (pb == 0xffffffffu) { ++dropped; dropping = true; continue; }
                bool ok = !dropping;
                const bool last = k + 1 == n || offs[2 * (k + 1)] == 0xffffffffu;
                const uint32_t next_p = last ? tot[0] : offs[2 * (k + 1)], next_q = last ? tot[1] : offs[2 * (k + 1) + 1];
                const uint32_t mp = next_p - pb, mq = next_q - qb;
                ok = ok && mp == rp && mq * arity == ri;
                for (uint32_t j = 0; ok && j < rp; ++j) ok = pt[2 * (pb + j)] == ruv[2 * j] && pt[2 * (pb + j) + 1] == ruv[2 * j + 1];
                // Each primitive: its patch (25 bits) and its points' indices in the patch (13 bits
                // each), unused ones 0 (tessellator_msl.h's tezhip_tess_pack).
                for (uint32_t j = 0; ok && j < mq; ++j) {
                    const uint32_t x = pr[2 * (qb + j)], y = pr[2 * (qb + j) + 1];
                    const uint32_t local[3] = {(x >> 25) | ((y & 63) << 7), (y >> 6) & 0x1fff, y >> 19};
                    if ((x & 0x1ffffff) != k) ok = false;
                    for (uint32_t a = 0; ok && a < 3; ++a) ok = local[a] == (a < arity ? rix[j * arity + a] : 0);
                }
                if (!ok) {
                    if (failed < 12) {
                        const uint32_t *w = &sweep[cases_in[k] * 9];
                        float x[6]; memcpy(x, w + 3, 24);
                        fprintf(stderr, "case %zu (patch %u): domain %u spacing %u output %u factors %g %g %g %g %g %g: points %u (ref %u), indices %u (ref %u)\n",
                            cases_in[k], k, w[0], w[1], w[2], x[0], x[1], x[2], x[3], x[4], x[5], mp, rp, mq * arity, ri);
                    }
                    ++failed;
                }
            }
        }
        printf("%s math%s: %zu patches, %zu differ, %zu dropped\n", fast ? "fast" : "safe", repeat > 1 ? ", repeated" : "", checked, failed, dropped);
        return failed ? 1 : 0;
    }
}
