#pragma once
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include "../recording/stream.h"
#include <algorithm>
#include <condition_variable>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <map>
#include <mutex>
#include <os/lock.h>
#include <unordered_map>
#include <vector>

// Native storage is owned by the API object that embeds the matching type.
struct TzBuffer {
    id<MTLBuffer> storage = nil;
    uint64_t offset = 0, length = 0;
};
// `opaque`: a BC1 RGB image (Vulkan's BC1_RGB formats, Metal's BC1_RGBA), whose alpha reads
// as 1 wherever Tezhip samples it itself.
// `opaque`: a BC1 RGB image, whose alpha reads 1; `swapped`: B4G4R4A4 held as ABGR4, whose red
// and blue read swapped (neutral.swapped_format). Blits read such sources through a swizzle.
struct TzImage { id<MTLTexture> texture = nil; bool opaque = false; bool swapped = false; };
// Block-compressed pixel formats' blocks: their bytes, 0 for other formats, and their texels (1 by 1 for other formats).
uint32_t tezhip_block_bytes(MTLPixelFormat format);
struct TzExtent;
TzExtent tezhip_block_size(MTLPixelFormat format);
// A color format's texel bytes and whether its values are integers (a clear color's bits
// are then integers), for the formats host.mm's pixel_format maps; 0 bytes otherwise.
struct TzColorFormat { uint32_t bytes; int integer, sign; };
TzColorFormat tezhip_color_format(MTLPixelFormat format);
// The pixel format of a neutral format, MTLPixelFormatInvalid for none.
MTLPixelFormat tezhip_pixel_format(uint32_t format);
// A swapchain's presentation: its layer, configured for the swapchain's format and size,
// whose next drawable each present copies an image into. Presents that found no drawable
// in time count as dropped.
struct TzPresenter {
    // What Metal's threads share with it. They hold it too: they may outlive the presenter.
    struct Pending {
        std::mutex lock;
        std::condition_variable answered;
        bool asked = false;                 // a thread waits in nextDrawable
        id<CAMetalDrawable> drawable = nil; // ... and what one was given that no present has taken
        // The last dropped frame, shown by the drawable that comes late unless a present is there first, so that a
        // program's last frame reaches the window.
        id<MTLTexture> kept = nil;
        id<MTLCommandQueue> queue = nil;    // that `kept` was written on; nil while there is nothing to show
        std::atomic<uint64_t> frame{0};     // presents so far, counted as each starts (the lock held)
    };
    std::shared_ptr<Pending> pending = std::make_shared<Pending>();
    bool late = false;          // the last present found none
    CAMetalLayer *layer = nil;
    uint32_t width = 0, height = 0;
    uint64_t dropped = 0;
    ~TzPresenter() {
        std::lock_guard<std::mutex> held(pending->lock);
        pending->queue = nil;
        ++pending->frame;
    }
};
// One attachment of a pass: an image at a level and slice (an array layer or cube face).
struct TzAttachment { TzImage *image = nullptr; uint32_t level = 0, slice = 0; };
// A render pass's attachments: `count` color slots (an unused slot has no image) and a
// depth attachment, whose image also holds stencil when `stencil` is set; every attachment
// is `width` by `height`. An image's own pass has the image as its one color attachment.
struct TzCompact;
struct TzPass {
    TzAttachment colors[8];
    uint32_t count = 0;
    uint32_t width = 0, height = 0;
    TzAttachment depth;
    bool stencil = false;
    // Each color slot's single-sampled resolve attachment (no image for none), which a
    // multisampled slot resolves into as the pass ends.
    TzAttachment resolves[8];
    // The depth attachment's (no image for none), and its depth and stencil resolve modes
    // (tz::Attachments::depth_resolve_modes).
    TzAttachment depthResolve;
    uint32_t depthResolveModes = 0;
    // The framebuffer's layers: above 1, a layered pass over each attachment's that many
    // slices from its own (renderTargetArrayLength), which load, clear, store and resolve
    // every one; draws render into the first.
    uint32_t layers = 1;
    // The samples a pass without attachments rasterizes at.
    uint32_t samples = 1;
    // An emulated 8x pass's sample positions (D3D11's 8x MSAA): 1 for D3D's standard 8x pattern's
    // samples 0 to 3, 2 for its 4 to 7, on 4x attachments; 0 for the device's own.
    uint32_t positions = 0;
    // Views of attachments in formats other than their images' (8 color slots, then 8
    // resolves), owned by a framebuffer's targets (tezhip_mtl_host_attachments); null when
    // none. An image's own pass never has them.
    TzImage *formatted = nullptr;
    // The compact images (host.mm) some of those are of.
    std::vector<std::shared_ptr<TzCompact>> compacts;
};
// A depth-stencil description as one key (TzPipeline::depthKey): bit 0 depth test, 1 depth
// write, 2-4 the depth compare op, 5 stencil test, 6-17 the front face's stencil fail, pass and
// depth fail ops and compare op (3 bits each, as tezhip_face_ops packs them), 18-29 the back
// face's, then 8 bits each for the front and back compare masks (30, 38) and write masks (46,
// 54). Vulkan's VkCompareOp and VkStencilOp share Metal's numbering.
inline uint64_t tezhip_face_ops(uint32_t fail, uint32_t pass, uint32_t depth_fail, uint32_t compare) {
    return uint64_t(fail & 7) | uint64_t(pass & 7) << 3 | uint64_t(depth_fail & 7) << 6 | uint64_t(compare & 7) << 9;
}
// The description a depth key names (stencil only when the pass has a stencil attachment);
// host.mm.
MTLDepthStencilDescriptor *tezhip_depth_descriptor(uint64_t key, bool depth, bool stencil);
// Whether a depth-stencil pixel format has a depth aspect, and a stencil one (Stencil8, Vulkan's
// S8_UINT, has stencil alone).
static inline bool tezhip_has_depth(MTLPixelFormat format) {
    return format == MTLPixelFormatDepth16Unorm || format == MTLPixelFormatDepth32Float || format == MTLPixelFormatDepth32Float_Stencil8;
}
static inline bool tezhip_has_stencil(MTLPixelFormat format) {
    return format == MTLPixelFormatDepth32Float_Stencil8 || format == MTLPixelFormatStencil8;
}
// The depth a clear of `format` is given. Direct3D and Vulkan store a D16 clear rounded to the
// nearest step; Apple GPUs truncate it (0.5 is stored as 32767, 0.25 as 16383). The value
// quantized, then nudged a quarter step up, is stored alike by either rule. Other formats keep it.
static inline float tezhip_depth_clear(MTLPixelFormat format, float depth) {
    if (format != MTLPixelFormatDepth16Unorm || !(depth > 0.0f))
        return depth;
    const double steps = depth >= 1.0f ? 65535.0 : floor((double)depth * 65535.0 + 0.5);
    return steps >= 65535.0 ? 1.0f : (float)((steps + 0.25) / 65535.0);
}
// A pipeline's depth-stencil states for the depth and stencil state packets set, by depth key
// (TzPipeline::depthKey), made on first use.
struct TzDepthStates {
    std::mutex lock;
    std::unordered_map<uint64_t, id<MTLDepthStencilState>> states;
};
// What a pipeline made in the background still lacks: its functions, states and what their reflection tells. settle() makes
// it, once, on the thread that asks first (Tezhip's background queue, or a replay needing it before then), and says whether
// Metal took it. cancel() is for a pipeline going away: it waits for a build that runs and keeps any other from starting.
struct TzPendingPipeline {
    std::once_flag once;
    std::atomic<bool> ready{false};
    bool made = false;
    std::function<bool()> build;
    bool settle() {
        if (!ready.load(std::memory_order_acquire)) [[unlikely]]
            finish(true);
        return made;
    }
    void cancel() { finish(false); }
private:
    void finish(bool run) {
        std::call_once(once, [&] {
            @autoreleasepool {
                made = run && build();
                build = nullptr;
            }
            ready.store(true, std::memory_order_release);
        });
    }
};
struct TzPipeline {
    id<MTLRenderPipelineState> state = nil;
    // Set for a pipeline made in the background, whose other fields nothing may read before it settles: replay asks first
    // as it binds one (tezhip_mtl_pipeline_state), captures as they attach.
    std::shared_ptr<TzPendingPipeline> pending;
    bool settled() const { return !pending || pending->settle(); }
    MTLViewport viewport = {};
    MTLScissorRect scissor = {};
    MTLCullMode cull = MTLCullModeNone;
    MTLWinding winding = MTLWindingClockwise;
    MTLPrimitiveType topology = MTLPrimitiveTypeTriangle;
    // A geometry pipeline (rumi.spirv_mesh_stage): its vertex and geometry stages are one mesh
    // function, which takes what other pipelines' vertex functions take at the same indices. Read
    // on every bind, so it sits with the fields binding reads (meshGroup and the rest below), as
    // does whether it tessellates (tessKernel below).
    bool mesh = false, tess = false;
    // A mesh shading pipeline with a task stage (meshlet below): its object function takes the
    // same resources as its mesh function (stage bit 8 beside the mesh stage's 4).
    bool object = false;
    // Argument sets each stage reads, bit n for set n.
    uint32_t stageSets = 0, vertexSets = 0;
    // The buffer index of vertex binding 0, and the push-constant bytes each stage
    // reads at buffer 0.
    uint32_t vertexBase = 0, vertexPush = 0, fragmentPush = 0;
    bool dynamicViewport = false, dynamicScissor = false;
    // The layout's dynamic uniform buffers outside directly bound sets (bit 16n + b for
    // binding b of set n), and the stages that read their offsets at buffer 17 (1 vertex,
    // 2 fragment).
    uint64_t dynamicBindings = 0;
    uint32_t dynamicStages = 0;
    // Where each one's offsets start among them when one is an array (bit k for offset k, and
    // one after the last), else 0.
    uint32_t dynamicStarts = 0;
    // The words the encoder keeps for a pass that the pipeline's stages read: the view a
    // multiview pass renders, at buffer 24 (rumi.msl.kir_msl_view_buffer; 1 vertex, 2
    // fragment), and the draw index, at buffer 23 (rumi.msl.kir_msl_draw_buffer; 4 vertex).
    uint32_t wordStages = 0;
    // Whether the vertex function pulls its attributes (a robust device's; it reads each
    // binding's bytes at buffer 18, rumi.msl.kir_msl_vertex_bytes_buffer).
    bool pullsVertices = false;
    // State commands give that its functions read, sent at its bind (bind_commanded; one test for
    // both at the hot bind): bit 0 the vertex layout, as its vertex function fetches as the draw lays
    // out (dynamic vertex input, buffer 22, rumi.msl.kir_msl_vertex_layout_buffer); bit 1 the sample
    // mask its fragment function applies (extended dynamic state 3's, fragment buffer 19,
    // rumi.msl.kir_msl_sample_mask_buffer).
    uint32_t commanded = 0;
    // Depth and stencil tests, nil for none; the device's state without tests, which a
    // pass's encoder starts with, to restore after a pipeline with tests; the stencil
    // references; and the blend constants when blending reads them.
    id<MTLDepthStencilState> depthStencil = nil;
    id<MTLDepthStencilState> noDepthStencil = nil;
    uint32_t stencilFront = 0, stencilBack = 0;
    bool blendConstants = false;
    float blendColor[4] = {0, 0, 0, 0};
    // Whether the pipeline fills polygons, clips depth and has no depth bias, as a new
    // encoder does, so binding it to such an encoder sets none of them.
    bool rasterDefault = true;
    // Polygons filled or as lines, depth clipped or clamped, and the depth bias (constant
    // factor, slope factor, clamp; zero without bias).
    MTLTriangleFillMode fill = MTLTriangleFillModeFill;
    MTLDepthClipMode clip = MTLDepthClipModeClip;
    float depthBias[3] = {0, 0, 0};
    // State that packets set while the pipeline is bound, which binding it leaves alone.
    bool dynamicDepthBias = false, dynamicBlendConstants = false, dynamicStencilReference = false;
    // Depth and stencil state packets set (stencil masks, and VK_EXT_extended_dynamic_state's
    // tests and ops): Metal keeps them in the depth-stencil state, so the pipeline keeps its own
    // description as a key (tezhip_depth_key's layout), the key bits packets set, whether its
    // pass's depth-stencil attachment has a depth and a stencil aspect, and, out of line, its
    // states for each key.
    uint64_t depthKey = 0, depthKeyMask = 0;
    bool hasDepth = false, hasStencil = false;
    std::unique_ptr<TzDepthStates> depthStates;
    // Raster state packets set (bit 0 cull mode, 1 front face, 2 topology, 3 rasterizer
    // discard, 4 depth bias enable, 5 primitive restart enable, which Metal leaves on), and,
    // for a triangle pipeline whose culling packets set or a pipeline whose discard they set,
    // the pipeline with Tezhip's discard fragment function, which culling both faces of
    // triangles or discarding binds (Metal culls one face at most). Whether it draws
    // triangles; its own depth bias factors (Metal's order) whether or not its bias is on, and
    // whether it is.
    uint32_t dynamicRaster = 0;
    // Whether it tests depth bounds, packets' (neutral.dynamic_depth_bounds).
    bool depthBounds = false;
    id<MTLRenderPipelineState> discardState = nil;
    bool triangles = false;
    float biasFactors[3] = {0, 0, 0};
    bool biasStatic = false;
    // Whether vertex binds give the strides (MTLBufferLayoutStrideDynamic), and the
    // pipeline's own, for a binding bound without one.
    bool dynamicStrides = false;
    uint32_t strides[16] = {};
    // A geometry pipeline's mesh function (`mesh`): the invocations a mesh threadgroup runs, the
    // geometry stage's invocations a primitive, the pipeline's VkPrimitiveTopology (0-10), by
    // which the function reads its primitives; and whether its indexed strips restart (any pipeline's
    // primitiveRestartEnable, which 8-bit indices widened for it follow too).
    bool meshRestart = false;
    // Whether its draws take the last vertex of each primitive as the provoking one (PipelineDesc.provoking; Vulkan's
    // VK_EXT_provoking_vertex, GL's convention) where its fragment function reads flat inputs: rotated before their
    // pass (tezhip_mtl_rotate), as Metal's flat inputs take a primitive's first vertex.
    bool provokingLast = false;
    // A pipeline whose last pre-raster stage declares transform feedback: its capture kernel (Rumi's
    // spirv_capture), attached when the pipeline is made (tezhip_mtl_attach_capture), with the sets it reads, its push
    // bytes, whether it reads dynamic offsets, pulls vertex buffers and takes a dynamic vertex layout (as tessKernel's),
    // and the buffers it writes (bit b) with their strides.
    id<MTLComputePipelineState> captureKernel = nil;
    uint32_t captureSets = 0, capturePush = 0, captureBuffers = 0, captureStrides[4] = {};
    // A geometry stage's capture (two passes and a sum, tezhip_mtl_xfb_capture), with its output primitives' vertices.
    bool captureGeometry = false;
    uint32_t captureCorners = 0;
    // Its streams (1 to 4) and each buffer's stream (buffer b's in bits 2b and 2b + 1).
    uint32_t captureStreams = 1, captureBufferStreams = 0;
    bool captureGlOrder = false;  // a vertex stage's strips are captured in GL's order (tezhip_xfb_unroll's type 10)
    // A tessellation pipeline's capture: a thread a corner of a primitive of Tezhip's tessellator's output, which the
    // draw's preparation then makes (tezhip_mtl_tess_prepare's `capture`).
    bool captureTess = false;
    bool captureDynamic = false, capturePulls = false, captureLayout = false;
    uint32_t meshGroup = 0, meshInvocations = 0, vkTopology = 0;
    // A geometry or tessellation pipeline discarding after its capture ran its stages (cull 5): its draws draw nothing.
    bool unrun = false;
    // A tessellation pipeline (rumi.spirv_tess_stage): its kernel (the vertex and control
    // stages), run before the pass for each draw (tezhip_mtl_tess_prepare), with the sets it reads
    // (bit n), its push-constant bytes, and whether it reads dynamic offsets and pulls vertex
    // buffers; its output and input control points, the words of a control point's and a patch's
    // records, and whether its domain is quads.
    id<MTLComputePipelineState> tessKernel = nil;
    // Whether the kernel's vertex call fetches as the draw lays out (dynamic vertex input): the layout at buffer 22.
    bool tessLayout = false;
    uint32_t tessSets = 0, tessPush = 0, tessPoints = 0, tessInputs = 0, tessPointWords = 0, tessPatchWords = 0;
    bool tessDynamic = false, tessPulls = false, tessQuads = false;
    // A tessellation pipeline with a geometry stage after it (`tess` and `mesh`): Tezhip's
    // tessellator's kernels (tessellator_msl.h; count, scan, emit), run after the kernel, and its
    // domain (0 triangles, 1 quads, 2 isolines), spacing (the reference's numbering: 0 integer,
    // 2 fractional odd, 3 fractional even) and output (0 points, 1 lines, 2 triangles clockwise,
    // 3 counter-clockwise, in Vulkan's upper-left domain).
    id<MTLComputePipelineState> tessellator[3] = {nil, nil, nil};
    // Whether tessDomain, tessSpacing and tessOutput hold the pipeline's shape (any tessellation pipeline's).
    bool tessShaped = false;
    uint32_t tessDomain = 0, tessSpacing = 0, tessOutput = 0;
    // A mesh shading pipeline (VK_EXT_mesh_shader; `mesh` too, as its stages' resources bind to
    // the mesh stage): its mesh function's threadgroup and its object function's (1 without a task
    // stage), which tezhip_mtl_mesh_tasks draws with.
    bool meshlet = false;
    MTLSize meshThreads = MTLSizeMake(1, 1, 1), objectThreads = MTLSizeMake(1, 1, 1);
    // Its task stage's object function, threads a threadgroup and payload bytes (Metal's
    // payloadMemoryLength), which the pipeline is built with (tezhip_build_pipeline).
    id<MTLFunction> objectFunction = nil;
    uint32_t objectGroup = 0, payloadBytes = 0;
};
// Tezhip's tessellator's kernels on `device` (tessellator_msl.h), compiled once a device; false when
// they do not compile.
bool tezhip_tessellator_pipelines(id<MTLDevice> device, id<MTLComputePipelineState> __strong *out);
// A compute pipeline: its workgroup size, the argument sets the kernel reads (bit n for
// set n, bound at buffer 26 + n), and the push-constant bytes it reads at buffer 0.
// A compute pipeline's state while Metal compiles it in the background.
struct TzPendingCompute {
    std::mutex mutex;
    std::condition_variable done;
    std::atomic<bool> ready{false};
    id<MTLComputePipelineState> state = nil;
    void finish(id<MTLComputePipelineState> made) {
        {
            std::lock_guard<std::mutex> hold(mutex);
            state = made;
            ready.store(true, std::memory_order_release);
        }
        done.notify_all();
    }
    id<MTLComputePipelineState> wait() {
        if (!ready.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> hold(mutex);
            done.wait(hold, [this] { return ready.load(std::memory_order_relaxed); });
        }
        return state;
    }
};
struct TzComputePipeline {
    id<MTLComputePipelineState> state = nil;
    // Set instead of `state` for a pipeline made in the background, which its first dispatch waits for (made()); nil from it
    // when Metal refuses the kernel, whose dispatches then do nothing.
    std::shared_ptr<TzPendingCompute> pending;
    id<MTLComputePipelineState> made() const { return pending ? pending->wait() : state; }
    MTLSize local = {1, 1, 1};
    uint32_t sets = 0, push = 0;
    // The layout's dynamic uniform buffers when the kernel moves some by their offsets
    // (bit 16n + b for binding b of set n), else 0; and where each one's offsets start when one
    // is an array, else 0.
    uint64_t dynamic = 0;
    uint32_t dynamicStarts = 0;
};
enum class TzBinding { Empty, Combined, Image, Sampler, Uniform, Table };
struct TzSet;
// Occlusion counts on Apple GPUs (probed, macOS 26.3, M2 Pro). A pass resetting its visibility
// results as it starts resets only the first 4,096 and restarts them whenever the GPU renders the
// pass in parts, losing counts; and a result counts in 32 bits. A pass with queries therefore
// counts into a scratch buffer of its Tezhip device's (one queue, whose command buffers Metal
// orders on it), accumulating from zero where macOS 26 offers MTLVisibilityResultTypeAccumulate
// (before it, partial renders still lose counts). A kernel adds the slots into the pool right
// after the pass, behind `fence`, signalled after the pass's fragments, and zeroes them; it
// signals `fence` in turn, which the next pass with queries waits for. A query moves to a new slot
// before its draws could count 2^31 samples into one (visibility_draw). The scratch, zeroed when
// made, grows to the largest pass used; command buffers keep the one they name alive.
struct TzVisibility {
    std::mutex lock;
    id<MTLBuffer> buffer = nil;
    id<MTLFence> fence = nil;
};
// An occlusion query pool: each query's sample count (8 bytes), then each query's
// availability word (nonzero once its query ended), in one shared buffer; `visibility` is its
// device's scratch.
struct TzQueries {
    id<MTLBuffer> buffer = nil;
    uint32_t count = 0;
    TzVisibility *visibility = nullptr;
};
// A timestamp pool (D3D12's timestamp queries): a counter sample buffer of the timestamp counter
// set, one sample a query.
// A pool's samples lie in counter sample buffers of `tezhip_samples_each` (Metal's 32 KB limit), in order.
constexpr uint32_t tezhip_samples_each = 4096;
struct TzTimestamps {
    NSArray<id<MTLCounterSampleBuffer>> *samples = nil;
    uint32_t count = 0;
    // A word the settling encoder's one-thread dispatch writes: Metal merges empty encoders,
    // whose samples are then lost.
    id<MTLBuffer> scratch = nil;
    // Vulkan's results, laid out as TzQueries' buffer (shared): `count` 8-byte timestamps, which a
    // copy resolves the samples into (tezhip_mtl_copy_timestamp_results), then `count` availability
    // words, which each sampling encoder's dispatch sets (tezhip_mtl_write_timestamp) and a reset
    // clears.
    id<MTLBuffer> results = nil;
    // D3D12's pools (landing.mm): each write takes a sample of its own, and copies are written when they land. `samples` is
    // empty then. Null for the others.
    std::shared_ptr<struct TzTurns> turns;
};
// D3D12's timestamps landing (landing.mm). A device's landings: those of command buffers not yet known to have completed, in
// queue order; their numbers, and an event with the last one's. The lock guards them and the pools' slots.
struct TzLanding;
struct TzLandings {
    std::mutex lock;
    std::deque<std::unique_ptr<TzLanding>> waiting;
    uint64_t pushed = 0, done = 0;
    id<MTLSharedEvent> event = nil;
    // The latest GPU end of the work landed, where timestamps compare with it (0 otherwise).
    uint64_t ended = 0;
    bool comparable = false;
    void land(uint64_t through);
};
// A pool's samples: each query's slot (-1 before its first write), the slots free, and for each slot the reads of it waiting,
// whether its query has another by now, and a time its sample is past.
struct TzTurns {
    std::shared_ptr<TzLandings> landings;
    id<MTLDevice> gpu = nil;
    id<MTLCounterSet> set = nil;
    NSMutableArray<id<MTLCounterSampleBuffer>> *samples = nil;
    std::vector<int64_t> current;
    std::deque<uint32_t> free;
    std::vector<uint32_t> reads;
    std::vector<bool> retired;
    std::vector<uint64_t> after;
    uint64_t last = 0;
};
// What a command buffer's completion does: values to write, and slots whose queries took others.
struct TzLanding {
    struct Read {
        std::shared_ptr<TzTurns> turns;
        std::vector<int64_t> slots;
        id<MTLBuffer> to;
        uint64_t offset;
    };
    struct Retired {
        std::shared_ptr<TzTurns> turns;
        uint32_t slot;
    };
    std::shared_ptr<TzLandings> landings;
    std::vector<Read> reads;
    std::vector<Retired> retired;
    id<MTLCommandBuffer> command = nil;
};
std::shared_ptr<TzLandings> tezhip_landings_create(id<MTLDevice> gpu);
std::shared_ptr<TzTurns> tezhip_turns_create(std::shared_ptr<TzLandings> landings, id<MTLDevice> gpu, id<MTLCounterSet> set, uint32_t count);
// The slot of a new timestamp for query `index`.
uint32_t tezhip_turn_take(TzLanding &landing, const std::shared_ptr<TzTurns> &turns, uint32_t index);
// `count` queries' values from `first`, as the queue has them now, into shared buffer `to` once they land.
void tezhip_landing_read(TzLanding &landing, const std::shared_ptr<TzTurns> &turns, uint32_t first, uint32_t count, id<MTLBuffer> to,
                         uint64_t offset);
// Gives `command`, before its commit, its landing; the landing's number, which the event has once it is done.
uint64_t tezhip_landing_push(std::unique_ptr<TzLanding> landing, id<MTLCommandBuffer> command);
bool tezhip_landing_marked(id<MTLCommandBuffer> command);
// A completed command buffer's landing, done if it was not.
void tezhip_land_completed(id<MTLCommandBuffer> command);
// Calls `each(buffer, range, done)` for each counter sample buffer holding some of `count` samples from `first`: its
// samples, `done` of the count before them.
template <typename F> void tezhip_each_samples(NSArray<id<MTLCounterSampleBuffer>> *samples, uint32_t first, uint32_t count, F each) {
    for (uint32_t done = 0; done < count;) {
        const uint32_t at = first + done, start = at % tezhip_samples_each;
        const uint32_t some = std::min(count - done, tezhip_samples_each - start);
        each(samples[at / tezhip_samples_each], NSMakeRange(start, some), done);
        done += some;
    }
}
// A Vulkan event: a shared event whose value counts the event's changes, odd while it is set.
// Each set or reset, by the host or (assigned as a submission encodes it) by a command buffer,
// takes the next value of `last`; the shared event reaches it when the change happens.
struct TzEvent {
    id<MTLSharedEvent> shared = nil;
    std::atomic<uint64_t> last{0};
    // The value of the next change to the set (`set`) or reset state.
    uint64_t change(bool set) {
        uint64_t current = last.load(), next;
        do {
            next = (current / 2 + 1) * 2 + (set ? 1 : 0);
        } while (!last.compare_exchange_weak(current, next));
        return next;
    }
};
// A fragment function discarding every fragment (pipelines culling both faces).
id<MTLFunction> tezhip_discard_function(id<MTLDevice> device);
id<MTLFunction> tezhip_silent_function(id<MTLDevice> device);
id<MTLFunction> tezhip_unrun_function(id<MTLDevice> device);

// A Vulkan descriptor set's resources by binding. Its argument slot holds their IDs
// at Rumi's fixed layout: binding b's buffer address or texture at byte 16b, its
// sampler at 16b + 8. These strong references keep everything the set names alive,
// and `resident` has a bit for each binding whose resource a render pass declares.
constexpr uint32_t tezhip_table_bindings = 16;
// Bytes before each part of a descriptor array's handles in its set's storage: the array's last
// index as a 32-bit word (Rumi reads it 16 bytes before the part's first handle to clamp
// the element a shader reads), the rest zero.
constexpr uint32_t tezhip_array_header = 16;
struct TzTable {
    id<MTLResource> resources[tezhip_table_bindings];
    id<MTLSamplerState> samplers[tezhip_table_bindings];
    uint32_t resident = 0;
    // Bindings shaders may write (storage buffers and images), declared with write usage.
    uint32_t writable = 0;
    // Dynamic uniform buffers, which shaders move by their bind's offsets, and for each the
    // largest offset that keeps its range inside its buffer (buffers are at most 4 GiB).
    uint32_t dynamic = 0;
    uint32_t dynamicLimit[tezhip_table_bindings] = {};
    // Arrays of dynamic buffers (their elements' limits in TzElements), which bind offsets an
    // element each.
    uint32_t dynamicArrays = 0;
};

// Argument buffers for image and sampler sets, carved from shared pages so a
// descriptor costs one slot rather than its own MTLBuffer. A slot is 256 bytes
// because macOS requires constant buffer offsets in multiples of 256; a set
// writes at most two 8-byte resource IDs. Pages live as long as the device.
// Sets on any thread may take and return slots.
class TzArgumentPages {
public:
    static constexpr uint64_t slot_bytes = 256;
    static constexpr uint32_t page_slots = 256;
    bool acquire(id<MTLDevice>, TzSet &);
    void release(uint32_t slot);
    id<MTLBuffer> page(uint32_t slot);
private:
    std::mutex mutex;
    std::vector<id<MTLBuffer>> pages;
    // Capacity always covers every slot, so returning one never allocates.
    std::vector<uint32_t> free;
};

// A uniform set is its buffer range, bound directly. An image or sampler set is
// a slot of argument storage holding resource IDs. A table set is a Vulkan
// descriptor set in its pool's argument storage, with its resources in `table`.
// A set's descriptor arrays (Vulkan): its own argument buffer, the 256-byte slot then each
// array's texture handles and its sampler handles, which the array binding's two parts point
// to; and each element's resources, by element, which keep them alive and resident.
// The binding indices a Vulkan set may have (neutral.layout_bindings).
constexpr uint32_t tezhip_layout_bindings = 128;
// Inline uniform blocks a set holds at most (neutral.set_inline_limit).
constexpr uint32_t tezhip_set_inline_limit = 4;
// The descriptors of a set with arrays or with bindings from tezhip_table_bindings ("wide"),
// which binds a buffer of its own: 16 bytes for each binding below max(top, 16), as the fixed
// slot has them, then the arrays' handles. A wide binding (single, from 16) keeps its handles
// there inline, as a narrow one does, and its resource, sampler and write usage below.
struct TzElements {
    id<MTLBuffer> storage = nil;
    uint32_t offset[tezhip_layout_bindings] = {};   // an array binding's texture handles, in bytes
    // An array binding's elements in this set (a variable descriptor count's may be 0 or 1;
    // its storage holds at least one); 1 for a wide binding; 0 for others.
    uint32_t count[tezhip_layout_bindings] = {};
    uint8_t array[tezhip_layout_bindings] = {};     // 1 for an array binding (its layout's count above 1)
    uint32_t first[tezhip_layout_bindings] = {};    // its first element's index below
    std::vector<id<MTLResource>> resources;
    std::vector<id<MTLSamplerState>> samplers;
    std::vector<uint8_t> writable;
    // A dynamic buffer element's flag and largest offset (TzTable::dynamicArrays).
    std::vector<uint8_t> dynamic;
    std::vector<uint32_t> limits;
    // Residency by owner, which render passes and compute encoders declare rather than each
    // element (tezhip_mtl_bind_set, tezhip_mtl_dispatch): the placement heap of read-only
    // textures (one useHeap: covers every texture in it), else the resource itself (a buffer
    // once for all the elements in its memory), read or read-write; each counted by the
    // elements naming it (set_resource in host.mm). `lock` orders element writes and reads
    // against the declarations: an update-after-bind set may be written while a submission
    // that uses it is encoded on another thread.
    struct Owner {
        id object;
        uint32_t count;
        bool writable;
        bool heap;
    };
    std::vector<Owner> owners;
    std::unordered_map<uintptr_t, uint32_t> owner_index;
    os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;
    // Inline uniform blocks: each one's binding, and its bytes' offset and size in `storage`
    // (after the table and the arrays' handles), which its slot's parts 0 and 1 name as a
    // uniform buffer's address and range.
    uint32_t inline_count = 0;
    uint32_t inline_binding[tezhip_set_inline_limit] = {};
    uint32_t inline_offset[tezhip_set_inline_limit] = {};
    uint32_t inline_size[tezhip_set_inline_limit] = {};
};

struct TzSet {
    TzBinding kind = TzBinding::Empty;
    TzTable *table = nullptr;
    id<MTLTexture> texture = nil;
    id<MTLSamplerState> sampler = nil;
    id<MTLBuffer> buffer = nil;
    uint64_t offset = 0, length = 0;
    id<MTLBuffer> arguments = nil;
    uint64_t argument_offset = 0;
    // A pool set's own slot in its pool's arguments, which a set without arrays binds.
    uint64_t pool_offset = 0;
    std::unique_ptr<TzElements> elements;
    TzArgumentPages *pages = nullptr;
    uint32_t slot = 0;
    // The last render pass that declared this set's resources resident. Pass ids
    // are unique per process, so a stale stamp only costs a repeated declaration.
    // Accessed with relaxed atomics because encoders may run on several threads.
    uint64_t resident = 0;

    TzSet() = default;
    // A set owns its slot; copying contents goes through tezhip_copy_set.
    TzSet(const TzSet &) = delete;
    TzSet &operator=(const TzSet &) = delete;
    ~TzSet() { if (pages) pages->release(slot); }
};

// Tezhip's Metal backend requires a Metal 3 GPU with Tier 2 argument buffers,
// which every Apple silicon Mac provides from macOS 13. Argument buffers then
// hold 8-byte resource IDs and addresses that Tezhip can write directly.
bool tezhip_mtl_supported(id<MTLDevice>);
// macOS requires constant-address-space buffer offsets to be multiples of 256 bytes.
// D3D12 CBVs and Tezhip's Vulkan uniform descriptors already use that alignment.
constexpr uint64_t tezhip_constant_alignment = 256;

// Set arguments are immutable after publication. Recording keeps the set
// identity so an update before submission is visible when the stream is read.
bool tezhip_update_set(id<MTLDevice>, TzArgumentPages &, TzSet &, id<MTLTexture>, id<MTLSamplerState>);
bool tezhip_copy_set(id<MTLDevice>, TzArgumentPages &, TzSet &dst, const TzSet &src);
bool tezhip_update_uniform(id<MTLDevice>, TzSet &, const TzBuffer &, uint64_t offset, uint64_t size);
// A device's memory that shaders may reach by address alone (Vulkan's buffer device
// addresses), which every application render pass and compute encoder declares resident.
// Memory adds its buffer when made addressable and removes it when freed; submissions take a
// snapshot, or skip it while `count` is 0.
struct TzResidency;
void tezhip_residency_change(TzResidency *, id allocation, bool add);
struct TzAddressed {
    std::mutex lock;
    std::vector<id<MTLBuffer>> buffers;
    // Acceleration structures (acceleration.mm), resident wherever addressed memory is, as an
    // instance structure reaches its primitive structures indirectly; and their Vulkan device
    // addresses with their resource ids, sorted by address, by which instance conversion finds
    // the structure an instance names.
    std::vector<id<MTLAccelerationStructure>> structures;
    std::vector<std::pair<uint64_t, uint64_t>> addresses;
    std::atomic<uint32_t> count{0};
    // A D3D12 device's: its residency set, which holds its structures in place of `structures`, and its buffers by address, which
    // are resident there too, so that no encoder declares them. Placed buffers may share addresses.
    TzResidency *residency = nullptr;
    std::multimap<uint64_t, id<MTLBuffer>> reachable;
    void reach(id<MTLBuffer> buffer, bool add) {
        const uint64_t base = buffer.gpuAddress;
        std::lock_guard<std::mutex> held(lock);
        if (add) {
            reachable.emplace(base, buffer);
            return;
        }
        for (auto range = reachable.equal_range(base); range.first != range.second; ++range.first)
            if (range.first->second == buffer) { reachable.erase(range.first); return; }
    }
    void add(id<MTLBuffer> buffer) {
        std::lock_guard<std::mutex> held(lock);
        buffers.push_back(buffer);
        count.store(uint32_t(buffers.size() + structures.size()), std::memory_order_release);
    }
    void remove(id<MTLBuffer> buffer) {
        std::lock_guard<std::mutex> held(lock);
        auto found = std::find(buffers.begin(), buffers.end(), buffer);
        if (found != buffers.end()) buffers.erase(found);
        count.store(uint32_t(buffers.size() + structures.size()), std::memory_order_release);
    }
    void add_structure(id<MTLAccelerationStructure> structure) {
        std::lock_guard<std::mutex> held(lock);
        if (residency) { tezhip_residency_change(residency, structure, true); return; }
        structures.push_back(structure);
        count.store(uint32_t(buffers.size() + structures.size()), std::memory_order_release);
    }
    // A structure's Vulkan address, once known (the lock held).
    void add_address(id<MTLAccelerationStructure> structure, uint64_t address) {
        const std::pair<uint64_t, uint64_t> entry{address, structure.gpuResourceID._impl};
        addresses.insert(std::lower_bound(addresses.begin(), addresses.end(), entry), entry);
    }
    void remove_structure(id<MTLAccelerationStructure> structure) {
        std::lock_guard<std::mutex> held(lock);
        auto found = std::find(structures.begin(), structures.end(), structure);
        if (found != structures.end()) structures.erase(found);
        if (residency) tezhip_residency_change(residency, structure, false);
        const uint64_t id = structure.gpuResourceID._impl;
        for (auto at = addresses.begin(); at != addresses.end(); ++at)
            if (at->second == id) { addresses.erase(at); break; }
        count.store(uint32_t(buffers.size() + structures.size()), std::memory_order_release);
    }
    // The buffer holding `address` and its offset there (the lock held), or nil.
    id<MTLBuffer> find(uint64_t address, uint64_t &offset) const {
        // The buffer starting nearest below; the longest of those starting there.
        id<MTLBuffer> best = nil;
        for (auto at = reachable.upper_bound(address); at != reachable.begin();) {
            --at;
            if (best && at->first != best.gpuAddress) break;
            if (address - at->first < at->second.length && (!best || at->second.length > best.length)) best = at->second;
        }
        if (best) {
            offset = address - best.gpuAddress;
            return best;
        }
        for (id<MTLBuffer> buffer : buffers) {
            const uint64_t base = buffer.gpuAddress;
            if (address >= base && address - base < buffer.length) {
                offset = address - base;
                return buffer;
            }
        }
        return nil;
    }
};
// A Vulkan acceleration structure: Metal's, at its Vulkan device address (its buffer's address
// plus its offset), registered with its device's TzAddressed while it lives.
// The header of a structure's side data, at its address: its Metal resource id (then a word
// unused), by which a shader converts the address to the structure (Rumi's rumi_as_at,
// OpConvertUToAccelerationStructureKHR). Descriptors, and instance structures' side data, point
// past it, at the rest.
constexpr uint64_t tezhip_side_header = 16;
struct TzAcceleration {
    id<MTLAccelerationStructure> structure = nil;
    uint64_t address = 0;
    // `address` is 0 until its buffer is bound and its address first asked for (Vulkan creates
    // structures over buffers it binds later): tezhip_acceleration_resolve sets it once, under the
    // registry's lock, and registers it; builds, copies and descriptors resolve it first.
    // The bytes of Tezhip's side data its last build or copy wrote at `address`, in its Vulkan
    // buffer's memory (acceleration.mm: tezhip_side_header's, then an instance structure's instances'
    // structures' side data addresses and binding table offsets, a box structure's boxes), which
    // queries' box tests read; set as work is encoded.
    uint64_t side = 0;
    // Its create size (VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SIZE_KHR), and the instances of its last
    // build or copy, 0 for a primitive structure (bottom-level pointer counts); set as work is encoded.
    uint64_t size = 0;
    uint64_t instances = 0;
    // Its level: 0 an instance structure, 1 a primitive structure, 2 either (Vulkan's generic),
    // from its create info and then its builds. A primitive structure deserialized is a placeholder:
    // its own Metal structure stays empty, its side data's header naming the hidden copy its blob
    // names (acceleration.mm's serialization), which instance structures over it reach.
    uint32_t level = 2;
    bool placeholder = false;
    // An instance structure's instances as Metal's indirect descriptors (its last build's, or its
    // deserialization's), which serializing it writes into its blob.
    id<MTLBuffer> descriptors = nil;
    // One deserialized with no level known (Direct3D's): its blob, which its copies, sizes and serialization come from.
    id<MTLBuffer> blob = nil;
    std::shared_ptr<TzAddressed> registry;
    ~TzAcceleration() { if (registry && structure) registry->remove_structure(structure); }
};
// Where acceleration.mm's work goes: its command buffer, no encoder open, and a D3D12 device's serial fence (nil on others), which
// orders the encoders it opens as it does every other of the device's.
struct TzWork {
    id<MTLCommandBuffer> command;
    id<MTLFence> serial;
    id<MTLComputeCommandEncoder> compute() const { return begun([command computeCommandEncoder]); }
    id<MTLBlitCommandEncoder> blit() const { return begun([command blitCommandEncoder]); }
    id<MTLAccelerationStructureCommandEncoder> acceleration() const { return begun([command accelerationStructureCommandEncoder]); }
    template <typename E> E begun(E encoder) const {
        if (serial && encoder) [encoder waitForFence:serial];
        return encoder;
    }
    template <typename E> void end(E encoder) const {
        if (serial && encoder) [encoder updateFence:serial];
        [encoder endEncoding];
    }
};
// acceleration.mm's work: a build or update
// (tz::BuildHeader and its geometries), whose instance conversion's compute encoder declares the
// `addressed` resources resident; a copy (`mode` 0 clone, 1 compact); and a compacted size into
// `pool` at `offset` (8 bytes). False when a structure or address is missing.
bool tezhip_acceleration_build(const TzWork &work, TzAddressed *registry, const void *build,
                              const __unsafe_unretained id<MTLResource> *addressed, uint32_t addressedCount);
bool tezhip_acceleration_copy(const TzWork &work, TzAcceleration *destination, TzAcceleration *source, uint32_t mode);
// Serialization (vkCmdCopyAccelerationStructureToMemoryKHR): `structure` into the blob at Vulkan
// address `address`; deserialization (vkCmdCopyMemoryToAccelerationStructureKHR): the blob at
// `address` into `structure`. False when an address or structure is missing.
bool tezhip_acceleration_serialize(const TzWork &work, TzAddressed *registry, TzAcceleration *structure, uint64_t address,
                                  const __unsafe_unretained id<MTLResource> *addressed, uint32_t addressedCount);
bool tezhip_acceleration_deserialize(const TzWork &work, TzAddressed *registry, TzAcceleration *structure, uint64_t address,
                                    const __unsafe_unretained id<MTLResource> *addressed, uint32_t addressedCount);
// The blob's first 32 bytes, Vulkan's driver UUID and Tezhip's compatibility UUID (this process's):
// a blob deserializes only here (vkGetDeviceAccelerationStructureCompatibilityKHR).
void tezhip_acceleration_uuids(uint8_t out[32]);
// A structure of `size` bytes, its Vulkan device address unknown; its address, set once
// (tezhip_acceleration_resolve: `address` the first time, returned after); a build's sizes
// (structure, build scratch, update scratch), false when Metal cannot describe it.
TzAcceleration *tezhip_acceleration_create(id<MTLDevice> device, const std::shared_ptr<TzAddressed> &registry, uint64_t size, uint32_t level);
uint64_t tezhip_acceleration_resolve(TzAcceleration *structure, uint64_t address);
bool tezhip_acceleration_sizes(id<MTLDevice> device, const void *build, uint64_t *sizes);
// A structure's property into `pool` at `offset` (8 bytes): `kind` 0 its compacted size, 1 its
// size, 2 its bottom-level pointer count, 3 its serialized size.
bool tezhip_acceleration_property(const TzWork &work, TzAcceleration *structure, id<MTLBuffer> pool, uint64_t offset, uint32_t kind);
// D3D12's residency and descriptor heaps (heaps.mm): a device's residency set
// on its queue (nullptr before macOS 15), counted additions and removals of allocations (buffers,
// textures, heaps), committed before a submission; and a descriptor heap of `count` entries whose
// entries buffer is resident.
struct TzResidency;
struct TzDescriptorHeap;
TzResidency *tezhip_residency_create(id<MTLDevice>, id<MTLCommandQueue>);
void tezhip_residency_destroy(TzResidency *, id<MTLCommandQueue>);
void tezhip_residency_change(TzResidency *, id allocation, bool add);
void tezhip_residency_commit(TzResidency *);
TzDescriptorHeap *tezhip_descriptor_heap(id<MTLDevice>, TzResidency *, uint32_t count, uint32_t kind);
void tezhip_descriptor_heaps_replace(TzResidency *, bool visible, const std::vector<uint64_t> &from, const std::vector<uint64_t> &to);
// Tiled resources (sparse.mm): a device's Metal 4 queue and event for
// placement-sparse mapping updates (nullptr before macOS 26); updates and copies of mappings in
// `queue`'s order (tz::TileOperation, tz::TileCopy; `texture` for textures, else buffers); and the
// self-test (bit 0 textures, bit 1 buffers, bit 2 samplers' minimum and maximum reduction), run once
// with a two-tile texture of `texture_desc`.
struct TzSparse;
namespace tz { struct TileOperation; struct TileCopy; }
TzSparse *tezhip_sparse_create(id<MTLDevice>);
void tezhip_sparse_destroy(TzSparse *);
bool tezhip_sparse_update(TzSparse *, id<MTLCommandQueue> queue, id resource, bool texture, id<MTLHeap> heap, const tz::TileOperation *ops,
                         uint32_t count);
bool tezhip_sparse_copy(TzSparse *, id<MTLCommandQueue> queue, id destination, id source, bool texture, const tz::TileCopy *ops,
                       uint32_t count);
uint32_t tezhip_sparse_support(TzSparse *, id<MTLDevice>, id<MTLCommandQueue> queue, MTLTextureDescriptor *texture_desc);
// Encodes a recording.Batch into `command`. `serial`: a D3D12 device's serial fence (Encoder::serial), or nil.
int32_t tezhip_encode_batch(id<MTLCommandBuffer>, const void *batch, TzAddressed *addressed, id<MTLFence> serial = nil,
                           id<MTLCommandBuffer> __strong *last = nullptr);

void tezhip_color_attachment(MTLRenderPipelineDescriptor *,uint32_t mask,MTLPixelFormat format = MTLPixelFormatRGBA8Unorm);
bool tezhip_build_pipeline(id<MTLDevice>,MTLRenderPipelineDescriptor *,TzPipeline &,id<MTLFunction> mesh = nil);
// A mesh pipeline's descriptor from a render pipeline's, its mesh function `mesh` running `threads`
// threads a threadgroup (the pipeline's meshGroup, which its code assumes).
MTLMeshRenderPipelineDescriptor *tezhip_mesh_descriptor(MTLRenderPipelineDescriptor *, id<MTLFunction>, NSUInteger threads,
                                                       id<MTLFunction> object = nil, NSUInteger objectThreads = 0, NSUInteger payload = 0);
