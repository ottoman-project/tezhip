// Whether the GPU bounds texel accesses itself, as tezhip_mtl_host_bounded_texels answers and Direct3D's
// stages leave out their guards by: random reads outside views (2D, a slice and a part of an array, 3D, depth, 4x, texel buffers) give zeros,
// writes outside a view change nothing, and null textures read and sample as zeros. A GPU Tezhip trusts (Apple 8) must pass; another may
// fail, and one that passes here can be trusted too.
#import <Metal/Metal.h>
#include <stdio.h>

static id<MTLDevice> gpu;
static id<MTLCommandQueue> queue;

// Coordinates past `n`: just past, far, negative, wrapping at 16 bits, any.
static NSString *const head = @"#include <metal_stdlib>\nusing namespace metal;\n"
    "static uint rnd(thread uint &s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }\n"
    "static uint any_of(thread uint &s, uint n) {\n"
    "  if (rnd(s) & 1u) return rnd(s) % n;\n"
    "  uint r = rnd(s), m = rnd(s) % 6u;\n"
    "  return m == 0u ? r % (n + 4u) : m == 1u ? n + r % 64u : m == 2u ? r : m == 3u ? ~(r % 70u) : m == 4u ? ((r % 9u) << 16) + rnd(s) % n : r & 0xffffu;\n"
    "}\n";

static const uint32_t *run(NSString *body, NSString *type, id<MTLTexture> view, id<MTLTexture> parent) {
    static id<MTLBuffer> handle, counts;
    if (!handle) {
        handle = [gpu newBufferWithLength:64 options:0];
        counts = [gpu newBufferWithLength:64 options:0];
    }
    memset(counts.contents, 0, 64);
    *(MTLResourceID *)handle.contents = view ? view.gpuResourceID : (MTLResourceID){0};
    NSString *source = [NSString stringWithFormat:@"%@struct H { %@ t; };\nkernel void k(constant H &handles [[buffer(0)]], device atomic_uint *o [[buffer(1)]], uint i [[thread_position_in_grid]]) {\n"
        "  uint s = i * 2654435761u + 77u; for (int j = 0; j < 4; j++) rnd(s);\n  auto t = handles.t;\n%@}\n", head, type, body];
    NSError *error = nil;
    id<MTLLibrary> library = [gpu newLibraryWithSource:source options:nil error:&error];
    id<MTLComputePipelineState> pipeline = library ? [gpu newComputePipelineStateWithFunction:[library newFunctionWithName:@"k"] error:&error] : nil;
    if (!pipeline) { fprintf(stderr, "%s\n", error.localizedDescription.UTF8String); exit(2); }
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    id<MTLComputeCommandEncoder> e = [commands computeCommandEncoder];
    [e setComputePipelineState:pipeline];
    if (parent) {
        [e useResource:view usage:MTLResourceUsageRead | (view.usage & MTLTextureUsageShaderWrite ? MTLResourceUsageWrite : 0)];
        [e useResource:parent usage:MTLResourceUsageRead | (parent.usage & MTLTextureUsageShaderWrite ? MTLResourceUsageWrite : 0)];
    }
    [e setBuffer:handle offset:0 atIndex:0];
    [e setBuffer:counts offset:0 atIndex:1];
    [e dispatchThreads:MTLSizeMake(1 << 19, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
    [e endEncoding];
    [commands commit];
    [commands waitUntilCompleted];
    if (commands.error) { fprintf(stderr, "%s\n", commands.error.localizedDescription.UTF8String); exit(2); }
    return counts.contents;
}

// Reads of a view of w x h (x n layers or depth) with `levels` levels or samples: nonzero outside, or zero inside, is wrong.
static int reads(const char *name, NSString *type, NSString *read, id<MTLTexture> view, id<MTLTexture> parent, int w, int h, int n, int levels, bool mips, bool deep) {
    const uint32_t *c = run([NSString stringWithFormat:@"  uint l = any_of(s, %du), m = %d ? min(l, 31u) : 0u, w = max(%du >> m, 1u), h = max(%du >> m, 1u), n = %d ? max(%du >> m, 1u) : %du;\n"
        "  uint x = any_of(s, w), y = any_of(s, h), z = any_of(s, n); if (%d) z = 0u; if (%d) l = 0u;\n"
        "  bool inside = l < %du && x < w && y < h && z < n; float r = t.%@.x;\n"
        "  atomic_fetch_add_explicit(&o[inside ? (r != 0 ? 0 : 1) : (r != 0 ? 3 : 2)], 1u, memory_order_relaxed);\n", levels, mips, w, h, deep, n, n, n == 1, levels == 1, levels, read], type, view, parent);
    const bool wrong = c[1] || c[3] || !c[0] || !c[2];
    if (wrong) printf("%s: %u read inside (%u zero), %u outside (%u not zero)\n", name, c[0] + c[1], c[1], c[2] + c[3], c[3]);
    return wrong;
}

// Samples of null textures through every kind of sampler: nonzero is wrong. Kernels, and pixels for implicit levels of detail.
static int null_samples(void) {
    static const struct { const char *type, *access; bool compares, pixels, scalar; } kinds[] = {
        {"texture2d<float>", "sample(q, p.xy, level(l))", false, false, false}, {"texture2d<float>", "sample(q, p.xy, gradient2d(p.yz, p.zx))", false, false, false},
        {"texture2d<float>", "sample(q, p.xy, level(l), int2(3, -2))", false, false, false}, {"texture2d<float>", "gather(q, p.xy)", false, false, false}, {"texture2d<uint>", "gather(q, p.xy)", false, false, false},
        {"texture2d_array<float>", "sample(q, p.xy, i & 7u, level(l))", false, false, false}, {"texture3d<float>", "sample(q, p, level(l))", false, false, false},
        {"texturecube<float>", "sample(q, p, level(l))", false, false, false}, {"texturecube_array<float>", "sample(q, p, i & 3u, level(l))", false, false, false},
        {"depth2d<float>", "sample_compare(q, p.xy, r, level(0))", true, false, true}, {"depth2d<float>", "gather_compare(q, p.xy, r)", true, false, false},
        {"depth2d_array<float>", "sample_compare(q, p.xy, i & 7u, r, level(0))", true, false, true},
        {"depthcube<float>", "sample_compare(q, p, r, level(0))", true, false, true}, {"depthcube_array<float>", "sample_compare(q, p, i & 3u, r, level(0))", true, false, true},
        {"texture2d<float>", "sample(q, p.xy)", false, true, false}, {"texture2d<float>", "sample(q, p.xy, bias(l - 8.0f))", false, true, false},
        {"texture2d<float>", "sample(q, p.xy, min_lod_clamp(l))", false, true, false}, {"texture2d_array<float>", "sample(q, p.xy, i & 7u)", false, true, false},
        {"texturecube<float>", "sample(q, p)", false, true, false}, {"texture3d<float>", "sample(q, p)", false, true, false},
        {"depth2d<float>", "sample_compare(q, p.xy, r)", true, true, true}, {"depth2d_array<float>", "sample_compare(q, p.xy, i & 7u, r)", true, true, true},
        {"depthcube<float>", "sample_compare(q, p, r)", true, true, true}};
    id<MTLBuffer> count = [gpu newBufferWithLength:64 options:0];
    int wrong = 0;
    for (size_t k = 0; k < sizeof kinds / sizeof *kinds; k++) {
        NSString *source = [NSString stringWithFormat:@"%@struct H { %s t; ulong unused; sampler q; };\n"
            "vertex float4 v(uint i [[vertex_id]]) { return float4(i == 1u ? 3.0f : -1.0f, i == 2u ? 3.0f : -1.0f, 0, 1); }\n"
            "%s\n  uint s = i * 2654435761u + 77u; for (int j = 0; j < 4; j++) rnd(s);\n"
            "  float3 p; for (int j = 0; j < 3; j++) p[j] = float(rnd(s) & 1023u) / 256.0f - 1.5f;\n"
            "  float l = float(rnd(s) & 15u), r = (i & 3u) == 0u ? 0.0f : (i & 3u) == 1u ? 1.0f : float(rnd(s) & 255u) / 200.0f - 0.1f; sampler q = h.q;\n"
            "  auto x = h.t.%s; if (%s) atomic_fetch_add_explicit(&o[0], 1u, memory_order_relaxed);\n}\n", head, kinds[k].type,
            kinds[k].pixels ? "fragment void f(float4 at [[position]], constant H &h [[buffer(0)]], device atomic_uint *o [[buffer(1)]]) { uint i = uint(at.y) * 128u + uint(at.x);"
                            : "kernel void f(constant H &h [[buffer(0)]], device atomic_uint *o [[buffer(1)]], uint i [[thread_position_in_grid]]) {",
            kinds[k].access, kinds[k].scalar ? "x != 0" : "any(x != 0)"];
        NSError *error = nil;
        id<MTLLibrary> library = [gpu newLibraryWithSource:source options:nil error:&error];
        id<MTLComputePipelineState> kernel = nil;
        id<MTLRenderPipelineState> pixels = nil;
        if (library && kinds[k].pixels) {
            MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
            d.vertexFunction = [library newFunctionWithName:@"v"]; d.fragmentFunction = [library newFunctionWithName:@"f"];
            d.rasterSampleCount = 1;
            pixels = [gpu newRenderPipelineStateWithDescriptor:d error:&error];
        } else if (library) kernel = [gpu newComputePipelineStateWithFunction:[library newFunctionWithName:@"f"] error:&error];
        if (!kernel && !pixels) { fprintf(stderr, "%s\n", error.localizedDescription.UTF8String); exit(2); }
        // Six address modes (three colours of border), three filters, eight comparisons: all in one command buffer.
        NSMutableArray *samplers = [NSMutableArray new];
        id<MTLCommandBuffer> commands = [queue commandBuffer];
        *(uint32_t *)count.contents = 0;
        for (int c = 0; c < (kinds[k].compares ? 8 : 1); c++) for (int address = 0; address < 8; address++) for (int filter = 0; filter < 3; filter++) {
            MTLSamplerDescriptor *d = [MTLSamplerDescriptor new];
            d.supportArgumentBuffers = YES;
            d.sAddressMode = d.tAddressMode = d.rAddressMode = (MTLSamplerAddressMode)MIN(address, 5);
            d.borderColor = (MTLSamplerBorderColor)(address > 5 ? address - 5 : 0);
            d.minFilter = d.magFilter = filter ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
            d.mipFilter = (MTLSamplerMipFilter)filter;
            if (filter == 2) d.maxAnisotropy = 8;
            if (kinds[k].compares) d.compareFunction = (MTLCompareFunction)c;
            id<MTLSamplerState> sampler = [gpu newSamplerStateWithDescriptor:d];
            [samplers addObject:sampler];
            MTLResourceID table[3] = {{0}, {0}, sampler.gpuResourceID};
            if (pixels) {
                MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
                pass.renderTargetWidth = pass.renderTargetHeight = 128; pass.defaultRasterSampleCount = 1;
                id<MTLRenderCommandEncoder> e = [commands renderCommandEncoderWithDescriptor:pass];
                [e setRenderPipelineState:pixels];
                [e setFragmentBytes:table length:sizeof table atIndex:0];
                [e setFragmentBuffer:count offset:0 atIndex:1];
                [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
                [e endEncoding];
            } else {
                id<MTLComputeCommandEncoder> e = [commands computeCommandEncoder];
                [e setComputePipelineState:kernel];
                [e setBytes:table length:sizeof table atIndex:0];
                [e setBuffer:count offset:0 atIndex:1];
                [e dispatchThreads:MTLSizeMake(1 << 14, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
                [e endEncoding];
            }
        }
        [commands commit];
        [commands waitUntilCompleted];
        if (commands.error) { fprintf(stderr, "%s\n", commands.error.localizedDescription.UTF8String); exit(2); }
        const uint32_t n = *(uint32_t *)count.contents;
        if (n) { printf("null %s.%s: %u not zero\n", kinds[k].type, kinds[k].access, n); wrong++; }
    }
    return wrong;
}

int main(void) {
    @autoreleasepool {
        gpu = MTLCreateSystemDefaultDevice();
        queue = [gpu newCommandQueue];
        const bool trusted = [gpu supportsFamily:MTLGPUFamilyApple8] && ![gpu supportsFamily:MTLGPUFamilyApple9];
        int wrong = 0;
        static const struct { const char *name; MTLPixelFormat format; int bytes; } formats[] = {{"rgba8", MTLPixelFormatRGBA8Unorm, 4},
            {"r8", MTLPixelFormatR8Unorm, 1}, {"rgba16f", MTLPixelFormatRGBA16Float, 8}, {"rgba32f", MTLPixelFormatRGBA32Float, 16}};
        static uint8_t bytes[60 * 44 * 12 * 16];
        memset(bytes, 0x3c, sizeof bytes);
        // Every texel of a 60 x 44 parent is nonzero; views take part of it.
        for (int f = 0; f < 4; f++) for (int kind = 0; kind < 4; kind++) for (int hidden = 0; hidden < 2; hidden++) {
            MTLTextureDescriptor *d = [MTLTextureDescriptor new];
            const int layers = kind == 1 || kind == 2 ? 6 : 1, depth = kind == 3 ? 12 : 1;
            d.textureType = kind == 3 ? MTLTextureType3D : kind ? MTLTextureType2DArray : MTLTextureType2D;
            d.pixelFormat = formats[f].format; d.width = 60; d.height = 44; d.depth = depth; d.arrayLength = layers; d.mipmapLevelCount = 4;
            d.usage = MTLTextureUsageShaderRead | MTLTextureUsagePixelFormatView;
            id<MTLTexture> t = [gpu newTextureWithDescriptor:d];
            for (int s = 0; s < layers; s++) for (int m = 0; m < 4; m++) {
                const int row = (60 >> m) * formats[f].bytes;
                [t replaceRegion:MTLRegionMake3D(0, 0, 0, 60 >> m, 44 >> m, MAX(depth >> m, 1)) mipmapLevel:m slice:s withBytes:bytes bytesPerRow:row
                   bytesPerImage:kind == 3 ? row * (44 >> m) : 0];
            }
            if (hidden) {   // private, laid out for the GPU
                d.storageMode = MTLStorageModePrivate;
                id<MTLTexture> p = [gpu newTextureWithDescriptor:d];
                id<MTLCommandBuffer> commands = [queue commandBuffer];
                id<MTLBlitCommandEncoder> b = [commands blitCommandEncoder];
                [b copyFromTexture:t toTexture:p];
                [b optimizeContentsForGPUAccess:p];
                [b endEncoding];
                [commands commit];
                t = p;
            }
            const bool part = kind == 1 || kind == 2;
            id<MTLTexture> view = part ? [t newTextureViewWithPixelFormat:d.pixelFormat textureType:kind == 1 ? MTLTextureType2D : MTLTextureType2DArray
                                                                  levels:NSMakeRange(1, 2) slices:NSMakeRange(2, kind)] : t;
            wrong += reads(formats[f].name, kind == 3 ? @"texture3d<float>" : kind == 2 ? @"texture2d_array<float>" : @"texture2d<float>",
                kind == 3 ? @"read(uint3(x, y, z), l)" : kind == 2 ? @"read(uint2(x, y), z, l)" : @"read(uint2(x, y), l)", view, t,
                part ? 30 : 60, part ? 22 : 44, kind == 3 ? 12 : kind == 2 ? 2 : 1, part ? 2 : 4, true, kind == 3);
        }
        // Rendered ones: depth, and four samples.
        for (int k = 0; k < 3; k++) {
            MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:k ? MTLPixelFormatRGBA8Unorm : MTLPixelFormatDepth32Float width:60 height:44 mipmapped:NO];
            d.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
            d.storageMode = MTLStorageModePrivate;
            if (k) { d.textureType = k == 1 ? MTLTextureType2DMultisample : MTLTextureType2DMultisampleArray; d.sampleCount = 4; d.arrayLength = k == 1 ? 1 : 3; }
            id<MTLTexture> t = [gpu newTextureWithDescriptor:d];
            id<MTLCommandBuffer> commands = [queue commandBuffer];
            for (int s = 0; s < (k == 2 ? 3 : 1); s++) {
                MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
                MTLRenderPassAttachmentDescriptor *a = k ? (MTLRenderPassAttachmentDescriptor *)pass.colorAttachments[0] : pass.depthAttachment;
                a.texture = t; a.slice = s; a.loadAction = MTLLoadActionClear; a.storeAction = MTLStoreActionStore;
                pass.colorAttachments[0].clearColor = MTLClearColorMake(1, 1, 1, 1);
                [[commands renderCommandEncoderWithDescriptor:pass] endEncoding];
            }
            [commands commit];
            wrong += reads(k == 0 ? "depth" : k == 1 ? "4x" : "4x array", @[@"texture2d<float>", @"texture2d_ms<float>", @"texture2d_ms_array<float>"][k],
                @[@"read(uint2(x, y), l)", @"read(uint2(x, y), l)", @"read(uint2(x, y), z, l)"][k], t, t, 60, 44, k == 2 ? 3 : 1, k ? 4 : 1, false, false);
        }
        // Writes outside one level and two layers of five.
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR32Uint width:60 height:44 mipmapped:NO];
        d.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | MTLTextureUsagePixelFormatView;
        d.storageMode = MTLStorageModeShared; d.textureType = MTLTextureType2DArray; d.arrayLength = 5; d.mipmapLevelCount = 3;
        id<MTLTexture> t = [gpu newTextureWithDescriptor:d];
        memset(bytes, 0, sizeof bytes);
        for (int s = 0; s < 5; s++) for (int m = 0; m < 3; m++) [t replaceRegion:MTLRegionMake2D(0, 0, 60 >> m, 44 >> m) mipmapLevel:m slice:s withBytes:bytes bytesPerRow:240 bytesPerImage:0];
        id<MTLTexture> view = [t newTextureViewWithPixelFormat:d.pixelFormat textureType:MTLTextureType2DArray levels:NSMakeRange(1, 1) slices:NSMakeRange(1, 2)];
        run(@"  uint x = any_of(s, 30u), y = any_of(s, 22u), z = any_of(s, 2u); if (x < 30u && y < 22u && z < 2u) return; t.write(uint4(1u), uint2(x, y), z);\n",
            @"texture2d_array<uint, access::read_write>", view, t);
        int changed = 0;
        for (int s = 0; s < 5; s++) for (int m = 0; m < 3; m++) {
            [t getBytes:bytes bytesPerRow:240 bytesPerImage:0 fromRegion:MTLRegionMake2D(0, 0, 60 >> m, 44 >> m) mipmapLevel:m slice:s];
            for (int y = 0; y < 44 >> m; y++) for (int x = 0; x < 60 >> m; x++) changed += ((uint32_t *)bytes)[60 * y + x] != 0;
        }
        if (changed) printf("writes: %d texels outside the view changed\n", changed);
        wrong += changed != 0;
        // Texel buffers of many lengths, inside a buffer of nonzero bytes: reads and writes just past, far past and wrapping.
        static const struct { const char *name; MTLPixelFormat format; int bytes; bool whole; } texels[] = {{"rgba32f", MTLPixelFormatRGBA32Float, 16, false},
            {"r32u", MTLPixelFormatR32Uint, 4, true}, {"rgba8", MTLPixelFormatRGBA8Unorm, 4, false}, {"r8", MTLPixelFormatR8Unorm, 1, false},
            {"r16u", MTLPixelFormatR16Uint, 2, true}, {"rgba16f", MTLPixelFormatRGBA16Float, 8, false}};
        static const uint32_t lengths[] = {1, 3, 16, 63, 64, 65, 1000, 1023, 1024, 1025, 4097, 16383, 16384, 16385, 65537, 1000003};
        for (int f = 0; f < 6; f++) for (int k = 0; k < 16; k++) {
            const uint32_t n = lengths[k];
            const size_t length = 256 + (size_t)n * texels[f].bytes + (1 << 20);
            id<MTLBuffer> buffer = [gpu newBufferWithLength:length options:0];
            memset(buffer.contents, 0x3c, length);
            MTLTextureDescriptor *d = [MTLTextureDescriptor textureBufferDescriptorWithPixelFormat:texels[f].format width:n resourceOptions:0
                usage:MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite];
            id<MTLTexture> t = [buffer newTextureWithDescriptor:d offset:256 bytesPerRow:n * texels[f].bytes];
            NSString *at = [NSString stringWithFormat:@"  const uint n = %uu; uint m = i & 7u, r = rnd(s), x = m == 0u ? r %% n : m < 3u ? n + i / 8u : m == 3u ? n + r %% 4096u : m == 4u ? r\n"
                "    : m == 5u ? ~(i / 8u) : m == 6u ? ((r %% 64u) << 16) + n + i %% 97u : ((1u + r %% 15u) << 28) + (i / 8u) %% n;\n", n];
            NSString *type = texels[f].whole ? @"texture_buffer<uint, access::read_write>" : @"texture_buffer<float, access::read>";
            const uint32_t *c = run([at stringByAppendingString:@"  bool inside = x < n, some = t.read(x).x != 0;\n"
                "  atomic_fetch_add_explicit(&o[inside ? (some ? 0 : 1) : (some ? 3 : 2)], 1u, memory_order_relaxed);\n"], type, t, t);
            if (c[1] || c[3] || !c[0] || !c[2]) {
                printf("%s buffer of %u: %u read inside (%u zero), %u outside (%u not zero)\n", texels[f].name, n, c[0] + c[1], c[1], c[2] + c[3], c[3]);
                wrong++;
            }
            if (!texels[f].whole) continue;
            run([at stringByAppendingString:@"  if (x >= n) t.write(uint4(0u), x);\n"], type, t, t);
            size_t written = 0;
            for (size_t b = 0; b < length; b++) written += ((uint8_t *)buffer.contents)[b] != 0x3c;
            if (written) { printf("%s buffer of %u: %zu bytes outside written\n", texels[f].name, n, written); wrong++; }
        }
        // Null textures.
        NSArray *types = @[@"texture2d<float>", @"texture2d_array<float>", @"texture3d<float>", @"texture2d_ms<float>", @"texture2d_ms_array<float>", @"texture2d<uint>",
                           @"texture2d<float, access::read_write>", @"texture2d_array<int, access::read_write>", @"texture3d<float, access::read_write>",
                           @"texture_buffer<float, access::read>", @"texture_buffer<uint, access::read_write>"];
        NSArray *accesses = @[@"read(u, i & 3u)", @"read(u, i & 7u, i & 3u)", @"read(uint3(u, i & 7u), 0)", @"read(u, i & 3u)", @"read(u, i & 7u, i & 3u)", @"read(u, 0)",
                              @"read(u)", @"read(u, i & 7u)", @"read(uint3(u, i & 7u))", @"read(i)", @"read(i * 65537u)"];
        for (int k = 0; k < 11; k++) {
            const uint32_t *c = run([NSString stringWithFormat:@"  uint2 u = uint2(i & 511u, i >> 9); if (any(t.%@ != 0)) atomic_fetch_add_explicit(&o[0], 1u, memory_order_relaxed);\n", accesses[k]], types[k], nil, nil);
            if (c[0]) printf("null %s: %u not zero\n", [types[k] UTF8String], c[0]);
            wrong += c[0] != 0;
        }
        wrong += null_samples();
        printf("texel_bounds: %s: %s%s\n", gpu.name.UTF8String, wrong ? "not bounded" : "bounded", trusted ? "" : " (Tezhip keeps its guards)");
        return trusted && wrong;
    }
}
