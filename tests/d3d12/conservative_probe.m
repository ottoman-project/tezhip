// Probe: conservative rasterization by grown triangles. Apple M2 Pro, macOS 26.3: the grown
// triangles with the fragment test give exactly the pixels whose squares the triangles touch (none extra, none missing),
// a superset of plain rasterization, attributes within 2e-4 of it.
// Standalone: clang -fobjc-arc -framework Metal -framework Foundation tests/d3d12/conservative_probe.m -o conservative_probe
// Each vertex function invocation reads its
// triangle's three clip-space vertices, grows the triangle in pixels by the semi-diagonal, and outputs its corner as an
// affine combination of the originals (perspective-correct barycentrics); the fragment function keeps pixels whose square
// the original triangle touches (edges and box), and writes the interpolated attribute and a coverage flag.
#import <Metal/Metal.h>
#include <stdio.h>
#include <math.h>
static NSString *const source = @R"(
#include <metal_stdlib>
using namespace metal;
struct In { float x, y, z, w, a; };
float4 pos(In v) { return float4(v.x, v.y, v.z, v.w); }
struct V { float4 p [[position]]; float a; float3 e0 [[flat]]; float3 e1 [[flat]]; float3 e2 [[flat]]; float4 box [[flat]]; };
constant float2 view = float2(32, 32);
float2 screen(float4 c) { return float2((c.x / c.w * 0.5 + 0.5) * view.x, (0.5 - c.y / c.w * 0.5) * view.y); }
float3 edge(float2 a, float2 b, float2 inside) {   // a*x + b*y + c >= 0 inside
    float3 e = float3(a.y - b.y, b.x - a.x, a.x * b.y - a.y * b.x);
    if (dot(e, float3(inside, 1)) < 0) e = -e;
    return e;
}
vertex V vs(uint id [[vertex_id]], device const In *v [[buffer(0)]], constant uint &grow [[buffer(1)]]) {
    uint t = id / 3, k = id % 3;
    In in[3] = { v[3 * t], v[3 * t + 1], v[3 * t + 2] };
    float4 P[3] = { pos(in[0]), pos(in[1]), pos(in[2]) };
    float2 s[3] = { screen(P[0]), screen(P[1]), screen(P[2]) };
    float2 c = (s[0] + s[1] + s[2]) / 3;
    float3 e[3] = { edge(s[1], s[2], c), edge(s[2], s[0], c), edge(s[0], s[1], c) };   // e[i] opposite vertex i
    V out;
    out.e0 = e[0]; out.e1 = e[1]; out.e2 = e[2];
    out.box = float4(min(s[0], min(s[1], s[2])), max(s[0], max(s[1], s[2])));
    if (!grow) { out.p = P[k]; out.a = in[k].a; return out; }
    // Grown edges: each moved out by the semi-diagonal along its normal; corner k meets the two edges at vertex k.
    float3 g[3];
    for (uint i = 0; i < 3; i++) g[i] = float3(e[i].xy, e[i].z + 0.5 * (abs(e[i].x) + abs(e[i].y)));
    float3 p1 = g[(k + 1) % 3], p2 = g[(k + 2) % 3];
    float det = p1.x * p2.y - p1.y * p2.x;
    float2 q = float2(-(p1.z * p2.y - p2.z * p1.y), -(p1.x * p2.z - p2.x * p1.z)) / det;
    // Screen barycentrics of q in the original triangle, then perspective-correct weights.
    float area = dot(e[0], float3(s[0], 1));
    float3 l = float3(dot(e[0], float3(q, 1)), dot(e[1], float3(q, 1)), dot(e[2], float3(q, 1))) / area;
    float3 mu = l / float3(P[0].w, P[1].w, P[2].w);
    mu /= (mu.x + mu.y + mu.z);
    out.p = mu.x * P[0] + mu.y * P[1] + mu.z * P[2];
    out.a = mu.x * in[0].a + mu.y * in[1].a + mu.z * in[2].a;
    return out;
}
fragment float4 fs(V in [[stage_in]], constant uint &grow [[buffer(1)]]) {
    float2 c = in.p.xy;
    if (grow) {
        float3 e[3] = { in.e0, in.e1, in.e2 };
        for (uint i = 0; i < 3; i++) if (dot(e[i], float3(c, 1)) + 0.5 * (abs(e[i].x) + abs(e[i].y)) < 0) discard_fragment();
        if (c.x + 0.5 < in.box.x || c.y + 0.5 < in.box.y || c.x - 0.5 > in.box.z || c.y - 0.5 > in.box.w) discard_fragment();
    }
    return float4(in.a, 1, 0, 1);
}
)";

// Whether pixel (px, py)'s square meets the triangle (screen space): separating axis test on its edges and the box.
static int touches(const float s[3][2], int px, int py) {
    float cx = px + 0.5f, cy = py + 0.5f;
    float mx = fminf(s[0][0], fminf(s[1][0], s[2][0])), Mx = fmaxf(s[0][0], fmaxf(s[1][0], s[2][0]));
    float my = fminf(s[0][1], fminf(s[1][1], s[2][1])), My = fmaxf(s[0][1], fmaxf(s[1][1], s[2][1]));
    if (cx + 0.5f < mx || cx - 0.5f > Mx || cy + 0.5f < my || cy - 0.5f > My) return 0;
    float gx = (s[0][0] + s[1][0] + s[2][0]) / 3, gy = (s[0][1] + s[1][1] + s[2][1]) / 3;
    for (int i = 0; i < 3; i++) {
        const float *a = s[(i + 1) % 3], *b = s[(i + 2) % 3];
        float ea = a[1] - b[1], eb = b[0] - a[0], ec = a[0] * b[1] - a[1] * b[0];
        if (ea * gx + eb * gy + ec < 0) { ea = -ea; eb = -eb; ec = -ec; }
        if (ea * cx + eb * cy + ec + 0.5f * (fabsf(ea) + fabsf(eb)) < 0) return 0;
    }
    return 1;
}
int main(void) {
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    NSError *err = nil;
    id<MTLLibrary> lib = [dev newLibraryWithSource:source options:nil error:&err];
    if (!lib) { printf("%s\n", err.description.UTF8String); return 1; }
    MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
    pd.vertexFunction = [lib newFunctionWithName:@"vs"]; pd.fragmentFunction = [lib newFunctionWithName:@"fs"];
    pd.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA32Float;
    id<MTLRenderPipelineState> p = [dev newRenderPipelineStateWithDescriptor:pd error:&err];
    if (!p) { printf("%s\n", err.description.UTF8String); return 1; }
    // Triangles in clip space with varying w: a thin sliver and a large one (attribute check), a = x-ish ramp.
    float tri[2][3][5] = {
        {{-0.9f, -0.80f, 0, 1, 0}, {0.9f, -0.78f, 0, 1, 1}, {-0.9f, -0.77f, 0, 1, 0}},   // a sliver less than a pixel tall
        {{-1.6f, 1.6f, 0, 2, 0}, {0.4f, 0.2f, 0, 1, 1}, {-0.6f, -0.2f, 0, 1, 0.5f}},       // perspective (w 2 and 1)
    };
    id<MTLBuffer> vb = [dev newBufferWithBytes:tri length:sizeof tri options:MTLResourceStorageModeShared];
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA32Float width:32 height:32 mipmapped:NO];
    td.usage = MTLTextureUsageRenderTarget; td.storageMode = MTLStorageModeShared;
    float images[2][32 * 32 * 4];
    for (uint32_t grow = 0; grow < 2; grow++) {
        id<MTLTexture> t = [dev newTextureWithDescriptor:td];
        id<MTLCommandQueue> q = [dev newCommandQueue];
        id<MTLCommandBuffer> cb = [q commandBuffer];
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture = t; rp.colorAttachments[0].loadAction = MTLLoadActionClear;
        rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0); rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> r = [cb renderCommandEncoderWithDescriptor:rp];
        [r setRenderPipelineState:p]; [r setVertexBuffer:vb offset:0 atIndex:0];
        [r setVertexBytes:&grow length:4 atIndex:1]; [r setFragmentBytes:&grow length:4 atIndex:1];
        [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6]; [r endEncoding];
        [cb commit]; [cb waitUntilCompleted];
        [t getBytes:images[grow] bytesPerRow:32 * 16 fromRegion:MTLRegionMake2D(0, 0, 32, 32) mipmapLevel:0];
    }
    int plain = 0, grown = 0, lost = 0, worst_bad = 0; float worst = 0;
    for (int i = 0; i < 32 * 32; i++) {
        int a = images[0][4 * i + 1] > 0, b = images[1][4 * i + 1] > 0;
        plain += a; grown += b; if (a && !b) lost++;
        if (a && b) { float d = fabsf(images[0][4 * i] - images[1][4 * i]); if (d > worst) worst = d; if (d > 1e-4f) worst_bad++; }
    }
    // The sliver: rows it touches (y from 0.77 to 0.80 of NDC -> pixel rows ~28.3-28.8): plain rasterization may miss it.
    int sliver_plain = 0, sliver_grown = 0;
    for (int x = 0; x < 32; x++) for (int y = 26; y < 32; y++) { sliver_plain += images[0][4 * (y * 32 + x) + 1] > 0; sliver_grown += images[1][4 * (y * 32 + x) + 1] > 0; }
    int extra = 0, missing = 0;
    for (int y = 0; y < 32; y++) for (int x = 0; x < 32; x++) {
        int want = 0;
        for (int t = 0; t < 2; t++) {
            float sc[3][2];
            for (int k = 0; k < 3; k++) { float w = tri[t][k][3]; sc[k][0] = (tri[t][k][0] / w * 0.5f + 0.5f) * 32; sc[k][1] = (0.5f - tri[t][k][1] / w * 0.5f) * 32; }
            want |= touches(sc, x, y);
        }
        int got = images[1][4 * (y * 32 + x) + 1] > 0;
        if (got && !want) extra++;
        if (want && !got) missing++;
    }
    printf("exact: extra %d missing %d\n", extra, missing);
    printf("pixels plain %d grown %d (lost %d); sliver rows plain %d grown %d; attribute worst diff %g (%d over 1e-4)\n",
           plain, grown, lost, sliver_plain, sliver_grown, worst, worst_bad);
    return 0;
}
