#include "renderer.h"
#include "shader.h"
#include "../target.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <algorithm>
#include <new>
#include <set>
#include <unistd.h>
#include <pthread.h>
#include <mach/mach.h>
#include <sys/mman.h>
#import <IOSurface/IOSurface.h>
#import <CoreVideo/CVPixelBuffer.h>
#import <QuartzCore/CATransaction.h>

extern "C" uint32_t tezhip_mtl_color_mask(uint32_t);

// Wine's Unix dispatcher is still on the calling thread. Its macOS ID is
// the one printed by sample, even for a 32-bit application under Rosetta.
extern "C" uint32_t tezhip_trace_thread(uint64_t *tid, int64_t *cpu_ns) {
    if (pthread_threadid_np(nullptr, tid) != 0)
        *tid = 0;
    // CLOCK_THREAD_CPUTIME_ID undercounts translated execution on Rosetta.
    // Borrow the current thread's port. Mach reports user and system time in microseconds.
    thread_basic_info_data_t info;
    mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
    *cpu_ns = -1;
    if (thread_info(pthread_mach_thread_np(pthread_self()), THREAD_BASIC_INFO,
                    reinterpret_cast<thread_info_t>(&info), &count) == KERN_SUCCESS) {
        *cpu_ns = (int64_t(info.user_time.seconds) + info.system_time.seconds) * 1000000000LL
                + (info.user_time.microseconds + info.system_time.microseconds) * 1000LL;
    }
    return uint32_t(getpid());
}

// The Metal side of src/conversion/target: native objects for every frontend.
namespace {
// Compact images' moves to other textures (widen): `gate` counts those whose descriptors have changed, which submissions after a
// move wait for. Held by the copies' handlers too, which may outlive the device.
struct TzMoves {
    std::mutex lock;
    TzResidency *residency = nullptr;   // null once the device is gone
    id<MTLSharedEvent> gate = nil;
    std::atomic<uint64_t> last{0};      // the moves begun (Device::textures held)
    uint64_t done = 0;                  // ... and the first of them finished, with `early` ones past them
    std::set<uint64_t> early;
};
struct Device {
    id<MTLDevice> gpu = nil;
    id<MTLCommandQueue> queue = nil;
    TzArgumentPages pages;
    // Submissions that ask for it signal their serial here, so a timed wait can
    // block on the event rather than poll.
    id<MTLSharedEvent> timeline = nil;
    // Depth and stencil tests off, for pipelines without them.
    id<MTLDepthStencilState> noDepthStencil = nil;
    // Where passes with occlusion queries count (see TzVisibility).
    TzVisibility visibility;
    // Its memory shaders may reach by address (TzAddressed), shared with that memory.
    std::shared_ptr<TzAddressed> addressed = std::make_shared<TzAddressed>();
    // A D3D12 device's (tezhip_mtl_host_heaps): its residency set and its encoders' serial fence
    // (renderer.mm's Encoder::serial); none for other devices.
    TzResidency *residency = nullptr;
    id<MTLFence> serial = nil;
    // The GPU timestamp counter's rate in hertz, measured at its first use (0 before).
    std::atomic<uint64_t> timestamp_frequency{0};
    // D3D12's timestamps landing (landing.mm), from its first timestamp pool on.
    std::shared_ptr<TzLandings> landings;
    // Held shared as a D3D12 device's batches encode and commit, and alone as a compact image takes another texture (widen).
    std::shared_mutex textures;
    std::shared_ptr<TzMoves> moves;   // from its first such move on
    // Tiled resources' Metal 4 queue and event (sparse.mm), made at first use.
    TzSparse *sparse = nullptr;
    std::once_flag sparse_once;
    // New images' clears to zero (tezhip_mtl_host_zero_image), committed before the next submission.
    std::mutex zeroing_lock;
    id<MTLCommandBuffer> zeroing = nil, zeroing_last = nil;    // `zeroing_last`: the last committed
    id<MTLEvent> zeroed = nil;
    uint64_t zeroed_value = 0;
    uint32_t zeroing_count = 0;
    ~Device() {
        if (moves) {
            std::lock_guard<std::mutex> held(moves->lock);
            moves->residency = nullptr;
        }
        tezhip_sparse_destroy(sparse);
        tezhip_residency_destroy(residency, queue);
    }
};
struct Image {
    TzImage image;
    TzPass pass;
    // A sampled depth image's view with Vulkan's swizzle, which descriptors take; Metal
    // allows no swizzle on the render-target texture itself.
    id<MTLTexture> sampled = nil;
    // The minimum LOD a sampled image binding of it carries in its part 1 (tezhip_mtl_host_write_image's flag
    // 32; Direct3D 11's RESOURCE_CLAMP), 0 unless its frontend sets one.
    float minLod = 0.0f;
    // The shift such a binding carries in its part 1's high word: 1 for a view of Direct3D 11's emulated 8x textures
    // (rumi.msl's KirMsl.ms_split), 0 unless its frontend sets one.
    uint32_t split = 0;
    // A compact image's, and its views'; none for others.
    std::shared_ptr<TzCompact> compact;
    ~Image();
};
// Device memory: a shared buffer when the host maps it, else a placement heap. A shared buffer
// shaders may reach by address is in its device's registry (`addressed`) until freed.
struct Memory {
    id<MTLBuffer> buffer = nil;
    id<MTLHeap> heap = nil;
    // A dedicated display image owns a texture over an IOSurface. It
    // never has a CPU buffer mapping or a heap that can be re-placed.
    id<MTLTexture> display = nil;
    // Keep at most one previous generation per dedicated allocation.
    // A frame lease pins its own texture across binding changes, even
    // when the last reference is released on a display thread.
    id<MTLTexture> spare = nil;
    bool displayLease = false;
    void pinDisplay() {
        IOSurfaceIncrementUseCount(display.iosurface);
        displayLease = true;
    }
    std::shared_ptr<TzAddressed> addressed;
    ~Memory() {
        if (displayLease) IOSurfaceDecrementUseCount(display.iosurface);
        if (addressed) addressed->remove(buffer);
    }
};
}
// A compact image (neutral.image_flags bit 4): its views may take other formats of its class, but seldom do. Metal compresses
// textures losslessly unless they ask for pixel format views (which linear and sRGB views of each other need not), so it is made
// without, and the first view of another format moves it to a texture that asks (widen). Views and passes made from it are
// listed here, to move with it.
struct TzCompact {
    // One for all of them: held where their textures, views and targets are read or changed, other than by encoding, which
    // Device::textures (taken after it) covers.
    static std::recursive_mutex lock;
    Device *device = nullptr;
    Image *image = nullptr; // null once it is dropped
    std::vector<Image *> views;
    std::vector<TzImage *> targets;   // TzPass::formatted's
    bool wide = false;
};
std::recursive_mutex TzCompact::lock;
namespace {
// A sampler and its LOD bias, which a sampler binding's part 0 carries to the stages (Metal's own
// lodBias does nothing on Apple 8 GPUs, and setting it too would apply the bias twice where it works).
// `tie`: what a heap entry adds to the LOD (tezhip_mtl_host_sampler_bias).
struct Sampler { id<MTLSamplerState> state = nil; float bias = 0, tie = 0; };
// A Vulkan descriptor pool's sets. Each set owns one 256-byte slot of `arguments`.
struct SetPool {
    id<MTLBuffer> arguments = nil;
    std::unique_ptr<TzSet[]> sets;
    std::unique_ptr<TzTable[]> tables;
};
}

extern "C" Device *tezhip_mtl_host_open() {
    @autoreleasepool {
        auto gpu = MTLCreateSystemDefaultDevice();
        if (!tezhip_mtl_supported(gpu))
            return nullptr;
        auto queue = [gpu newCommandQueue];
        auto timeline = [gpu newSharedEvent];
        if (!queue || !timeline)
            return nullptr;
        auto none = [gpu newDepthStencilStateWithDescriptor:[MTLDepthStencilDescriptor new]];
        if (!none)
            return nullptr;
        auto device = new (std::nothrow) Device{gpu, queue};
        if (device) {
            device->timeline = timeline;
            device->noDepthStencil = none;
        }
        return device;
    }
}
extern "C" void tezhip_mtl_host_close(Device *d) { delete d; }

// Makes the device a D3D12 device's: a residency set on its queue, holding
// what shaders reach through descriptor heaps, and a serial fence ordering its encoders, for which
// Metal tracks no hazards. 0 before macOS 15, which has no residency sets.
extern "C" uint32_t tezhip_mtl_host_heaps(Device *d) {
    if (d->residency)
        return 1;
    d->serial = [d->gpu newFence];
    d->residency = d->serial ? tezhip_residency_create(d->gpu, d->queue) : nullptr;
    d->addressed->residency = d->residency;
    return d->residency ? 1 : 0;
}
// Gives another device (D3D11's, for tiled resources' memory) a residency set on its queue alone, without the serial
// fence; 1 when it has one (as tezhip_mtl_host_heaps answers), 0 before macOS 15.
extern "C" uint32_t tezhip_mtl_host_residency(Device *d) {
    if (d->residency)
        return 1;
    d->residency = tezhip_residency_create(d->gpu, d->queue);
    return d->residency ? 1 : 0;
}
// A descriptor heap of `count` 32-byte entries (heaps.mm), on a D3D12 device: `kind` 0 of views, 1 of samplers, 2 of views the
// GPU never reads.
extern "C" TzDescriptorHeap *tezhip_mtl_host_descriptor_heap(Device *d, uint32_t count, uint32_t kind) {
    return tezhip_descriptor_heap(d->gpu, d->residency, count, kind);
}

// Names the adapter Tezhip would open, with the memory Metal recommends it use.
extern "C" uint32_t tezhip_mtl_host_describe(char *name, intptr_t capacity, uint64_t *memory, uint64_t *storage_range) {
    @autoreleasepool {
        auto gpu = MTLCreateSystemDefaultDevice();
        if (!tezhip_mtl_supported(gpu) || !gpu.hasUnifiedMemory || capacity <= 0)
            return 0;
        strlcpy(name, gpu.name.UTF8String, size_t(capacity));
        *memory = gpu.recommendedMaxWorkingSetSize;
        // A buffer's whole length, which shaders see as a 32-bit byte count.
        *storage_range = std::min<uint64_t>(gpu.maxBufferLength, UINT32_MAX);
        return 1;
    }
}

extern "C" TzBuffer *tezhip_mtl_host_buffer(Device *d, uint32_t bytes) {
    @autoreleasepool {
        auto buffer = [d->gpu newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        return buffer ? new (std::nothrow) TzBuffer{buffer, 0, bytes} : nullptr;
    }
}
// Pages below 4 GB for buffers a 32-bit Windows program maps: given by the Windows side, which alone may take addresses
// there, and kept here, as Metal lets a buffer's memory go on a thread that may not call Windows. The free ones hold zeros, as a new
// buffer of Metal's own does.
namespace {
struct LowPages {
    static constexpr uint64_t granule = 16384;  // Metal takes whole pages, of the Mac's size
    std::mutex lock;
    std::map<uintptr_t, uint64_t> spans;        // the free ones: address, bytes; no two touch

    void give(uintptr_t at, uint64_t bytes) {
        std::lock_guard<std::mutex> held(lock);
        auto next = spans.lower_bound(at);
        if (next != spans.end() && at + bytes == next->first) {
            bytes += next->second;
            next = spans.erase(next);
        }
        if (next != spans.begin()) {
            auto before = std::prev(next);
            if (before->first + before->second == at) {
                before->second += bytes;
                return;
            }
        }
        spans.emplace(at, bytes);
    }
    // The smallest span that has room, so large ones stay whole; nullptr for none.
    void *take(uint64_t bytes) {
        std::lock_guard<std::mutex> held(lock);
        auto best = spans.end();
        for (auto i = spans.begin(); i != spans.end(); ++i)
            if (i->second >= bytes && (best == spans.end() || i->second < best->second))
                best = i;
        if (best == spans.end())
            return nullptr;
        const uintptr_t at = best->first;
        const uint64_t left = best->second - bytes;
        spans.erase(best);
        if (left)
            spans.emplace(at + bytes, left);
        return reinterpret_cast<void *>(at);
    }
};
LowPages &low_pages() {
    static auto *pages = new LowPages;          // for good: Metal may let buffers go as the process ends
    return *pages;
}
}
extern "C" void tezhip_mtl_host_low_pages(void *pages, uint64_t bytes) {
    // Windows hands out whole 64 KiB.
    low_pages().give(reinterpret_cast<uintptr_t>(pages), bytes);
}
extern "C" TzBuffer *tezhip_mtl_host_low_buffer(Device *d, uint32_t bytes) {
    @autoreleasepool {
        const uint64_t size = (std::max<uint64_t>(bytes, 1) + LowPages::granule - 1) & ~(LowPages::granule - 1);
        void *at = low_pages().take(size);
        if (!at)
            return nullptr;
        auto buffer = [d->gpu newBufferWithBytesNoCopy:at length:size options:MTLResourceStorageModeShared
            deallocator:^(void *base, NSUInteger length) {
                memset(base, 0, length);
                low_pages().give(reinterpret_cast<uintptr_t>(base), length);
            }];
        if (!buffer) {
            low_pages().give(reinterpret_cast<uintptr_t>(at), size);
            return nullptr;
        }
        return new (std::nothrow) TzBuffer{buffer, 0, bytes};
    }
}
extern "C" void tezhip_mtl_host_buffer_drop(TzBuffer *buffer) { delete buffer; }
extern "C" void *tezhip_mtl_host_mapping(const TzBuffer *buffer) { return buffer->storage.contents; }

// The pixel format of a color or depth format (a VkFormat number), or Invalid.
// A vertex buffer layout's step from a binding's (target.h VertexBinding): per vertex, per
// instance at the binding's divisor, or (Vulkan's divisor 0) per instance at the largest rate,
// which reads the base instance's element for every instance (probed: Metal fetches the base
// instance's element plus (instance - base) / rate).
static void set_step(MTLVertexBufferLayoutDescriptor *layout, uint32_t step) {
    const uint32_t kind = step & 0xff, divisor = step >> 8;
    if (kind == 1) {
        layout.stepFunction = MTLVertexStepFunctionPerInstance;
        layout.stepRate = divisor > 1 ? divisor : 1;
    } else if (kind == 3) {
        layout.stepFunction = MTLVertexStepFunctionPerInstance;
        layout.stepRate = UINT32_MAX;
    } else {
        layout.stepFunction = MTLVertexStepFunctionPerVertex;
        layout.stepRate = 1;
    }
}

static MTLPixelFormat pixel_format(uint32_t format);
MTLPixelFormat tezhip_pixel_format(uint32_t format) { return pixel_format(format); }
static MTLPixelFormat pixel_format(uint32_t format) {
    switch (format) {
    case 9: return MTLPixelFormatR8Unorm;
    case 10: return MTLPixelFormatR8Snorm;
    case 13: return MTLPixelFormatR8Uint;
    case 14: return MTLPixelFormatR8Sint;
    case 16: return MTLPixelFormatRG8Unorm;
    case 17: return MTLPixelFormatRG8Snorm;
    case 20: return MTLPixelFormatRG8Uint;
    case 21: return MTLPixelFormatRG8Sint;
    case 37: return MTLPixelFormatRGBA8Unorm;
    case 38: return MTLPixelFormatRGBA8Snorm;
    case 41: return MTLPixelFormatRGBA8Uint;
    case 42: return MTLPixelFormatRGBA8Sint;
    case 43: return MTLPixelFormatRGBA8Unorm_sRGB;
    case 44: return MTLPixelFormatBGRA8Unorm;
    case 50: return MTLPixelFormatBGRA8Unorm_sRGB;
    // Vulkan's A2B10G10R10 and B10G11R11 pack red in the low bits, as Metal's do.
    case 64: return MTLPixelFormatRGB10A2Unorm;
    case 68: return MTLPixelFormatRGB10A2Uint;
    case 70: return MTLPixelFormatR16Unorm;
    case 71: return MTLPixelFormatR16Snorm;
    case 74: return MTLPixelFormatR16Uint;
    case 75: return MTLPixelFormatR16Sint;
    case 76: return MTLPixelFormatR16Float;
    case 77: return MTLPixelFormatRG16Unorm;
    case 78: return MTLPixelFormatRG16Snorm;
    case 81: return MTLPixelFormatRG16Uint;
    case 82: return MTLPixelFormatRG16Sint;
    case 83: return MTLPixelFormatRG16Float;
    case 91: return MTLPixelFormatRGBA16Unorm;
    case 92: return MTLPixelFormatRGBA16Snorm;
    case 95: return MTLPixelFormatRGBA16Uint;
    case 96: return MTLPixelFormatRGBA16Sint;
    case 97: return MTLPixelFormatRGBA16Float;
    case 98: return MTLPixelFormatR32Uint;
    case 99: return MTLPixelFormatR32Sint;
    case 100: return MTLPixelFormatR32Float;
    case 101: return MTLPixelFormatRG32Uint;
    case 102: return MTLPixelFormatRG32Sint;
    case 103: return MTLPixelFormatRG32Float;
    case 107: return MTLPixelFormatRGBA32Uint;
    case 108: return MTLPixelFormatRGBA32Sint;
    case 109: return MTLPixelFormatRGBA32Float;
    case 122: return MTLPixelFormatRG11B10Float;
    // A8B8G8R8 is RGBA8's bytes; the packed formats' bits match Vulkan's (probed).
    case 51: return MTLPixelFormatRGBA8Unorm;
    case 52: return MTLPixelFormatRGBA8Snorm;
    case 55: return MTLPixelFormatRGBA8Uint;
    case 56: return MTLPixelFormatRGBA8Sint;
    case 57: return MTLPixelFormatRGBA8Unorm_sRGB;
    case 2: case 3: return MTLPixelFormatABGR4Unorm;
    case 4: return MTLPixelFormatB5G6R5Unorm;
    case 6: return MTLPixelFormatA1BGR5Unorm;
    case 8: return MTLPixelFormatBGR5A1Unorm;
    case 123: return MTLPixelFormatRGB9E5Float;
    // BC1 to BC7; BC1's RGB forms are its RGBA texture, read with alpha 1 (TzImage::opaque).
    case 131: case 133: return MTLPixelFormatBC1_RGBA;
    case 132: case 134: return MTLPixelFormatBC1_RGBA_sRGB;
    case 135: return MTLPixelFormatBC2_RGBA;
    case 136: return MTLPixelFormatBC2_RGBA_sRGB;
    case 137: return MTLPixelFormatBC3_RGBA;
    case 138: return MTLPixelFormatBC3_RGBA_sRGB;
    case 139: return MTLPixelFormatBC4_RUnorm;
    case 140: return MTLPixelFormatBC4_RSnorm;
    case 141: return MTLPixelFormatBC5_RGUnorm;
    case 142: return MTLPixelFormatBC5_RGSnorm;
    case 143: return MTLPixelFormatBC6H_RGBUfloat;
    case 144: return MTLPixelFormatBC6H_RGBFloat;
    case 145: return MTLPixelFormatBC7_RGBAUnorm;
    case 146: return MTLPixelFormatBC7_RGBAUnorm_sRGB;
    // ETC2 and EAC, which Apple GPUs sample (tezhip_mtl_system_etc2).
    case 147: return MTLPixelFormatETC2_RGB8;
    case 148: return MTLPixelFormatETC2_RGB8_sRGB;
    case 149: return MTLPixelFormatETC2_RGB8A1;
    case 150: return MTLPixelFormatETC2_RGB8A1_sRGB;
    case 151: return MTLPixelFormatEAC_RGBA8;
    case 152: return MTLPixelFormatEAC_RGBA8_sRGB;
    case 153: return MTLPixelFormatEAC_R11Unorm;
    case 154: return MTLPixelFormatEAC_R11Snorm;
    case 155: return MTLPixelFormatEAC_RG11Unorm;
    case 156: return MTLPixelFormatEAC_RG11Snorm;
    // ASTC (LDR), which Apple GPUs sample from their second family on (tezhip_mtl_system_astc).
    case 157: return MTLPixelFormatASTC_4x4_LDR;
    case 158: return MTLPixelFormatASTC_4x4_sRGB;
    case 159: return MTLPixelFormatASTC_5x4_LDR;
    case 160: return MTLPixelFormatASTC_5x4_sRGB;
    case 161: return MTLPixelFormatASTC_5x5_LDR;
    case 162: return MTLPixelFormatASTC_5x5_sRGB;
    case 163: return MTLPixelFormatASTC_6x5_LDR;
    case 164: return MTLPixelFormatASTC_6x5_sRGB;
    case 165: return MTLPixelFormatASTC_6x6_LDR;
    case 166: return MTLPixelFormatASTC_6x6_sRGB;
    case 167: return MTLPixelFormatASTC_8x5_LDR;
    case 168: return MTLPixelFormatASTC_8x5_sRGB;
    case 169: return MTLPixelFormatASTC_8x6_LDR;
    case 170: return MTLPixelFormatASTC_8x6_sRGB;
    case 171: return MTLPixelFormatASTC_8x8_LDR;
    case 172: return MTLPixelFormatASTC_8x8_sRGB;
    case 173: return MTLPixelFormatASTC_10x5_LDR;
    case 174: return MTLPixelFormatASTC_10x5_sRGB;
    case 175: return MTLPixelFormatASTC_10x6_LDR;
    case 176: return MTLPixelFormatASTC_10x6_sRGB;
    case 177: return MTLPixelFormatASTC_10x8_LDR;
    case 178: return MTLPixelFormatASTC_10x8_sRGB;
    case 179: return MTLPixelFormatASTC_10x10_LDR;
    case 180: return MTLPixelFormatASTC_10x10_sRGB;
    case 181: return MTLPixelFormatASTC_12x10_LDR;
    case 182: return MTLPixelFormatASTC_12x10_sRGB;
    case 183: return MTLPixelFormatASTC_12x12_LDR;
    case 184: return MTLPixelFormatASTC_12x12_sRGB;
    case 124: return MTLPixelFormatDepth16Unorm;
    case 126: return MTLPixelFormatDepth32Float;
    case 127: return MTLPixelFormatStencil8;
    case 130: return MTLPixelFormatDepth32Float_Stencil8;
    // Tezhip's private format (neutral.format_bgr10_xr; no VkFormat has XR's encoding): Direct3D's
    // R10G10B10_XR_BIAS_A2_UNORM, whose 2.8-biased fixed point Metal's BGR10_XR keeps.
    case 1999000089: return MTLPixelFormatBGR10_XR;
    default: return MTLPixelFormatInvalid;
    }
}
// Sampling a depth texture reads (D, D, D, 1) on Metal and (D, 0, 0, 1) in Vulkan; a view
// with this swizzle, which shader reads alone take, gives Vulkan's.
// Stencil8 reads its stencil likewise, (S, 0, 0, 1) through the same swizzle.
static bool is_depth(MTLPixelFormat format) {
    return tezhip_has_depth(format) || format == MTLPixelFormatStencil8;
}
static MTLTextureSwizzleChannels depth_swizzle() {
    return MTLTextureSwizzleChannelsMake(MTLTextureSwizzleRed, MTLTextureSwizzleZero, MTLTextureSwizzleZero, MTLTextureSwizzleOne);
}

// An image of `mips` levels and `layers` layers. A cube-compatible image (`cube`) of 6
// layers is a cube texture, of a multiple of 6 a cube array; other images of several
// layers are 2D arrays (whose cube views Metal takes at any slice, probed); with `depth` nonzero, a 3D texture that deep. 1D images are 2D of
// height 1. Views (tezhip_mtl_host_view) take other types of the same texture. With
// `samples` above 1, a 2D multisample texture of one level, or a 2D multisample array of
// several layers. `flags` (neutral.image_flags): bit 0 a storage image, read and written by
// shaders, and with a 32-bit integer format updated atomically; bit 1 an image whose views
// take other formats of its class; bit 3 one its draws read while it is their attachment (GL 4.5's texture barriers); bit 4
// a compact one (TzCompact), made here as one without bit 1.
static MTLTextureDescriptor *image_descriptor(uint32_t width, uint32_t height, uint32_t format, uint32_t color,
                                              uint32_t sampled, uint32_t mips = 1, uint32_t layers = 1, uint32_t cube = 0,
                                              uint32_t depth = 0, uint32_t samples = 1, uint32_t flags = 0) {
    auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pixel_format(format)
                                                                   width:width
                                                                  height:height
                                                               mipmapped:NO];
    desc.mipmapLevelCount = mips;
    if (samples > 1) {
        desc.textureType = layers > 1 ? MTLTextureType2DMultisampleArray : MTLTextureType2DMultisample;
        desc.arrayLength = layers;
        desc.sampleCount = samples;
    } else if (depth) {
        desc.textureType = MTLTextureType3D;
        desc.depth = depth;
    } else if (cube && layers % 6 == 0) {
        desc.textureType = layers == 6 ? MTLTextureTypeCube : MTLTextureTypeCubeArray;
        desc.arrayLength = layers / 6;
    } else if (layers > 1) {
        desc.textureType = MTLTextureType2DArray;
        desc.arrayLength = layers;
    }
    // Images the host copies (flags bit 2) are shared, in shared heaps (tezhip_mtl_host_memory);
    // the others private.
    desc.storageMode = (flags & 4) ? MTLStorageModeShared : MTLStorageModePrivate;
    desc.hazardTrackingMode = MTLHazardTrackingModeTracked;
    // Render-target usage on every image, so a clear of any image can run as a pass; block
    // formats, which are never cleared or rendered, are read.
    (void)color;
    desc.usage = tezhip_block_bytes(desc.pixelFormat) != 0 ? MTLTextureUsageShaderRead
        : MTLTextureUsageRenderTarget | (sampled ? MTLTextureUsageShaderRead : 0);
    // A sampled depth-stencil image's stencil is read through an X32_Stencil8 view, which
    // Metal allows only with pixel-format-view usage (which may cost lossless compression).
    if (sampled && desc.pixelFormat == MTLPixelFormatDepth32Float_Stencil8)
        desc.usage |= MTLTextureUsagePixelFormatView;
    // Views in other formats of the class (VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT) need it too;
    // other images go without.
    // So do shared exponents: without it Metal keeps their texels normalized, not bit for bit
    // as they were uploaded (seen on an M2 Pro).
    if ((flags & 2) || desc.pixelFormat == MTLPixelFormatRGB9E5Float)
        desc.usage |= MTLTextureUsagePixelFormatView;
    // A texture read while attached reads stale or wrong texels of losslessly compressed contents (seen on an M2 Pro).
    if (flags & 8)
        desc.allowGPUOptimizedContents = NO;
    if (flags & 1) {
        desc.usage |= MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
        if (desc.pixelFormat == MTLPixelFormatR32Uint || desc.pixelFormat == MTLPixelFormatR32Sint)
            desc.usage |= MTLTextureUsageShaderAtomic;
    }
    return desc;
}
// Atomics on an R32Uint view of an R32Float texture reach its first level and slice alone, whichever
// the view or shader names: Metal addresses the others only with ShaderAtomic usage, which it refuses
// float textures (probed on an M2 Pro, macOS 26). So a float storage image whose views take other
// formats, of several levels, layers or slices, is stored as R32Uint, and `placed_texture` gives its
// R32Float view as the image.
static bool stored_as_words(const MTLTextureDescriptor *desc, uint32_t flags) {
    return (flags & 3) == 3 && desc.pixelFormat == MTLPixelFormatR32Float &&
           (desc.mipmapLevelCount > 1 || desc.textureType != MTLTextureType2D) && desc.sampleCount == 1;
}
static MTLTextureDescriptor *placed_descriptor(MTLTextureDescriptor *desc, uint32_t flags) {
    if (stored_as_words(desc, flags)) {
        desc.pixelFormat = MTLPixelFormatR32Uint;
        desc.usage |= MTLTextureUsageShaderAtomic;
    }
    return desc;
}
static id<MTLTexture> placed_texture(id<MTLTexture> texture, uint32_t format) {
    const MTLPixelFormat pixels = pixel_format(format);
    return !texture || texture.pixelFormat == pixels ? texture : [texture newTextureViewWithPixelFormat:pixels];
}
// `swizzled` for a view that already reads as Vulkan does, which is then sampled as is.
static Image *adopt_texture(id<MTLTexture> texture, uint32_t width, uint32_t height, bool swizzled = false) {
    if (!texture)
        return nullptr;
    auto image = new (std::nothrow) Image;
    if (!image)
        return nullptr;
    image->image.texture = texture;
    image->pass.colors[0].image = &image->image;
    image->pass.count = 1;
    image->pass.width = width;
    image->pass.height = height;
    if (!swizzled && is_depth(texture.pixelFormat) && (texture.usage & MTLTextureUsageShaderRead)) {
        const NSUInteger slices = texture.arrayLength * (texture.textureType == MTLTextureTypeCube ||
                                                         texture.textureType == MTLTextureTypeCubeArray ? 6 : 1);
        image->sampled = [texture newTextureViewWithPixelFormat:texture.pixelFormat textureType:texture.textureType
                                                         levels:NSMakeRange(0, texture.mipmapLevelCount)
                                                         slices:NSMakeRange(0, slices)
                                                        swizzle:depth_swizzle()];
        if (!image->sampled) {
            delete image;
            return nullptr;
        }
    }
    return image;
}
// The texture a descriptor of `image` names.
static id<MTLTexture> sampled_texture(const Image *image) { return image->sampled ? image->sampled : image->image.texture; }

Image::~Image() {
    if (!compact)
        return;
    std::lock_guard<std::recursive_mutex> held(TzCompact::lock);
    if (compact->image != this) {
        auto &views = compact->views;
        views.erase(std::remove(views.begin(), views.end(), this), views.end());
        return;
    }
    compact->image = nullptr;
}
// A pixel format's linear counterpart, itself for others: what views may change without pixel-format-view usage.
static MTLPixelFormat linear_format(MTLPixelFormat format) {
    return format == MTLPixelFormatRGBA8Unorm_sRGB ? MTLPixelFormatRGBA8Unorm
        : format == MTLPixelFormatBGRA8Unorm_sRGB ? MTLPixelFormatBGRA8Unorm : format;
}
static bool takes_view(id<MTLTexture> texture, MTLPixelFormat format) {
    return (texture.usage & MTLTextureUsagePixelFormatView) || linear_format(format) == linear_format(texture.pixelFormat);
}
static std::unique_lock<std::recursive_mutex> hold_compact(const TzCompact *compact) {
    return compact ? std::unique_lock<std::recursive_mutex>(TzCompact::lock) : std::unique_lock<std::recursive_mutex>();
}
static bool widen(TzCompact &c);
static void flush_zeroing(Device *d);
extern "C" void tezhip_mtl_host_image_compact(Device *d, Image *image) {
    auto compact = std::make_shared<TzCompact>();
    compact->device = d;
    compact->image = image;
    image->compact = compact;
}

extern "C" void tezhip_mtl_host_image_drop(Image *image) { delete image; }
extern "C" void tezhip_mtl_host_image_set_min_lod(Image *image, float value) { image->minLod = value; }
extern "C" void tezhip_mtl_host_image_set_split(Image *image, uint32_t shift) { image->split = shift; }
// What a descriptor heap entry holds for an image or view: the texture shaders sample.
extern "C" uint64_t tezhip_mtl_host_image_id(const Image *image) {
    const auto held = hold_compact(image->compact.get());
    id<MTLTexture> texture = image->sampled ? image->sampled : image->image.texture;
    return texture ? texture.gpuResourceID._impl : 0;
}
extern "C" TzImage *tezhip_mtl_host_image_packet(Image *image) { return &image->image; }
// The Metal swizzle of a view whose components `swizzle` packs as neutral.swizzle_of does
// (a VkComponentSwizzle a byte), over a texture that reads (R, G, B, A), or for depth and
// stencil (D, 0, 0, 1) as Vulkan defines, whose own components it picks from.
static MTLTextureSwizzleChannels view_swizzle(uint32_t swizzle, bool depth) {
    static const MTLTextureSwizzle color[7] = {MTLTextureSwizzleRed, MTLTextureSwizzleZero, MTLTextureSwizzleOne,
                                               MTLTextureSwizzleRed, MTLTextureSwizzleGreen, MTLTextureSwizzleBlue, MTLTextureSwizzleAlpha};
    static const MTLTextureSwizzle single[7] = {MTLTextureSwizzleRed, MTLTextureSwizzleZero, MTLTextureSwizzleOne,
                                                MTLTextureSwizzleRed, MTLTextureSwizzleZero, MTLTextureSwizzleZero, MTLTextureSwizzleOne};
    const MTLTextureSwizzle *table = depth ? single : color;
    return MTLTextureSwizzleChannelsMake(table[(swizzle & 0xff) % 7], table[((swizzle >> 8) & 0xff) % 7],
                                         table[((swizzle >> 16) & 0xff) % 7], table[(swizzle >> 24) % 7]);
}
// A view of `image`: `type` 0 2D, 1 2D array, 2 cube, 3 cube array, 4 1D and 5 1D array (2D
// and 2D array of height 1), 6 3D (the whole depth, `layers` 1), over levels
// [base_mip, base_mip + mips) and layers [base_layer, base_layer + layers), in the image's
// format, or of a depth-stencil image's stencil when `stencil`, with the components
// `swizzle` packs (neutral.swizzle_of). The view keeps its image's texture alive; its pass
// renders into its first level. A swizzled view is only sampled.
// `view_format` (a VkFormat) is the view's format, 0 for the image's own; another needs an
// image made with pixel-format-view usage (image_descriptor's flags bit 1).
extern "C" Image *tezhip_mtl_host_view(const Image *image, uint32_t type, uint32_t base_mip, uint32_t mips, uint32_t base_layer,
                                    uint32_t layers, uint32_t stencil, uint32_t swizzle, uint32_t view_format) {
    @autoreleasepool {
        static const MTLTextureType types[] = {MTLTextureType2D, MTLTextureType2DArray, MTLTextureTypeCube,
                                               MTLTextureTypeCubeArray, MTLTextureType2D, MTLTextureType2DArray,
                                               MTLTextureType3D};
        // A view of a compact image's view is not one of its own to move, and no frontend makes one.
        TzCompact *compact = image && image->compact && image->compact->image == image ? image->compact.get() : nullptr;
        const auto held = hold_compact(compact);
        if (compact) {
            const MTLPixelFormat wanted = view_format ? pixel_format(view_format) : MTLPixelFormatInvalid;
            if (wanted != MTLPixelFormatInvalid && !takes_view(image->image.texture, wanted) && !widen(*compact))
                return nullptr;
        }
        const auto listed = [&](Image *view) {
            if (view && compact) {
                view->compact = image->compact;
                compact->views.push_back(view);
            }
            return view;
        };
        id<MTLTexture> texture = image ? image->image.texture : nil;
        if (!texture || type > 6 || (type == 6) != (texture.textureType == MTLTextureType3D) || mips == 0 || layers == 0 || base_mip >= texture.mipmapLevelCount ||
            mips > texture.mipmapLevelCount - base_mip)
            return nullptr;
        // A multisampled image's views are multisampled: 2D of a layer, or 2D arrays of layers.
        const bool multisampled = texture.textureType == MTLTextureType2DMultisample ||
                                  texture.textureType == MTLTextureType2DMultisampleArray;
        if (multisampled && type > 1)
            return nullptr;
        const MTLTextureType view_type = !multisampled ? types[type]
            : type == 1 ? MTLTextureType2DMultisampleArray : MTLTextureType2DMultisample;
        const NSUInteger total = texture.arrayLength * (texture.textureType == MTLTextureTypeCube ||
                                                        texture.textureType == MTLTextureTypeCubeArray ? 6 : 1);
        if (base_layer >= total || layers > total - base_layer || (stencil && !tezhip_has_stencil(texture.pixelFormat)))
            return nullptr;
        // A combined image's stencil reads through an X32_Stencil8 view, a Stencil8 image's as itself.
        const MTLPixelFormat format = stencil ? (texture.pixelFormat == MTLPixelFormatStencil8 ? MTLPixelFormatStencil8 : MTLPixelFormatX32_Stencil8)
            : view_format ? pixel_format(view_format) : texture.pixelFormat;
        if (format == MTLPixelFormatInvalid ||
            (!stencil && !takes_view(texture, format)))
            return nullptr;
        const uint32_t width = uint32_t(std::max<NSUInteger>(1, texture.width >> base_mip));
        const uint32_t height = uint32_t(std::max<NSUInteger>(1, texture.height >> base_mip));
        if (swizzle != 0x06050403u) {
            // Depth and stencil read (D, 0, 0, 1) before the view's own swizzle.
            id<MTLTexture> view = [texture newTextureViewWithPixelFormat:format textureType:view_type
                                                                  levels:NSMakeRange(base_mip, mips)
                                                                  slices:NSMakeRange(base_layer, layers)
                                                                 swizzle:view_swizzle(swizzle, stencil || is_depth(format))];
            return listed(adopt_texture(view, width, height, true));
        }
        id<MTLTexture> view = [texture newTextureViewWithPixelFormat:format textureType:view_type
                                                              levels:NSMakeRange(base_mip, mips)
                                                              slices:NSMakeRange(base_layer, layers)];
        return listed(adopt_texture(view, width, height));
    }
}
extern "C" TzPass *tezhip_mtl_host_pass(Image *image) { return &image->pass; }
// A texel buffer: `texels` texels of `format` from byte `offset` of `buffer`, as a texture
// buffer over its storage (any row length; offsets 16-byte aligned for every format, probed),
// which shaders read, or with `storage` also write and, for R32 integers, update atomically.
// Descriptors take it as an image whose texture it is.
extern "C" Image *tezhip_mtl_host_buffer_view(const TzBuffer *buffer, uint64_t offset, uint32_t texels, uint32_t format,
                                            uint32_t storage) {
    @autoreleasepool {
        // RGB32's three formats, 104 to 106, are three texels each of R32's, 98 to 100, in the same order.
        const bool triple = format >= 104 && format <= 106;
        const MTLPixelFormat pf = pixel_format(triple ? format - 104 + 98 : format);
        if (triple && texels > UINT32_MAX / 3)
            return nullptr;
        texels *= triple ? 3 : 1;
        const uint64_t bytes = uint64_t(tezhip_color_format(pf).bytes) * texels;
        if (!buffer || !buffer->storage || pf == MTLPixelFormatInvalid || bytes == 0 || offset > buffer->length ||
            bytes > buffer->length - offset)
            return nullptr;
        MTLTextureUsage usage = MTLTextureUsageShaderRead;
        if (storage)
            usage |= MTLTextureUsageShaderWrite |
                     (pf == MTLPixelFormatR32Uint || pf == MTLPixelFormatR32Sint ? MTLTextureUsageShaderAtomic : 0);
        MTLTextureDescriptor *desc = [MTLTextureDescriptor textureBufferDescriptorWithPixelFormat:pf width:texels
                                                                                 resourceOptions:buffer->storage.resourceOptions
                                                                                           usage:usage];
        return adopt_texture([buffer->storage newTextureWithDescriptor:desc offset:buffer->offset + offset bytesPerRow:bytes],
                             texels, 1, true);
    }
}
// Whether `image` has a level `level` of at least `width` by `height` and slices [slice,
// slice + layers), and a color (or, with `depth`, depth) format.
static bool attachment_fits(const Image *image, uint32_t level, uint32_t slice, uint32_t width, uint32_t height, bool depth,
                            uint32_t layers) {
    id<MTLTexture> texture = image ? image->image.texture : nil;
    if (!texture || level >= texture.mipmapLevelCount || is_depth(texture.pixelFormat) != depth)
        return false;
    // A 3D texture's slices are its depth planes at the level, which passes address by depthPlane.
    const NSUInteger slices = texture.textureType == MTLTextureType3D ? std::max<NSUInteger>(1, texture.depth >> level)
        : texture.arrayLength * (texture.textureType == MTLTextureTypeCube || texture.textureType == MTLTextureTypeCubeArray ? 6 : 1);
    // Attachments may be larger than the framebuffer (`width` by `height`), as Vulkan allows.
    return slice < slices && layers <= slices - slice && std::max<NSUInteger>(1, texture.width >> level) >= width &&
           std::max<NSUInteger>(1, texture.height >> level) >= height;
}
// The image an attachment renders into: `image` itself for `format` 0 or its own, else a
// view of the whole texture in `format` (same type, levels and slices, so levels and slices
// address it as they do the image), which the pass keeps at `slot` of its `formatted`
// images (made on first need). Null when the image takes no views in other formats.
static TzImage *reformatted(TzPass &pass, uint32_t slot, const Image *image, uint32_t format) {
    TzCompact *compact = image->compact.get();
    const auto held = hold_compact(compact);
    const MTLPixelFormat own = image->image.texture.pixelFormat;
    const MTLPixelFormat pixels = format ? pixel_format(format) : own;
    if (pixels == own)
        return const_cast<TzImage *>(&image->image);
    if (pixels == MTLPixelFormatInvalid)
        return nullptr;
    if (!takes_view(image->image.texture, pixels) && (!compact || compact->image != image || !widen(*compact)))
        return nullptr;
    id<MTLTexture> texture = image->image.texture;
    if (!pass.formatted) {
        pass.formatted = new (std::nothrow) TzImage[16];
        if (!pass.formatted)
            return nullptr;
    }
    id<MTLTexture> view = [texture newTextureViewWithPixelFormat:pixels];
    if (!view)
        return nullptr;
    pass.formatted[slot].texture = view;
    if (compact) {
        compact->targets.push_back(&pass.formatted[slot]);
        pass.compacts.push_back(image->compact);
    }
    return &pass.formatted[slot];
}
// A framebuffer's targets: its color slots and depth image, each at its level and slice,
// whose own stencil the pass also uses when its format has one, each color slot and resolve
// in its format (a->formats, a->resolve_formats; 0 for the image's own). The caller keeps
// the images alive.
// An emulated 8x pass's sample positions (TzPass::positions): 1 or 2 for D3D's 8x pattern's first or second four.
extern "C" void tezhip_mtl_host_pass_positions(TzPass *pass, uint32_t half) {
    if (pass)
        pass->positions = half <= 2 ? half : 0;
}
extern "C" TzPass *tezhip_mtl_host_attachments(const tz::Attachments *a) {
    // A layered pass's attachments are its layers; multiview renders a pass per view instead.
    const uint32_t layers = a ? std::max<uint32_t>(a->framebuffer_layers, 1) : 1;
    if (!a || a->count > 8 || a->width == 0 || a->height == 0 || (layers > 1 && a->views != 0) || layers > 2048)
        return nullptr;
    auto pass = std::unique_ptr<TzPass>(new (std::nothrow) TzPass);
    if (!pass)
        return nullptr;
    // A compact target keeps its texture until this is done.
    const TzCompact *compact = nullptr;
    for (uint32_t i = 0; i < a->count; ++i)
        if (const auto *image = static_cast<const Image *>(a->colors[i]); image && image->compact)
            compact = image->compact.get();
    const auto held = hold_compact(compact);
    bool any = false;
    for (uint32_t i = 0; i < a->count; ++i) {
        const auto *image = static_cast<const Image *>(a->colors[i]);
        if (!image)
            continue;
        if (!attachment_fits(image, a->levels[i], a->layers[i], a->width, a->height, false, layers))
            return nullptr;
        TzImage *target = reformatted(*pass, i, image, a->formats[i]);
        if (!target)
            return nullptr;
        pass->colors[i] = {target, a->levels[i], a->layers[i]};
        any = true;
    }
    if (a->depth) {
        const auto *image = static_cast<const Image *>(a->depth);
        if (!attachment_fits(image, a->levels[8], a->layers[8], a->width, a->height, true, layers))
            return nullptr;
        pass->depth = {const_cast<TzImage *>(&image->image), a->levels[8], a->layers[8]};
        pass->stencil = tezhip_has_stencil(image->image.texture.pixelFormat);
        any = true;
    }
    // Every attachment has the same samples.
    NSUInteger samples = 0;
    for (uint32_t i = 0; i <= 8; ++i) {
        const TzAttachment &target = i == 8 ? pass->depth : pass->colors[i];
        if (!target.image)
            continue;
        if (samples && target.image->texture.sampleCount != samples)
            return nullptr;
        samples = target.image->texture.sampleCount;
    }
    // Resolve images: single-sampled, of their multisampled slot's format.
    for (uint32_t i = 0; i < a->count; ++i) {
        const auto *image = static_cast<const Image *>(a->resolves[i]);
        if (!image)
            continue;
        id<MTLTexture> from = pass->colors[i].image ? pass->colors[i].image->texture : nil;
        TzImage *target = from ? reformatted(*pass, 8 + i, image, a->resolve_formats[i]) : nullptr;
        if (!target || from.sampleCount < 2 || image->image.texture.sampleCount != 1 ||
            target->texture.pixelFormat != from.pixelFormat ||
            !attachment_fits(image, a->resolve_levels[i], a->resolve_layers[i], a->width, a->height, false, layers))
            return nullptr;
        pass->resolves[i] = {target, a->resolve_levels[i], a->resolve_layers[i]};
    }
    // The depth attachment's resolve image: single-sampled, of its format (Metal resolves into
    // no other: its debug layer asserts resolving Depth32Float_Stencil8 into Depth32Float).
    // Metal resolves depth by sample 0, the minimum or the maximum, and stencil by sample 0.
    if (a->depth_resolve) {
        const auto *image = static_cast<const Image *>(a->depth_resolve);
        const uint32_t depth_mode = a->depth_resolve_modes & 0xff, stencil_mode = (a->depth_resolve_modes >> 8) & 0xff;
        id<MTLTexture> from = pass->depth.image ? pass->depth.image->texture : nil;
        if (!from || from.sampleCount < 2 || image->image.texture.sampleCount != 1 ||
            image->image.texture.pixelFormat != from.pixelFormat || (depth_mode == 0 && stencil_mode == 0) ||
            (depth_mode != 0 && depth_mode != 1 && depth_mode != 4 && depth_mode != 8) || stencil_mode > 1 ||
            (stencil_mode != 0 && !pass->stencil) ||
            !attachment_fits(image, a->depth_resolve_level, a->depth_resolve_layer, a->width, a->height, true, layers))
            return nullptr;
        pass->depthResolve = {const_cast<TzImage *>(&image->image), a->depth_resolve_level, a->depth_resolve_layer};
        pass->depthResolveModes = a->depth_resolve_modes & 0xffff;
    }
    // Targets without attachments render over their size alone.
    pass->samples = any ? 1 : std::max(a->raster_samples, 1u);
    pass->count = a->count;
    pass->width = a->width;
    pass->height = a->height;
    pass->layers = layers;
    return pass.release();
}
extern "C" void tezhip_mtl_host_targets_drop(TzPass *pass) {
    if (pass) {
        for (auto &compact : pass->compacts) {
            const auto held = hold_compact(compact.get());
            auto &targets = compact->targets;
            targets.erase(std::remove_if(targets.begin(), targets.end(), [&](TzImage *image) {
                return image >= pass->formatted && image < pass->formatted + 16; }), targets.end());
        }
        delete[] pass->formatted;
    }
    delete pass;
}

// MTLDevice.newBufferWithBytesNoCopy needs whole host pages. Ordinary
// Metal allocations can share pages with unrelated buffers. Anonymous
// memory gives this buffer isolated, zero-filled pages and the last Metal
// owner (including placed resources) releases them.
extern "C" uint64_t tezhip_mtl_host_shared_granule() { return getpagesize(); }
extern "C" Memory *tezhip_mtl_host_shared_pages(Device *d, uint64_t size) {
    @autoreleasepool {
        if (!size || size % getpagesize() || size > d->gpu.maxBufferLength)
            return nullptr;
        auto memory = std::unique_ptr<Memory>(new (std::nothrow) Memory);
        if (!memory)
            return nullptr;
        void *pages = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
        if (pages == MAP_FAILED)
            return nullptr;
        memory->buffer = [d->gpu newBufferWithBytesNoCopy:pages length:size
            options:MTLResourceStorageModeShared
            deallocator:^(void *base, NSUInteger bytes) { munmap(base, bytes); }];
        if (!memory->buffer) {
            munmap(pages, size);
            return nullptr;
        }
        return memory.release();
    }
}

// Memory the host maps (`kind` 1, neutral.memory_visible) is one shared buffer that buffers
// are placed in. Other memory is a placement heap for images: private (0), or shared (2,
// neutral.memory_host_images) for images the host copies, whose textures are then shared.
// Memory whose 64 KiB tiles reserved resources may map (macOS 26): images'
// (3, neutral.memory_image_tiles), a private placement heap; buffers' (4,
// neutral.memory_buffer_tiles), a private placement heap with one buffer over all of it, which
// buffers are placed in as in memory of kind 1 (the host maps neither: placement-sparse buffers
// are private, and so must their heaps' be).
extern "C" Memory *tezhip_mtl_host_memory(Device *d, uint64_t size, uint32_t kind) {
    @autoreleasepool {
        auto memory = std::unique_ptr<Memory>(new (std::nothrow) Memory);
        if (!memory || size == 0 || kind > 4)
            return nullptr;
        if (kind >= 3) {
            if (@available(macOS 26.0, *)) {
                if (kind == 4 && size > d->gpu.maxBufferLength)
                    return nullptr;
                auto desc = [MTLHeapDescriptor new];
                desc.type = MTLHeapTypePlacement;
                desc.storageMode = MTLStorageModePrivate;
                desc.hazardTrackingMode = MTLHazardTrackingModeTracked;
                desc.maxCompatiblePlacementSparsePageSize = MTLSparsePageSize64;
                desc.size = size;
                memory->heap = [d->gpu newHeapWithDescriptor:desc];
                if (memory->heap && kind == 4)
                    memory->buffer = [memory->heap newBufferWithLength:size options:MTLResourceStorageModePrivate offset:0];
                return memory->heap && (kind == 3 || memory->buffer) ? memory.release() : nullptr;
            }
            return nullptr;
        }
        if (kind == 1) {
            if (size > d->gpu.maxBufferLength)
                return nullptr;
            memory->buffer = [d->gpu newBufferWithLength:size options:MTLResourceStorageModeShared];
        } else {
            auto desc = [MTLHeapDescriptor new];
            desc.type = MTLHeapTypePlacement;
            desc.storageMode = kind == 2 ? MTLStorageModeShared : MTLStorageModePrivate;
            desc.hazardTrackingMode = MTLHazardTrackingModeTracked;
            desc.size = size;
            memory->heap = [d->gpu newHeapWithDescriptor:desc];
        }
        return memory->buffer || memory->heap ? memory.release() : nullptr;
    }
}
extern "C" void tezhip_mtl_host_memory_drop(Memory *memory) { delete memory; }
// Lets shaders reach `memory` by address: every later submission declares it resident.
extern "C" uint32_t tezhip_mtl_host_memory_addressed(Device *d, Memory *memory) {
    if (!memory->buffer || !d->addressed)
        return 0;
    if (!memory->addressed) {
        memory->addressed = d->addressed;
        memory->addressed->add(memory->buffer);
    }
    return 1;
}
// Acceleration structures (acceleration.mm): one of `size` bytes, its Vulkan device address
// (set by the first call, `address`; returned after), its drop, and a build's sizes
// (tz::BuildHeader with counts; structure, build scratch and update scratch bytes).
extern "C" TzAcceleration *tezhip_mtl_host_acceleration(Device *d, uint64_t size, uint32_t level) {
    return tezhip_acceleration_create(d->gpu, d->addressed, size, level);
}
// The serialized blobs' first 32 bytes (tezhip_acceleration_uuids).
extern "C" void tezhip_mtl_host_acceleration_uuids(uint8_t *out) { tezhip_acceleration_uuids(out); }
extern "C" uint64_t tezhip_mtl_host_acceleration_address(TzAcceleration *structure, uint64_t address) {
    return structure ? tezhip_acceleration_resolve(structure, address) : 0;
}
extern "C" void tezhip_mtl_host_acceleration_drop(TzAcceleration *structure) { delete structure; }
extern "C" uint32_t tezhip_mtl_host_acceleration_sizes(Device *d, const void *build, uint64_t *sizes) {
    return tezhip_acceleration_sizes(d->gpu, build, sizes) ? 1 : 0;
}
// Whether the system's GPU traces rays (Metal's ray tracing in compute and render stages), for an
// instance's offers.
extern "C" uint32_t tezhip_mtl_system_ray_tracing() {
    @autoreleasepool {
        id<MTLDevice> gpu = MTLCreateSystemDefaultDevice();
        return gpu && gpu.supportsRaytracing && gpu.supportsRaytracingFromRender ? 1 : 0;
    }
}
// Whether the system's GPU samples its timestamp counter at stage boundaries (Vulkan's timestamps,
// tezhip_mtl_host_timestamp_pool), and the nanoseconds a count lasts: an Apple GPU's counts are
// nanoseconds; another's rate is measured over 5 ms. 0 without timestamps.
extern "C" float tezhip_mtl_system_timestamp_period() {
    @autoreleasepool {
        id<MTLDevice> gpu = MTLCreateSystemDefaultDevice();
        if (!gpu || ![gpu supportsCounterSampling:MTLCounterSamplingPointAtStageBoundary])
            return 0;
        bool timestamps = false;
        for (id<MTLCounterSet> set in gpu.counterSets)
            if ([set.name isEqualToString:MTLCommonCounterSetTimestamp])
                timestamps = true;
        if (!timestamps)
            return 0;
        if ([gpu supportsFamily:MTLGPUFamilyApple1])
            return 1.0f;
        MTLTimestamp cpu0 = 0, gpu0 = 0, cpu1 = 0, gpu1 = 0;
        [gpu sampleTimestamps:&cpu0 gpuTimestamp:&gpu0];
        usleep(5000);
        [gpu sampleTimestamps:&cpu1 gpuTimestamp:&gpu1];
        return gpu1 > gpu0 && cpu1 > cpu0 ? float(double(cpu1 - cpu0) / double(gpu1 - gpu0)) : 0;
    }
}
// Whether the system's GPU reads color attachments at the fragment, for an instance's offers.
// Whether the system GPU reads and writes RG32 and RGBA8 SNORM storage textures in one shader,
// past read-write tier 2's formats: Apple 8 (M2) and later, probed on the M2 Pro.
extern "C" uint32_t tezhip_mtl_system_wide_storage() {
    @autoreleasepool {
        id<MTLDevice> gpu = MTLCreateSystemDefaultDevice();
        return gpu && [gpu supportsFamily:MTLGPUFamilyApple8] ? 1 : 0;
    }
}
// Whether render encoders test depth bounds (setDepthTestMinBound:maxBound:): macOS 26's on GPUs of the family Apple10 (the M5's).
extern "C" uint32_t tezhip_mtl_system_depth_bounds() {
    static const uint32_t found = [] {
        if (@available(macOS 26.0, *))
            @autoreleasepool { return [MTLCreateSystemDefaultDevice() supportsFamily:MTLGPUFamily(1010)] ? 1u : 0u; }
        return 0u;
    }();
    return found;
}
extern "C" uint32_t tezhip_mtl_system_framebuffer_fetch() {
    @autoreleasepool {
        id<MTLDevice> gpu = MTLCreateSystemDefaultDevice();
        return gpu && [gpu supportsFamily:MTLGPUFamilyApple1] ? 1 : 0;
    }
}
// Whether the system's GPU samples ETC2 and EAC textures: Apple GPUs' (every Apple family), not other Macs'.
extern "C" uint32_t tezhip_mtl_system_etc2() {
    @autoreleasepool {
        id<MTLDevice> gpu = MTLCreateSystemDefaultDevice();
        return gpu && [gpu supportsFamily:MTLGPUFamilyApple1] ? 1 : 0;
    }
}
// Whether the system's GPU samples ASTC textures: Apple GPUs' from the second family on.
extern "C" uint32_t tezhip_mtl_system_astc() {
    @autoreleasepool {
        id<MTLDevice> gpu = MTLCreateSystemDefaultDevice();
        return gpu && [gpu supportsFamily:MTLGPUFamilyApple2] ? 1 : 0;
    }
}
// Whether fragment functions read color attachments at the fragment ([[color(n)]]): Apple GPUs'.
extern "C" uint32_t tezhip_mtl_host_framebuffer_fetch(Device *d) { return [d->gpu supportsFamily:MTLGPUFamilyApple1] ? 1 : 0; }
// A buffer's address: its memory's GPU address at its offset.
extern "C" uint64_t tezhip_mtl_host_buffer_address(const TzBuffer *buffer) {
    return buffer->storage ? buffer->storage.gpuAddress + buffer->offset : 0;
}
extern "C" void *tezhip_mtl_host_memory_mapping(const Memory *memory) {
    return memory->buffer ? memory->buffer.contents : nullptr;
}
// The buffer keeps its memory's storage alive.
extern "C" TzBuffer *tezhip_mtl_host_placed_buffer(const Memory *memory, uint64_t offset, uint64_t length) {
    if (!memory->buffer || offset > memory->buffer.length || length > memory->buffer.length - offset)
        return nullptr;
    return new (std::nothrow) TzBuffer{memory->buffer, offset, length};
}
extern "C" uint32_t tezhip_mtl_host_image_requirements(Device *d, uint32_t width, uint32_t height, uint32_t format,
                                                    uint32_t color, uint32_t sampled, uint32_t mips, uint32_t layers,
                                                    uint32_t cube, uint32_t depth, uint32_t samples, uint32_t flags,
                                                    uint64_t *size, uint64_t *alignment) {
    @autoreleasepool {
        if (pixel_format(format) == MTLPixelFormatInvalid || mips == 0 || layers == 0 ||
            (samples > 1 && (mips != 1 || cube || depth || ![d->gpu supportsTextureSampleCount:samples])))
            return 0;
        auto required = [d->gpu heapTextureSizeAndAlignWithDescriptor:placed_descriptor(
            image_descriptor(width, height, format, color, sampled, mips, layers, cube, depth, samples, flags), flags)];
        *size = required.size;
        *alignment = required.align;
        return required.size != 0;
    }
}
// Query the same native padding used at allocation, including for
// non-power-of-two widths. Zero means the layout cannot be represented.
extern "C" uint64_t gpu_embed_surface_layout_v1(uint32_t width, uint32_t height, uint64_t *pitch) {
    if (!pitch || !width || !height)
        return 0;
    constexpr size_t pixel_bytes = 4; // one BGRA8 texel
    const size_t row = IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, size_t(width) * pixel_bytes);
    if (row < size_t(width) * pixel_bytes || row > SIZE_MAX / height)
        return 0;
    const size_t bytes = IOSurfaceAlignProperty(kIOSurfaceAllocSize, row * height);
    if (bytes < row * height)
        return 0;
    *pitch = row;
    return bytes;
}
// IOSurface is the render target itself. Neither a CPU mapping nor a
// second Metal texture is needed to hand the completed image to a layer.
extern "C" Memory *tezhip_mtl_host_surface_memory(Device *d, uint32_t width, uint32_t height, uint32_t format,
                                                 uint64_t budget, void **surface, uint64_t *pitch) {
    @autoreleasepool {
        const auto pixels = pixel_format(format);
        if (!width || !height || (pixels != MTLPixelFormatBGRA8Unorm && pixels != MTLPixelFormatBGRA8Unorm_sRGB))
            return nullptr;
        constexpr size_t pixel_bytes = 4; // one BGRA8 texel
        uint64_t row = 0;
        const uint64_t bytes = gpu_embed_surface_layout_v1(width, height, &row);
        if (!bytes || bytes > budget)
            return nullptr;
        NSDictionary *description = @{
            (id)kIOSurfaceWidth: @(width), (id)kIOSurfaceHeight: @(height),
            (id)kIOSurfaceBytesPerElement: @(pixel_bytes), (id)kIOSurfaceBytesPerRow: @(row),
            (id)kIOSurfaceAllocSize: @(bytes), (id)kIOSurfacePixelFormat: @(kCVPixelFormatType_32BGRA)
        };
        IOSurfaceRef backing = IOSurfaceCreate((__bridge CFDictionaryRef)description);
        if (!backing)
            return nullptr;
        CGColorSpaceRef color = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CFPropertyListRef metadata = color ? CGColorSpaceCopyPropertyList(color) : nullptr;
        if (color) CGColorSpaceRelease(color);
        if (!metadata || IOSurfaceGetAllocSize(backing) > budget || IOSurfaceGetBytesPerRow(backing) != row) {
            if (metadata) CFRelease(metadata);
            CFRelease(backing);
            return nullptr;
        }
        IOSurfaceSetValue(backing, kIOSurfaceColorSpace, metadata);
        CFRelease(metadata);
        auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pixels width:width height:height mipmapped:NO];
        desc.storageMode = MTLStorageModeShared;
        desc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        id<MTLTexture> texture = [d->gpu newTextureWithDescriptor:desc iosurface:backing plane:0];
        CFRelease(backing);
        if (!texture || !texture.iosurface)
            return nullptr;
        auto memory = new (std::nothrow) Memory;
        if (!memory)
            return nullptr;
        memory->display = texture;
        *surface = texture.iosurface; // borrowed for the lifetime of the memory lease
        *pitch = row;
        return memory;
    }
}
// Keep the texture that was handed out even when the dedicated binding
// later moves on to a new frame. ARC retains the texture and IOSurface.
extern "C" Memory *tezhip_mtl_host_surface_lease(const Memory *memory) {
    if (!memory->display)
        return nullptr;
    auto lease = new (std::nothrow) Memory;
    if (lease) {
        lease->display = memory->display;
        lease->pinDisplay();
    }
    return lease;
}

// Only this producer can issue a new lease. Its queue is idle, the
// current binding is excluded and every existing consumer holds a use
// count. IOSurfaceRef.h requires the system-wide check for recycling.
extern "C" Memory *tezhip_mtl_host_surface_spare(const Memory *memory, void **surface, uint64_t *pitch) {
    auto texture = memory->spare;
    if (!texture || IOSurfaceIsInUse(texture.iosurface))
        return nullptr;
    auto next = new (std::nothrow) Memory;
    if (!next)
        return nullptr;
    next->display = texture;
    *surface = texture.iosurface;
    *pitch = IOSurfaceGetBytesPerRow(texture.iosurface);
    return next;
}

// Only whole, same-format attachments are eligible. Their framebuffers
// and recorded packets name the TzImage, resolved at encoding time. The
// embedding caller has retired all uses of this binding on the producer.
extern "C" uint32_t tezhip_mtl_host_renew_surface(Image *image, Memory *memory, Memory *next) {
    auto old = memory->display;
    auto texture = next->display;
    if (!old || !texture || next->displayLease || image->image.texture != old || image->sampled ||
        old.device != texture.device || old.pixelFormat != texture.pixelFormat ||
        old.width != texture.width || old.height != texture.height || old.iosurface == texture.iosurface)
        return 0;
    // Publish the pin before either native binding changes. Evicting
    // a busy spare only drops our cache reference, never a user's lease.
    next->pinDisplay();
    memory->spare = old;
    memory->display = texture;
    image->image.texture = texture;
    return 1;
}

extern "C" Image *tezhip_mtl_host_placed_image(const Memory *memory, uint64_t offset, uint32_t width, uint32_t height,
                                            uint32_t format, uint32_t color, uint32_t sampled, uint32_t mips,
                                            uint32_t layers, uint32_t cube, uint32_t depth, uint32_t samples,
                                            uint32_t flags) {
    @autoreleasepool {
        if (memory->display) {
            auto texture = memory->display;
            if (offset || texture.width != width || texture.height != height || texture.pixelFormat != pixel_format(format) ||
                !color || mips != 1 || layers != 1 || samples != 1 || depth || cube || flags)
                return nullptr;
            return adopt_texture(texture, width, height);
        }
        if (!memory->heap || pixel_format(format) == MTLPixelFormatInvalid || mips == 0 || layers == 0 ||
            (samples > 1 && (mips != 1 || cube || depth)))
            return nullptr;
        auto desc = placed_descriptor(
            image_descriptor(width, height, format, color, sampled, mips, layers, cube, depth, samples, flags), flags);
        // A heap places textures of its own storage mode alone.
        if (memory->heap.storageMode != desc.storageMode)
            return nullptr;
        Image *image = adopt_texture(placed_texture([memory->heap newTextureWithDescriptor:desc offset:offset], format), width, height);
        if (image) {
            image->image.opaque = format == 131 || format == 132;
            image->image.swapped = format == 3;
        }
        return image;
    }
}
// Tiled resources, macOS 26: the device's sparse state, made at first use.
static TzSparse *device_sparse(Device *d) {
    std::call_once(d->sparse_once, [d] { d->sparse = tezhip_sparse_create(d->gpu); });
    return d->sparse;
}
// Whether the GPU bounds texel accesses itself: reads outside a texture view, or of a null handle, give the format's zeros,
// and writes there are dropped (probed on Apple 8, which no Apple document promises; tests/metal/texel_bounds.m checks any GPU).
extern "C" uint32_t tezhip_mtl_host_bounded_texels(Device *d) {
    return [d->gpu supportsFamily:MTLGPUFamilyApple8] && ![d->gpu supportsFamily:MTLGPUFamilyApple9] ? 1 : 0;
}
// What the self-test found (sparse.mm): bit 0 reserved textures map as tiled resources need, bit
// 1 reserved buffers do, bit 2 samplers reduce to the minimum and maximum; 0 before macOS 26.
extern "C" uint32_t tezhip_mtl_host_sparse_support(Device *d) {
    @autoreleasepool {
        TzSparse *sparse = device_sparse(d);
        if (!sparse)
            return 0;
        // A two-tile RGBA8 texture (128x128 texels a tile), as reserved images are made: storage
        // (flags 1) and render-target usage, without GPU-optimized contents.
        auto desc = image_descriptor(256, 128, 37, 1, 1, 1, 1, 0, 0, 1, 1);
        desc.allowGPUOptimizedContents = NO;
        return tezhip_sparse_support(sparse, d->gpu, d->queue, desc);
    }
}
// A reserved buffer of `size` bytes (a multiple of 64 KiB), private (as Metal's placement-sparse
// buffers must be), its tiles unmapped.
extern "C" TzBuffer *tezhip_mtl_host_reserved_buffer(Device *d, uint64_t size) {
    if (@available(macOS 26.0, *)) {
        @autoreleasepool {
            if (size == 0 || size % 65536 || size > d->gpu.maxBufferLength)
                return nullptr;
            id<MTLBuffer> buffer = [d->gpu newBufferWithLength:size options:MTLResourceStorageModePrivate
                                       placementSparsePageSize:MTLSparsePageSize64];
            return buffer ? new (std::nothrow) TzBuffer{buffer, 0, size} : nullptr;
        }
    }
    return nullptr;
}
// A reserved image, as tezhip_mtl_host_placed_image's would be, its tiles unmapped: 2D, with layers
// and levels, one sample (3D tiles are not Direct3D's shape on Metal).
extern "C" Image *tezhip_mtl_host_reserved_image(Device *d, uint32_t width, uint32_t height, uint32_t format, uint32_t color,
                                              uint32_t sampled, uint32_t mips, uint32_t layers, uint32_t cube, uint32_t depth,
                                              uint32_t samples, uint32_t flags) {
    if (@available(macOS 26.0, *)) {
        @autoreleasepool {
            if (pixel_format(format) == MTLPixelFormatInvalid || mips == 0 || layers == 0 || depth || samples > 1 || (flags & 4))
                return nullptr;
            auto desc = image_descriptor(width, height, format, color, sampled, mips, layers, cube, depth, samples, flags);
            desc.placementSparsePageSize = MTLSparsePageSize64;
            // Without lossless compression, whose state is the texture's: a tile another reserved
            // image maps (CopyTileMappings, aliasing) then holds texels either reads.
            desc.allowGPUOptimizedContents = NO;
            Image *image = adopt_texture([d->gpu newTextureWithDescriptor:desc], width, height);
            if (image) {
                image->image.opaque = format == 131 || format == 132;
                image->image.swapped = format == 3;
            }
            return image;
        }
    }
    return nullptr;
}
// A reserved image's tiling: out[0..2] a tile's width, height and depth in texels (blocks' texels
// for block formats), out[3] its first level in the mip tail (its level count when none), out[4] the
// tiles of a slice's tail.
extern "C" uint32_t tezhip_mtl_host_image_tiling(Device *d, const Image *image, uint32_t *out) {
    if (@available(macOS 26.0, *)) {
        @autoreleasepool {
            id<MTLTexture> texture = image ? image->image.texture : nil;
            if (!texture || texture.sparseTextureTier == MTLTextureSparseTierNone)
                return 0;
            MTLSize tile = [d->gpu sparseTileSizeWithTextureType:texture.textureType pixelFormat:texture.pixelFormat
                                                     sampleCount:texture.sampleCount sparsePageSize:MTLSparsePageSize64];
            out[0] = (uint32_t)tile.width;
            out[1] = (uint32_t)tile.height;
            out[2] = (uint32_t)tile.depth;
            out[3] = (uint32_t)std::min(texture.firstMipmapInTail, texture.mipmapLevelCount);
            out[4] = (uint32_t)((texture.tailSizeInBytes + 65535) / 65536);
            return tile.width != 0;
        }
    }
    return 0;
}
// Mapping updates of a reserved buffer (`kind` 0, TzBuffer) or image (1, Image) to `memory`'s tiles
// (memory of kind 3 or 4; nil when every operation unmaps), or copies of mappings from `source`, in
// the queue's order (sparse.mm).
extern "C" uint32_t tezhip_mtl_host_update_tiles(Device *d, uint32_t kind, void *resource, const Memory *memory,
                                              const tz::TileOperation *ops, uint32_t count) {
    TzSparse *sparse = device_sparse(d);
    if (!sparse || !resource)
        return 0;
    id object = kind == 0 ? (id) static_cast<TzBuffer *>(resource)->storage : (id) static_cast<Image *>(resource)->image.texture;
    return tezhip_sparse_update(sparse, d->queue, object, kind == 1, memory ? memory->heap : nil, ops, count) ? 1 : 0;
}
extern "C" uint32_t tezhip_mtl_host_copy_tile_mappings(Device *d, uint32_t kind, void *destination, void *source,
                                                    const tz::TileCopy *ops, uint32_t count) {
    TzSparse *sparse = device_sparse(d);
    if (!sparse || !destination || !source)
        return 0;
    id to = kind == 0 ? (id) static_cast<TzBuffer *>(destination)->storage : (id) static_cast<Image *>(destination)->image.texture;
    id from = kind == 0 ? (id) static_cast<TzBuffer *>(source)->storage : (id) static_cast<Image *>(source)->image.texture;
    return tezhip_sparse_copy(sparse, d->queue, to, from, kind == 1, ops, count) ? 1 : 0;
}

// The host's copies to (`write`) and from a shared texture (an image the host copies):
// `layers` layers from `layer` at `level`, the region at (x, y, z) of width x height x depth
// texels, rows `row_bytes` apart and layers or a 3D texture's slices `image_bytes` apart in
// `data`. Metal's replaceRegion and getBytes run on the CPU at once; the caller keeps the
// texture out of use by the GPU meanwhile.
static uint32_t host_image_copy(Image *image, void *data, uint32_t level, uint32_t layer, uint32_t layers, uint32_t x,
                                uint32_t y, uint32_t z, uint32_t width, uint32_t height, uint32_t depth, uint64_t row_bytes,
                                uint64_t image_bytes, bool write) {
    @autoreleasepool {
        id<MTLTexture> texture = image ? image->image.texture : nil;
        if (!texture || texture.storageMode != MTLStorageModeShared || level >= texture.mipmapLevelCount || layers == 0)
            return 0;
        const bool volume = texture.textureType == MTLTextureType3D;
        const MTLRegion region = MTLRegionMake3D(x, y, volume ? z : 0, width, height, volume ? depth : 1);
        // A 3D texture's slices go in one call, bytesPerImage apart; other textures' layers one
        // call each (bytesPerImage is 0 for them).
        for (uint32_t k = 0; k < layers; ++k) {
            uint8_t *bytes = static_cast<uint8_t *>(data) + uint64_t(k) * image_bytes;
            const NSUInteger slice = volume ? 0 : layer + k;
            if (write)
                [texture replaceRegion:region mipmapLevel:level slice:slice withBytes:bytes bytesPerRow:row_bytes
                         bytesPerImage:volume ? image_bytes : 0];
            else
                [texture getBytes:bytes bytesPerRow:row_bytes bytesPerImage:volume ? image_bytes : 0 fromRegion:region
                      mipmapLevel:level slice:slice];
        }
        return 1;
    }
}
extern "C" uint32_t tezhip_mtl_host_image_write(Image *image, const void *data, uint32_t level, uint32_t layer, uint32_t layers,
                                              uint32_t x, uint32_t y, uint32_t z, uint32_t width, uint32_t height,
                                              uint32_t depth, uint64_t row_bytes, uint64_t image_bytes) {
    // replaceRegion reads the bytes alone.
    return host_image_copy(image, const_cast<void *>(data), level, layer, layers, x, y, z, width, height, depth, row_bytes,
                           image_bytes, true);
}
extern "C" uint32_t tezhip_mtl_host_image_read(Image *image, void *data, uint32_t level, uint32_t layer, uint32_t layers,
                                             uint32_t x, uint32_t y, uint32_t z, uint32_t width, uint32_t height,
                                             uint32_t depth, uint64_t row_bytes, uint64_t image_bytes) {
    return host_image_copy(image, data, level, layer, layers, x, y, z, width, height, depth, row_bytes, image_bytes, false);
}
// A linear color image's layout in host-visible memory: rows `row_pitch` bytes apart,
// both it and the image's offset aligned as Metal requires of a texture over a buffer.
extern "C" uint32_t tezhip_mtl_host_linear_layout(Device *d, uint32_t width, uint32_t height, uint32_t format,
                                               uint64_t *size, uint64_t *alignment, uint64_t *row_pitch) {
    const MTLPixelFormat pixels = pixel_format(format);
    if (pixels == MTLPixelFormatInvalid || is_depth(pixels) || width == 0 || height == 0)
        return 0;
    const uint64_t align = [d->gpu minimumLinearTextureAlignmentForPixelFormat:pixels];
    const uint64_t texel = tezhip_color_format(pixels).bytes;
    if (align == 0 || texel == 0)
        return 0;
    *row_pitch = (uint64_t(width) * texel + align - 1) / align * align;
    *size = *row_pitch * height;
    *alignment = align;
    return 1;
}
// A linear color image over host-visible memory at `offset`, as tezhip_mtl_host_linear_layout
// lays it out. The texture keeps the memory's buffer alive.
extern "C" Image *tezhip_mtl_host_linear_image(Device *d, const Memory *memory, uint64_t offset, uint32_t width,
                                            uint32_t height, uint32_t format, uint32_t storage) {
    @autoreleasepool {
        uint64_t size = 0, alignment = 0, row_pitch = 0;
        if (!memory->buffer || !tezhip_mtl_host_linear_layout(d, width, height, format, &size, &alignment, &row_pitch) ||
            offset % alignment != 0 || offset > memory->buffer.length || size > memory->buffer.length - offset)
            return nullptr;
        auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pixel_format(format) width:width height:height
                                                                   mipmapped:NO];
        desc.storageMode = MTLStorageModeShared;
        // Render-target usage, as every image has, so a clear can run as a pass; a storage
        // image's shaders write it too (and update R32 integers atomically).
        desc.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
        if (storage) {
            desc.usage |= MTLTextureUsageShaderWrite;
            if (desc.pixelFormat == MTLPixelFormatR32Uint || desc.pixelFormat == MTLPixelFormatR32Sint)
                desc.usage |= MTLTextureUsageShaderAtomic;
        }
        return adopt_texture([memory->buffer newTextureWithDescriptor:desc offset:offset bytesPerRow:row_pitch], width, height);
    }
}

// A render target over `width` texels of a buffer from byte `offset` (D3D11's buffer render target views): a linear
// texture of one row sharing the buffer's storage, which Metal orders with the buffer's own uses as it does any
// tracked resource's. Null where the format has no texel size here, its start misses Metal's linear alignment for
// the format, or the texels pass the buffer's end.
extern "C" Image *tezhip_mtl_host_buffer_image(Device *d, const TzBuffer *buffer, uint64_t offset, uint32_t width, uint32_t format) {
    @autoreleasepool {
        const MTLPixelFormat pf = pixel_format(format);
        const TzColorFormat color = tezhip_color_format(pf);
        if (!buffer || !buffer->storage || pf == MTLPixelFormatInvalid || color.bytes == 0 || width == 0)
            return nullptr;
        const uint64_t alignment = [d->gpu minimumLinearTextureAlignmentForPixelFormat:pf];
        const uint64_t bytes = (uint64_t)width * color.bytes;
        const uint64_t start = buffer->offset + offset;
        if (alignment == 0 || start % alignment != 0 || offset > buffer->length || bytes > buffer->length - offset)
            return nullptr;
        const uint64_t row = (bytes + alignment - 1) / alignment * alignment;
        if (start + row > buffer->storage.length)
            return nullptr;
        auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pf width:width height:1 mipmapped:NO];
        desc.storageMode = buffer->storage.storageMode;
        desc.cpuCacheMode = buffer->storage.cpuCacheMode;
        desc.hazardTrackingMode = buffer->storage.hazardTrackingMode;
        desc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        return adopt_texture([buffer->storage newTextureWithDescriptor:desc offset:start bytesPerRow:row], width, 1);
    }
}

// Presentation's platform calls on a CAMetalLayer, which a Vulkan surface holds. They
// check the object is one, since the application passes it as an opaque pointer.
static CAMetalLayer *metal_layer(const void *layer) {
    if (!layer)
        return nil;
    id object = (__bridge id)layer;
    return [object isKindOfClass:[CAMetalLayer class]] ? (CAMetalLayer *)object : nil;
}
// The layer's size in whole pixels: its bounds times its contentsScale, which a
// swapchain's images match. A view's layer leaves its drawable size at zero until it is
// first laid out, which may follow swapchain creation, so that size is not used. 1 on
// success, 0 when the object is not a CAMetalLayer or its size is not a pixel count.
extern "C" uint32_t tezhip_layer_extent(const void *layer, uint32_t *width, uint32_t *height) {
    CAMetalLayer *metal = metal_layer(layer);
    if (!metal)
        return 0;
    const double scale = metal.contentsScale;
    const double wide = metal.bounds.size.width * scale, high = metal.bounds.size.height * scale;
    if (!(wide >= 0 && high >= 0 && wide <= 65536 && high <= 65536))
        return 0;
    *width = uint32_t(wide);
    *height = uint32_t(high);
    return 1;
}
// A surface keeps its layer alive from creation to destruction.
extern "C" uint32_t tezhip_layer_retain(const void *layer) {
    if (!metal_layer(layer))
        return 0;
    CFRetain(layer);
    return 1;
}
extern "C" void tezhip_layer_release(const void *layer) {
    if (layer)
        CFRelease(layer);
}
// An EGL window surface's layer (EGL's native window on macOS): a CAMetalLayer is
// presented into itself; any other CALayer, or an object answering -layer with one (a layer-backed
// NSView, read without AppKit), gets a CAMetalLayer sublayer that fills it at its scale, as ANGLE's
// Metal backend does (GLFW and SDL hand EGL their view's plain backing layer). Returns the
// CAMetalLayer and sets `*parent` to the layer it was added to (nil for a CAMetalLayer), both
// retained; nil when the object is neither.
extern "C" void *tezhip_window_layer_open(const void *object, void **parent) {
    *parent = nullptr;
    if (!object)
        return nullptr;
    @autoreleasepool {
        id named = (__bridge id)object;
        if ([named isKindOfClass:[CAMetalLayer class]])
            return (void *)CFBridgingRetain(named);
        CALayer *layer = nil;
        if ([named isKindOfClass:[CALayer class]])
            layer = (CALayer *)named;
        else if ([named respondsToSelector:@selector(layer)]) {
            id backing = [named performSelector:@selector(layer)];
            if ([backing isKindOfClass:[CAMetalLayer class]])
                return (void *)CFBridgingRetain(backing);
            if ([backing isKindOfClass:[CALayer class]])
                layer = (CALayer *)backing;
        }
        if (!layer)
            return nullptr;
        CAMetalLayer *metal = [CAMetalLayer layer];
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        metal.frame = layer.bounds;
        metal.contentsScale = layer.contentsScale;
        metal.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
        metal.name = @"tezhip.gl";
        [layer addSublayer:metal];
        [CATransaction commit];
        *parent = (void *)CFBridgingRetain(layer);
        return (void *)CFBridgingRetain(metal);
    }
}
// Before each frame: a sublayer takes its parent's bounds and scale (without animating). Then the
// CAMetalLayer's size in pixels, as tezhip_layer_extent gives it.
extern "C" uint32_t tezhip_window_layer_follow(const void *metal, const void *parent, uint32_t *width, uint32_t *height) {
    if (parent) {
        CAMetalLayer *own = (__bridge CAMetalLayer *)metal;
        CALayer *outer = (__bridge CALayer *)parent;
        const CGRect bounds = outer.bounds;
        const CGFloat scale = outer.contentsScale;
        if (!CGRectEqualToRect(own.frame, bounds) || own.contentsScale != scale) {
            [CATransaction begin];
            [CATransaction setDisableActions:YES];
            own.frame = bounds;
            own.contentsScale = scale;
            [CATransaction commit];
        }
    }
    return tezhip_layer_extent(metal, width, height);
}
// A window surface's layers let go: a sublayer leaves its parent first.
extern "C" void tezhip_window_layer_close(const void *metal, const void *parent) {
    if (parent) {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        [(__bridge CAMetalLayer *)metal removeFromSuperlayer];
        [CATransaction commit];
        CFRelease(parent);
    }
    if (metal)
        CFRelease(metal);
}
// A host Vulkan swapchain that replaces another on `layer` keeps the drawable size it was made for.
// MoltenVK 1.4.1 (MVKSwapchain::initCAMetalLayer) writes the new extent into drawableSize, then, if the
// old swapchain has presents pending, writes 1x1 to force them to complete; the check meant to limit
// that to a replacement at the same size compares against the size it has just written, so it always
// passes, and the new swapchain's drawables come out 1x1 when the old one's last present is still
// pending. Writing the extent back still lets the old drawables go (the size changed under them).
extern "C" void tezhip_layer_keep_drawable(const void *layer, uint32_t width, uint32_t height) {
    CAMetalLayer *metal = metal_layer(layer);
    if (!metal)
        return;
    const CGSize size = CGSizeMake(width, height);
    if (!CGSizeEqualToSize(metal.drawableSize, size))
        metal.drawableSize = size;
}
// A swapchain's presenter: the layer takes the device, the swapchain's format (B8G8R8A8,
// UNORM or sRGB) and size, drawables a blit may write, and whether it syncs to the display
// (FIFO) or presents each drawable as soon as it is ready (`sync` 0, Vulkan's immediate mode).
extern "C" TzPresenter *tezhip_mtl_host_presenter(Device *d, const void *layer, uint32_t format, uint32_t sync, uint32_t width,
                                                 uint32_t height) {
    @autoreleasepool {
        CAMetalLayer *metal = metal_layer(layer);
        const MTLPixelFormat pixels = pixel_format(format);
        if (!metal || width == 0 || height == 0 || (pixels != MTLPixelFormatBGRA8Unorm && pixels != MTLPixelFormatBGRA8Unorm_sRGB))
            return nullptr;
        auto presenter = new (std::nothrow) TzPresenter;
        if (!presenter)
            return nullptr;
        metal.device = d->gpu;
        metal.pixelFormat = pixels;
        metal.framebufferOnly = NO;
        metal.displaySyncEnabled = sync ? YES : NO;
        metal.drawableSize = CGSizeMake(width, height);
        // Vulkan's opaque composite alpha (the only one Tezhip offers): the window server shows the
        // drawables without blending them. The sRGB nonlinear color space (the only one): the
        // drawables hold sRGB-encoded colors, which the window server matches to the display.
        metal.opaque = YES;
        CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        metal.colorspace = srgb;
        CGColorSpaceRelease(srgb);
        presenter->layer = metal;
        presenter->width = width;
        presenter->height = height;
        return presenter;
    }
}
extern "C" void tezhip_mtl_host_presenter_drop(TzPresenter *presenter) { delete presenter; }
// Presents whose layer gave no drawable in time.
extern "C" uint64_t tezhip_mtl_host_presenter_dropped(const TzPresenter *presenter) { return presenter->dropped; }

// Rumi has already translated and validated the shader. Metal compiles it in the
// background while the application continues, and pipeline creation waits for
// it. A Metal compile failure therefore surfaces when a pipeline is created.
static int32_t host_shader(Device *d, const uint8_t *code, intptr_t length, bool later, void **out) {
    @autoreleasepool {
        auto pending = tezhip_metal_source_async(d->gpu, code, length, later);
        if (!pending)
            return TEZHIP_TARGET_ERROR;
        auto holder = new (std::nothrow) TzFunction(std::move(pending));
        if (!holder)
            return TEZHIP_TARGET_ERROR;
        *out = holder;
        return TEZHIP_OK;
    }
}
extern "C" int32_t tezhip_mtl_host_shader(Device *d, const uint8_t *code, intptr_t length, void **out) {
    return host_shader(d, code, length, false, out);
}
// One whose compile waits until a pipeline asks for it: a stage that pipelines usually translate again for themselves.
extern "C" int32_t tezhip_mtl_host_shader_later(Device *d, const uint8_t *code, intptr_t length, void **out) {
    return host_shader(d, code, length, true, out);
}
extern "C" void tezhip_mtl_host_shader_drop(void *function) { delete static_cast<TzFunction *>(function); }

// The Metal vertex format of a VkFormat neutral.vertex_format or neutral.vulkan_vertex_format takes, or Invalid.
static MTLVertexFormat vertex_format(uint32_t format) {
    switch (format) {
    case 9: return MTLVertexFormatUCharNormalized;
    case 10: return MTLVertexFormatCharNormalized;
    // USCALED and SSCALED: Metal reads integer formats into float attributes as their values (probed on the M2 Pro).
    case 11: return MTLVertexFormatUChar;
    case 12: return MTLVertexFormatChar;
    case 18: return MTLVertexFormatUChar2;
    case 19: return MTLVertexFormatChar2;
    case 39: case 53: return MTLVertexFormatUChar4;
    case 40: case 54: return MTLVertexFormatChar4;
    case 72: return MTLVertexFormatUShort;
    case 73: return MTLVertexFormatShort;
    case 79: return MTLVertexFormatUShort2;
    case 80: return MTLVertexFormatShort2;
    case 93: return MTLVertexFormatUShort4;
    case 94: return MTLVertexFormatShort4;
    // RGB8 and RGB16.
    case 23: return MTLVertexFormatUChar3Normalized;
    case 24: return MTLVertexFormatChar3Normalized;
    case 25: case 27: return MTLVertexFormatUChar3;
    case 26: case 28: return MTLVertexFormatChar3;
    case 84: return MTLVertexFormatUShort3Normalized;
    case 85: return MTLVertexFormatShort3Normalized;
    case 86: case 88: return MTLVertexFormatUShort3;
    case 87: case 89: return MTLVertexFormatShort3;
    case 90: return MTLVertexFormatHalf3;
    case 65: return MTLVertexFormatInt1010102Normalized;
    case 13: return MTLVertexFormatUChar;
    case 14: return MTLVertexFormatChar;
    case 16: return MTLVertexFormatUChar2Normalized;
    case 17: return MTLVertexFormatChar2Normalized;
    case 20: return MTLVertexFormatUChar2;
    case 21: return MTLVertexFormatChar2;
    case 37: return MTLVertexFormatUChar4Normalized;
    case 38: return MTLVertexFormatChar4Normalized;
    case 41: case 55: return MTLVertexFormatUChar4;
    case 42: case 56: return MTLVertexFormatChar4;
    case 51: return MTLVertexFormatUChar4Normalized;
    case 52: return MTLVertexFormatChar4Normalized;
    case 44: return MTLVertexFormatUChar4Normalized_BGRA;
    case 64: return MTLVertexFormatUInt1010102Normalized;
    case 122: return MTLVertexFormatFloatRG11B10;
    case 70: return MTLVertexFormatUShortNormalized;
    case 71: return MTLVertexFormatShortNormalized;
    case 74: return MTLVertexFormatUShort;
    case 75: return MTLVertexFormatShort;
    case 76: return MTLVertexFormatHalf;
    case 77: return MTLVertexFormatUShort2Normalized;
    case 78: return MTLVertexFormatShort2Normalized;
    case 81: return MTLVertexFormatUShort2;
    case 82: return MTLVertexFormatShort2;
    case 83: return MTLVertexFormatHalf2;
    case 91: return MTLVertexFormatUShort4Normalized;
    case 92: return MTLVertexFormatShort4Normalized;
    case 95: return MTLVertexFormatUShort4;
    case 96: return MTLVertexFormatShort4;
    case 97: return MTLVertexFormatHalf4;
    case 98: return MTLVertexFormatUInt;
    case 99: return MTLVertexFormatInt;
    case 100: return MTLVertexFormatFloat;
    case 101: return MTLVertexFormatUInt2;
    case 102: return MTLVertexFormatInt2;
    case 103: return MTLVertexFormatFloat2;
    case 104: return MTLVertexFormatUInt3;
    case 105: return MTLVertexFormatInt3;
    case 106: return MTLVertexFormatFloat3;
    case 107: return MTLVertexFormatUInt4;
    case 108: return MTLVertexFormatInt4;
    case 109: return MTLVertexFormatFloat4;
    default: return MTLVertexFormatInvalid;
    }
}

// Waits for both stages and builds the pipeline. Viewport and scissor are dynamic.
// Vulkan's VkBlendFactor, in Metal's order.
static const MTLBlendFactor blend_factors[] = {
    MTLBlendFactorZero, MTLBlendFactorOne, MTLBlendFactorSourceColor, MTLBlendFactorOneMinusSourceColor,
    MTLBlendFactorDestinationColor, MTLBlendFactorOneMinusDestinationColor, MTLBlendFactorSourceAlpha,
    MTLBlendFactorOneMinusSourceAlpha, MTLBlendFactorDestinationAlpha, MTLBlendFactorOneMinusDestinationAlpha,
    MTLBlendFactorBlendColor, MTLBlendFactorOneMinusBlendColor, MTLBlendFactorBlendAlpha, MTLBlendFactorOneMinusBlendAlpha,
    MTLBlendFactorSourceAlphaSaturated,
    // Dual-source blending's second source (VK_BLEND_FACTOR_SRC1_COLOR to ONE_MINUS_SRC1_ALPHA),
    // which a fragment function writes as colour 0's index 1.
    MTLBlendFactorSource1Color, MTLBlendFactorOneMinusSource1Color, MTLBlendFactorSource1Alpha,
    MTLBlendFactorOneMinusSource1Alpha};
static bool constant_factor(uint32_t factor) { return factor >= 10 && factor <= 13; }

// `depth` and `stencil`: whether the pass's attachment has each aspect; a stencil-only one
// (Stencil8) tests and writes no depth, whatever the key says.
MTLDepthStencilDescriptor *tezhip_depth_descriptor(uint64_t key, bool depth, bool stencil) {
    auto state = [MTLDepthStencilDescriptor new];
    const bool test = depth && (key & 1);
    state.depthCompareFunction = test ? MTLCompareFunction((key >> 2) & 7) : MTLCompareFunctionAlways;
    state.depthWriteEnabled = test && (key & 2);
    if (stencil && (key & 0x20)) {
        MTLStencilDescriptor *faces[2] = {[MTLStencilDescriptor new], [MTLStencilDescriptor new]};
        for (int f = 0; f < 2; ++f) {
            const uint64_t ops = key >> (6 + 12 * f);
            faces[f].stencilFailureOperation = MTLStencilOperation(ops & 7);
            faces[f].depthStencilPassOperation = MTLStencilOperation((ops >> 3) & 7);
            faces[f].depthFailureOperation = MTLStencilOperation((ops >> 6) & 7);
            faces[f].stencilCompareFunction = MTLCompareFunction((ops >> 9) & 7);
            faces[f].readMask = uint32_t(key >> (30 + 8 * f)) & 0xff;
            faces[f].writeMask = uint32_t(key >> (46 + 8 * f)) & 0xff;
        }
        state.frontFaceStencil = faces[0];
        state.backFaceStencil = faces[1];
    }
    return state;
}

// A pipeline's depth, stencil and blend state from its description. Vulkan's
// VkCompareOp, VkStencilOp and VkBlendOp share Metal's numbering.
static bool describe_depth_blend(Device *d, MTLRenderPipelineDescriptor *descriptor, const tz::PipelineDesc *desc,
                                 TzPipeline &pipeline) {
    if (desc->depth_format) {
        const MTLPixelFormat depth = pixel_format(desc->depth_format);
        if (!tezhip_has_depth(depth) && !tezhip_has_stencil(depth))
            return false;
        if (tezhip_has_depth(depth)) descriptor.depthAttachmentPixelFormat = depth;
        if (tezhip_has_stencil(depth)) descriptor.stencilAttachmentPixelFormat = depth;
        if (desc->depth_compare > 7 || (desc->stencil_test && !tezhip_has_stencil(depth)))
            return false;
        // The pipeline's description as a depth key, its state, and the key bits packets set
        // (stencil masks; extended dynamic state's tests and ops), whose states it makes as
        // they come.
        uint64_t key = uint64_t(desc->depth_test != 0) | uint64_t(desc->depth_write != 0) << 1 | uint64_t(desc->depth_compare) << 2 |
                       uint64_t(desc->stencil_test != 0) << 5;
        for (int f = 0; f < 2; ++f) {
            const auto &face = desc->stencil[f];
            if (face.fail > 7 || face.pass > 7 || face.depth_fail > 7 || face.compare > 7)
                return false;
            key |= tezhip_face_ops(face.fail, face.pass, face.depth_fail, face.compare) << (6 + 12 * f);
            key |= uint64_t(face.compare_mask & 0xff) << (30 + 8 * f) | uint64_t(face.write_mask & 0xff) << (46 + 8 * f);
        }
        pipeline.stencilFront = desc->stencil[0].reference & 0xff;
        pipeline.stencilBack = desc->stencil[1].reference & 0xff;
        pipeline.hasDepth = tezhip_has_depth(depth);
        pipeline.hasStencil = tezhip_has_stencil(depth);
        pipeline.depthKey = key;
        pipeline.depthStencil =
            [d->gpu newDepthStencilStateWithDescriptor:tezhip_depth_descriptor(key, pipeline.hasDepth, pipeline.hasStencil)];
        const uint32_t states = desc->dynamic_states;
        uint64_t mask = 0;
        if (states & 256) mask |= 1;                      // neutral.dynamic_depth_test
        if (states & 512) mask |= 2;                      // dynamic_depth_write
        if (states & 1024) mask |= 0x1c;                  // dynamic_depth_compare
        if (states & 2048) mask |= 0x20;                  // dynamic_stencil_test
        if (states & 4096) mask |= 0xffffffull << 6;      // dynamic_stencil_op
        if (states & 8) mask |= 0xffffull << 30;          // dynamic_stencil_compare_mask
        if (states & 16) mask |= 0xffffull << 46;         // dynamic_stencil_write_mask
        pipeline.depthKeyMask = mask;
        if (mask) {
            pipeline.depthStates.reset(new (std::nothrow) TzDepthStates);
            if (!pipeline.depthStates)
                return false;
        }
        if (!pipeline.depthStencil)
            return false;
    } else if (desc->depth_test || desc->stencil_test) {
        return false;
    }
    for (uint32_t i = 0; i < desc->color_count; ++i) {
        const auto &target = desc->colors[i];
        if (!target.blend || !target.format)
            continue;
        const uint32_t *c = target.blend_color, *a = target.blend_alpha;
        if (c[0] > 18 || c[1] > 18 || a[0] > 18 || a[1] > 18 || c[2] > 4 || a[2] > 4)
            return false;
        auto color = descriptor.colorAttachments[i];
        color.blendingEnabled = YES;
        color.sourceRGBBlendFactor = blend_factors[c[0]];
        color.destinationRGBBlendFactor = blend_factors[c[1]];
        color.rgbBlendOperation = (MTLBlendOperation)c[2];
        color.sourceAlphaBlendFactor = blend_factors[a[0]];
        color.destinationAlphaBlendFactor = blend_factors[a[1]];
        color.alphaBlendOperation = (MTLBlendOperation)a[2];
        if (constant_factor(c[0]) || constant_factor(c[1]) || constant_factor(a[0]) || constant_factor(a[1]))
            pipeline.blendConstants = true;
    }
    if (pipeline.blendConstants)
        for (int i = 0; i < 4; ++i) pipeline.blendColor[i] = desc->blend_constants[i];
    return true;
}

// The end of a described pipeline, which its functions have to have compiled for: they are waited for, their kinds checked,
// and its states made. It reads no state shared between pipelines, so it may run on any thread, as the process exits too.
static bool finish_pipeline(id<MTLDevice> gpu, TzPipeline *result, MTLRenderPipelineDescriptor *descriptor, MTLVertexDescriptor *vertices,
                            id<MTLFunction> ownVertex, id<MTLFunction> ownFragment, id<MTLFunction> discard, bool mesh, bool tess, uint32_t domain, bool shaped,
                            const tz::PipelineDesc &desc, const TzFunction &vertex, const TzFunction &fragment, const TzFunction &object) {
    id<MTLFunction> vertexFunction = ownVertex ? ownVertex : tess && !mesh ? vertex->named(@"tezhip_tes::main0") : vertex->wait();
    id<MTLFunction> tessKernel = tess ? vertex->named(@"tezhip_tcs::main0") : nil;
    id<MTLFunction> fragmentFunction = ownFragment ? ownFragment : fragment ? fragment->wait() : nil;
    if (!vertexFunction || (tess && !tessKernel) || (fragment && !fragmentFunction) ||
        vertexFunction.functionType != (mesh ? MTLFunctionTypeMesh : MTLFunctionTypeVertex) ||
        (fragmentFunction && fragmentFunction.functionType != MTLFunctionTypeFragment))
        return false;
    if (object) {
        result->objectFunction = object->wait();
        if (!result->objectFunction || result->objectFunction.functionType != MTLFunctionTypeObject)
            return false;
    }
    // A geometry pipeline's mesh function takes its place at tezhip_build_pipeline.
    descriptor.vertexFunction = mesh ? nil : vertexFunction;
    descriptor.fragmentFunction = fragmentFunction;
    // A vertex function that pulls its attributes (a robust device's) takes no stage_in.
    descriptor.vertexDescriptor = !mesh && vertexFunction.vertexAttributes.count ? vertices : nil;
    if (!tezhip_build_pipeline(gpu, descriptor, *result, mesh ? vertexFunction : nil))
        return false;
    if (discard) {
        MTLRenderPipelineDescriptor *variant = [descriptor copy];
        variant.fragmentFunction = discard;
        NSError *error = nil;
        result->discardState = mesh ? [gpu newRenderPipelineStateWithMeshDescriptor:tezhip_mesh_descriptor(variant, vertexFunction, result->meshGroup,
                                                                                    result->objectFunction, result->objectGroup, result->payloadBytes)
                                                                                options:MTLPipelineOptionNone reflection:nil error:&error]
                                    : [gpu newRenderPipelineStateWithDescriptor:variant error:&error];
        if (!result->discardState)
            return false;
    }
    if (tess) {
        NSError *error = nil;
        MTLComputePipelineReflection *reflection = nil;
        result->tessKernel = [gpu newComputePipelineStateWithFunction:tessKernel options:MTLPipelineOptionBindingInfo
                                                              reflection:&reflection error:&error];
        if (!result->tessKernel || result->tessKernel.maxTotalThreadsPerThreadgroup < desc.tessellation[0]) {
            NSLog(@"Tezhip Metal tessellation kernel: %@", error);
            return false;
        }
        for (id<MTLBinding> b in reflection.bindings)
            if (b.type == MTLBindingTypeBuffer) {
                if (b.index >= 26 && b.index < 30) result->tessSets |= 1u << (b.index - 26);
                if (b.index == 17) result->tessDynamic = true;
                if (b.index == 18) result->tessPulls = true;
                if (b.index == 22) result->tessLayout = true;
                if (b.index == 0) result->tessPush = desc.vertex_push;
            }
        result->tess = true;
        result->tessPoints = desc.tessellation[0];
        result->tessPointWords = desc.tessellation[1] & 0xffff;
        result->tessPatchWords = desc.tessellation[1] >> 16;
        result->tessInputs = desc.tessellation[2] & 0xff;
        result->tessQuads = ((desc.tessellation[2] >> 8) & 0xff) == 24;
        // Tezhip's tessellator: SPIR-V's domain (22 triangles, 24 quads, 25 isolines) and spacing
        // (1 equal, 2 fractional even, 3 fractional odd) in the reference's numbering; its output
        // points where the geometry stage takes points (point mode), lines for isolines, else
        // triangles in the winding (4 clockwise, else counter-clockwise) Vulkan's upper-left domain
        // gives them, mirrored for the lower left (bit 31). Its kernels with a geometry stage after
        // tessellation; a pipeline Metal's tessellator draws takes them for a transform feedback
        // capture alone (tezhip_mtl_attach_capture), its domain, spacing and output kept for that.
        const uint32_t shape = desc.tessellation[2], spacing = (shape >> 16) & 0xff,
                       order = (shape >> 24) & 0x7f, inputs = mesh ? desc.geometry[2] & 0xff : 3;
        const bool lower_left = shape >> 31;
        if (shaped) {
            result->tessShaped = true;
            result->tessDomain = domain == 22 ? 0 : domain == 24 ? 1 : 2;
            result->tessSpacing = spacing == 2 ? 3 : spacing == 3 ? 2 : 0;
            result->tessOutput = inputs == 1 ? 0 : domain == 25 ? 1 : (order == 4) != lower_left ? 2 : 3;
        }
    }
    return true;
}
// Has a pipeline settle on Tezhip's background queue once its functions have compiled.
static void settle_later(const std::shared_ptr<TzPendingPipeline> &pending, const TzFunction &vertex, void *fragment, void *object) {
    // As many at once as there are cores, each waiting for Metal's compiler. Never freed: pipelines may still be in it as
    // the process exits.
    static void *const queue = [] {
        NSOperationQueue *made = [NSOperationQueue new];
        made.maxConcurrentOperationCount = NSInteger(NSProcessInfo.processInfo.activeProcessorCount);
        made.qualityOfService = NSQualityOfServiceUserInitiated;
        return (__bridge_retained void *)made;
    }();
    const TzFunction pixel = fragment ? *static_cast<TzFunction *>(fragment) : vertex, task = object ? *static_cast<TzFunction *>(object) : vertex;
    vertex->then([pending, pixel, task](id<MTLFunction>) {
        pixel->then([pending, task](id<MTLFunction>) {
            task->then([pending](id<MTLFunction>) {
                [(__bridge NSOperationQueue *)queue addOperationWithBlock:^{ pending->settle(); }];
            });
        });
    });
}
// A pipeline of `desc`, with its color attachments: `desc->color_count` slots, an unused one of format 0.
// The description is checked here; what needs the compiled functions is left in the result's `pending`, which the caller
// settles or leaves to the background.
static TzPipeline *build_pipeline(Device *d, void *vertex, void *fragment, MTLVertexDescriptor *vertices, uint32_t cull,
                                  uint32_t counter_clockwise, const tz::PipelineDesc *desc, void *object) {
    // A depth-only pipeline has no color attachment, and only it may have no fragment
    // function; a pipeline for a pass without attachments has neither. A described pipeline
    // without a fragment stage but with color attachments (Vulkan's, whose values it leaves
    // undefined) writes none of them (silent).
    const bool colored = desc->color_count != 0;
    if (desc->color_count > tz::color_targets)
        return nullptr;
    // Tezhip's own fragment function in place of the pipeline's, if any.
    id<MTLFunction> ownFragment = nil;
    // ... and its own vertex function, for a pipeline whose vertices are never run (cull 5).
    id<MTLFunction> ownVertex = nil;
    // Culling both faces (Vulkan's): triangles, filled or drawn as lines, leave no fragment,
    // though their vertex function runs; Metal culls one face at most, and disabling
    // rasterization takes a vertex function without outputs, so a built-in fragment function
    // discards every fragment. Lines and points are never culled. Rasterizer discard (4)
    // leaves no fragment of any primitive, so it discards them all, with or without a
    // fragment stage of the pipeline's.
    // A geometry pipeline (desc->geometry[0], rumi.spirv_mesh_stage) rasterizes its geometry
    // stage's output (desc->geometry[2] bits 8-15: 0 points, 1 lines, 2 triangles); a tessellation
    // pipeline (desc->tessellation[0]) the tessellator's triangles, its vertex function the
    // module's post-tessellation one (tezhip_tes::main0) and its kernel tezhip_tcs::main0. A
    // tessellation pipeline with a geometry stage after it (both) has that kernel, then Tezhip's
    // tessellator, and its mesh function (main0) runs the evaluation and geometry stages.
    // A mesh shading pipeline (desc->mesh[0], rumi's spirv_mesh_shader) draws its mesh function
    // as a geometry pipeline's, its primitives the stage's (desc->mesh[2]: 0 points, 1 lines, 2 triangles).
    const bool meshlet = desc->mesh[0] != 0;
    const bool mesh = desc->geometry[0] != 0 || meshlet;
    const bool tess = desc->tessellation[0] != 0;
    const bool triangles = (meshlet ? (desc->mesh[2] & 0xff) == 2 : mesh ? (desc->geometry[2] >> 8) == 2 : tess || desc->topology >= 3);
    // A pipeline whose culling packets set (extended dynamic state) draws with a variant that
    // discards when they cull both faces, so it is made without discarding itself.
    const bool unrun = cull == 5 && (mesh || tess) && !meshlet;
    if (cull == 5) {
        if (!mesh && !tess && !(ownVertex = tezhip_unrun_function(d->gpu)))
            return nullptr;
        cull = 4;
    }
    const bool dynamic_cull = (desc->dynamic_states & 32) && triangles && cull != 4;
    // Likewise a pipeline whose rasterizer discard packets set (extended dynamic state 2).
    const bool dynamic_discard = (desc->dynamic_states & 16384) && cull != 4;
    const bool discarding = cull == 4 || (cull == 3 && triangles && !dynamic_cull);
    if (discarding) {
        ownFragment = tezhip_discard_function(d->gpu);
        if (!ownFragment)
            return nullptr;
    }
    // Metal's mesh pipelines take a fragment function always: tezhip_silent, which writes nothing. So
    // does a described pipeline without a fragment stage in a pass without attachments (its vertex
    // stage storing, or counted by occlusion queries), whose primitives still rasterize.
    const bool bare = !colored && desc->depth_format == 0;
    const bool silent = !fragment && !ownFragment && (colored || bare);
    if (silent || (!fragment && !ownFragment && mesh)) {
        ownFragment = tezhip_silent_function(d->gpu);
        if (!ownFragment)
            return nullptr;
    }
    // Which pipelines whose packets discard take too.
    id<MTLFunction> discard = dynamic_cull || dynamic_discard ? tezhip_discard_function(d->gpu) : nil;
    if ((dynamic_cull || dynamic_discard) && !discard)
        return nullptr;
    if (cull > 4)
        return nullptr;
    if (cull >= 3)
        cull = 0;
    auto descriptor = [MTLRenderPipelineDescriptor new];
    for (uint32_t i = 0; i < desc->color_count; ++i) {
        const auto &target = desc->colors[i];
        if (!target.format)
            continue;
        const MTLPixelFormat format = pixel_format(target.format);
        if (format == MTLPixelFormatInvalid || is_depth(format) || target.mask > 15)
            return nullptr;
        descriptor.colorAttachments[i].pixelFormat = format;
        descriptor.colorAttachments[i].writeMask = silent ? MTLColorWriteMaskNone : MTLColorWriteMask(tezhip_mtl_color_mask(target.mask));
    }
    auto result = std::unique_ptr<TzPipeline>(new (std::nothrow) TzPipeline);
    if (!result)
        return nullptr;
    const MTLCullMode modes[] = {MTLCullModeNone, MTLCullModeFront, MTLCullModeBack};
    result->cull = modes[cull];
    result->winding = counter_clockwise ? MTLWindingCounterClockwise : MTLWindingClockwise;
    result->dynamicViewport = result->dynamicScissor = true;
    result->noDepthStencil = d->noDepthStencil;
    if (!describe_depth_blend(d, descriptor, desc, *result))
        return nullptr;
    // VkPrimitiveTopology 0-4 matches MTLPrimitiveType's numbering.
    const MTLPrimitiveTopologyClass classes[] = {MTLPrimitiveTopologyClassPoint, MTLPrimitiveTopologyClassLine,
        MTLPrimitiveTopologyClassLine, MTLPrimitiveTopologyClassTriangle, MTLPrimitiveTopologyClassTriangle};
    result->topology = MTLPrimitiveType(std::min<uint32_t>(desc->topology, 4));
    if (!mesh && !tess)
        descriptor.inputPrimitiveTopology = classes[desc->topology];
    if (tess && !mesh) {
        // SPIR-V's spacing (1 equal, 2 fractional even, 3 fractional odd) and winding (4 clockwise,
        // 5 counterclockwise), factors as the kernel writes them (half, one set a patch of an instance). Metal's
        // windings read as Vulkan's with the domain's origin at the lower left (bit 31, from
        // VkPipelineTessellationDomainOriginStateCreateInfo); Vulkan's default upper left
        // mirrors them (CTS tessellation.winding).
        const uint32_t shape = desc->tessellation[2], spacing = (shape >> 16) & 0xff, order = (shape >> 24) & 0x7f;
        const bool lower_left = shape >> 31;
        descriptor.tessellationPartitionMode = spacing == 2 ? MTLTessellationPartitionModeFractionalEven
            : spacing == 3 ? MTLTessellationPartitionModeFractionalOdd : MTLTessellationPartitionModeInteger;
        descriptor.tessellationOutputWindingOrder = (order == 4) == lower_left ? MTLWindingClockwise : MTLWindingCounterClockwise;
        descriptor.tessellationFactorFormat = MTLTessellationFactorFormatHalf;
        // An instance's factors after the previous instance's (tezhip_mtl_tess_draw's stride).
        descriptor.tessellationFactorStepFunction = MTLTessellationFactorStepFunctionPerPatchAndPerInstance;
        descriptor.tessellationControlPointIndexType = MTLTessellationControlPointIndexTypeNone;
        descriptor.tessellationFactorScaleEnabled = NO;
        descriptor.maxTessellationFactor = 64;
        // Metal's tessellator draws triangles; an evaluation stage writing the layer (its function's
        // render_target_array_index) needs the class named (Metal refuses the pipeline otherwise).
        descriptor.inputPrimitiveTopology = MTLPrimitiveTopologyClassTriangle;
    }
    // Samples as the pass's attachments have; alpha to one after alpha to coverage.
    if (desc->samples != 1 && desc->samples != 2 && desc->samples != 4)
        return nullptr;
    descriptor.rasterSampleCount = desc->samples;
    descriptor.alphaToCoverageEnabled = desc->alpha_to_coverage != 0;
    descriptor.alphaToOneEnabled = desc->alpha_to_one != 0;
    // neutral.dynamic_cull, front face, topology; rasterizer discard, depth bias and primitive restart enables;
    // polygon mode and depth clamp enable (bits 25 and 26); tessellation domain origin (bit 28).
    result->dynamicRaster = ((desc->dynamic_states >> 5) & 7) | ((desc->dynamic_states >> 11) & 0x38) |
                            ((desc->dynamic_states >> 19) & 0xc0) | ((desc->dynamic_states >> 20) & 0x300);
    result->triangles = triangles;
    // A mesh function's threadgroup (rumi's), which its pipeline is built for: a geometry
    // pipeline's invocations, or a mesh stage's workgroup.
    if (meshlet) {
        const uint32_t size = desc->mesh[0];
        result->meshThreads = MTLSizeMake(size & 0xff, (size >> 8) & 0xff, (size >> 16) & 0xff);
        result->meshGroup = uint32_t(result->meshThreads.width * result->meshThreads.height * result->meshThreads.depth);
        if (!result->meshGroup || result->meshGroup > 1024)
            return nullptr;
        // A task stage (desc->mesh[1], its workgroup): its object function, and the payload's
        // bytes (bits 8 and up of desc->mesh[2]; Metal's payloads hold 16 KiB, Vulkan's minimum).
        if (const uint32_t tasks = desc->mesh[1]) {
            result->objectThreads = MTLSizeMake(tasks & 0xff, (tasks >> 8) & 0xff, (tasks >> 16) & 0xff);
            result->objectGroup = uint32_t(result->objectThreads.width * result->objectThreads.height * result->objectThreads.depth);
            result->payloadBytes = desc->mesh[2] >> 8;
            if (!object || !result->objectGroup ||
                result->objectGroup > 1024 || result->payloadBytes > 16384)
                return nullptr;
        }
    } else if (mesh)
        result->meshGroup = desc->geometry[0];
    result->unrun = unrun;
    // Tezhip's tessellator's kernels, for a geometry stage after tessellation.
    const uint32_t domain = tess ? (desc->tessellation[2] >> 8) & 0xff : 0;
    const bool shaped = domain == 22 || domain == 24 || domain == 25;
    if (tess && mesh && (!shaped || !tezhip_tessellator_pipelines(d->gpu, result->tessellator)))
        return nullptr;
    if (mesh) {
        result->mesh = true;
        result->meshlet = meshlet;
        if (!meshlet) {
            result->meshGroup = desc->geometry[0];
            result->meshInvocations = desc->geometry[1];
        }
        result->vkTopology = desc->topology;
    }
    // Any pipeline's (geometry pipelines' strips; 8-bit indices widened, tezhip_mtl_widen_indices).
    result->meshRestart = desc->primitive_restart;
    // Plain vertex pipelines' draws, of lines or triangles (geometry, tessellation and mesh pipelines order their primitives
    // in their own functions).
    result->provokingLast = desc->provoking != 0 && !mesh && !tess && desc->topology != 0;
    try {
        result->pending = std::make_shared<TzPendingPipeline>();
        result->pending->build = [gpu = d->gpu, result = result.get(), descriptor, vertices, ownVertex, ownFragment, discard, mesh, tess, domain, shaped,
                                  desc = *desc, vertex = *static_cast<TzFunction *>(vertex),
                                  fragment = fragment ? *static_cast<TzFunction *>(fragment) : TzFunction(),
                                  object = result->objectGroup ? *static_cast<TzFunction *>(object) : TzFunction()] {
            return finish_pipeline(gpu, result, descriptor, vertices, ownVertex, ownFragment, discard, mesh, tess, domain, shaped, desc, vertex, fragment, object);
        };
    } catch (...) {
        return nullptr;
    }
    return result.release();
}

// Vertex binding b reads Metal buffer 1 + b, after the push constants at buffer 0.
// Inputs must be floating point.
// `later`: the pipeline is made in the background, as soon as its functions have compiled, and the first replay to bind it
// waits for it. What Metal refuses of it is then logged rather than reported, and its draws do nothing.
extern "C" TzPipeline *tezhip_mtl_host_described_pipeline(Device *d, void *vertex, void *fragment,
                                                       const tz::PipelineDesc *desc, intptr_t desc_bytes, void *object, uint32_t later) {
    // A geometry pipeline takes adjacency topologies (6-9) and fans (5), and its strips with
    // adjacency restart too (its mesh function reads them, rumi_strip_window).
    const bool mesh = desc_bytes == sizeof(tz::PipelineDesc) && desc->geometry[0] != 0;
    const bool tess = desc_bytes == sizeof(tz::PipelineDesc) && desc->tessellation[0] != 0;
    // A tessellation pipeline draws patch lists alone.
    if (desc_bytes == sizeof(tz::PipelineDesc) && (tess != (desc->topology == 10)))
        return nullptr;
    if (desc_bytes != sizeof(tz::PipelineDesc) || desc->topology > (tess ? 10u : mesh ? 9u : 4u) ||
        (desc->primitive_restart && desc->topology != 2 && desc->topology != 4 && !(mesh && (desc->topology == 7 || desc->topology == 9 || desc->topology == 5))))
        return nullptr;
    @autoreleasepool {
        auto vertices = [MTLVertexDescriptor vertexDescriptor];
        for (uint32_t location = 0; location < tz::vertex_bindings; ++location) {
            const auto &input = desc->inputs[location];
            if (!input.components)
                continue;
            const MTLVertexFormat format = vertex_format(input.format);
            // A2R10G10B10 (58 to 63) and A2B10G10R10's USCALED, SSCALED, UINT and SINT (66 to 69), which Metal has no
            // vertex format for, only a function pulling its attributes reads (Rumi's fetch; the Vulkan driver's
            // pulls_formats): they stay out of the descriptor, and a function taking one as stage_in fails to link.
            const bool pulled_only = (input.format >= 58 && input.format <= 63) || (input.format >= 66 && input.format <= 69);
            if (format == MTLVertexFormatInvalid && pulled_only && input.binding < tz::vertex_bindings)
                continue;
            if (format == MTLVertexFormatInvalid || input.kind > 2 || input.components > 4 || input.binding >= tz::vertex_bindings)
                return nullptr;
            const auto &binding = desc->bindings[input.binding];
            const bool constant = binding.per_instance == 2;
            // Strides vertex binds give (extended dynamic state) may be any, 0 included.
            const bool strided = desc->dynamic_states & 8192;   // neutral.dynamic_vertex_stride
            if (!binding.stride && !constant && !strided)
                return nullptr;
            const uint32_t index = 1 + input.binding;
            if (strided) {
                vertices.layouts[index].stride = MTLBufferLayoutStrideDynamic;
                set_step(vertices.layouts[index], binding.per_instance);
            } else if (constant) {
                // Every vertex and instance reads the first element; the stride only has to
                // cover the binding's attributes (16 bytes is the largest format).
                const uint32_t covers = (input.offset + 16 + 3) / 4 * 4;
                vertices.layouts[index].stride = std::max<NSUInteger>(vertices.layouts[index].stride, covers);
                vertices.layouts[index].stepFunction = MTLVertexStepFunctionConstant;
                vertices.layouts[index].stepRate = 0;
            } else {
                vertices.layouts[index].stride = binding.stride;
                set_step(vertices.layouts[index], binding.per_instance);
            }
            vertices.attributes[location].bufferIndex = index;
            vertices.attributes[location].format = format;
            vertices.attributes[location].offset = input.offset;
        }
        if (desc->polygon_mode > 1 || desc->vertex_push > tz::push_block_bytes || desc->fragment_push > tz::push_block_bytes || desc->vertex_push % 4 ||
            desc->fragment_push % 4)
            return nullptr;
        auto pipeline = build_pipeline(d, vertex, fragment, vertices, desc->cull, desc->counter_clockwise, desc, object);
        if (pipeline) {
            pipeline->vertexBase = 1;
            pipeline->dynamicStrides = desc->dynamic_states & 8192;
            for (uint32_t b = 0; b < tz::vertex_bindings && b < 16; ++b) pipeline->strides[b] = desc->bindings[b].stride;
            pipeline->dynamicBindings = uint64_t(desc->dynamic_bindings[0]) | uint64_t(desc->dynamic_bindings[1]) << 32;
            pipeline->dynamicStarts = desc->dynamic_starts;
            pipeline->vertexPush = desc->vertex_push;
            pipeline->fragmentPush = desc->fragment_push;
            pipeline->fill = desc->polygon_mode ? MTLTriangleFillModeLines : MTLTriangleFillModeFill;
            pipeline->clip = desc->depth_clamp ? MTLDepthClipModeClamp : MTLDepthClipModeClip;
            // Vulkan orders the factors constant, clamp, slope; Metal constant, slope, clamp. A
            // pipeline whose bias enable packets set keeps its factors whether or not it is on.
            pipeline->biasFactors[0] = desc->depth_bias_factors[0];
            pipeline->biasFactors[1] = desc->depth_bias_factors[2];
            pipeline->biasFactors[2] = desc->depth_bias_factors[1];
            pipeline->biasStatic = desc->depth_bias;
            const bool bias_enable = desc->dynamic_states & 32768;   // neutral.dynamic_depth_bias_enable
            if (desc->depth_bias)
                memcpy(pipeline->depthBias, pipeline->biasFactors, sizeof pipeline->depthBias);
            pipeline->dynamicDepthBias = (desc->depth_bias || bias_enable) && (desc->dynamic_states & 1);
            pipeline->dynamicBlendConstants = desc->dynamic_states & 2;
            pipeline->dynamicStencilReference = desc->dynamic_states & 4;
            // neutral.dynamic_polygon_mode and dynamic_depth_clamp: modes commands set.
            const bool modes = desc->dynamic_states & (3u << 25);
            pipeline->depthBounds = desc->dynamic_states & (1u << 30);
            pipeline->rasterDefault = !desc->polygon_mode && !desc->depth_clamp && !desc->depth_bias && !bias_enable && !modes &&
                                      !pipeline->depthBounds;
            if (later) {
                try {
                    settle_later(pipeline->pending, *static_cast<TzFunction *>(vertex), fragment, object);
                } catch (...) {
                    // The first replay to bind it makes it.
                }
            } else {
                if (!pipeline->settled()) {
                    delete pipeline;
                    return nullptr;
                }
                pipeline->pending = nullptr;
            }
        }
        return pipeline;
    }
}
extern "C" void tezhip_mtl_host_pipeline_drop(TzPipeline *pipeline) {
    if (pipeline && pipeline->pending)
        pipeline->pending->cancel();
    delete pipeline;
}

// A compute pipeline from a translated kernel, once it finishes compiling. `local` is
// the kernel's workgroup size, which must fit the pipeline's threadgroup limit.
// `dynamic` names the layout's dynamic uniform buffers when the kernel moves some by their
// offsets (read as sixteen words at buffer 17), else 0, and `dynamic_starts` where each one's
// offsets start when one is an array.
// A kernel whose registers leave fewer threads a threadgroup than its workgroup's (a ray
// query's at 1,024: ray_query.misc.ray_per_inv_1024_all) compiles again for that many,
// which Metal fits by spilling (rounded to the 32-thread SIMD group). Nil when even that leaves too few.
static id<MTLComputePipelineState> compute_state_for(id<MTLDevice> gpu, id<MTLFunction> function, id<MTLComputePipelineState> state,
                                                     uint64_t threads) {
    if (state && threads > state.maxTotalThreadsPerThreadgroup && threads <= 1024) {
        MTLComputePipelineDescriptor *desc = [MTLComputePipelineDescriptor new];
        desc.computeFunction = function;
        desc.maxTotalThreadsPerThreadgroup = (threads + 31) / 32 * 32;
        state = [gpu newComputePipelineStateWithDescriptor:desc options:MTLPipelineOptionNone reflection:nil error:nil];
    }
    return state && threads <= state.maxTotalThreadsPerThreadgroup ? state : nil;
}
// `later`: the pipeline is made in the background, as soon as its kernel has compiled, and its first dispatch waits for it.
// What Metal refuses of it is then logged rather than reported.
extern "C" TzComputePipeline *tezhip_mtl_host_compute_pipeline(Device *d, void *kernel, const uint32_t *local,
                                                             uint32_t sets, uint32_t push, uint64_t dynamic,
                                                             uint32_t dynamic_starts, uint32_t later) {
    @autoreleasepool {
        const uint64_t threads = uint64_t(local[0]) * local[1] * local[2];
        if (push > tz::push_block_bytes || push % 4 || sets > 15 || !local[0] || !local[1] || !local[2])
            return nullptr;
        auto result = std::unique_ptr<TzComputePipeline>(new (std::nothrow) TzComputePipeline);
        if (!result)
            return nullptr;
        TzFunction &source = *static_cast<TzFunction *>(kernel);
        if (later) {
            std::shared_ptr<TzPendingCompute> pending;
            id<MTLDevice> gpu = d->gpu;
            try {
                pending = std::make_shared<TzPendingCompute>();
                source->then([gpu, pending, threads](id<MTLFunction> function) {
                    if (!function || function.functionType != MTLFunctionTypeKernel) {
                        pending->finish(nil);
                        return;
                    }
                    [gpu newComputePipelineStateWithFunction:function completionHandler:^(id<MTLComputePipelineState> made, NSError *error) {
                        id<MTLComputePipelineState> state = compute_state_for(gpu, function, made, threads);
                        if (!state)
                            NSLog(@"Tezhip Metal compute pipeline: %@", error);
                        pending->finish(state);
                    }];
                });
            } catch (...) {
                return nullptr;
            }
            result->pending = std::move(pending);
        } else {
            id<MTLFunction> function = source->wait();
            if (!function || function.functionType != MTLFunctionTypeKernel)
                return nullptr;
            NSError *error = nil;
            result->state = compute_state_for(d->gpu, function, [d->gpu newComputePipelineStateWithFunction:function error:&error], threads);
            if (!result->state)
                return nullptr;
        }
        result->local = MTLSizeMake(local[0], local[1], local[2]);
        result->sets = sets;
        result->push = push;
        result->dynamic = dynamic;
        result->dynamicStarts = dynamic_starts;
        return result.release();
    }
}
extern "C" void tezhip_mtl_host_compute_pipeline_drop(TzComputePipeline *pipeline) { delete pipeline; }
// A pipeline's transform feedback capture kernel (Rumi's spirv_capture), attached as it is made, before any draw
// reads it: `capture` the kernel's function, `shape` its local size (strides of buffers 0 and 1, of 2 and 3, and the
// buffers it writes), `push` its push bytes. 0 when it cannot be made.
extern "C" uint32_t tezhip_mtl_attach_capture(Device *d, TzPipeline *p, void *capture, const uint32_t *shape, uint32_t push) {
    @autoreleasepool {
        id<MTLFunction> function = (*static_cast<TzFunction *>(capture))->wait();
        if (!p || !p->settled() || !function || function.functionType != MTLFunctionTypeKernel || push > tz::push_block_bytes || push % 4)
            return 0;
        NSError *error = nil;
        MTLComputePipelineReflection *reflection = nil;
        id<MTLComputePipelineState> kernel = [d->gpu newComputePipelineStateWithFunction:function options:MTLPipelineOptionBindingInfo
                                                                         reflection:&reflection error:&error];
        if (!kernel) {
            NSLog(@"Tezhip Metal capture kernel: %@", error);
            return 0;
        }
        p->captureSets = 0;
        for (id<MTLBinding> b in reflection.bindings)
            if (b.type == MTLBindingTypeBuffer) {
                if (b.index >= 26 && b.index < 30) p->captureSets |= 1u << (b.index - 26);
                if (b.index == 17) p->captureDynamic = true;
                if (b.index == 18) p->capturePulls = true;
                if (b.index == 22) p->captureLayout = true;
                if (b.index == 0) p->capturePush = push;
            }
        p->captureStrides[0] = shape[0] & 0xffff;
        p->captureStrides[1] = shape[0] >> 16;
        p->captureStrides[2] = shape[1] & 0xffff;
        p->captureStrides[3] = shape[1] >> 16;
        p->captureBuffers = shape[2] & 15;
        p->captureGeometry = (shape[2] & 0x100) != 0;
        p->captureTess = (shape[2] & 0x800) != 0;
        p->captureCorners = (shape[2] >> 9) & 3;
        // A tessellation evaluation stage's capture has one stream; a geometry stage's (after tessellation too) its own.
        p->captureStreams = p->captureTess && !p->captureGeometry ? 1 : ((shape[2] >> 12) & 3) + 1;
        p->captureGlOrder = (shape[2] >> 14) & 1;
        p->captureBufferStreams = p->captureTess && !p->captureGeometry ? 0 : (shape[2] >> 16) & 0xff;
        if (p->captureGeometry && (!p->mesh || !p->captureCorners))
            return 0;
        // A tessellation pipeline's: Tezhip's tessellator's kernels, which Metal's tessellator's pipelines lack.
        if (p->captureTess && (!p->tess || !p->tessShaped || !p->captureCorners ||
                               (!p->tessellator[0] && !tezhip_tessellator_pipelines(d->gpu, p->tessellator))))
            return 0;
        p->captureKernel = kernel;
        return 1;
    }
}

// A tessellation pipeline Metal's tessellator draws, made on a device counting primitives (primitives-generated
// queries): Tezhip's tessellator's kernels, which its draws' preparation runs to count their primitives
// (tezhip_mtl_tess_prepare), attached as it is made rather than compiled as a draw is prepared. 0 when they cannot be.
extern "C" uint32_t tezhip_mtl_attach_tessellator(Device *d, TzPipeline *p) {
    if (!p || !p->settled() || !p->tess || !p->tessShaped)
        return 0;
    return p->tessellator[0] || tezhip_tessellator_pipelines(d->gpu, p->tessellator) ? 1 : 0;
}

extern "C" TzSet *tezhip_mtl_host_uniform(Device *d, const TzBuffer *buffer, uint64_t offset, uint32_t size) {
    @autoreleasepool {
        auto result = std::unique_ptr<TzSet>(new (std::nothrow) TzSet);
        if (!result)
            return nullptr;
        result->kind = TzBinding::Uniform;
        return tezhip_update_uniform(d->gpu, *result, *buffer, offset, size) ? result.release() : nullptr;
    }
}
static const MTLSamplerAddressMode address_modes[] = {MTLSamplerAddressModeRepeat, MTLSamplerAddressModeMirrorRepeat,
                                                      MTLSamplerAddressModeClampToEdge, MTLSamplerAddressModeClampToBorderColor,
                                                      MTLSamplerAddressModeMirrorClampToEdge};
extern "C" void tezhip_mtl_host_set_drop(TzSet *set) { delete set; }

// A sampler a frontend writes into descriptor sets. The target layer checked the
// description's ranges.
extern "C" Sampler *tezhip_mtl_host_sampler_state(Device *d, const tz::SamplerDesc *s) {
    @autoreleasepool {
        auto desc = [MTLSamplerDescriptor new];
        desc.minFilter = s->min_filter ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
        desc.magFilter = s->mag_filter ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
        desc.mipFilter = s->mip_filter ? MTLSamplerMipFilterLinear : MTLSamplerMipFilterNearest;
        desc.sAddressMode = address_modes[s->address[0]];
        desc.tAddressMode = address_modes[s->address[1]];
        desc.rAddressMode = address_modes[s->address[2]];
        desc.lodMinClamp = s->min_lod;
        desc.lodMaxClamp = s->max_lod;
        // Metal's three border colors serve float and integer textures alike.
        static const MTLSamplerBorderColor borders[] = {MTLSamplerBorderColorTransparentBlack, MTLSamplerBorderColorOpaqueBlack,
                                                        MTLSamplerBorderColorOpaqueWhite};
        desc.borderColor = borders[s->border / 2];
        desc.maxAnisotropy = s->anisotropy;
        if (s->compare)
            desc.compareFunction = MTLCompareFunction(s->compare - 1);
        // Minimum and maximum filtering (macOS 26).
        if (s->reduction) {
            if (@available(macOS 26.0, *))
                desc.reductionMode = s->reduction == 1 ? MTLSamplerReductionModeMinimum : MTLSamplerReductionModeMaximum;
            else
                return nullptr;
        }
        // Texel coordinates sample level 0 alone (Vulkan's rule), which Metal takes unmipmapped.
        desc.normalizedCoordinates = !s->unnormalized;
        if (s->unnormalized)
            desc.mipFilter = MTLSamplerMipFilterNotMipmapped;
        desc.supportArgumentBuffers = YES;
        auto state = [d->gpu newSamplerStateWithDescriptor:desc];
        // Point mip filtering takes the nearer level, Direct3D the higher of two as near. Apple's GPUs take LODs in steps of
        // 1/64 and the higher level from 0.0146 to 0.0154 past the half (measured, M2 Pro): a step more moves that to within
        // 0.001 of the half. Not where it would choose between unlike minifying and
        // magnifying filters, at level 0.
        const float tie = !s->mip_filter && s->min_filter == s->mag_filter && s->anisotropy <= 1 ? 1.0f / 64 : 0;
        return state ? new (std::nothrow) Sampler{state, s->lod_bias, tie} : nullptr;
    }
}
extern "C" void tezhip_mtl_host_sampler_state_drop(Sampler *sampler) { delete sampler; }
// What a sampler heap entry holds for a sampler (made for argument buffers).
extern "C" uint64_t tezhip_mtl_host_sampler_id(const Sampler *sampler) { return sampler->state.gpuResourceID._impl; }
extern "C" float tezhip_mtl_host_sampler_bias(const Sampler *sampler) { return sampler->bias + sampler->tie; }

// Adds (`add`) or removes an allocation in a D3D12 device's residency set: a buffer's storage
// (`kind` 0, TzBuffer), an image's texture (1, Image) or a memory's buffer or heap (2, Memory).
// Removals pair with additions; a buffer placed in memory shares the memory's.
extern "C" void tezhip_mtl_host_resident(Device *d, uint32_t kind, void *object, uint32_t add) {
    if (!d->residency || !object)
        return;
    id allocation = nil;
    if (kind == 0) {
        allocation = static_cast<TzBuffer *>(object)->storage;
    } else if (kind == 1) {
        allocation = static_cast<Image *>(object)->image.texture;
    } else if (kind == 2) {
        // A heap holding a buffer over all of it (memory of tiles) is resident as the heap.
        auto memory = static_cast<Memory *>(object);
        allocation = memory->heap ? (id)memory->heap : (id)memory->buffer;
    }
    tezhip_residency_change(d->residency, allocation, add != 0);
    // Acceleration structures' builds find their inputs' buffers by address.
    if (kind == 0 && d->addressed->residency)
        d->addressed->reach(allocation, add != 0);
}

// An occlusion query pool of `count` queries (TzQueries), zeroed.
extern "C" TzQueries *tezhip_mtl_host_query_pool(Device *d, uint32_t count) {
    @autoreleasepool {
        if (count == 0)
            return nullptr;
        auto pool = std::unique_ptr<TzQueries>(new (std::nothrow) TzQueries);
        if (!pool)
            return nullptr;
        pool->buffer = [d->gpu newBufferWithLength:16ull * count options:MTLResourceStorageModeShared];
        if (!pool->buffer)
            return nullptr;
        memset(pool->buffer.contents, 0, 16ull * count);
        pool->count = count;
        pool->visibility = &d->visibility;
        return pool.release();
    }
}
extern "C" void tezhip_mtl_host_query_pool_drop(TzQueries *pool) { delete pool; }
// A timestamp pool of `count` samples (TzTimestamps), where the GPU samples its timestamp counter at
// stage boundaries; null where it cannot.
extern "C" TzTimestamps *tezhip_mtl_host_timestamp_pool(Device *d, uint32_t count) {
    @autoreleasepool {
        if (count == 0 || ![d->gpu supportsCounterSampling:MTLCounterSamplingPointAtStageBoundary])
            return nullptr;
        id<MTLCounterSet> timestamps = nil;
        for (id<MTLCounterSet> set in d->gpu.counterSets)
            if ([set.name isEqualToString:MTLCommonCounterSetTimestamp])
                timestamps = set;
        if (!timestamps)
            return nullptr;
        auto pool = std::unique_ptr<TzTimestamps>(new (std::nothrow) TzTimestamps);
        if (!pool)
            return nullptr;
        MTLCounterSampleBufferDescriptor *desc = [MTLCounterSampleBufferDescriptor new];
        desc.counterSet = timestamps;
        desc.storageMode = MTLStorageModeShared;
        NSMutableArray<id<MTLCounterSampleBuffer>> *samples = [NSMutableArray new];
        for (uint32_t made = 0; made < count; made += std::min(count - made, tezhip_samples_each)) {
            desc.sampleCount = std::min(count - made, tezhip_samples_each);
            NSError *error = nil;
            id<MTLCounterSampleBuffer> buffer = [d->gpu newCounterSampleBufferWithDescriptor:desc error:&error];
            if (!buffer)
                return nullptr;
            [samples addObject:buffer];
        }
        pool->samples = samples;
        pool->scratch = [d->gpu newBufferWithLength:4 options:MTLResourceStorageModePrivate];
        pool->results = [d->gpu newBufferWithLength:16ull * count options:MTLResourceStorageModeShared];
        if (!pool->scratch || !pool->results)
            return nullptr;
        memset(pool->results.contents, 0, 16ull * count);
        pool->count = count;
        return pool.release();
    }
}
// D3D12's timestamp pool (landing.mm): each write takes a sample of its own, and copies are written once they land. The
// device lock is held, as at every submission.
extern "C" TzTimestamps *tezhip_mtl_host_landing_pool(Device *d, uint32_t count) {
    @autoreleasepool {
        if (count == 0 || ![d->gpu supportsCounterSampling:MTLCounterSamplingPointAtStageBoundary])
            return nullptr;
        id<MTLCounterSet> timestamps = nil;
        for (id<MTLCounterSet> set in d->gpu.counterSets)
            if ([set.name isEqualToString:MTLCommonCounterSetTimestamp])
                timestamps = set;
        if (!timestamps)
            return nullptr;
        std::shared_ptr<TzLandings> landings = std::atomic_load(&d->landings);
        if (!landings) {
            std::shared_ptr<TzLandings> made = tezhip_landings_create(d->gpu);
            if (made && std::atomic_compare_exchange_strong(&d->landings, &landings, made))
                landings = made;
            if (!landings)
                return nullptr;
        }
        auto pool = std::unique_ptr<TzTimestamps>(new (std::nothrow) TzTimestamps);
        if (!pool || !(pool->turns = tezhip_turns_create(landings, d->gpu, timestamps, count)))
            return nullptr;
        pool->scratch = [d->gpu newBufferWithLength:4 options:MTLResourceStorageModePrivate];
        pool->results = [d->gpu newBufferWithLength:16ull * count options:MTLResourceStorageModeShared];
        if (!pool->scratch || !pool->results)
            return nullptr;
        pool->count = count;
        return pool.release();
    }
}
extern "C" void tezhip_mtl_host_timestamp_pool_drop(TzTimestamps *pool) { delete pool; }
// A timestamp pool's `count` samples from `first`, resolved on the CPU into `out` (0 for a sample
// not yet taken), and their availability (`available`): 1 where both the sample and its word (the
// pool's results, after its timestamps) are there. A sample lands after its encoder's work, and
// at times after its command buffer completes (the CTS's multiview timestamps read 0 under load,
// 2026-12-12): with `wait`, a sample whose word is set but whose value is missing is resolved
// again, every 50 µs for up to 10 ms. 0 on failure.
extern "C" uint32_t tezhip_mtl_host_timestamp_results(const TzTimestamps *pool, uint32_t first, uint32_t count, uint64_t *out,
                                                     uint32_t *available, uint32_t wait) {
    if (!pool || first > pool->count || count > pool->count - first || count == 0)
        return 0;
    const uint64_t *words = static_cast<const uint64_t *>(pool->results.contents) + pool->count + first;
    for (uint32_t attempt = 0;; ++attempt) {
        bool landing = false;
        @autoreleasepool {
            bool failed = false;
            tezhip_each_samples(pool->samples, first, count, [&](id<MTLCounterSampleBuffer> buffer, NSRange range, uint32_t done) {
                NSData *data = [buffer resolveCounterRange:range];
                if (!data || data.length < sizeof(MTLCounterResultTimestamp) * range.length) {
                    failed = true;
                    return;
                }
                const MTLCounterResultTimestamp *values = static_cast<const MTLCounterResultTimestamp *>(data.bytes);
                for (uint32_t k = 0; k < range.length; ++k) {
                    const uint64_t value = values[k].timestamp;
                    const bool taken = value != 0 && value != MTLCounterErrorValue;
                    out[done + k] = taken ? value : 0;
                    available[done + k] = taken && words[done + k] != 0 ? 1 : 0;
                    landing |= !taken && words[done + k] != 0;
                }
            });
            if (failed)
                return 0;
        }
        if (!wait || !landing || attempt == 200)
            return 1;
        usleep(50);
    }
}
// Clears `count` timestamps' availability from `first` (vkResetQueryPool; no work in flight uses them).
extern "C" void tezhip_mtl_host_reset_timestamps(TzTimestamps *pool, uint32_t first, uint32_t count) {
    if (!pool || first > pool->count || count > pool->count - first)
        return;
    uint64_t *words = static_cast<uint64_t *>(pool->results.contents);
    memset(words + first, 0, 8ull * count);
    memset(words + pool->count + first, 0, 8ull * count);
}
// The GPU timestamp counter's rate: its count over 5 ms of the CPU's (sampleTimestamps', in
// nanoseconds), as the nearest round rate (Apple GPUs count nanoseconds).
extern "C" uint64_t tezhip_mtl_host_timestamp_frequency(Device *d) {
    const uint64_t known = d->timestamp_frequency.load(std::memory_order_relaxed);
    if (known)
        return known;
    MTLTimestamp cpu0 = 0, gpu0 = 0, cpu1 = 0, gpu1 = 0;
    [d->gpu sampleTimestamps:&cpu0 gpuTimestamp:&gpu0];
    usleep(5000);
    [d->gpu sampleTimestamps:&cpu1 gpuTimestamp:&gpu1];
    // sampleTimestamps gives the CPU's time in nanoseconds.
    const double seconds = double(cpu1 - cpu0) / 1e9;
    if (seconds <= 0 || gpu1 <= gpu0)
        return 0;
    const double hz = double(gpu1 - gpu0) / seconds;
    const uint64_t rate = std::fabs(hz - 1e9) < 2e7 ? 1000000000ull : uint64_t(std::llround(hz / 1e6)) * 1000000ull;
    d->timestamp_frequency.store(rate, std::memory_order_relaxed);
    return rate;
}
// The GPU's timestamp counter and the CPU's clock (in nanoseconds) sampled together.
extern "C" void tezhip_mtl_host_timestamps(Device *d, uint64_t *gpu, uint64_t *cpu) {
    MTLTimestamp cpu_time = 0, gpu_time = 0;
    [d->gpu sampleTimestamps:&cpu_time gpuTimestamp:&gpu_time];
    *gpu = gpu_time;
    *cpu = cpu_time;
}
// The pool's results then availability words, which the host reads once work completes.
extern "C" const uint64_t *tezhip_mtl_host_query_words(const TzQueries *pool) {
    return static_cast<const uint64_t *>(pool->buffer.contents);
}
extern "C" uint32_t tezhip_mtl_host_query_count(const TzQueries *pool) { return pool->count; }
// Events (TzEvent), set, reset and read by the host.
extern "C" TzEvent *tezhip_mtl_host_event(Device *d) {
    @autoreleasepool {
        auto event = std::unique_ptr<TzEvent>(new (std::nothrow) TzEvent);
        if (!event)
            return nullptr;
        event->shared = [d->gpu newSharedEvent];
        return event->shared ? event.release() : nullptr;
    }
}
extern "C" void tezhip_mtl_host_event_drop(TzEvent *event) { delete event; }
extern "C" void tezhip_mtl_host_change_event(TzEvent *event, uint32_t set) { event->shared.signaledValue = event->change(set != 0); }
extern "C" uint32_t tezhip_mtl_host_event_set(const TzEvent *event) { return uint32_t(event->shared.signaledValue & 1); }
// vkResetQueryPool from the host: the queries' results and availability zeroed.
extern "C" void tezhip_mtl_host_reset_queries(TzQueries *pool, uint32_t first, uint32_t count) {
    if (first > pool->count || count > pool->count - first)
        return;
    uint64_t *words = static_cast<uint64_t *>(pool->buffer.contents);
    memset(words + first, 0, 8ull * count);
    memset(words + pool->count + first, 0, 8ull * count);
}

// A Vulkan descriptor pool's `count` sets, each with its own argument slot. A set
// writes its slot directly, so writes to different sets need no lock.
extern "C" SetPool *tezhip_mtl_host_set_pool(Device *d, uint32_t count) {
    @autoreleasepool {
        auto pool = std::unique_ptr<SetPool>(new (std::nothrow) SetPool);
        if (!pool || count == 0)
            return nullptr;
        pool->sets.reset(new (std::nothrow) TzSet[count]);
        pool->tables.reset(new (std::nothrow) TzTable[count]);
        pool->arguments = [d->gpu newBufferWithLength:TzArgumentPages::slot_bytes * count
                                              options:MTLResourceStorageModeShared];
        if (!pool->sets || !pool->tables || !pool->arguments)
            return nullptr;
        memset(pool->arguments.contents, 0, pool->arguments.length);
        for (uint32_t i = 0; i < count; ++i) {
            TzSet &set = pool->sets[i];
            set.table = &pool->tables[i];
            set.argument_offset = set.pool_offset = uint64_t(i) * TzArgumentPages::slot_bytes;
        }
        return pool.release();
    }
}
extern "C" void tezhip_mtl_host_set_pool_drop(SetPool *pool) { delete pool; }
extern "C" TzSet *tezhip_mtl_host_pool_set(SetPool *pool, uint32_t index) { return &pool->sets[index]; }

// Empties a set for a new allocation: a direct set binds one uniform buffer range,
// any other set its argument slot. Nothing in the slot is read until written. `counts`
// gives each binding's descriptors (tezhip_table_bindings of them); a set with arrays binds
// an argument buffer of its own, the slot then the arrays' handles.
// `counts` holds the layout's descriptor counts by binding index below `top`
// (neutral.SetLayoutDesc.counts). A set with arrays, or with bindings from 16, takes a buffer
// of its own (TzElements).
// Prepares a pool set for a layout: `counts` of its bindings below `top` (an array's length,
// else 0 or 1), and its `inline_count` inline uniform blocks' bindings (ascending) and sizes.
// Binding `variable_binding`, when an array, holds `variable_count` elements in this set (a
// variable descriptor count) rather than its layout's count. A
// set with arrays, bindings from tezhip_table_bindings or inline uniform blocks gets its own
// buffer: the table, the arrays' handles, then each inline block's bytes (16-byte aligned).
extern "C" uint32_t tezhip_mtl_host_set_reset(SetPool *pool, TzSet *set, uint32_t direct, const uint32_t *counts, uint32_t top,
                                             uint32_t inline_count, const uint8_t *inline_at, const uint16_t *inline_bytes,
                                             uint32_t variable_binding, uint32_t variable_count) {
    *set->table = TzTable{};
    set->buffer = nil;
    set->offset = set->length = 0;
    set->kind = direct ? TzBinding::Uniform : TzBinding::Table;
    set->arguments = direct ? nil : pool->arguments;
    set->argument_offset = set->pool_offset;
    set->elements.reset();
    __atomic_store_n(&set->resident, 0, __ATOMIC_RELAXED);
    if (top > tezhip_layout_bindings || inline_count > tezhip_set_inline_limit)
        return 0;
    auto block = [&](uint32_t b) {
        for (uint32_t k = 0; k < inline_count; ++k)
            if (inline_at[k] == b) return true;
        return false;
    };
    // An array binding's elements in this set, and the handles its storage holds (at least one,
    // which an empty variable-count array's clamped index reads).
    auto elements_of = [&](uint32_t b) { return b == variable_binding ? variable_count : counts[b]; };
    auto stored = [&](uint32_t b) { return std::max(elements_of(b), 1u); };
    uint32_t total = 0, wide = 0, arrays = 0;
    uint64_t blocks = 0;
    for (uint32_t b = 0; b < top; ++b) {
        if (counts[b] > 1) { total += stored(b); ++arrays; }
        else if (counts[b] == 1 && b >= tezhip_table_bindings && !block(b)) ++wide;
    }
    // Each inline block's bytes: the layout's, or this set's for a variable-count block.
    uint32_t inline_sizes[tezhip_set_inline_limit] = {};
    for (uint32_t k = 0; k < inline_count; ++k) {
        inline_sizes[k] = inline_at[k] == variable_binding ? variable_count : inline_bytes[k];
        if (inline_at[k] >= top || inline_sizes[k] % 4)
            return 0;
        blocks += (inline_sizes[k] + 15ull) & ~15ull;
    }
    if (direct || (total == 0 && wide == 0 && inline_count == 0))
        return 1;
    @autoreleasepool {
        auto elements = std::unique_ptr<TzElements>(new (std::nothrow) TzElements);
        if (!elements)
            return 0;
        const uint64_t head = 16ull * std::max(top, tezhip_table_bindings);
        const uint64_t bytes = head + 16ull * total + 2ull * tezhip_array_header * arrays + blocks;
        elements->storage = [pool->arguments.device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        if (!elements->storage)
            return 0;
        memset(elements->storage.contents, 0, bytes);
        elements->resources.assign(total + wide, nil);
        elements->samplers.assign(total + wide, nil);
        elements->writable.assign(total + wide, 0);
        elements->dynamic.assign(total + wide, 0);
        elements->limits.assign(total + wide, 0);
        uint64_t *words = static_cast<uint64_t *>(elements->storage.contents);
        uint32_t offset = uint32_t(head), first = 0;
        for (uint32_t b = 0; b < top; ++b) {
            if (counts[b] == 1 && b >= tezhip_table_bindings && !block(b)) {
                elements->count[b] = 1;
                elements->first[b] = first++;
                continue;
            }
            if (counts[b] < 2)
                continue;
            // Part 0 points to the textures, part 1 to the samplers (Rumi's RumiArray
            // structs), each after a header holding the array's last index, by which Rumi
            // clamps the element a shader reads.
            uint8_t *storage = static_cast<uint8_t *>(elements->storage.contents);
            const uint32_t held = stored(b);
            *reinterpret_cast<uint32_t *>(storage + offset) = held - 1;
            offset += tezhip_array_header;
            elements->offset[b] = offset;
            elements->count[b] = elements_of(b);
            elements->array[b] = 1;
            elements->first[b] = first;
            words[2 * b] = elements->storage.gpuAddress + offset;
            offset += 8 * held;
            *reinterpret_cast<uint32_t *>(storage + offset) = held - 1;
            offset += tezhip_array_header;
            words[2 * b + 1] = elements->storage.gpuAddress + offset;
            offset += 8 * held;
            first += held;
        }
        for (uint32_t k = 0; k < inline_count; ++k) {
            const uint32_t b = inline_at[k];
            elements->inline_binding[k] = b;
            elements->inline_offset[k] = offset;
            elements->inline_size[k] = inline_sizes[k];
            words[2 * b] = elements->storage.gpuAddress + offset;
            words[2 * b + 1] = inline_sizes[k];
            offset += (inline_sizes[k] + 15u) & ~15u;
        }
        elements->inline_count = inline_count;
        set->arguments = elements->storage;
        set->argument_offset = 0;
        set->elements = std::move(elements);
    }
    return 1;
}

// Inline uniform block `binding`'s place among the set's (TzElements), or -1.
static int inline_block(const TzSet *set, uint32_t binding) {
    if (set->kind != TzBinding::Table || !set->elements)
        return -1;
    for (uint32_t k = 0; k < set->elements->inline_count; ++k)
        if (set->elements->inline_binding[k] == binding) return int(k);
    return -1;
}

// Writes `size` bytes at byte `offset` of inline uniform block `binding`. Sets are not in use
// while written (Vulkan), and their storage is shared, so the bytes are copied in place.
extern "C" uint32_t tezhip_mtl_host_write_inline(TzSet *set, uint32_t binding, uint32_t offset, const void *data, uint32_t size) {
    const int k = inline_block(set, binding);
    if (k < 0 || offset > set->elements->inline_size[k] || size > set->elements->inline_size[k] - offset)
        return 0;
    memcpy(static_cast<uint8_t *>(set->elements->storage.contents) + set->elements->inline_offset[k] + offset, data, size);
    return 1;
}

// Copies `size` bytes between inline uniform blocks (of one set or two).
extern "C" uint32_t tezhip_mtl_host_copy_inline(TzSet *dst, uint32_t dst_binding, uint32_t dst_offset, TzSet *src,
                                             uint32_t src_binding, uint32_t src_offset, uint32_t size) {
    const int to = inline_block(dst, dst_binding), from = inline_block(src, src_binding);
    if (to < 0 || from < 0 || dst_offset > dst->elements->inline_size[to] || size > dst->elements->inline_size[to] - dst_offset ||
        src_offset > src->elements->inline_size[from] || size > src->elements->inline_size[from] - src_offset)
        return 0;
    memmove(static_cast<uint8_t *>(dst->elements->storage.contents) + dst->elements->inline_offset[to] + dst_offset,
            static_cast<const uint8_t *>(src->elements->storage.contents) + src->elements->inline_offset[from] + src_offset, size);
    return 1;
}

static uint64_t *slot_words(TzSet *set) {
    return reinterpret_cast<uint64_t *>(static_cast<uint8_t *>(set->arguments.contents) + set->argument_offset);
}

// An array element's handles, resource, sampler and write usage; a dynamic buffer's flag and
// largest offset.
struct TzElement {
    uint64_t texture = 0, sampler = 0;
    id<MTLResource> resource = nil;
    id<MTLSamplerState> state = nil;
    uint8_t writable = 0, dynamic = 0;
    uint32_t limit = 0;
};
static bool array_binding(const TzSet *set, uint32_t binding) {
    return set->elements && binding < tezhip_layout_bindings && set->elements->array[binding];
}
// A wide binding: single, from tezhip_table_bindings, its handles inline (TzElements).
static bool wide_binding(const TzSet *set, uint32_t binding) {
    return set->elements && binding >= tezhip_table_bindings && binding < tezhip_layout_bindings && !set->elements->array[binding] &&
           set->elements->count[binding] == 1;
}
// The owner an element's resource is made resident through (TzElements::owners): the
// placement heap a read-only texture, or a view of one, lives in; else the resource.
static id residency_owner(id<MTLResource> resource, bool writable, bool &heap) {
    heap = false;
    if (!writable) {
        id<MTLHeap> h = resource.heap;
        if (!h && [resource conformsToProtocol:@protocol(MTLTexture)])
            h = static_cast<id<MTLTexture>>(resource).parentTexture.heap;
        if (h) {
            heap = true;
            return h;
        }
    }
    return resource;
}
static uintptr_t owner_key(id owner, bool writable) {
    return reinterpret_cast<uintptr_t>((__bridge void *)owner) | (writable ? 1u : 0u);
}
static void own(TzElements &e, id<MTLResource> resource, bool writable) {
    bool heap = false;
    id owner = residency_owner(resource, writable, heap);
    const uintptr_t key = owner_key(owner, writable);
    auto found = e.owner_index.find(key);
    if (found != e.owner_index.end()) {
        ++e.owners[found->second].count;
        return;
    }
    e.owner_index.emplace(key, uint32_t(e.owners.size()));
    e.owners.push_back(TzElements::Owner{owner, 1, writable, heap});
}
static void disown(TzElements &e, id<MTLResource> resource, bool writable) {
    bool heap = false;
    auto found = e.owner_index.find(owner_key(residency_owner(resource, writable, heap), writable));
    if (found == e.owner_index.end())
        return;
    const uint32_t at = found->second;
    if (--e.owners[at].count)
        return;
    e.owner_index.erase(found);
    const uint32_t last = uint32_t(e.owners.size() - 1);
    if (at != last) {
        e.owners[at] = std::move(e.owners[last]);
        e.owner_index[owner_key(e.owners[at].object, e.owners[at].writable)] = at;
    }
    e.owners.pop_back();
}
// Gives element `index` its resource and write flag, keeping the owners' counts. The caller
// holds the elements' lock.
static void set_resource(TzElements &e, uint32_t index, id<MTLResource> resource, uint8_t writable) {
    if (e.resources[index] == resource && e.writable[index] == writable)
        return;
    if (e.resources[index])
        disown(e, e.resources[index], e.writable[index]);
    e.resources[index] = resource;
    e.writable[index] = writable;
    if (resource)
        own(e, resource, writable);
}
static TzElement load_wide(TzSet *set, uint32_t binding) {
    const uint64_t *words = slot_words(set);
    TzElements &e = *set->elements;
    const uint32_t index = e.first[binding];
    TzElement value;
    value.texture = words[2 * binding];
    value.sampler = words[2 * binding + 1];
    os_unfair_lock_lock(&e.lock);
    value.resource = e.resources[index];
    value.state = e.samplers[index];
    value.writable = e.writable[index];
    value.dynamic = e.dynamic[index];
    value.limit = e.limits[index];
    os_unfair_lock_unlock(&e.lock);
    return value;
}
static void store_wide(TzSet *set, uint32_t binding, const TzElement &value) {
    uint64_t *words = slot_words(set);
    TzElements &e = *set->elements;
    const uint32_t index = e.first[binding];
    words[2 * binding] = value.texture;
    words[2 * binding + 1] = value.sampler;
    os_unfair_lock_lock(&e.lock);
    set_resource(e, index, value.resource, value.writable);
    e.samplers[index] = value.state;
    os_unfair_lock_unlock(&e.lock);
}
static uint64_t *array_handles(TzSet *set, uint32_t binding) {
    return reinterpret_cast<uint64_t *>(static_cast<uint8_t *>(set->elements->storage.contents) + set->elements->offset[binding]);
}
// An array binding's sampler handles: part 1, after the textures and part 1's header.
static uint64_t *sampler_handles(TzSet *set, uint32_t binding) {
    return array_handles(set, binding) + std::max(set->elements->count[binding], 1u) + tezhip_array_header / 8;
}
static void store_element(TzSet *set, uint32_t binding, uint32_t element, const TzElement &value) {
    TzElements &e = *set->elements;
    array_handles(set, binding)[element] = value.texture;
    sampler_handles(set, binding)[element] = value.sampler;
    const uint32_t index = e.first[binding] + element;
    os_unfair_lock_lock(&e.lock);
    set_resource(e, index, value.resource, value.writable);
    e.samplers[index] = value.state;
    e.dynamic[index] = value.dynamic;
    e.limits[index] = value.limit;
    os_unfair_lock_unlock(&e.lock);
    if (value.dynamic && binding < tezhip_table_bindings) set->table->dynamicArrays |= 1u << binding;
}

// Writes a uniform buffer range. A direct set binds it with its offset, which must
// meet Metal's constant-buffer alignment; a table set stores its address.
// A buffer range at a binding; `flags` bit 0 for a storage buffer, which shaders may write,
// bit 1 for a dynamic uniform buffer, which shaders move by the offset its bind carries.
// An array binding's element (`element`) holds its buffer's address and range as a single
// binding's parts do; arrays of buffers are not dynamic.
extern "C" uint32_t tezhip_mtl_host_write_buffer(TzSet *set, uint32_t binding, uint32_t element, const TzBuffer *buffer,
                                              uint64_t offset, uint64_t range, uint32_t flags) {
    const uint32_t writable = flags & 1;
    if (!buffer->storage || binding >= tezhip_layout_bindings || offset > buffer->length || range == 0 ||
        range > buffer->length - offset)
        return 0;
    // A wide binding's buffer: its address and range inline, as a narrow binding's; wide
    // bindings are not dynamic (the frontend numbers dynamic buffers below 16).
    if (set->kind == TzBinding::Table && wide_binding(set, binding)) {
        if (element != 0 || (flags & 2))
            return 0;
        TzElement value;
        value.texture = buffer->storage.gpuAddress + buffer->offset + offset;
        value.sampler = range;
        value.resource = buffer->storage;
        value.writable = writable ? 1 : 0;
        store_wide(set, binding, value);
        __atomic_store_n(&set->resident, 0, __ATOMIC_RELAXED);
        return 1;
    }
    if (binding >= tezhip_table_bindings && !array_binding(set, binding))
        return 0;
    if (set->kind == TzBinding::Table && array_binding(set, binding)) {
        // An array of dynamic buffers sits below tezhip_table_bindings, as single ones do.
        if (element >= set->elements->count[binding] || ((flags & 2) && binding >= tezhip_table_bindings))
            return 0;
        TzElement value;
        value.texture = buffer->storage.gpuAddress + buffer->offset + offset;
        value.sampler = range;
        value.resource = buffer->storage;
        value.writable = writable ? 1 : 0;
        value.dynamic = (flags & 2) ? 1 : 0;
        value.limit = uint32_t(buffer->length - offset - range);
        store_element(set, binding, element, value);
        __atomic_store_n(&set->resident, 0, __ATOMIC_RELAXED);
        return 1;
    }
    if (element != 0)
        return 0;
    __atomic_store_n(&set->resident, 0, __ATOMIC_RELAXED);
    if (set->kind == TzBinding::Uniform) {
        if ((buffer->offset + offset) % tezhip_constant_alignment)
            return 0;
        set->buffer = buffer->storage;
        set->offset = buffer->offset + offset;
        set->length = range;
        return 1;
    }
    if (set->kind != TzBinding::Table)
        return 0;
    // Part 1 holds the range, which Rumi reads a storage buffer's runtime array length from.
    slot_words(set)[2 * binding] = buffer->storage.gpuAddress + buffer->offset + offset;
    slot_words(set)[2 * binding + 1] = range;
    set->table->resources[binding] = buffer->storage;
    set->table->samplers[binding] = nil;
    set->table->resident |= 1u << binding;
    if (writable) set->table->writable |= 1u << binding;
    else set->table->writable &= ~(1u << binding);
    if (flags & 2) {
        set->table->dynamic |= 1u << binding;
        set->table->dynamicLimit[binding] = uint32_t(buffer->length - offset - range);
    } else {
        set->table->dynamic &= ~(1u << binding);
    }
    return 1;
}

// An acceleration structure at a table set's binding (a single one): its resource id in the
// slot's first word, which Rumi's shaders read as an argument buffer's
// instance_acceleration_structure, the structure declared resident with the set's resources. An
// array binding's element: its resource id in part 0 and its address in part 1 (Rumi's
// rumi_as_array), as a combined image sampler's texture and sampler.
extern "C" uint32_t tezhip_mtl_host_write_acceleration(TzSet *set, uint32_t binding, uint32_t element, const TzAcceleration *structure) {
    if ((structure && !structure->structure) || set->kind != TzBinding::Table)
        return 0;
    if (array_binding(set, binding)) {
        if (element >= set->elements->count[binding])
            return 0;
        __atomic_store_n(&set->resident, 0, __ATOMIC_RELAXED);
        TzElement value;
        if (structure) {
            value.texture = structure->structure.gpuResourceID._impl;
            value.sampler = structure->address + tezhip_side_header;
            value.resource = structure->structure;
        }
        store_element(set, binding, element, value);
        return 1;
    }
    if (binding >= tezhip_table_bindings || element != 0 || wide_binding(set, binding))
        return 0;
    __atomic_store_n(&set->resident, 0, __ATOMIC_RELAXED);
    // No structure (a null descriptor): resource id 0, in which Metal's queries find nothing
    // (build/tools/probe/rt_null.mm), and no side data.
    if (!structure) {
        slot_words(set)[2 * binding] = 0;
        slot_words(set)[2 * binding + 1] = 0;
        set->table->resources[binding] = nil;
        set->table->samplers[binding] = nil;
        set->table->resident &= ~(1u << binding);
        set->table->writable &= ~(1u << binding);
        set->table->dynamic &= ~(1u << binding);
        return 1;
    }
    // Its resource id and its side data's address, past the header at its Vulkan address
    // (acceleration.mm, Rumi's rumi_as).
    slot_words(set)[2 * binding] = structure->structure.gpuResourceID._impl;
    slot_words(set)[2 * binding + 1] = structure->address + tezhip_side_header;
    set->table->resources[binding] = structure->structure;
    set->table->samplers[binding] = nil;
    set->table->resident |= 1u << binding;
    set->table->writable &= ~(1u << binding);
    set->table->dynamic &= ~(1u << binding);
    return 1;
}

// Writes a texture, a sampler or both at a table set's binding, or (`element`) an array
// binding's element. `flags` bit 0: a storage image's texture itself, which shaders may write;
// bit 1: no image (robustness2's null descriptor), whose zero handle robust stages read as null
// (is_null_texture), with or without a sampler; bit 2: a texel buffer view, whose part 1 (a
// sampler's place) takes bit 3, 1 when its format has no alpha (robustBufferAccess2's stages
// replace texels past it with (0, 0, 0, 1) then: KirMsl.texel_alpha); bit 4: a sampler binding,
// whose part 0 (a texture's place) takes the sampler's LOD bias as float bits for stages that add
// it (KirMsl.sampler_bias); bit 6: an RGB32 texel buffer view, whose part 1 takes 2 as well, for
// three of its texture's texels are one of the view's (kir_msl_texel_triples).
extern "C" uint32_t tezhip_mtl_host_write_image(TzSet *set, uint32_t binding, uint32_t element, const Image *image,
                                             const Sampler *sampler, uint32_t flags) {
    const bool storage = flags & 1, null_image = (flags & 2) && !image, texel = flags & 4;
    const uint64_t texel_word = ((flags >> 3) & 1) | ((flags >> 5) & 2);
    // A sampler binding's bias, in its part 0.
    const bool biased = (flags & 16) && sampler && !image;
    uint64_t bias = 0;
    if (biased) {
        uint32_t bits;
        memcpy(&bits, &sampler->bias, sizeof(bits));
        bias = bits;
    }
    // A sampled image binding's minimum LOD, in its part 1 (flag 32).
    const bool clamped = (flags & 32) && image && !sampler && !texel && !storage;
    uint64_t min_lod = 0;
    if (clamped) {
        uint32_t bits;
        memcpy(&bits, &image->minLod, sizeof(bits));
        min_lod = bits | (uint64_t(image->split) << 32);
    }
    if (set->kind != TzBinding::Table || binding >= tezhip_layout_bindings || (!image && !sampler && !null_image))
        return 0;
    if (image && !image->image.texture)
        return 0;
    if (wide_binding(set, binding)) {
        if (element != 0)
            return 0;
        // A sampler alone keeps the binding's texture, and an image alone its sampler.
        TzElement value = load_wide(set, binding);
        if (image) {
            id<MTLTexture> texture = storage ? image->image.texture : sampled_texture(image);
            MTLResourceID id = texture.gpuResourceID;
            memcpy(&value.texture, &id, sizeof(id));
            value.resource = texture;
            value.writable = storage ? 1 : 0;
        } else if (null_image) {
            value.texture = 0;
            value.resource = nil;
            value.writable = 0;
        } else if (biased) {
            value.texture = bias;
            value.resource = nil;
            value.writable = 0;
        }
        if (sampler) {
            MTLResourceID id = sampler->state.gpuResourceID;
            memcpy(&value.sampler, &id, sizeof(id));
            value.state = sampler->state;
        } else if (texel) {
            value.sampler = texel_word;
            value.state = nil;
        } else if (clamped) {
            value.sampler = min_lod;
            value.state = nil;
        }
        store_wide(set, binding, value);
        __atomic_store_n(&set->resident, 0, __ATOMIC_RELAXED);
        return 1;
    }
    if (binding >= tezhip_table_bindings && !array_binding(set, binding))
        return 0;
    if (array_binding(set, binding)) {
        if (element >= set->elements->count[binding])
            return 0;
        TzElement value;
        if (image) {
            id<MTLTexture> texture = storage ? image->image.texture : sampled_texture(image);
            MTLResourceID id = texture.gpuResourceID;
            memcpy(&value.texture, &id, sizeof(id));
            value.resource = texture;
            value.writable = storage ? 1 : 0;
        }
        if (sampler) {
            MTLResourceID id = sampler->state.gpuResourceID;
            memcpy(&value.sampler, &id, sizeof(id));
            value.state = sampler->state;
        } else if (texel) {
            value.sampler = texel_word;
        } else if (clamped) {
            value.sampler = min_lod;
            value.state = nil;
        }
        // A sampler alone keeps the element's texture, and an image alone its sampler (but a clamped one's minimum LOD).
        const uint32_t index = set->elements->first[binding] + element;
        os_unfair_lock_lock(&set->elements->lock);
        if (biased) {
            value.texture = bias;
            value.resource = nil;
            value.writable = 0;
        } else if (!image && !null_image) {
            value.texture = array_handles(set, binding)[element];
            value.resource = set->elements->resources[index];
            value.writable = set->elements->writable[index];
        }
        if (!sampler && !texel && !clamped) {
            value.sampler = sampler_handles(set, binding)[element];
            value.state = set->elements->samplers[index];
        }
        os_unfair_lock_unlock(&set->elements->lock);
        store_element(set, binding, element, value);
        __atomic_store_n(&set->resident, 0, __ATOMIC_RELAXED);
        return 1;
    }
    if (element != 0)
        return 0;
    uint64_t *words = slot_words(set);
    TzTable &table = *set->table;
    id<MTLTexture> texture = !image ? nil : storage ? image->image.texture : sampled_texture(image);
    table.resources[binding] = texture;
    table.samplers[binding] = sampler ? sampler->state : nil;
    if (storage) table.writable |= 1u << binding;
    else table.writable &= ~(1u << binding);
    static_assert(sizeof(MTLResourceID) == sizeof(uint64_t));
    if (image) {
        MTLResourceID id = texture.gpuResourceID;
        memcpy(&words[2 * binding], &id, sizeof(id));
        table.resident |= 1u << binding;
    } else {
        if (null_image) words[2 * binding] = 0;
        else if (biased) words[2 * binding] = bias;
        table.resident &= ~(1u << binding);
    }
    if (sampler) {
        MTLResourceID id = sampler->state.gpuResourceID;
        memcpy(&words[2 * binding + 1], &id, sizeof(id));
    } else if (texel) {
        words[2 * binding + 1] = texel_word;
    } else if (clamped) {
        words[2 * binding + 1] = min_lod;
    }
    __atomic_store_n(&set->resident, 0, __ATOMIC_RELAXED);
    return 1;
}
// Writes no buffer at a table set's binding or array element (robustness2's null descriptor):
// address and range 0, which robust stages' guards read as no bytes (zeros; writes dropped), and
// no resource to declare. `flags` bit 1 for a dynamic buffer, which binds at offset 0 alone (as
// any whole-size range).
extern "C" uint32_t tezhip_mtl_host_write_null_buffer(TzSet *set, uint32_t binding, uint32_t element, uint32_t flags) {
    if (set->kind != TzBinding::Table || binding >= tezhip_layout_bindings)
        return 0;
    TzElement value;
    value.dynamic = (flags & 2) ? 1 : 0;
    value.limit = 0;
    if (wide_binding(set, binding)) {
        if (element != 0 || (flags & 2))
            return 0;
        store_wide(set, binding, value);
        __atomic_store_n(&set->resident, 0, __ATOMIC_RELAXED);
        return 1;
    }
    if (binding >= tezhip_table_bindings && !array_binding(set, binding))
        return 0;
    if (array_binding(set, binding)) {
        if (element >= set->elements->count[binding] || ((flags & 2) && binding >= tezhip_table_bindings))
            return 0;
        store_element(set, binding, element, value);
        __atomic_store_n(&set->resident, 0, __ATOMIC_RELAXED);
        return 1;
    }
    if (element != 0)
        return 0;
    const uint32_t bit = 1u << binding;
    slot_words(set)[2 * binding] = 0;
    slot_words(set)[2 * binding + 1] = 0;
    set->table->resources[binding] = nil;
    set->table->samplers[binding] = nil;
    set->table->resident &= ~bit;
    set->table->writable &= ~bit;
    if (flags & 2) {
        set->table->dynamic |= bit;
        set->table->dynamicLimit[binding] = 0;
    } else {
        set->table->dynamic &= ~bit;
    }
    __atomic_store_n(&set->resident, 0, __ATOMIC_RELAXED);
    return 1;
}
// Copies one descriptor between sets: a binding's, or an array element's. A uniform buffer
// moves between a set bound directly as it and a table set's binding as well.
extern "C" uint32_t tezhip_mtl_host_copy_binding(TzSet *dst, uint32_t dst_binding, uint32_t dst_element, const TzSet *src,
                                              uint32_t src_binding, uint32_t src_element) {
    if (dst_binding >= tezhip_layout_bindings || src_binding >= tezhip_layout_bindings ||
        (dst_element != 0 && !array_binding(dst, dst_binding)) || (src_element != 0 && !array_binding(src, src_binding)))
        return 0;
    // From 16, only arrays and wide bindings; a set bound directly copies with narrow ones.
    if ((dst_binding >= tezhip_table_bindings && !array_binding(dst, dst_binding) && !wide_binding(dst, dst_binding)) ||
        (src_binding >= tezhip_table_bindings && !array_binding(src, src_binding) && !wide_binding(src, src_binding)) ||
        (dst->kind != src->kind && (dst_binding >= tezhip_table_bindings || src_binding >= tezhip_table_bindings)))
        return 0;
    if (dst->kind != src->kind) {
        if (src->kind == TzBinding::Uniform && dst->kind == TzBinding::Table) {
            if (!src->buffer)
                return 0;
            uint64_t *to = slot_words(dst);
            to[2 * dst_binding] = src->buffer.gpuAddress + src->offset;
            to[2 * dst_binding + 1] = src->length;
            dst->table->resources[dst_binding] = src->buffer;
            dst->table->samplers[dst_binding] = nil;
            const uint32_t bit = 1u << dst_binding;
            dst->table->resident |= bit;
            dst->table->writable &= ~bit;
            // Whether the binding is dynamic is the destination layout's, which its writes set;
            // a copied buffer keeps it, with its own limit.
            dst->table->dynamicLimit[dst_binding] = uint32_t(src->buffer.length - src->offset - src->length);
            __atomic_store_n(&dst->resident, 0, __ATOMIC_RELAXED);
            return 1;
        }
        if (src->kind == TzBinding::Table && dst->kind == TzBinding::Uniform) {
            id<MTLBuffer> buffer = (id<MTLBuffer>)src->table->resources[src_binding];
            if (!buffer || !((src->table->resident >> src_binding) & 1) || ![buffer conformsToProtocol:@protocol(MTLBuffer)])
                return 0;
            const uint64_t *from = slot_words(const_cast<TzSet *>(src));
            const uint64_t offset = from[2 * src_binding] - buffer.gpuAddress;
            if (offset % tezhip_constant_alignment)
                return 0;
            dst->buffer = buffer;
            dst->offset = offset;
            dst->length = from[2 * src_binding + 1];
            __atomic_store_n(&dst->resident, 0, __ATOMIC_RELAXED);
            return 1;
        }
        return 0;
    }
    const bool from_array = array_binding(src, src_binding), to_array = array_binding(dst, dst_binding);
    const bool from_wide = wide_binding(src, src_binding), to_wide = wide_binding(dst, dst_binding);
    if (from_array || to_array || from_wide || to_wide) {
        // Arrays and wide bindings hold images, samplers and buffers, which copy between them and
        // narrow bindings alike.
        if (src->kind != TzBinding::Table || (from_array ? src_element >= src->elements->count[src_binding] : src_element != 0) ||
            (to_array ? dst_element >= dst->elements->count[dst_binding] : dst_element != 0))
            return 0;
        TzElement value;
        if (from_wide) {
            value = load_wide(const_cast<TzSet *>(src), src_binding);
        } else if (from_array) {
            TzSet *from = const_cast<TzSet *>(src);
            const uint32_t index = src->elements->first[src_binding] + src_element;
            value.texture = array_handles(from, src_binding)[src_element];
            value.sampler = sampler_handles(from, src_binding)[src_element];
            os_unfair_lock_lock(&src->elements->lock);
            value.resource = src->elements->resources[index];
            value.state = src->elements->samplers[index];
            value.writable = src->elements->writable[index];
            value.dynamic = src->elements->dynamic[index];
            value.limit = src->elements->limits[index];
            os_unfair_lock_unlock(&src->elements->lock);
        } else {
            const uint64_t *from = slot_words(const_cast<TzSet *>(src));
            value.texture = from[2 * src_binding];
            value.sampler = from[2 * src_binding + 1];
            value.resource = src->table->resources[src_binding];
            value.state = src->table->samplers[src_binding];
            value.writable = (src->table->writable >> src_binding) & 1;
            value.dynamic = (src->table->dynamic >> src_binding) & 1;
            value.limit = src->table->dynamicLimit[src_binding];
            if (!((src->table->resident >> src_binding) & 1)) { value.texture = 0; value.resource = nil; }
        }
        __atomic_store_n(&dst->resident, 0, __ATOMIC_RELAXED);
        if (to_array) {
            store_element(dst, dst_binding, dst_element, value);
            return 1;
        }
        if (to_wide) {
            store_wide(dst, dst_binding, value);
            return 1;
        }
        uint64_t *to = slot_words(dst);
        to[2 * dst_binding] = value.texture;
        to[2 * dst_binding + 1] = value.sampler;
        dst->table->resources[dst_binding] = value.resource;
        dst->table->samplers[dst_binding] = value.state;
        const uint32_t bit = 1u << dst_binding;
        dst->table->resident = value.resource ? dst->table->resident | bit : dst->table->resident & ~bit;
        dst->table->writable = value.writable ? dst->table->writable | bit : dst->table->writable & ~bit;
        dst->table->dynamic = value.dynamic ? dst->table->dynamic | bit : dst->table->dynamic & ~bit;
        dst->table->dynamicLimit[dst_binding] = value.limit;
        return 1;
    }
    if (dst_element != 0 || src_element != 0)
        return 0;
    __atomic_store_n(&dst->resident, 0, __ATOMIC_RELAXED);
    if (src->kind == TzBinding::Uniform) {
        dst->buffer = src->buffer;
        dst->offset = src->offset;
        dst->length = src->length;
        return 1;
    }
    if (src->kind != TzBinding::Table)
        return 0;
    const uint64_t *from = slot_words(const_cast<TzSet *>(src));
    uint64_t *to = slot_words(dst);
    to[2 * dst_binding] = from[2 * src_binding];
    to[2 * dst_binding + 1] = from[2 * src_binding + 1];
    dst->table->resources[dst_binding] = src->table->resources[src_binding];
    dst->table->samplers[dst_binding] = src->table->samplers[src_binding];
    uint32_t bit = 1u << dst_binding;
    dst->table->resident = (dst->table->resident & ~bit) |
        (((src->table->resident >> src_binding) & 1u) << dst_binding);
    dst->table->writable = (dst->table->writable & ~bit) |
        (((src->table->writable >> src_binding) & 1u) << dst_binding);
    dst->table->dynamic = (dst->table->dynamic & ~bit) | (((src->table->dynamic >> src_binding) & 1u) << dst_binding);
    dst->table->dynamicLimit[dst_binding] = src->table->dynamicLimit[src_binding];
    return 1;
}

// Whether `offsets`, a bind's dynamic offsets for a table set's dynamic uniform buffers in
// binding order (an array's one an element), number as many as the set holds and keep each
// range inside its buffer, at whole words, which shaders add to their buffers' word pointers
// (the frontend checks Vulkan's alignments).
extern "C" uint32_t tezhip_mtl_dynamic_fits(const TzSet *set, const uint32_t *offsets, uint32_t count) {
    if (set->kind != TzBinding::Table)
        return 0;
    const TzTable &table = *set->table;
    uint32_t j = 0;
    for (uint32_t bits = table.dynamic | table.dynamicArrays; bits; bits &= bits - 1) {
        const uint32_t b = __builtin_ctz(bits);
        if (!((table.dynamicArrays >> b) & 1)) {
            if (j >= count || offsets[j] % 4 || offsets[j] > table.dynamicLimit[b])
                return 0;
            ++j;
            continue;
        }
        const TzElements &e = *set->elements;
        for (uint32_t k = 0; k < e.count[b]; ++k, ++j) {
            const uint32_t index = e.first[b] + k;
            if (j >= count || !e.dynamic[index] || offsets[j] % 4 || offsets[j] > e.limits[index])
                return 0;
        }
    }
    return j == count;
}

// Commits the clears new images wait for, if any (`d->zeroing_lock` held). Shaders reach images through descriptor
// heaps, which Metal's hazard tracking does not see: the event holds later work until the clears are done.
static id<MTLCommandBuffer> commit_zeroing(Device *d) {
    id<MTLCommandBuffer> command = d->zeroing;
    if (!command)
        return nil;
    const uint64_t value = ++d->zeroed_value;
    [command encodeSignalEvent:d->zeroed value:value];
    [command encodeWaitForEvent:d->zeroed value:value];
    [command commit];
    d->zeroing = nil;
    d->zeroing_last = command;
    d->zeroing_count = 0;
    return command;
}
static void flush_zeroing(Device *d) {
    std::lock_guard lock(d->zeroing_lock);
    commit_zeroing(d);
}
// Moves a compact color image (depth's views are of its own format), and all made from it, to a texture whose views take other
// formats (TzCompact::lock held; no thread writes or copies descriptors, by Direct3D 12's device lock). Work submitted before keeps the
// old texture and work submitted after has the new one, with its contents: the copy goes to the queue between them. CPU heaps'
// descriptors change at once. Work before the copy may still read shader-visible ones, so those change once it is done, and
// submissions after it wait on the GPU until they have (TzMoves). Nothing waits here: the caller may be who signals a fence the
// queue waits for.
static bool widen(TzCompact &c) {
    if (c.wide)
        return true;
    Device *d = c.device;
    id<MTLTexture> old = c.image->image.texture;
    MTLTextureDescriptor *desc = [MTLTextureDescriptor new];
    desc.textureType = old.textureType;
    desc.pixelFormat = old.pixelFormat;
    desc.width = old.width;
    desc.height = old.height;
    desc.arrayLength = old.arrayLength;
    desc.sampleCount = old.sampleCount;
    desc.storageMode = old.storageMode;
    desc.hazardTrackingMode = MTLHazardTrackingModeUntracked;
    desc.usage = old.usage | MTLTextureUsagePixelFormatView;
    id<MTLTexture> fresh = [d->gpu newTextureWithDescriptor:desc];
    if (!fresh)
        return false;
    // All that can fail comes first.
    std::vector<id<MTLTexture>> views, targets;
    std::vector<id<MTLTexture>> olds;   // kept until the descriptors change: Metal gives a freed view's ID to the next
    std::vector<uint64_t> from = {old.gpuResourceID._impl}, to = {fresh.gpuResourceID._impl};
    for (const Image *view : c.views) {
        id<MTLTexture> was = view->image.texture;
        const NSRange levels = NSMakeRange(was.parentRelativeLevel, was.mipmapLevelCount);
        const NSRange slices = NSMakeRange(was.parentRelativeSlice, was.arrayLength);
        const MTLTextureSwizzleChannels s = was.swizzle, none = MTLTextureSwizzleChannelsDefault;
        id<MTLTexture> now = memcmp(&s, &none, sizeof s)
            ? [fresh newTextureViewWithPixelFormat:was.pixelFormat textureType:was.textureType levels:levels slices:slices swizzle:s]
            : [fresh newTextureViewWithPixelFormat:was.pixelFormat textureType:was.textureType levels:levels slices:slices];
        if (!now)
            return false;
        views.push_back(now);
        olds.push_back(was);
        from.push_back(was.gpuResourceID._impl);
        to.push_back(now.gpuResourceID._impl);
    }
    for (const TzImage *target : c.targets) {
        id<MTLTexture> now = [fresh newTextureViewWithPixelFormat:target->texture.pixelFormat];
        if (!now)
            return false;
        targets.push_back(now);
    }
    std::unique_lock<std::shared_mutex> alone(d->textures);
    if (!d->moves) {
        d->moves = std::make_shared<TzMoves>();
        d->moves->residency = d->residency;
        d->moves->gate = [d->gpu newSharedEvent];
    }
    if (!d->moves->gate)
        return false;
    const std::shared_ptr<TzMoves> moves = d->moves;
    tezhip_residency_change(d->residency, fresh, true);
    tezhip_residency_commit(d->residency);
    flush_zeroing(d);
    id<MTLCommandBuffer> command = [d->queue commandBuffer];
    id<MTLBlitCommandEncoder> blit = [command blitCommandEncoder];
    if (!blit) {
        tezhip_residency_change(d->residency, fresh, false);
        return false;
    }
    if (d->serial)
        [blit waitForFence:d->serial];
    [blit copyFromTexture:old toTexture:fresh];
    if (d->serial)
        [blit updateFence:d->serial];
    [blit endEncoding];
    const uint64_t serial = d->moves->last.load(std::memory_order_relaxed) + 1;
    [command addCompletedHandler:^(id<MTLCommandBuffer>) {
        std::lock_guard<std::mutex> held(moves->lock);
        if (moves->residency) {
            tezhip_descriptor_heaps_replace(moves->residency, true, from, to);
            tezhip_residency_change(moves->residency, old, false);
        }
        // In order, as handlers need not come so.
        moves->early.insert(serial);
        while (moves->early.erase(moves->done + 1)) ++moves->done;
        moves->gate.signaledValue = moves->done;
        (void)olds;
    }];
    [command commit];
    d->moves->last.store(serial, std::memory_order_relaxed);
    c.image->image.texture = fresh;
    for (size_t k = 0; k < views.size(); ++k) c.views[k]->image.texture = views[k];
    for (size_t k = 0; k < targets.size(); ++k) c.targets[k]->texture = targets[k];
    tezhip_descriptor_heaps_replace(d->residency, false, from, to);
    c.wide = true;
    return true;
}
// Returns once every image zeroed so far is, and compact images' moves are done: before another device's queue first writes one (Direct3D 11 on 12's wrapping), whose
// work the clears' next submission would follow.
extern "C" void tezhip_mtl_host_finish_zeroing(Device *d) {
    @autoreleasepool {
        id<MTLCommandBuffer> last;
        {
            std::lock_guard lock(d->zeroing_lock);
            commit_zeroing(d);
            last = d->zeroing_last;
            d->zeroing_last = nil;
        }
        [last waitUntilCompleted];
        std::shared_ptr<TzMoves> moves;
        {
            std::shared_lock<std::shared_mutex> held(d->textures);
            moves = d->moves;
        }
        // Not without end: work before the copy may wait for a fence this thread signals later.
        if (moves)
            [moves->gate waitUntilSignaledValue:moves->last.load(std::memory_order_relaxed) timeoutMS:2000];
    }
}
// Zeros every texel of a new private image before any work submitted from now on (Direct3D 12's committed textures):
// the clears gather in one command buffer, which the next submission commits first. With `wait`
// (an image other devices open) they are done on return. 0 when they cannot be encoded.
extern "C" uint32_t tezhip_mtl_host_zero_image(Device *d, const Image *image, uint32_t wait) {
    @autoreleasepool {
        id<MTLTexture> texture = image->image.texture;
        std::lock_guard lock(d->zeroing_lock);
        if (!d->zeroed && !(d->zeroed = [d->gpu newEvent]))
            return 0;
        if (!d->zeroing && !(d->zeroing = [d->queue commandBuffer]))
            return 0;
        if (d->residency)
            tezhip_residency_commit(d->residency);
        const MTLPixelFormat format = texture.pixelFormat;
        const bool cube = texture.textureType == MTLTextureTypeCube || texture.textureType == MTLTextureTypeCubeArray;
        const NSUInteger slices = texture.arrayLength * (cube ? 6 : 1);
        const uint32_t block = tezhip_block_bytes(format);
        if (block) {
            // Block formats render nowhere: their blocks are copied from zeros, the first level's the most.
            const NSUInteger row = (texture.width + 3) / 4 * block, size = row * ((texture.height + 3) / 4);
            id<MTLBuffer> zeros = [d->gpu newBufferWithLength:size options:MTLResourceStorageModePrivate];
            id<MTLBlitCommandEncoder> blit = zeros ? [d->zeroing blitCommandEncoder] : nil;
            if (!blit)
                return 0;
            [blit fillBuffer:zeros range:NSMakeRange(0, size) value:0];
            for (NSUInteger level = 0; level < texture.mipmapLevelCount; ++level) {
                const NSUInteger width = std::max<NSUInteger>(texture.width >> level, 1);
                const NSUInteger height = std::max<NSUInteger>(texture.height >> level, 1);
                const NSUInteger depth = std::max<NSUInteger>(texture.depth >> level, 1);
                const NSUInteger pitch = (width + 3) / 4 * block;
                for (NSUInteger slice = 0; slice < slices; ++slice)
                    for (NSUInteger z = 0; z < depth; ++z)
                        [blit copyFromBuffer:zeros sourceOffset:0 sourceBytesPerRow:pitch
                             sourceBytesPerImage:pitch * ((height + 3) / 4) sourceSize:MTLSizeMake(width, height, 1) toTexture:texture
                                 destinationSlice:slice destinationLevel:level destinationOrigin:MTLOriginMake(0, 0, z)];
            }
            [blit endEncoding];
        } else {
            // Every other image is a render target (image_descriptor): a pass clears a level, all its layers at once.
            for (NSUInteger level = 0; level < texture.mipmapLevelCount; ++level) {
                MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
                const NSUInteger layers = texture.textureType == MTLTextureType3D ? std::max<NSUInteger>(texture.depth >> level, 1) : slices;
                if (layers > 1)
                    pass.renderTargetArrayLength = layers;
                const auto clear = [&](MTLRenderPassAttachmentDescriptor *attachment) {
                    attachment.texture = texture;
                    attachment.level = level;
                    attachment.loadAction = MTLLoadActionClear;
                    attachment.storeAction = MTLStoreActionStore;
                };
                if (is_depth(format)) {
                    if (tezhip_has_depth(format)) {
                        clear(pass.depthAttachment);
                        pass.depthAttachment.clearDepth = 0;
                    }
                    if (tezhip_has_stencil(format)) {
                        clear(pass.stencilAttachment);
                        pass.stencilAttachment.clearStencil = 0;
                    }
                } else {
                    clear(pass.colorAttachments[0]);
                    pass.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
                }
                id<MTLRenderCommandEncoder> encoder = [d->zeroing renderCommandEncoderWithDescriptor:pass];
                if (!encoder)
                    return 0;
                [encoder endEncoding];
            }
        }
        // A frontend making images without submitting keeps few of them waiting.
        if (wait)
            [commit_zeroing(d) waitUntilCompleted];
        else if (++d->zeroing_count == 64)
            commit_zeroing(d);
        return 1;
    }
}

// Holds `command` until the descriptors of images moved so far have changed (widen).
static void wait_for_moves(Device *d, id<MTLCommandBuffer> command) {
    const uint64_t last = d->moves->last.load(std::memory_order_relaxed);
    if (d->moves->gate.signaledValue < last)
        [command encodeWaitForEvent:d->moves->gate value:last];
}

// The Direct3D frontends retain every resource a submission uses until it
// retires, but the command buffer still retains them too. With unretained
// references, releasing a resource once polling reports the command buffer
// complete tripped Metal's debug-layer use-after-release check, intermittently
// under load. Completion status may be set before Metal's own tracking ends.
// A nonzero `signal` is written to the device timeline when the work completes.
// As tezhip_mtl_host_submit, the work first waiting for each of `count` shared events (other devices'
// timelines, retained by the caller) to reach its value: shared resources' order across devices.
extern "C" void *tezhip_mtl_host_submit_after(Device *d, const void *batch, uint64_t signal, void *const *events,
                                             const uint64_t *values, uint32_t count) {
    @autoreleasepool {
        id<MTLCommandBuffer> first = [d->queue commandBuffer];
        std::shared_lock<std::shared_mutex> textures;
        if (d->residency) [[unlikely]] {
            textures = std::shared_lock<std::shared_mutex>(d->textures);
            if (d->moves) wait_for_moves(d, first);
            tezhip_residency_commit(d->residency);
            flush_zeroing(d);
        }
        for (uint32_t k = 0; first && k < count; ++k)
            [first encodeWaitForEvent:(__bridge id<MTLSharedEvent>)events[k] value:values[k]];
        id<MTLCommandBuffer> command = first;
        if (!first || tezhip_encode_batch(first, batch, d->addressed.get(), d->serial, &command))
            return nullptr;
        if (signal)
            [command encodeSignalEvent:d->timeline value:signal];
        [command commit];
        return (__bridge_retained void *)command;
    }
}
// As tezhip_mtl_host_submit_after, the work then also signaling each of `signal_count` shared events (fences' events,
// DXGI's fences.yugo) with its value, after the device timeline's: D3D11 and D3D12 fences' GPU signals.
extern "C" void *tezhip_mtl_host_submit_fenced(Device *d, const void *batch, uint64_t signal, void *const *events,
                                              const uint64_t *values, uint32_t count, void *const *signals,
                                              const uint64_t *signal_values, uint32_t signal_count) {
    @autoreleasepool {
        id<MTLCommandBuffer> first = [d->queue commandBuffer];
        std::shared_lock<std::shared_mutex> textures;
        if (d->residency) [[unlikely]] {
            textures = std::shared_lock<std::shared_mutex>(d->textures);
            if (d->moves) wait_for_moves(d, first);
            tezhip_residency_commit(d->residency);
            flush_zeroing(d);
        }
        for (uint32_t k = 0; first && k < count; ++k)
            [first encodeWaitForEvent:(__bridge id<MTLSharedEvent>)events[k] value:values[k]];
        id<MTLCommandBuffer> command = first;
        if (!first || tezhip_encode_batch(first, batch, d->addressed.get(), d->serial, &command))
            return nullptr;
        // The GPU gives shared fences their values: not before the timestamps of the work before them have landed.
        if (signal_count) {
            const std::shared_ptr<TzLandings> landings = std::atomic_load(&d->landings);
            uint64_t number = 0;
            if (landings) [[unlikely]] {
                std::lock_guard<std::mutex> held(landings->lock);
                number = landings->pushed > landings->done ? landings->pushed : 0;
            }
            if (number) [[unlikely]] {
                if (tezhip_landing_marked(command)) {
                    [command commit];
                    if (!(command = [d->queue commandBuffer]))
                        return nullptr;
                }
                [command encodeWaitForEvent:landings->event value:number];
            }
        }
        if (signal)
            [command encodeSignalEvent:d->timeline value:signal];
        for (uint32_t k = 0; k < signal_count; ++k)
            [command encodeSignalEvent:(__bridge id<MTLSharedEvent>)signals[k] value:signal_values[k]];
        [command commit];
        return (__bridge_retained void *)command;
    }
}
// A fence's shared event (DXGI's fences.yugo) at `initial`, retained for the caller (tezhip_mtl_host_release_object
// releases it); its value read, set from the CPU, and waited for up to `timeout` nanoseconds (1 when reached).
extern "C" void *tezhip_mtl_host_fence_event(Device *d, uint64_t initial) {
    @autoreleasepool {
        id<MTLSharedEvent> event = [d->gpu newSharedEvent];
        if (!event)
            return nullptr;
        event.signaledValue = initial;
        return (__bridge_retained void *)event;
    }
}
extern "C" uint64_t tezhip_mtl_host_fence_event_value(void *event) { return ((__bridge id<MTLSharedEvent>)event).signaledValue; }
extern "C" void tezhip_mtl_host_fence_event_set(void *event, uint64_t value) { ((__bridge id<MTLSharedEvent>)event).signaledValue = value; }
extern "C" uint32_t tezhip_mtl_host_fence_event_wait(void *event, uint64_t value, uint64_t timeout) {
    id<MTLSharedEvent> shared = (__bridge id<MTLSharedEvent>)event;
    if (shared.signaledValue >= value)
        return 1;
    if (timeout == 0)
        return 0;
    const uint64_t milliseconds = timeout / 1'000'000 + (timeout % 1'000'000 != 0);
    return [shared waitUntilSignaledValue:value timeoutMS:milliseconds] ? 1 : 0;
}
// The device's timeline, retained for the caller (tezhip_mtl_host_release_object releases it).
extern "C" void *tezhip_mtl_host_timeline(Device *d) { return (__bridge_retained void *)d->timeline; }
extern "C" void tezhip_mtl_host_release_object(void *object) {
    if (object)
        CFRelease(object);
}
// Another reference to a retained Metal object (a device's timeline a fence core keeps for a waiting device; DXGI's
// fences.yugo), which tezhip_mtl_host_release_object releases.
extern "C" void tezhip_mtl_host_retain_object(void *object) {
    if (object)
        CFRetain(object);
}
// Shared resources across frontends' libraries: each library links its
// own copy of this file, so an Image is its library's alone. What one shares is this record: the image's
// texture and the two settings its format gave it, which every copy of this file lays out alike. The
// library that made it drops it.
struct TzSharedImage {
    id<MTLTexture> texture = nil;
    bool opaque = false, swapped = false;
};
extern "C" TzSharedImage *tezhip_mtl_host_image_share(const Image *image) {
    if (!image || !image->image.texture)
        return nullptr;
    // Its texture is about to be another library's too, which cannot follow it to another.
    if (image->compact && !is_depth(image->image.texture.pixelFormat)) {
        const auto held = hold_compact(image->compact.get());
        if (image->compact->image != image || !widen(*image->compact))
            return nullptr;
    }
    auto shared = new (std::nothrow) TzSharedImage;
    if (!shared)
        return nullptr;
    shared->texture = image->image.texture;
    shared->opaque = image->image.opaque;
    shared->swapped = image->image.swapped;
    return shared;
}
extern "C" void tezhip_mtl_host_image_share_drop(TzSharedImage *shared) { delete shared; }
// A shared buffer's record (D3D12's shared buffers, D3D11's), as the image's: its buffer and the
// range of it the buffer is, laid out alike by every library's copy of this file.
struct TzSharedBuffer {
    id<MTLBuffer> storage = nil;
    uint64_t offset = 0, length = 0;
};
extern "C" TzSharedBuffer *tezhip_mtl_host_buffer_share(const TzBuffer *buffer) {
    if (!buffer || !buffer->storage)
        return nullptr;
    auto shared = new (std::nothrow) TzSharedBuffer;
    if (!shared)
        return nullptr;
    shared->storage = buffer->storage;
    shared->offset = buffer->offset;
    shared->length = buffer->length;
    return shared;
}
extern "C" void tezhip_mtl_host_buffer_share_drop(TzSharedBuffer *shared) { delete shared; }
// A buffer of `d`'s over a shared record, null when its buffer belongs to another MTLDevice.
extern "C" TzBuffer *tezhip_mtl_host_shared_buffer(Device *d, const TzSharedBuffer *shared) {
    if (!shared || !shared->storage || shared->storage.device != d->gpu)
        return nullptr;
    return new (std::nothrow) TzBuffer{shared->storage, shared->offset, shared->length};
}
// An image of `d`'s over a shared record (from any library's copy of this file), as the texture was
// made; null when it belongs to another MTLDevice. A placed texture keeps its heap alive.
extern "C" Image *tezhip_mtl_host_shared_image(Device *d, const TzSharedImage *shared) {
    @autoreleasepool {
        if (!shared || !shared->texture || shared->texture.device != d->gpu)
            return nullptr;
        Image *image = adopt_texture(shared->texture, (uint32_t)shared->texture.width, (uint32_t)shared->texture.height);
        if (image) {
            image->image.opaque = shared->opaque;
            image->image.swapped = shared->swapped;
        }
        return image;
    }
}
extern "C" void *tezhip_mtl_host_submit(Device *d, const void *batch, uint64_t signal) {
    @autoreleasepool {
        id<MTLCommandBuffer> first = [d->queue commandBuffer];
        std::shared_lock<std::shared_mutex> textures;
        if (d->residency) [[unlikely]] {
            textures = std::shared_lock<std::shared_mutex>(d->textures);
            if (d->moves) wait_for_moves(d, first);
            tezhip_residency_commit(d->residency);
            flush_zeroing(d);
        }
        id<MTLCommandBuffer> command = first;
        if (!first || tezhip_encode_batch(first, batch, d->addressed.get(), d->serial, &command))
            return nullptr;
        if (signal)
            [command encodeSignalEvent:d->timeline value:signal];
        [command commit];
        return (__bridge_retained void *)command;
    }
}
// TEZHIP_GPU_TIMES=1 reports each completed submission's GPU execution time when it
// is released, for untimed diagnostic runs. TEZHIP_GPU_TIMES=summary keeps each one's GPU
// start and end in memory instead and reports, at exit, the median and 95th percentile of
// their GPU time and of the time from one's start to the next one's: GPU time near that
// interval means the GPU is saturated, far below it that it waits between submissions.
static int report_gpu_times() {
    static const int mode = [] {
        const char *value = getenv("TEZHIP_GPU_TIMES");
        if (!value) return 0;
        if (!strcmp(value, "1")) return 1;
        return strcmp(value, "summary") ? 0 : 2;
    }();
    return mode;
}
struct GpuSpans {
    std::mutex lock;
    std::vector<std::pair<double, double>> spans;
};
static GpuSpans &gpu_spans() {
    static GpuSpans *spans = [] {
        auto made = new GpuSpans;
        atexit([] {
            GpuSpans &all = gpu_spans();
            std::lock_guard<std::mutex> hold(all.lock);
            auto &s = all.spans;
            if (s.size() < 8) return;
            std::sort(s.begin(), s.end());
            // The first quarter is start-up.
            std::vector<double> busy, apart;
            for (size_t k = s.size() / 4; k < s.size(); ++k) {
                busy.push_back((s[k].second - s[k].first) * 1e6);
                if (k + 1 < s.size()) apart.push_back((s[k + 1].first - s[k].first) * 1e6);
            }
            auto at = [](std::vector<double> v, double q) { std::sort(v.begin(), v.end()); return v[size_t(q * (v.size() - 1))]; };
            double total = 0;
            for (double b : busy) total += b;
            const double span = (s.back().second - s[s.size() / 4].first) * 1e6;
            fprintf(stderr, "tezhip_gpu_summary submissions=%zu busy_median_us=%.1f busy_p95_us=%.1f apart_median_us=%.1f apart_p95_us=%.1f busy_share=%.2f\n",
                busy.size(), at(busy, 0.5), at(busy, 0.95), at(apart, 0.5), at(apart, 0.95), span > 0 ? total / span : 0.0);
        });
        return made;
    }();
    return *spans;
}
extern "C" void tezhip_mtl_host_submission_drop(void *command) {
    id<MTLCommandBuffer> buffer = CFBridgingRelease(command);
    const int mode = report_gpu_times();
    if (!mode || buffer.status != MTLCommandBufferStatusCompleted)
        return;
    if (mode == 1) {
        fprintf(stderr, "tezhip_gpu us=%.1f\n", (buffer.GPUEndTime - buffer.GPUStartTime) * 1e6);
        return;
    }
    GpuSpans &all = gpu_spans();
    std::lock_guard<std::mutex> hold(all.lock);
    all.spans.emplace_back(buffer.GPUStartTime, buffer.GPUEndTime);
}

static uint32_t command_status(id<MTLCommandBuffer> command) {
    auto status = command.status;
    if (status == MTLCommandBufferStatusError)
        return 2;
    return status == MTLCommandBufferStatusCompleted ? 1 : 0;
}
// A completed submission's GPU start and end in microseconds on the host's clock (Metal's GPUStartTime and
// GPUEndTime). The start can precede the end of earlier submissions still running, so a submission's own time is
// its end less the later of its start and the previous one's end. 0 when it has not completed or failed.
extern "C" uint32_t tezhip_mtl_host_gpu_span(void *value, uint64_t *start, uint64_t *end) {
    auto command = (__bridge id<MTLCommandBuffer>)value;
    if (command.status != MTLCommandBufferStatusCompleted || command.GPUEndTime <= 0)
        return 0;
    *start = uint64_t(command.GPUStartTime * 1e6);
    *end = uint64_t(command.GPUEndTime * 1e6);
    return 1;
}
extern "C" uint32_t tezhip_mtl_host_poll(void *value, uint32_t wait) {
    auto command = (__bridge id<MTLCommandBuffer>)value;
    if (wait)
        [command waitUntilCompleted];
    const uint32_t status = command_status(command);
    // Its timestamps are where they go before anyone learns that it completed.
    if (status)
        tezhip_land_completed(command);
    return status;
}

// Waits up to `timeout` nanoseconds for the device timeline to reach `value`, and
// reports whether it has. A failed command buffer may never signal, so callers wait
// in bounded slices and poll their submissions between them.
extern "C" uint32_t tezhip_mtl_host_wait_timeline(Device *d, uint64_t value, uint64_t timeout) {
    if (d->timeline.signaledValue >= value)
        return 1;
    if (timeout == 0)
        return 0;
    const uint64_t milliseconds = timeout / 1'000'000 + (timeout % 1'000'000 != 0);
    return [d->timeline waitUntilSignaledValue:value timeoutMS:milliseconds] ? 1 : 0;
}
