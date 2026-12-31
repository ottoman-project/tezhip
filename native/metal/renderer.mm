#include "renderer.h"
#include "shader.h"
#include "tessellator_msl.h"
#include "../replay.h"
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <string>
#include <unordered_map>

static MTLClearColor clear_color(MTLPixelFormat format, const uint32_t *words);

extern "C" uint32_t tezhip_mtl_argument_layout(uint32_t, uint32_t);
extern "C" uint32_t tezhip_mtl_uniform_fits(uint64_t, uint64_t, uint64_t);
extern "C" uint32_t tezhip_mtl_color_mask(uint32_t);
extern "C" uint32_t tezhip_mtl_fragment_set(uint32_t);

static_assert(MTLColorWriteMaskRed == 8 && MTLColorWriteMaskGreen == 4 &&
              MTLColorWriteMaskBlue == 2 && MTLColorWriteMaskAlpha == 1);

bool tezhip_mtl_supported(id<MTLDevice> gpu) {
    return gpu && [gpu supportsFamily:MTLGPUFamilyMetal3] && gpu.argumentBuffersSupport >= MTLArgumentBuffersTier2;
}

bool TzArgumentPages::acquire(id<MTLDevice> gpu, TzSet &set) {
    std::lock_guard<std::mutex> hold(mutex);
    if (free.empty()) {
        id<MTLBuffer> page = [gpu newBufferWithLength:slot_bytes * page_slots options:MTLResourceStorageModeShared];
        if (!page)
            return false;
        uint32_t base = uint32_t(pages.size()) * page_slots;
        try {
            free.reserve(base + page_slots);
            pages.push_back(page);
        } catch (...) {
            return false;
        }
        for (uint32_t i = page_slots; i-- > 0;)
            free.push_back(base + i);
    }
    set.slot = free.back();
    free.pop_back();
    set.pages = this;
    set.arguments = pages[set.slot / page_slots];
    set.argument_offset = uint64_t(set.slot % page_slots) * slot_bytes;
    return true;
}
void TzArgumentPages::release(uint32_t slot) {
    std::lock_guard<std::mutex> hold(mutex);
    free.push_back(slot);
}
id<MTLBuffer> TzArgumentPages::page(uint32_t slot) {
    std::lock_guard<std::mutex> hold(mutex);
    return pages[slot / page_slots];
}

// Writes the set's resource IDs into its argument slot. Tier 2 argument buffers
// lay members out 8 bytes apart in Rumi's order: the texture, then the sampler.
bool tezhip_update_set(id<MTLDevice> gpu, TzArgumentPages &pages, TzSet &set, id<MTLTexture> texture,
                      id<MTLSamplerState> sampler) {
    auto required = tezhip_mtl_argument_layout(uint32_t(set.kind), (texture ? 1u : 0u) | (sampler ? 2u : 0u));
    if (!required) return false;
    bool image = required & 1, sampling = required & 2;
    if (!set.pages) {
        if (!pages.acquire(gpu, set)) return false;
    } else if (!set.arguments) {
        set.arguments = set.pages->page(set.slot);
    }
    auto ids = reinterpret_cast<MTLResourceID *>(static_cast<uint8_t *>(set.arguments.contents) + set.argument_offset);
    if (image) ids[0] = texture.gpuResourceID;
    if (sampling) ids[image ? 1 : 0] = sampler.gpuResourceID;
    set.texture = texture;
    set.sampler = sampler;
    __atomic_store_n(&set.resident, 0, __ATOMIC_RELAXED);
    return true;
}
bool tezhip_copy_set(id<MTLDevice> gpu, TzArgumentPages &pages, TzSet &dst, const TzSet &src) {
    if (src.kind == TzBinding::Uniform) {
        dst.buffer = src.buffer;
        dst.offset = src.offset;
        dst.length = src.length;
        __atomic_store_n(&dst.resident, 0, __ATOMIC_RELAXED);
        return src.buffer != nil;
    }
    return src.arguments && tezhip_update_set(gpu, pages, dst, src.texture, src.sampler);
}
// Shaders read a uniform set as the buffer itself (Rumi binds a set whose only
// member is one uniform buffer directly), so no argument buffer is encoded.
bool tezhip_update_uniform(id<MTLDevice>, TzSet &set, const TzBuffer &buffer, uint64_t offset, uint64_t size) {
    if (!buffer.storage || !tezhip_mtl_uniform_fits(buffer.length, offset, size) ||
        (buffer.offset + offset) % tezhip_constant_alignment)
        return false;
    set.buffer = buffer.storage;
    set.offset = buffer.offset + offset;
    set.length = size;
    set.arguments = nil;
    __atomic_store_n(&set.resident, 0, __ATOMIC_RELAXED);
    return true;
}
namespace {
struct ScratchPool;
struct Encoder {
    id<MTLCommandBuffer> command;
    id<MTLRenderCommandEncoder> render = nil;
    id<MTLBlitCommandEncoder> blit = nil;
    id<MTLComputeCommandEncoder> compute = nil;
    // A D3D12 device's serial fence (tezhip_mtl_host_heaps), nil for other devices: its shaders
    // reach resources through descriptor heaps, resident by the device's residency set, for which
    // Metal tracks no hazards, so each of its encoders waits for the encoder before it, in queue
    // order, and updates the fence as it ends (serial_wait, serial_update).
    __unsafe_unretained id<MTLFence> serial = nil;
    // Where there is no serial fence, what timestamps are ordered by (tezhip_mtl_write_timestamp): an event of this batch's,
    // made at its first timestamp, and its last value.
    id<MTLEvent> stampOrder = nil;
    uint64_t stampValue = 0;
    // What the command buffer's completion does for D3D12's timestamps (landing.mm), made at the first.
    std::unique_ptr<TzLanding> landing;
    // Identifies the open render or compute encoder for TzSet::resident.
    uint64_t pass = 0;
    // The render encoder's depth-stencil state: nil for the no-test state a new encoder
    // starts with.
    __unsafe_unretained id<MTLDepthStencilState> depthStencil = nil;
    // The render encoder's fill mode, depth clip mode and depth bias (constant factor,
    // slope factor, clamp), as a new encoder starts and as last set, so binding a pipeline
    // sets them only when they change.
    MTLTriangleFillMode fill = MTLTriangleFillModeFill;
    MTLDepthClipMode clip = MTLDepthClipModeClip;
    float depthBias[3] = {0, 0, 0};
    // The depth bounds packets set, which pipelines testing them take, and those the encoder has.
    float bounds[2] = {0, 1}, encoderBounds[2] = {0, 1};
    // Whether those are a new encoder's: filled, clipped, without bias or bounds.
    bool rasterDefault = true;
    // The pipeline last bound in the pass; the depth and stencil state packets set, as a depth
    // key and the key bits set; and the raster state they set (bit 0 cull mode, 1 front face,
    // 2 topology): Vulkan's cull mode and front face, the topology, whether the bound pipeline's
    // discard variant is bound, and the primitive type draws take.
    const TzPipeline *pipeline = nullptr;
    uint64_t depthKey = 0, depthKeySet = 0;
    uint32_t rasterSet = 0, cullMode = 0, frontFace = 0, discardEnable = 0, biasEnable = 0;
    // Extended dynamic state 3's polygon mode (bit 6 of rasterSet; lines) and depth clamp enable (bit 7).
    bool linesSet = false, clampSet = false;
    // Its tessellation domain origin at the lower left (bit 8 of rasterSet), which mirrors the front face.
    bool lowerLeftSet = false;
    // The depth bias factors depth bias packets set (Metal's order), once `dynamicBiasSet`.
    float dynamicBias[3] = {0, 0, 0};
    bool dynamicBiasSet = false;
    MTLPrimitiveType dynamicTopology = MTLPrimitiveTypeTriangle, topology = MTLPrimitiveTypeTriangle;
    bool discarding = false;
    // Whether the bound pipeline is a geometry pipeline's mesh function, which takes the vertex
    // stage's resources: replay names the mesh stage (bit 2 of a stages mask) in set, offset and
    // push binds and draws through tezhip_mtl_mesh_draw, so the hot binds test no flag; the pass
    // words and pulled vertex buffers bind through stage_buffer and its kin.
    bool mesh = false;
    // Whether it has a task stage's object function, to which those binds also go (bit 8).
    bool object = false;
    // The mesh stage's rumi_grid (buffer 30, tezhip_mtl_mesh_tasks): 0 unset in the encoder,
    // 1 zero (a draw Metal runs whole), 2 a part of a split draw's; objectGrid the object stage's.
    uint8_t meshGrid = 0, objectGrid = 0;
    // The open render pass's attachment formats (Invalid when absent), which a clear of
    // its attachments draws with.
    MTLPixelFormat colorFormats[8] = {}, depthFormat = MTLPixelFormatInvalid;
    // The open pass's samples, which its clear pipelines must have.
    NSUInteger samples = 1;
    uint32_t colorCount = 0;
    // The last pass with occlusion queries: the scratch buffer it counted into, and the fence
    // signalled after its fragments, which the kernel summing its counts waits for.
    id<MTLBuffer> visibility = nil;
    id<MTLFence> visibilityFence = nil;
    // The open query's visibility mode, which Tezhip's own draws (attachment clears) leave out
    // of its count. Metal takes an offset once an encoder, so each query, and each resumption
    // after such a draw, counts into the pass's next scratch slot; `visibilityQueries` holds
    // each query's slots, which the pass's end adds into its pool, and whether the query ended
    // in the pass (a query begun outside passes spans several). Queries may overlap (D3D12's): each
    // begin and end moves on to the next slot, so a query's slots follow one another whatever else
    // counts in them. `visibilityOpen` holds the open ones' indices, and `visibilityShared` says
    // whether any slot counts for two.
    MTLVisibilityResultMode visibilityMode = MTLVisibilityResultModeDisabled;
    const TzQueries *visibilityPool = nullptr;
    uint32_t visibilityNext = 0, visibilityCapacity = 0;
    // A slot counts in 32 bits (Apple GPUs), so an open query moves on to its next slot before
    // the draws in its current one could cover the pass more than visibility_slot_samples
    // times over: what a draw can cover (the pass's area, samples and layers), and what the
    // current slot's draws could have.
    uint64_t visibilityDrawSamples = 0, visibilityCounted = 0;
    struct QuerySlots { uint32_t query, first, count, ends; };
    std::vector<QuerySlots> visibilityQueries;
    // Their pools, which may differ among a device's.
    std::vector<const TzQueries *> visibilityPools;
    std::vector<uint32_t> visibilityOpen;
    uint32_t visibilityPrecise = 0;
    bool visibilityShared = false;
    // The view the open pass renders (a multiview subpass renders a pass per view; 0
    // otherwise), and the pass words sent for pipelines that read them (TzPipeline::wordStages:
    // the view at buffer 24 to vertex and fragment stages, a draw index of 0 at buffer 23).
    uint32_t view = 0, wordsSent = 0;
    // The draw index of the direct draw whose vertex stage kernels run (a multi-draw's, KernelDraw; 0 otherwise), which
    // bind_stage_kernel binds at buffer 23.
    uint32_t kernelDraw = 0;
    // The open pass's layers (TzPass::layers), which its attachment clears may name.
    uint32_t layers = 1;
    // The bytes each vertex buffer slot's binding has from its offset (slot 1 + b for Vulkan
    // binding b), which pulling vertex functions read at buffer 18.
    // A pulling vertex function's table (buffer 18): each binding's bytes at 1 + binding, its
    // stride (where vertex binds give strides) 16 entries later; sent whole.
    uint32_t vertexBytes[33] = {};
    // Dynamic vertex input (vkCmdSetVertexInputEXT; rumi.msl.kir_msl_vertex_layout_buffer): four
    // words a location (VkFormat, binding, offset, step), then each binding's stride, which vertex
    // functions fetching generically read at buffer 22; and the vertex buffer slots the open pass
    // has bound (bit 1 + b), the others given zeros for such functions.
    uint32_t vertexLayout[80] = {};
    uint32_t vertexBound = 0;
    // The sample mask the draw gives (vkCmdSetSampleMaskEXT; rumi.msl.kir_msl_sample_mask_buffer), which
    // fragment functions applying it read at buffer 19; all samples until a packet sets it.
    uint32_t sampleMask = 0xffffffff;
    // The open pass's integer resolves (Metal's store action takes no integer formats): each
    // multisampled attachment and its slice, its resolve image's level and slice, resolved
    // drawn as the pass ends.
    struct DrawnResolve { id<MTLTexture> source, target; uint32_t from, level, slice; };
    std::vector<DrawnResolve> drawnResolves;
    // The device's addressable memory (TzAddressed) as the submission began, which application
    // render passes and compute encoders declare resident; none for most devices.
    const __unsafe_unretained id<MTLResource> *addressed = nullptr;
    uint32_t addressedCount = 0;
    // The device's registry of addressed memory and acceleration structures, which builds resolve
    // addresses through (acceleration.mm).
    TzAddressed *registry = nullptr;
    // The stages argument sets are declared resident for, the mesh stage's too once the pass
    // binds a geometry pipeline; and the Vulkan topology and primitive restart enable raster
    // state packets set (`dynamicTopology` is Metal's).
    MTLRenderStages residentStages = MTLRenderStageVertex | MTLRenderStageFragment;
    uint32_t dynamicVkTopology = 3, restartEnable = 1;
    // The next pass's geometry pipelines' indirect draws, converted before it began
    // (tezhip_mtl_mesh_prepare): each one's draws, 256 bytes a draw in `scratch`, its index buffer,
    // and the next to draw; cleared as the pass ends.
    struct MeshJob { id<MTLBuffer> scratch; uint64_t base; uint32_t count; const TzBuffer *index; uint64_t indexOffset; };
    std::vector<MeshJob> meshJobs;
    size_t meshNext = 0;
    // The next pass's mesh shading pipelines' indirect draws, split into parts before it began
    // (tezhip_mtl_mesh_tasks_prepare): `parts` a draw, 32 bytes a part in `scratch` (its grid words,
    // then its threadgroups), and the next to draw; cleared as the pass ends.
    struct TaskJob { id<MTLBuffer> scratch; uint64_t base; uint32_t count, parts; };
    std::vector<TaskJob> taskJobs;
    size_t taskNext = 0;
    // The next pass's indirect draws counted by a buffer (vkCmdDrawIndirectCount), their
    // parameters copied before it began (tezhip_mtl_count_prepare): each one's copy, of `count`
    // records, those past the buffer's count zeroed; taken in order (tezhip_mtl_count_draw).
    struct CountJob { id<MTLBuffer> scratch; uint64_t base; uint32_t count; };
    std::vector<CountJob> countJobs;
    size_t countNext = 0;
    // Counted copies a geometry or tessellation pipeline's prepare reads in place of the application's
    // buffer (tezhip_mtl_count_copy), kept at stable addresses until the pass ends.
    std::deque<TzBuffer> countCopies;
    // The next pass's conditional commands (VK_EXT_conditional_rendering): their arguments copied before it began, zeroed
    // where the predicate failed (tezhip_mtl_condition_copy, held in countCopies); taken in order (tezhip_mtl_condition_take).
    std::vector<const TzBuffer *> conditionJobs;
    size_t conditionNext = 0;
    // The next pass's 8-bit indices widened to 16 bits (tezhip_mtl_widen_indices), at stable addresses
    // until it ends: each copy with what it was made from (the source's storage, its first byte, the
    // count, whether 0xFF restarts), and whether its pass's draws take it (`queued`); the first copy
    // a draw may take next (widened_index).
    struct Widened { id<MTLBuffer> source; uint64_t at; uint32_t count; bool restarts, queued; TzBuffer copy; };
    std::deque<Widened> widened;
    size_t widenNext = 0;
    // The next pass's draws of pipelines taking the last provoking vertex (TzPipeline.provokingLast), their primitives
    // rotated before it began (tezhip_mtl_rotate): each with what it was made from (the index source's storage, or nil
    // for vertices from `first`; its first byte and width; the count; the draw's type; whether strips restart; its
    // instances, base vertex and first instance), its 32-bit list and, where restarts made its count the GPU's, its
    // indexed draw's arguments; the first a draw may take next (rotated_draw_of).
    struct Rotated {
        id<MTLBuffer> source; uint64_t at; uint32_t width, count, first, type; bool restarts; uint32_t instances; int32_t baseVertex;
        uint32_t firstInstance; TzBuffer copy; uint32_t listed; id<MTLBuffer> args; uint64_t argsBase;
    };
    std::deque<Rotated> rotated;
    size_t rotateNext = 0;
    // The next pass's transform feedback session: its counters in the pass's scratch (each slot's written bytes,
    // then the primitives generated and written), set as it begins (tezhip_mtl_xfb_begin).
    TzBuffer xfbCounters = {};
    // The next pass's tessellated draws, their kernels run before it began
    // (tezhip_mtl_tess_prepare): each one's records and factors (at `base`), its draw (rumi.msl's
    // RumiTessDraw), and its patches over its instances; the next to draw.
    struct TessDraw { uint32_t first, count; int32_t baseVertex; uint32_t firstInstance, instances, patches, indexWidth, indexBytes,
                      pointsOffset, patchesOffset, factorsOffset, totalsOffset, placesOffset, coordsOffset, primitivesOffset, controlPoints; };
    // An indirect command's job (tezhip_mtl_tess_prepare_indirect) has its draws' `count`, their
    // converted parameters at `base` (256 bytes a draw), each one's `region` of records and
    // factors after them, and where in a region the tessellator's totals lie (a geometry stage
    // after tessellation).
    struct TessJob { id<MTLBuffer> scratch; uint64_t base; TessDraw draw; uint32_t total, count; uint64_t region, totals; };
    std::vector<TessJob> tessJobs;
    size_t tessNext = 0;
    // The next pass's private scratch (pass_scratch), which its kernels write before it begins and
    // its draws read: the block being filled and the bytes used. A pass takes blocks of its own,
    // so no pass's kernels wait on an earlier pass's reads; the jobs and the command buffer keep
    // them. Every block the batch took returns to the device's pool once its command buffer
    // completes (tezhip_encode_batch).
    id<MTLBuffer> scratchBlock = nil;
    uint64_t scratchUsed = 0;
    ScratchPool *scratchPool = nullptr;
    std::vector<id<MTLBuffer>> scratchTaken;
};

// The serial fence's wait as an encoder begins and update as it ends (Encoder::serial).
static constexpr MTLRenderStages serial_stages = MTLRenderStageVertex | MTLRenderStageFragment | MTLRenderStageObject | MTLRenderStageMesh;
static inline void serial_wait_render(Encoder *e, id<MTLRenderCommandEncoder> r) {
    if (e->serial && r) [[unlikely]] [r waitForFence:e->serial beforeStages:serial_stages];
}
static inline void serial_update_render(Encoder *e, id<MTLRenderCommandEncoder> r) {
    if (e->serial && r) [[unlikely]] [r updateFence:e->serial afterStages:serial_stages];
}
__attribute__((always_inline)) static inline void serial_wait_compute(Encoder *e, id<MTLComputeCommandEncoder> c) {
    if (e->serial && c) [[unlikely]] [c waitForFence:e->serial];
}
__attribute__((always_inline)) static inline void serial_update_compute(Encoder *e, id<MTLComputeCommandEncoder> c) {
    if (e->serial && c) [[unlikely]] [c updateFence:e->serial];
}
static inline void serial_wait_blit(Encoder *e, id<MTLBlitCommandEncoder> b) {
    if (e->serial && b) [[unlikely]] [b waitForFence:e->serial];
}
static inline void serial_update_blit(Encoder *e, id<MTLBlitCommandEncoder> b) {
    if (e->serial && b) [[unlikely]] [b updateFence:e->serial];
}

// The vertex stage's resources: the bound pipeline's vertex function's, or its mesh function's
// (binds outside the hot path: pass words, pulled vertex buffers).
static inline void stage_buffer(Encoder *e, id<MTLBuffer> buffer, NSUInteger offset, NSUInteger index) {
    if (e->mesh) [[unlikely]] {
        [e->render setMeshBuffer:buffer offset:offset atIndex:index];
        if (e->object) [e->render setObjectBuffer:buffer offset:offset atIndex:index];
    } else
        [e->render setVertexBuffer:buffer offset:offset atIndex:index];
}
static inline void stage_bytes(Encoder *e, const void *bytes, NSUInteger length, NSUInteger index) {
    if (e->mesh) [[unlikely]] {
        [e->render setMeshBytes:bytes length:length atIndex:index];
        if (e->object) [e->render setObjectBytes:bytes length:length atIndex:index];
    } else
        [e->render setVertexBytes:bytes length:length atIndex:index];
}

// The device's scratch for a pass with queries (see TzVisibility), grown to `bytes` if needed.
static bool visibility_for(TzVisibility *v, id<MTLDevice> device, uint64_t bytes, id<MTLBuffer> __strong *buffer,
                           id<MTLFence> __strong *fence) {
    std::lock_guard<std::mutex> lock(v->lock);
    @autoreleasepool {
        if (!v->fence)
            v->fence = [device newFence];
        if (!v->buffer || v->buffer.length < bytes) {
            v->buffer = [device newBufferWithLength:std::max<uint64_t>(bytes, 4096) options:MTLResourceStorageModeShared];
            if (v->buffer) memset(v->buffer.contents, 0, v->buffer.length);
        }
    }
    *buffer = v->buffer;
    *fence = v->fence;
    return v->buffer && v->fence;
}
// Zero is never a pass id, so a new set is not resident in any pass.
std::atomic<uint64_t> next_pass{1};

struct PipelineState {
    uint32_t sets, dynamicViewport, dynamicScissor;
    TzRect scissor;
    uint32_t vertexSets, vertexBase, vertexPush, fragmentPush;
    uint64_t dynamicBindings;
    uint32_t dynamicStages;
    // How vertex buffers bind: bit 0 when the vertex function pulls its attributes
    // (TzPipeline::pullsVertices; tezhip_mtl_bind_vertex_bounded), bit 1 with their strides
    // (TzPipeline::dynamicStrides; tezhip_mtl_bind_vertex_strided), bit 2 to a geometry
    // pipeline's mesh function (TzPipeline::mesh), bit 3 for a tessellation pipeline, whose
    // kernel binds them (TzPipeline::tess).
    uint32_t vertexMode;
    // Where each dynamic binding's offsets start among them when one is an array, else 0
    // (TzPipeline::dynamicStarts).
    uint32_t dynamicStarts;
};
}

static void set_depth_bias(Encoder *e, const float *bias);
// A 3D texture's depth slices stand in for layers: a packet's layer is their z.
static void slice_of(id<MTLTexture> texture, uint32_t layer, NSUInteger *slice, NSUInteger *z) {
    const bool three = texture.textureType == MTLTextureType3D;
    *slice = three ? 0 : layer;
    *z = three ? layer : 0;
}
static bool raster_default(const Encoder *e);
static void set_depth_bounds(Encoder *e, float least, float most);

// Scratch blocks a device's command buffers have finished with (pass_scratch), kept for reuse up
// to scratch_pool_limit bytes: a frame's tessellated draws and indirect conversions take blocks of
// up to tens of MiB, which allocating anew every frame would cost.
namespace {
struct ScratchPool {
    id<MTLDevice> device;
    std::mutex lock;
    std::vector<id<MTLBuffer>> blocks;
    uint64_t bytes = 0;
};
}
static const uint64_t scratch_pool_limit = uint64_t(64) << 20;
static std::mutex scratch_pools_mutex;
// A deque, so a pool's address stays valid when another device's is added.
static std::deque<ScratchPool> scratch_pools;
static ScratchPool *scratch_pool(id<MTLDevice> device) {
    std::lock_guard<std::mutex> hold(scratch_pools_mutex);
    for (auto &pool : scratch_pools)
        if (pool.device == device) return &pool;
    scratch_pools.emplace_back();
    scratch_pools.back().device = device;
    return &scratch_pools.back();
}
// A pooled block of at least `size` bytes and at most four times that, or nil.
static id<MTLBuffer> take_scratch(ScratchPool *pool, uint64_t size) {
    std::lock_guard<std::mutex> hold(pool->lock);
    size_t best = pool->blocks.size();
    for (size_t k = 0; k < pool->blocks.size(); ++k) {
        const uint64_t length = pool->blocks[k].length;
        if (length >= size && length <= 4 * size && (best == pool->blocks.size() || length < pool->blocks[best].length))
            best = k;
    }
    if (best == pool->blocks.size())
        return nil;
    id<MTLBuffer> block = pool->blocks[best];
    pool->blocks.erase(pool->blocks.begin() + ptrdiff_t(best));
    pool->bytes -= block.length;
    return block;
}
static void give_scratch(ScratchPool *pool, const std::vector<id<MTLBuffer>> &blocks) {
    std::lock_guard<std::mutex> hold(pool->lock);
    for (id<MTLBuffer> block : blocks) {
        if (pool->bytes + block.length > scratch_pool_limit)
            continue;
        pool->blocks.push_back(block);
        pool->bytes += block.length;
    }
}

// The batch is opaque here; Yugo replay reads its spans and resolver.
extern "C" int32_t tezhip_metal_replay_batch(Encoder *, const void *);
int32_t tezhip_encode_batch(id<MTLCommandBuffer> buffer, const void *batch, TzAddressed *addressed, id<MTLFence> serial,
                           id<MTLCommandBuffer> __strong *last) {
    Encoder encoder{buffer};
    encoder.serial = serial;
    std::vector<id<MTLResource>> snapshot;
    encoder.registry = addressed;
    if (addressed && addressed->count.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> held(addressed->lock);
        snapshot.assign(addressed->buffers.begin(), addressed->buffers.end());
        snapshot.insert(snapshot.end(), addressed->structures.begin(), addressed->structures.end());
        encoder.addressed = snapshot.data();
        encoder.addressedCount = uint32_t(snapshot.size());
    }
    const int32_t result = tezhip_metal_replay_batch(&encoder, batch);
    // The scratch the batch took returns to the pool once the GPU is done with it (its last command
    // buffer, where a timestamp copy split it: tezhip_mtl_copy_timestamp_results).
    if (!result && !encoder.scratchTaken.empty()) [[unlikely]] {
        ScratchPool *pool = encoder.scratchPool;
        const std::vector<id<MTLBuffer>> blocks = std::move(encoder.scratchTaken);
        [encoder.command addCompletedHandler:^(id<MTLCommandBuffer>) { give_scratch(pool, blocks); }];
    }
    if (!result && encoder.landing) [[unlikely]]
        tezhip_landing_push(std::move(encoder.landing), encoder.command);
    if (last)
        *last = encoder.command;
    return result;
}
// Sets a pass's depth and stencil resolves into `target` by `modes`
// (tz::Attachments::depth_resolve_modes): depth by sample 0, the minimum or the maximum,
// stencil by sample 0; an aspect resolving none stores as `depth_ops` says.
static void resolve_depth(MTLRenderPassDescriptor *desc, const TzAttachment &target, uint32_t modes, uint32_t view,
                          uint32_t depth_ops) {
    const uint32_t depth_mode = modes & 0xff, stencil_mode = (modes >> 8) & 0xff;
    if (depth_mode) {
        desc.depthAttachment.resolveTexture = target.image->texture;
        desc.depthAttachment.resolveLevel = target.level;
        desc.depthAttachment.resolveSlice = target.slice + view;
        desc.depthAttachment.storeAction = ((depth_ops >> 2) & 1) ? MTLStoreActionStoreAndMultisampleResolve : MTLStoreActionMultisampleResolve;
        desc.depthAttachment.depthResolveFilter = depth_mode == 4 ? MTLMultisampleDepthResolveFilterMin
            : depth_mode == 8 ? MTLMultisampleDepthResolveFilterMax : MTLMultisampleDepthResolveFilterSample0;
    }
    if (stencil_mode) {
        desc.stencilAttachment.resolveTexture = target.image->texture;
        desc.stencilAttachment.resolveLevel = target.level;
        desc.stencilAttachment.resolveSlice = target.slice + view;
        desc.stencilAttachment.storeAction = ((depth_ops >> 5) & 1) ? MTLStoreActionStoreAndMultisampleResolve : MTLStoreActionMultisampleResolve;
        desc.stencilAttachment.stencilResolveFilter = MTLMultisampleStencilResolveFilterSample0;
    }
}


// `depth_clear` holds the depth clear value's bits, and `depth_ops` packs the depth load
// (bits 0-1) and store (bit 2) actions, the stencil load (3-4) and store (5) actions, and
// the stencil clear value (8-15), numbered as for color. `load`, `store` and `rgba` are
// color attachment 0's; `extra` holds attachments 1 to 7's, six words each (the clear
// color's four, then load and store), for those whose bit (1 << n) `extra_mask` sets.
// `view` is the view a multiview subpass's pass renders: every attachment's layer and its
// resolve's are that many past the targets' own, and shaders read it (0 otherwise).
extern "C" uint32_t tezhip_mtl_begin_pass(Encoder *e, const TzPass *pass, uint32_t load, uint32_t store,
                                     const float *rgba, TzExtent *extent, uint32_t depth_clear, uint32_t depth_ops,
                                     const uint32_t *extra, uint32_t extra_mask, const TzQueries *queries, uint32_t view) {
    if (!pass || pass->count > 8 || (pass->depth.image && !pass->depth.image->texture))
        return 0;
    e->drawnResolves.clear();
    MTLRenderPassDescriptor *desc = [MTLRenderPassDescriptor renderPassDescriptor];
    // A pass with occlusion queries counts into the device's scratch (see TzVisibility): a slot
    // for each query, and some for queries resumed after attachment clears. The previous pass
    // with queries left none of this set (tezhip_mtl_finish_queries).
    if (queries) {
        e->visibilityPool = queries;
        e->visibilityNext = 0;
        // At least all that Metal's offsets reach (256 KiB), as another pool's queries may count too.
        e->visibilityCapacity = std::max(2 * queries->count + 256, 32768u);
        if (!queries->visibility ||
            !visibility_for(queries->visibility, e->command.device, 8ull * e->visibilityCapacity, &e->visibility, &e->visibilityFence))
            return 0;
        desc.visibilityResultBuffer = e->visibility;
        // A pass the GPU renders in parts would restart reset results, losing counts.
        if (@available(macOS 26.0, *)) desc.visibilityResultType = MTLVisibilityResultTypeAccumulate;
    }
    bool any = pass->depth.image != nullptr;
    e->colorCount = pass->count;
    for (uint32_t i = 0; i < 8; ++i) {
        const TzAttachment &target = pass->colors[i];
        e->colorFormats[i] = MTLPixelFormatInvalid;
        if (i >= pass->count || !target.image)
            continue;
        if (!target.image->texture || (i != 0 && (!extra || !(extra_mask & (1u << i)))))
            return 0;
        uint32_t words[4];
        uint32_t color_load = load, color_store = store;
        if (i == 0) {
            memcpy(words, rgba, sizeof words);
        } else {
            const uint32_t *values = extra + 6 * (i - 1);
            memcpy(words, values, sizeof words);
            color_load = values[4];
            color_store = values[5];
        }
        if (color_load > 2 || color_store > 1)
            return 0;
        auto attachment = desc.colorAttachments[i];
        attachment.texture = target.image->texture;
        attachment.level = target.level;
        // A 3D texture's layers are depth planes (a layered pass covers them from the first).
        if (target.image->texture.textureType == MTLTextureType3D)
            attachment.depthPlane = target.slice + view;
        else
            attachment.slice = target.slice + view;
        attachment.loadAction = (MTLLoadAction)color_load;
        attachment.storeAction = (MTLStoreAction)color_store;
        // A multisampled slot resolves into its resolve image as the pass ends, keeping
        // its own samples only when stored.
        const TzAttachment &resolve = pass->resolves[i];
        // An integer format keeps its samples, resolved drawn when the pass ends.
        if (resolve.image && tezhip_color_format(target.image->texture.pixelFormat).integer) {
            attachment.storeAction = MTLStoreActionStore;
            for (uint32_t layer = 0; layer < pass->layers; ++layer)
                e->drawnResolves.push_back({target.image->texture, resolve.image->texture, uint32_t(target.slice + view + layer),
                                            resolve.level, resolve.slice + view + layer});
        } else if (resolve.image) {
            attachment.resolveTexture = resolve.image->texture;
            attachment.resolveLevel = resolve.level;
            // A 3D resolve image's slices are depth planes, as its attachment's are.
            if (resolve.image->texture.textureType == MTLTextureType3D)
                attachment.resolveDepthPlane = resolve.slice + view;
            else
                attachment.resolveSlice = resolve.slice + view;
            attachment.storeAction = color_store ? MTLStoreActionStoreAndMultisampleResolve : MTLStoreActionMultisampleResolve;
        }
        attachment.clearColor = clear_color(target.image->texture.pixelFormat, words);
        e->colorFormats[i] = target.image->texture.pixelFormat;
        any = true;
    }
    // A pass without attachments renders over its targets' size, at their sample count.
    if (!any) {
        if (pass->width == 0 || pass->height == 0)
            return 0;
        desc.renderTargetWidth = pass->width;
        desc.renderTargetHeight = pass->height;
        desc.defaultRasterSampleCount = pass->samples;
    }
    // A layered pass covers its attachments' layers from each one's slice.
    if (pass->layers > 1)
        desc.renderTargetArrayLength = pass->layers;
    // An emulated 8x pass: four of D3D's standard 8x positions (1/16 pixel offsets from the centre).
    if (pass->positions == 1 || pass->positions == 2) {
        static const int pattern[8][2] = {{1, -3}, {-1, 3}, {5, 1}, {-3, -5}, {-5, 5}, {-7, -1}, {3, 7}, {7, -7}};
        MTLSamplePosition positions[4];
        for (int k = 0; k < 4; ++k) {
            const int *p = pattern[(pass->positions - 1) * 4 + k];
            positions[k] = MTLSamplePositionMake(0.5f + p[0] / 16.0f, 0.5f + p[1] / 16.0f);
        }
        [desc setSamplePositions:positions count:4];
    }
    if (pass->depth.image) {
        float depth;
        memcpy(&depth, &depth_clear, sizeof depth);
        // A stencil-only attachment (Stencil8) is the stencil attachment alone.
        if (tezhip_has_depth(pass->depth.image->texture.pixelFormat)) {
            desc.depthAttachment.texture = pass->depth.image->texture;
            desc.depthAttachment.level = pass->depth.level;
            desc.depthAttachment.slice = pass->depth.slice + view;
            desc.depthAttachment.loadAction = (MTLLoadAction)(depth_ops & 3);
            desc.depthAttachment.storeAction = (MTLStoreAction)((depth_ops >> 2) & 1);
            desc.depthAttachment.clearDepth = tezhip_depth_clear(pass->depth.image->texture.pixelFormat, depth);
        }
        if (pass->stencil) {
            desc.stencilAttachment.texture = pass->depth.image->texture;
            desc.stencilAttachment.level = pass->depth.level;
            desc.stencilAttachment.slice = pass->depth.slice + view;
            desc.stencilAttachment.loadAction = (MTLLoadAction)((depth_ops >> 3) & 3);
            desc.stencilAttachment.storeAction = (MTLStoreAction)((depth_ops >> 5) & 1);
            desc.stencilAttachment.clearStencil = (depth_ops >> 8) & 0xff;
        }
        // A multisampled depth attachment resolves depth, stencil or both into its resolve
        // image as the pass ends, keeping its own samples only when stored.
        if (pass->depthResolve.image)
            resolve_depth(desc, pass->depthResolve, pass->depthResolveModes, view, depth_ops);
    }
    *extent = {pass->width, pass->height};
    e->render = [e->command renderCommandEncoderWithDescriptor:desc];
    serial_wait_render(e, e->render);
    if (queries && e->render)
        [e->render waitForFence:e->visibilityFence beforeStages:MTLRenderStageVertex];
    if (e->addressedCount) [[unlikely]]
        [e->render useResources:e->addressed count:e->addressedCount usage:MTLResourceUsageRead | MTLResourceUsageWrite
                         stages:MTLRenderStageVertex | MTLRenderStageFragment];
    e->depthStencil = nil;
    e->fill = MTLTriangleFillModeFill;
    e->clip = MTLDepthClipModeClip;
    e->depthBias[0] = e->depthBias[1] = e->depthBias[2] = 0;
    e->encoderBounds[0] = 0;
    e->encoderBounds[1] = 1;
    e->rasterDefault = true;
    e->pipeline = nullptr;
    e->depthKeySet = 0;
    e->rasterSet = 0;
    e->discarding = false;
    e->dynamicBiasSet = false;
    e->sampleMask = 0xffffffff;
    e->view = view;
    e->wordsSent = 0;
    e->vertexBound = 0;
    e->mesh = false;
    e->object = false;
    e->meshGrid = 0;
    e->objectGrid = 0;
    e->residentStages = MTLRenderStageVertex | MTLRenderStageFragment;
    e->layers = pass->layers;
    e->depthFormat = pass->depth.image ? pass->depth.image->texture.pixelFormat : MTLPixelFormatInvalid;
    e->samples = pass->depth.image ? pass->depth.image->texture.sampleCount : pass->samples;
    for (uint32_t i = 0; i < pass->count; ++i)
        if (pass->colors[i].image) e->samples = pass->colors[i].image->texture.sampleCount;
    e->visibilityDrawSamples = uint64_t(pass->width) * pass->height * e->samples * std::max(pass->layers, 1u);
    e->visibilityCounted = 0;
    e->pass = next_pass.fetch_add(1, std::memory_order_relaxed);
    return e->render != nil;
}
// Whether two attachments are the same subresources through views of one format (each its texture or a view of it), and
// whether they share any; `layers` and `others` the layers their passes cover.
static bool attachment_place(const TzAttachment &a, id<MTLTexture> *root, NSUInteger *level, NSUInteger *slice) {
    if (!a.image || !a.image->texture)
        return false;
    id<MTLTexture> texture = a.image->texture;
    *root = texture.parentTexture ? texture.parentTexture : texture;
    *level = a.level + (texture.parentTexture ? texture.parentRelativeLevel : 0);
    *slice = a.slice + (texture.parentTexture ? texture.parentRelativeSlice : 0);
    return true;
}
static bool same_attachment(const TzAttachment &a, const TzAttachment &b) {
    id<MTLTexture> ra, rb;
    NSUInteger la, lb, sa, sb;
    if (!attachment_place(a, &ra, &la, &sa) || !attachment_place(b, &rb, &lb, &sb))
        return !a.image && !b.image;
    return ra == rb && la == lb && sa == sb && a.image->texture.pixelFormat == b.image->texture.pixelFormat;
}
static bool overlapping(const TzAttachment &a, uint32_t layers, const TzAttachment &b, uint32_t others) {
    id<MTLTexture> ra, rb;
    NSUInteger la, lb, sa, sb;
    return attachment_place(a, &ra, &la, &sa) && attachment_place(b, &rb, &lb, &sb) && ra == rb && la == lb &&
           sa < sb + std::max(others, 1u) && sb < sa + std::max(layers, 1u);
}
// Which attachment of `next` the clearing pass `clear` (one color attachment, or depth and stencil) clears whole: its color
// slot, 8 for depth and stencil; -1 for none, -2 when it clears part of one or another view of it.
extern "C" int32_t tezhip_mtl_clears_attachment(const TzPass *clear, const TzPass *next) {
    if (!clear || !next || clear->count > 1 || (clear->count == 1) == (clear->depth.image != nullptr))
        return -2;
    const bool color = clear->count == 1;
    const TzAttachment &target = color ? clear->colors[0] : clear->depth;
    if (!target.image || clear->resolves[0].image || clear->depthResolve.image || clear->positions != next->positions)
        return -2;
    const bool alike = std::max(clear->layers, 1u) == std::max(next->layers, 1u) && clear->width == next->width && clear->height == next->height;
    int32_t found = -1;
    for (uint32_t i = 0; i <= 8; ++i) {
        const TzAttachment &other = i == 8 ? next->depth : next->colors[i];
        if ((i < 8 && i >= next->count) || !other.image || !overlapping(target, clear->layers, other, next->layers))
            continue;
        if (!alike || color != (i < 8) || !same_attachment(target, other) || (i == 8 && clear->stencil != next->stencil) || found >= 0)
            return -2;
        found = int32_t(i);
    }
    return found;
}
// The image the clearing pass `clear` clears, nil for none; and whether `image` is that image or shares its texture.
extern "C" const TzImage *tezhip_mtl_cleared_image(const TzPass *clear) {
    return !clear ? nullptr : clear->count ? clear->colors[0].image : clear->depth.image;
}
extern "C" uint32_t tezhip_mtl_clears_image(const TzPass *clear, const TzImage *image) {
    TzAttachment other;
    other.image = const_cast<TzImage *>(image);
    id<MTLTexture> cleared, named;
    NSUInteger level, slice;
    return !attachment_place(clear->count ? clear->colors[0] : clear->depth, &cleared, &level, &slice) ||
           !attachment_place(other, &named, &level, &slice) || cleared == named;
}
// Whether `next` renders to exactly what `open` does, resolving nothing.
extern "C" uint32_t tezhip_mtl_same_pass(const TzPass *open, const TzPass *next) {
    if (!open || !next || open->count > 8 || open->count != next->count || open->width != next->width || open->height != next->height ||
        std::max(open->layers, 1u) != std::max(next->layers, 1u) || open->positions != next->positions || open->stencil != next->stencil ||
        open->depthResolve.image || next->depthResolve.image || !same_attachment(open->depth, next->depth))
        return 0;
    for (uint32_t i = 0; i < open->count; ++i)
        if (open->resolves[i].image || next->resolves[i].image || !same_attachment(open->colors[i], next->colors[i]))
            return 0;
    return 1;
}
// The state a new pass's encoder starts with, given to one that goes on as the next pass (tezhip_mtl_same_pass): what this
// file keeps of it is as tezhip_mtl_begin_pass leaves it. Pipelines and packets set the rest before draws read it.
extern "C" void tezhip_mtl_continue_pass(Encoder *e) {
    if (!e->rasterDefault) {
        [e->render setTriangleFillMode:MTLTriangleFillModeFill];
        [e->render setDepthClipMode:MTLDepthClipModeClip];
        [e->render setDepthBias:0 slopeScale:0 clamp:0];
        e->fill = MTLTriangleFillModeFill;
        e->clip = MTLDepthClipModeClip;
        e->depthBias[0] = e->depthBias[1] = e->depthBias[2] = 0;
        set_depth_bounds(e, 0, 1);
        e->rasterDefault = true;
    }
    e->pipeline = nullptr;
    e->depthKeySet = 0;
    e->rasterSet = 0;
    e->discarding = false;
    e->dynamicBiasSet = false;
    e->sampleMask = 0xffffffff;
    e->wordsSent = 0;
}
// Clears level `level`, layer `layer` of `image` as a pass of its own: `values` holds the
// color's float bits, or for a depth image the depth's bits and the stencil, and
// `aspects` which of depth (bit 0) and stencil (bit 1) to clear. No other encoder is open.
extern "C" uint32_t tezhip_mtl_clear_image(Encoder *e, const TzImage *image, const uint32_t *values, uint32_t level,
                                       uint32_t layer, uint32_t depth, uint32_t aspects) {
    if (!image || !image->texture || e->render || e->blit || e->compute || level >= image->texture.mipmapLevelCount)
        return 0;
    MTLRenderPassDescriptor *desc = [MTLRenderPassDescriptor renderPassDescriptor];
    const MTLPixelFormat format = image->texture.pixelFormat;
    if (const uint32_t block = depth ? 0 : tezhip_block_bytes(format)) {
        // Block formats render nowhere. Vulkan has no clear for them either, so only zeros are taken: their blocks
        // are copied from a buffer of zeros.
        if (values[0] | values[1] | values[2] | values[3])
            return 0;
        const TzExtent side = tezhip_block_size(format);
        const NSUInteger width = std::max<NSUInteger>(image->texture.width >> level, 1);
        const NSUInteger height = std::max<NSUInteger>(image->texture.height >> level, 1);
        const NSUInteger row = (width + side.width - 1) / side.width * block, size = row * ((height + side.height - 1) / side.height);
        id<MTLBuffer> zeros = [e->command.device newBufferWithLength:size options:MTLResourceStorageModePrivate];
        id<MTLBlitCommandEncoder> blit = zeros ? [e->command blitCommandEncoder] : nil;
        if (!blit)
            return 0;
        serial_wait_blit(e, blit);
        [blit fillBuffer:zeros range:NSMakeRange(0, size) value:0];
        NSUInteger slice, z;
        slice_of(image->texture, layer, &slice, &z);
        [blit copyFromBuffer:zeros sourceOffset:0 sourceBytesPerRow:row sourceBytesPerImage:size sourceSize:MTLSizeMake(width, height, 1)
                   toTexture:image->texture destinationSlice:slice destinationLevel:level destinationOrigin:MTLOriginMake(0, 0, z)];
        serial_update_blit(e, blit);
        [blit endEncoding];
        return 1;
    }
    if (!depth) {
        auto attachment = desc.colorAttachments[0];
        attachment.texture = image->texture;
        attachment.level = level;
        NSUInteger slice, z;
        slice_of(image->texture, layer, &slice, &z);
        attachment.slice = slice;
        attachment.depthPlane = z;
        attachment.loadAction = MTLLoadActionClear;
        attachment.storeAction = MTLStoreActionStore;
        attachment.clearColor = clear_color(format, values);
    } else {
        float clear_depth;
        memcpy(&clear_depth, values, sizeof clear_depth);
        const bool stencil = tezhip_has_stencil(format);
        // Metal clears or keeps each aspect of a combined texture; a Stencil8 one is stencil alone.
        if (tezhip_has_depth(format)) {
            desc.depthAttachment.texture = image->texture;
            desc.depthAttachment.level = level;
            desc.depthAttachment.slice = layer;
            desc.depthAttachment.loadAction = aspects & 1 ? MTLLoadActionClear : MTLLoadActionLoad;
            desc.depthAttachment.storeAction = MTLStoreActionStore;
            desc.depthAttachment.clearDepth = tezhip_depth_clear(format, clear_depth);
        }
        if (stencil) {
            desc.stencilAttachment.texture = image->texture;
            desc.stencilAttachment.level = level;
            desc.stencilAttachment.slice = layer;
            desc.stencilAttachment.loadAction = aspects & 2 ? MTLLoadActionClear : MTLLoadActionLoad;
            desc.stencilAttachment.storeAction = MTLStoreActionStore;
            desc.stencilAttachment.clearStencil = values[1] & 0xff;
        }
    }
    id<MTLRenderCommandEncoder> clear = [e->command renderCommandEncoderWithDescriptor:desc];
    if (!clear)
        return 0;
    serial_wait_render(e, clear);
    serial_update_render(e, clear);
    [clear endEncoding];
    return 1;
}
// With no encoder open: a command buffer's set (`set`) or reset of `event`, reached once the
// work encoded before it completes.
extern "C" void tezhip_mtl_change_event(Encoder *e, TzEvent *event, uint32_t set) {
    [e->command encodeSignalEvent:event->shared value:event->change(set != 0)];
}
// With no encoder open: the work encoded after this waits for `event` to be set, by its latest
// change in queue order (a set already encoded or made), or else by its next set.
extern "C" void tezhip_mtl_wait_event(Encoder *e, TzEvent *event) {
    const uint64_t last = event->last.load();
    [e->command encodeWaitForEvent:event->shared value:last % 2 ? last : last + 3];
}
static uint32_t resolve_drawn(Encoder *e, id<MTLTexture> src, uint32_t from, id<MTLTexture> dst, uint32_t level, uint32_t slice,
                              uint32_t sx, uint32_t sy, uint32_t x, uint32_t y, uint32_t width, uint32_t height, bool pair = false);
// Query `k` of the pass's counts in every slot from its first to the last taken.
static inline void close_slots(Encoder *e, uint32_t k) {
    e->visibilityQueries[k].count = e->visibilityNext - e->visibilityQueries[k].first;
}
// The open queries count on in the pass's next slot, which it has.
static inline void next_slot(Encoder *e) {
    e->visibilityCounted = 0;
    [e->render setVisibilityResultMode:e->visibilityMode offset:8ull * e->visibilityNext++];
}
extern "C" void tezhip_mtl_end_pass(Encoder *e) {
    if (e->visibilityPool) {
        [e->render updateFence:e->visibilityFence afterStages:MTLRenderStageFragment];
        e->visibilityMode = MTLVisibilityResultModeDisabled;
        for (uint32_t k : e->visibilityOpen) close_slots(e, k);
        e->visibilityOpen.clear();
        e->visibilityPrecise = 0;
    }
    serial_update_render(e, e->render);
    [e->render endEncoding];
    e->render = nil;
    if (!e->meshJobs.empty()) [[unlikely]] {
        e->meshJobs.clear();
        e->meshNext = 0;
    }
    if (!e->taskJobs.empty()) [[unlikely]] {
        e->taskJobs.clear();
        e->taskNext = 0;
    }
    if (!e->countJobs.empty()) [[unlikely]] {
        e->countJobs.clear();
        e->countNext = 0;
    }
    if (!e->countCopies.empty()) [[unlikely]]
        e->countCopies.clear();
    if (!e->conditionJobs.empty()) [[unlikely]] {
        e->conditionJobs.clear();
        e->conditionNext = 0;
    }
    if (!e->widened.empty()) [[unlikely]] {
        e->widened.clear();
        e->widenNext = 0;
    }
    if (!e->rotated.empty()) [[unlikely]] {
        e->rotated.clear();
        e->rotateNext = 0;
    }
    e->xfbCounters = {};
    if (!e->tessJobs.empty()) [[unlikely]] {
        e->tessJobs.clear();
        e->tessNext = 0;
    }
    if (e->scratchBlock) [[unlikely]] {
        e->scratchBlock = nil;
        e->scratchUsed = 0;
    }
    if (!e->drawnResolves.empty()) [[unlikely]] {
        for (const auto &d : e->drawnResolves)
            resolve_drawn(e, d.source, d.from, d.target, d.level, d.slice, 0, 0, 0, 0, uint32_t(d.source.width),
                          uint32_t(d.source.height));
        e->drawnResolves.clear();
    }
}
// Kernels for the transfers Metal's blit encoder lacks: filling with a 32-bit word, and
// writing words the encoder passes inline; and a fragment function discarding every
// fragment, for pipelines culling both faces. Compiled once per device, on first use.
static const char *utility_source = R"(
#include <metal_stdlib>
using namespace metal;
kernel void tezhip_fill(device uint *dst [[buffer(0)]], constant uint &value [[buffer(1)]], constant uint &count [[buffer(2)]],
                       uint i [[thread_position_in_grid]]) { if (i < count) dst[i] = value; }
kernel void tezhip_update(device uint *dst [[buffer(0)]], constant uint *words [[buffer(1)]], constant uint &count [[buffer(2)]],
                         uint i [[thread_position_in_grid]]) { if (i < count) dst[i] = words[i]; }
// D3D12's count buffers and predication (recording's indirect_args): command k's words from
// `input` to `output`, zeros past the count or when the predicate skips it.
struct IndirectArgs { uint input, output, stride, words, commands, count, predicate, op; };
kernel void tezhip_indirect_args(device uint *scratch [[buffer(0)]], constant IndirectArgs &a [[buffer(1)]],
                                uint k [[thread_position_in_grid]]) {
    if (k >= a.commands) return;
    bool keep = a.count == 0xffffffffu || k < scratch[a.count];
    if (a.predicate != 0xffffffffu) {
        bool zero = (scratch[a.predicate] | scratch[a.predicate + 1]) == 0u;
        keep = keep && (a.op == 0u ? !zero : zero);
    }
    // words: the count, and in its high 16 bits the output's stride (0: the count).
    uint n = a.words & 0xffffu, m = (a.words >> 16) != 0u ? a.words >> 16 : n;
    for (uint w = 0; w < n; ++w) scratch[a.output + k * m + w] = keep ? scratch[a.input + k * a.stride + w] : 0u;
}
// D3D11's predicated draws (recording's indirect_args with a query pool): command k's words from `input` to `output`,
// zeros where the sum of its queries skips it. After its 5 words: its first query, their count, and whether zero keeps it.
kernel void tezhip_predicate_args(device uint *scratch [[buffer(0)]], constant IndirectArgs &a [[buffer(1)]],
                                 device const ulong *results [[buffer(2)]], constant uint &total [[buffer(3)]],
                                 uint k [[thread_position_in_grid]]) {
    if (k >= a.commands) return;
    device const uint *in = scratch + a.input + k * a.stride;
    bool any = false;
    for (uint q = 0; q < in[6] && !any; ++q) any = results[(in[5] + q) % total] != 0;
    bool keep = any == (in[7] == 0u);
    for (uint w = 0; w < a.words; ++w) scratch[a.output + k * a.words + w] = keep ? in[w] : 0u;
}
fragment void tezhip_discard() { discard_fragment(); }
// A pipeline without a fragment stage's (Vulkan's), whose fragments still test and write depth
// and stencil; its color slots are written by none (write masks of none).
fragment void tezhip_silent() {}
// The vertex stage of a discarding draw whose own a capture ran: every vertex outside the clip volume.
vertex float4 tezhip_unrun() { return float4(2, 2, 2, 1); }
// After a pass with occlusion queries: query i's scratch slots added to its count in the pool
// and zeroed, and, when it ended in the pass, its availability.
struct QuerySlots { uint query, first, count, ends; };
kernel void tezhip_sum_queries(device ulong *scratch [[buffer(0)]], device ulong *words [[buffer(1)]],
                              constant QuerySlots *queries [[buffer(2)]], constant uint &total [[buffer(3)]],
                              constant uint &count [[buffer(4)]], uint i [[thread_position_in_grid]]) {
    if (i >= count) return;
    ulong sum = 0;
    // Each slot is zeroed for the next pass, which adds to it; after every sum where queries shared slots (ends' bit 2).
    bool shared = (queries[i].ends & 4u) != 0u;
    for (uint k = 0; k < queries[i].count; ++k) {
        sum += scratch[queries[i].first + k];
        if (!shared) scratch[queries[i].first + k] = 0;
    }
    // A query started over in the pass (ends' bit 1) takes the sum alone.
    words[queries[i].query] = (queries[i].ends & 2u) != 0u ? sum : words[queries[i].query] + sum;
    if ((queries[i].ends & 1u) != 0u) words[total + queries[i].query] = 1;
}
// vkCmdCopyQueryPoolResults: query first + i's result (32 or 64 bits by VK_QUERY_RESULT_64_BIT)
// and, with WITH_AVAILABILITY, its availability, at byte stride * i of `dst`; an unavailable
// query's result only with PARTIAL. `words` holds the results, then from `total` on the
// availability words.
kernel void tezhip_copy_queries(device const ulong *words [[buffer(0)]], device uint *dst [[buffer(1)]],
                               constant uint4 &p [[buffer(2)]], constant uint &total [[buffer(3)]],
                               uint i [[thread_position_in_grid]]) {
    const uint first = p.x, count = p.y, stride = p.z, flags = p.w;
    if (i >= count) return;
    // A stream query pool's queries (bit 17): two values a query, words 2q and 2q + 1, available by word 2q's.
    const uint per = (flags & 0x20000u) != 0 ? 2u : 1u;
    const uint q = per * (first + i);
    const ulong value = words[q];
    // Timestamps (bit 16): a sample not yet landed (0, or Metal's error value) is unavailable.
    const bool available = words[total + q] != 0 && ((flags & 0x10000u) == 0 || (value != 0 && value != ~0ul));
    device uint *at = dst + i * (stride / 4);
    const bool wide = (flags & 1u) != 0;
    const uint unit = wide ? 2u : 1u;
    if (available || (flags & 8u) != 0)
        for (uint v = 0; v < per; ++v) {
            const ulong w = words[q + v];
            at[v * unit] = uint(w);
            if (wide) at[v * unit + 1] = uint(w >> 32);
        }
    if ((flags & 4u) != 0) {
        at[per * unit] = available ? 1u : 0u;
        if (wide) at[per * unit + 1] = 0u;
    }
}
// A geometry pipeline's indirect draws (tezhip_mtl_mesh_prepare): each of `count` draws' Vulkan
// parameters, `stride` bytes apart, as the mesh function's draw (RumiMeshDraw) at 256 bytes a
// draw, and 64 bytes on its mesh threadgroups (MTLDispatchThreadgroupsIndirectArguments).
// `cap`: the items a draw's threadgroups cover at most (a transform feedback capture's counts' capacity).
struct MeshIndirect { uint count, stride, indexed, width, index_bytes, restart, topology, group, invocations, cap; };
struct MeshDraw { uint first, count; int base_vertex; uint first_instance, instances, primitives, topology, index_width, index_bytes, restart; };
static uint input_primitives(uint t, uint n) {
    switch (t) {
    case 0: return n;
    case 1: return n / 2;
    case 2: return n >= 2 ? n - 1 : 0;
    case 3: return n / 3;
    case 4: case 5: return n >= 3 ? n - 2 : 0;
    case 6: return n / 4;
    case 7: return n >= 4 ? n - 3 : 0;
    case 8: return n / 6;
    case 9: return n >= 6 ? (n - 4) / 2 : 0;
    default: return 0;
    }
}
kernel void tezhip_mesh_indirect(device const uchar *args [[buffer(0)]], device uchar *out [[buffer(1)]],
                                constant MeshIndirect &p [[buffer(2)]], uint d [[thread_position_in_grid]]) {
    if (d >= p.count) return;
    device const uint *a = (device const uint *)(args + ulong(d) * p.stride);
    MeshDraw m;
    m.count = a[0];
    m.instances = a[1];
    m.first = a[2];
    m.base_vertex = p.indexed ? as_type<int>(a[3]) : as_type<int>(a[2]);
    m.first_instance = p.indexed ? a[4] : a[3];
    m.topology = p.topology;
    // A restarting strip with adjacency can start at any vertex: a window at each (rumi_strip_window).
    m.primitives = p.topology == 9 && p.indexed && p.restart ? (m.count >= 6 ? m.count - 5 : 0) : input_primitives(p.topology, m.count);
    m.index_width = p.indexed ? p.width : 0;
    m.index_bytes = p.index_bytes;
    m.restart = p.restart;
    *(device MeshDraw *)(out + ulong(d) * 256) = m;
    const ulong items = min(ulong(m.primitives) * p.invocations * m.instances, ulong(p.cap));
    device uint *grid = (device uint *)(out + ulong(d) * 256 + 64);
    grid[0] = uint(min((items + p.group - 1) / p.group, ulong(0xffffffff)));
    grid[1] = 1;
    grid[2] = 1;
    // The draw's primitives over its instances (+80), which a transform feedback capture's advance reads.
    grid[4] = uint(min(ulong(m.primitives) * m.instances, ulong(0xffffffff)));
}
// Indirect draws of a tessellation pipeline (tezhip_mtl_tess_prepare_indirect), 256 bytes a draw:
// its RumiTessDraw, the kernel's threadgroups (+64), drawPatches' arguments (+128) and, with a
// geometry stage after tessellation, Tezhip's tessellator's threadgroups (+192, 32 patches each),
// every instance's patches drawn as one range, at most `capacity`.
struct TessIndirect { uint count, stride, indexed, inputs, capacity, index_width, index_bytes, points_offset, patches_offset, factors_offset,
                      totals_offset, places_offset, coords_offset, primitives_offset; };
struct TessDraw { uint first, count; int base_vertex; uint first_instance, instances, patches, index_width, index_bytes,
                  points_offset, patches_offset, factors_offset, totals_offset, places_offset, coords_offset, primitives_offset, control_points; };
kernel void tezhip_tess_indirect(device const uchar *args [[buffer(0)]], device uchar *out [[buffer(1)]],
                                constant TessIndirect &p [[buffer(2)]], uint d [[thread_position_in_grid]]) {
    if (d >= p.count) return;
    device const uint *a = (device const uint *)(args + ulong(d) * p.stride);
    TessDraw t;
    t.count = a[0];
    t.instances = a[1];
    t.first = a[2];
    t.base_vertex = p.indexed ? as_type<int>(a[3]) : as_type<int>(a[2]);
    t.first_instance = p.indexed ? a[4] : a[3];
    t.patches = t.count / max(p.inputs, 1u);
    t.index_width = p.indexed ? p.index_width : 0;
    t.index_bytes = p.index_bytes;
    t.points_offset = p.points_offset;
    t.patches_offset = p.patches_offset;
    t.factors_offset = p.factors_offset;
    t.totals_offset = p.totals_offset;
    t.places_offset = p.places_offset;
    t.coords_offset = p.coords_offset;
    t.primitives_offset = p.primitives_offset;
    t.control_points = p.inputs;
    *(device TessDraw *)(out + ulong(d) * 256) = t;
    const uint total = uint(min(ulong(t.patches) * ulong(t.instances), ulong(p.capacity)));
    device uint *grid = (device uint *)(out + ulong(d) * 256 + 64);
    grid[0] = total;
    grid[1] = 1;
    grid[2] = 1;
    device uint *patches = (device uint *)(out + ulong(d) * 256 + 128);
    patches[0] = total;
    patches[1] = 1;
    patches[2] = 0;
    patches[3] = 0;
    device uint *tessellator = (device uint *)(out + ulong(d) * 256 + 192);
    tessellator[0] = (total + 31) / 32;
    tessellator[1] = 1;
    tessellator[2] = 1;
}
// A mesh shading pipeline's indirect draws split into parts (tezhip_mtl_mesh_tasks_prepare): draw d's
// part k (thread d * p.z + k) of p.w workgroups at most, of p.z parts, from its Vulkan workgroup
// counts at `args` (p.y bytes apart, p.x draws): its grid words (the Vulkan grid and its first
// workgroup, Rumi's rumi_group_id) and then its threadgroups (none past the draw's total, which
// p.z parts bound).
// Indirect draws counted by a buffer: the first p.x records of `args`, p.y bytes apart, copied as
// p.z words each (4; 5 with indices; 3 for mesh tasks), those from the count `count` holds on
// zeroed (no vertices, instances or workgroups), so a pass draws p.x records of which those past
// the count draw nothing.
kernel void tezhip_count_copy(device const uchar *args [[buffer(0)]], device const uint *count [[buffer(1)]], device uint *out [[buffer(2)]],
                             constant uint4 &p [[buffer(3)]], uint i [[thread_position_in_grid]]) {
    if (i >= p.x) return;
    device const uint *a = (device const uint *)(args + ulong(i) * p.y);
    const bool live = i < count[0];
    for (uint k = 0; k < p.z; ++k) out[i * p.z + k] = live ? a[k] : 0u;
}
// Conditional rendering's commands (VK_EXT_conditional_rendering; tezhip_mtl_condition_copy): p.x records of p.z words, from
// `args` p.y bytes apart or (p.w bit 0) each the words at `record`, zeroed (no vertices, instances or workgroups) unless the
// 32-bit predicate holds (is not zero; is zero with p.w bit 1) and, with p.w bit 2, the record is below the count `count` holds.
kernel void tezhip_condition_copy(device const uchar *args [[buffer(0)]], device const uint *count [[buffer(1)]], device uint *out [[buffer(2)]],
                                 constant uint4 &p [[buffer(3)]], device const uint *predicate [[buffer(4)]],
                                 constant uint *record [[buffer(5)]], uint i [[thread_position_in_grid]]) {
    if (i >= p.x) return;
    const bool holds = (predicate[0] != 0u) != ((p.w & 2u) != 0u);
    const bool live = holds && ((p.w & 4u) == 0u || i < count[0]);
    device const uint *a = (device const uint *)(args + ulong(i) * p.y);
    for (uint k = 0; k < p.z; ++k) out[i * p.z + k] = !live ? 0u : (p.w & 1u) != 0u ? record[k] : a[k];
}
// 8-bit indices widened to 16 bits (tezhip_mtl_widen_indices): p.x indices from byte p.y of `in`,
// 0xFF made the restart index 0xFFFF where p.z.
kernel void tezhip_widen_indices(device const uchar *in [[buffer(0)]], device ushort *out [[buffer(1)]], constant uint4 &p [[buffer(2)]],
                                uint i [[thread_position_in_grid]]) {
    if (i >= p.x) return;
    const uint v = in[p.y + i];
    out[i] = v == 0xFFu && p.z != 0 ? ushort(0xFFFF) : ushort(v);
}
// A draw's primitives with their last vertex first (tezhip_mtl_rotate; Vulkan's last provoking vertex, Metal's flat
// inputs taking a primitive's first): `count` source indices (width 1, 2 or 4 bytes from byte `at` of `in`) or vertices
// (width 0: first + k), drawn as `type` (MTLPrimitiveType 1-4), written as a 32-bit list of `type`'s class. Each primitive
// keeps Vulkan's vertex order rotated to start at its provoking vertex (so its winding): a list's triangle (a, b, c) as
// (c, a, b), a strip's even one likewise and its odd one, Vulkan's (t, t + 2, t + 1), as (t + 2, t + 1, t); lines reversed.
struct RotateParams { uint count, at, width, type, first, instances; int base_vertex; uint base_instance; };
static inline uint rotate_read(device const uchar *in, constant RotateParams &p, uint k) {
    if (p.width == 0) return p.first + k;
    if (p.width == 1) return in[p.at + k];
    if (p.width == 2) return ((device const ushort *)(in + p.at))[k];
    return ((device const uint *)(in + p.at))[k];
}
// One thread a primitive, without restarts.
kernel void tezhip_rotate_indices(device const uchar *in [[buffer(0)]], device uint *out [[buffer(1)]], constant RotateParams &p [[buffer(2)]],
                                 uint t [[thread_position_in_grid]]) {
    if (p.type >= 3) {
        const uint a = p.type == 3 ? 3 * t : t;
        if (a + 2 >= p.count) return;
        const bool odd = p.type == 4 && (t & 1);
        out[3 * t] = rotate_read(in, p, a + 2);
        out[3 * t + 1] = rotate_read(in, p, odd ? a + 1 : a);
        out[3 * t + 2] = rotate_read(in, p, odd ? a : a + 1);
    } else {
        const uint a = p.type == 1 ? 2 * t : t;
        if (a + 1 >= p.count) return;
        out[2 * t] = rotate_read(in, p, a + 1);
        out[2 * t + 1] = rotate_read(in, p, a);
    }
}
// Strips restarted at the width's all-ones index: one thread walks them, writing the list and then the indexed
// draw's arguments (MTLDrawIndexedPrimitivesIndirectArguments) at `args`.
kernel void tezhip_rotate_restart(device const uchar *in [[buffer(0)]], device uint *out [[buffer(1)]], constant RotateParams &p [[buffer(2)]],
                                 device uint *args [[buffer(3)]], uint t [[thread_position_in_grid]]) {
    if (t != 0) return;
    const uint restart = p.width == 1 ? 0xFFu : p.width == 2 ? 0xFFFFu : 0xFFFFFFFFu;
    uint written = 0, run = 0, before = 0, last = 0;
    for (uint k = 0; k < p.count; ++k) {
        const uint v = rotate_read(in, p, k);
        if (v == restart) { run = 0; continue; }
        if (p.type == 4 && run >= 2) {
            const bool odd = (run - 2) & 1;
            out[written] = v;
            out[written + 1] = odd ? last : before;
            out[written + 2] = odd ? before : last;
            written += 3;
        } else if (p.type == 2 && run >= 1) {
            out[written] = v;
            out[written + 1] = last;
            written += 2;
        }
        before = last;
        last = v;
        run += 1;
    }
    args[0] = written;
    args[1] = p.instances;
    args[2] = 0;
    args[3] = uint(p.base_vertex);
    args[4] = p.base_instance;
}
// Transform feedback: a vertex stage's capture of restarting strips and fans (`type` 2 line strips, 4 triangle
// strips, 10 those in GL's order (triangle i (i + i % 2, i + 1 - i % 2, i + 2)), 5 triangle fans, 7 line strips with
// adjacency, 9 triangle strips with adjacency; the rotate kernels' RotateParams), one thread walking them: from
// word 16 of `out`, the list of each primitive's indices in Vulkan's order (a strip's triangle i (i, i + 1 + i % 2,
// i + 2 - i % 2), line i (i, i + 1); a fan's triangle i (i + 1, i + 2, its run's first); an adjacent strip's line i its
// middle two, (i + 1, i + 2)), restarts dropped; at word 0 the capture kernel's RumiMeshDraw for that list (32-bit
// indices, no restart), at 10 its threadgroups of 64 threads, a thread a record, at 13 the primitives over the
// instances, which the advance reads.
kernel void tezhip_xfb_unroll(device const uchar *in [[buffer(0)]], device uint *out [[buffer(1)]], constant RotateParams &p [[buffer(2)]],
                              uint t [[thread_position_in_grid]]) {
    if (t != 0) return;
    const uint restart = p.width == 1 ? 0xFFu : p.width == 2 ? 0xFFFFu : 0xFFFFFFFFu;
    device uint *list = out + 16;
    uint written = 0, run = 0, before = 0, last = 0, first = 0;
    for (uint k = 0; k < p.count; ++k) {
        const uint v = rotate_read(in, p, k);
        if (v == restart) { run = 0; continue; }
        if (run == 0) first = v;
        if (p.type == 10 && run >= 2) {
            const bool odd = (run - 2) & 1;
            list[written] = odd ? last : before;
            list[written + 1] = odd ? before : last;
            list[written + 2] = v;
            written += 3;
        } else if (p.type == 4 && run >= 2) {
            const bool odd = (run - 2) & 1;
            list[written] = before;
            list[written + 1] = odd ? v : last;
            list[written + 2] = odd ? last : v;
            written += 3;
        } else if (p.type == 5 && run >= 2) {
            list[written] = last;
            list[written + 1] = v;
            list[written + 2] = first;
            written += 3;
        } else if (p.type == 2 && run >= 1) {
            list[written] = last;
            list[written + 1] = v;
            written += 2;
        } else if (p.type == 7 && run >= 3) {
            list[written] = before;
            list[written + 1] = last;
            written += 2;
        } else if (p.type == 9 && run >= 5 && (run & 1) != 0) {
            // Triangle j of the strip, complete at its sixth vertex: (2j, 2j + 2, 2j + 4), the first two swapped where odd.
            const bool odd = ((run - 5) / 2) & 1;
            list[written] = rotate_read(in, p, odd ? k - 3 : k - 5);
            list[written + 1] = rotate_read(in, p, odd ? k - 5 : k - 3);
            list[written + 2] = last; // vertex k - 1
            written += 3;
        }
        before = last;
        last = v;
        run += 1;
    }
    const bool triangles = p.type == 4 || p.type == 5 || p.type == 9 || p.type == 10;
    const uint n = triangles ? 3 : 2, primitives = written / n;
    out[0] = 0;
    out[1] = written;
    out[2] = uint(p.base_vertex);
    out[3] = p.base_instance;
    out[4] = p.instances;
    out[5] = primitives;
    out[6] = triangles ? 3u : 1u;
    out[7] = 4;
    out[8] = 4 * written;
    out[9] = 0;
    out[10] = uint((ulong(primitives) * p.instances * n + 63) / 64);
    out[11] = 1;
    out[12] = 1;
    out[13] = primitives * p.instances;
}
// Transform feedback: a session's counters zeroed (each slot's written bytes), and one word copied (a slot's counter
// loaded from a counter buffer at its begin, or stored at its end).
kernel void tezhip_xfb_clear(device uint *counters [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i < 8) counters[i] = 0; }
// A stream query (its words 2q and 2q + 1) or a primitives-generated query (its word q) begins (its words and
// availability zeroed) or ends (made available). p: its first word, the pool's words, begin, its words.
kernel void tezhip_xfb_query(device ulong *words [[buffer(0)]], constant uint4 &p [[buffer(1)]], uint i [[thread_position_in_grid]]) {
    if (i != 0) return;
    for (uint w = 0; w < p.w; ++w) {
        if (p.z != 0) words[p.x + w] = 0;
        words[p.y + p.x + w] = p.z != 0 ? 0 : 1;
    }
}
kernel void tezhip_xfb_copy(device const uint *from [[buffer(0)]], device uint *to [[buffer(1)]], uint i [[thread_position_in_grid]]) {
    if (i == 0) to[0] = from[0];
}
// After a draw's capture: on each of its streams, the buffers it writes advanced by the primitives that fit in all of
// them (as the kernel wrote them). p: the primitives' vertices, the draw's primitives over its instances, the buffers
// written (bit b), the streams, each buffer's stream (buffer b's in bits 2b and 2b + 1), each stream's open stream
// query (its word 2q in the pool bound at 4 + s, ~0 for none; counting the stream's written and generated primitives)
// and open primitives-generated query (its word q in the pool bound at 8 + s, ~0 for none; counting the stream's
// generated primitives), then each buffer's stride and bytes from its bound offset. A geometry stage's primitives
// (`primitives` ~0) are the sums its counts made (tezhip_xfb_sum's totals, stream s's at `total` + s); a vertex stage's
// are stream 0's. Counting alone (no session; tezhip_mtl_xfb_capture's), no buffer is written and no stream query open.
struct XfbAdvance { uint n, primitives, buffers, streams, buffer_streams; uint queries[4]; uint generated[4]; uint strides[4]; uint sizes[4]; };
kernel void tezhip_xfb_advance(device uint *counters [[buffer(0)]], constant XfbAdvance &p [[buffer(1)]], device const uint *total [[buffer(3)]],
                               device ulong *q0 [[buffer(4)]], device ulong *q1 [[buffer(5)]], device ulong *q2 [[buffer(6)]],
                               device ulong *q3 [[buffer(7)]], device ulong *g0 [[buffer(8)]], device ulong *g1 [[buffer(9)]],
                               device ulong *g2 [[buffer(10)]], device ulong *g3 [[buffer(11)]], uint i [[thread_position_in_grid]]) {
    if (i != 0) return;
    for (uint s = 0; s < p.streams; ++s) {
        const uint primitives = p.primitives == ~0u ? total[s] : p.primitives;
        ulong fit = primitives;
        for (uint b = 0; b < 4; ++b) {
            if (!((p.buffers >> b) & 1u) || ((p.buffer_streams >> (2 * b)) & 3u) != s) continue;
            const ulong record = ulong(p.n) * ulong(p.strides[b]);
            fit = min(fit, p.sizes[b] > counters[b] ? ulong(p.sizes[b] - counters[b]) / record : 0ul);
        }
        for (uint b = 0; b < 4; ++b)
            if (((p.buffers >> b) & 1u) && ((p.buffer_streams >> (2 * b)) & 3u) == s) counters[b] += uint(fit) * p.n * p.strides[b];
        if (p.queries[s] != ~0u) {
            device ulong *queries = s == 0 ? q0 : s == 1 ? q1 : s == 2 ? q2 : q3;
            queries[p.queries[s]] += fit;
            queries[p.queries[s] + 1] += primitives;
        }
        if (p.generated[s] != ~0u) {
            device ulong *generated = s == 0 ? g0 : s == 1 ? g1 : s == 2 ? g2 : g3;
            generated[p.generated[s]] += primitives;
        }
    }
}
// A geometry stage's capture between its passes: on each of p.y streams, each of p.x invocations' primitives made its
// first (an exclusive sum; stream s's counts from s * p.x), the stream's total after all streams' counts (at
// p.y * p.x + s). A threadgroup of xfb_sum_threads a stream, each thread a run of its counts: its run summed, the
// runs' sums scanned in threadgroup memory, then its run's firsts written from its own start. Its buffers at the
// capture kernel's indices its second pass binds again (the draw's 19 and the capture's 21), the others (push
// constants, vertex buffers, sets) kept for it.
constant constexpr uint xfb_sum_threads = 256;
// With p.z, only the counts of the invocations that ran (the tessellator's primitives, at `totals` + 1, times p.w), at
// most p.x, are summed: the stride stays p.x.
kernel void tezhip_xfb_sum(device uint *all [[buffer(21)]], constant uint4 &p [[buffer(19)]], device const uint *totals [[buffer(20)]],
                           uint t [[thread_index_in_threadgroup]], uint stream [[threadgroup_position_in_grid]]) {
    threadgroup uint sums[xfb_sum_threads];
    const uint stride = p.x, count = p.z ? uint(min(ulong(totals[1]) * p.w, ulong(stride))) : stride;
    device uint *counts = all + stream * stride;
    const uint run = (count + xfb_sum_threads - 1) / xfb_sum_threads;
    const uint first = min(t * run, count), last = min(first + run, count);
    uint sum = 0;
    for (uint k = first; k < last; ++k)
        sum += counts[k];
    sums[t] = sum;
    // An inclusive scan of the runs' sums (Hillis and Steele: log2 of the threads' steps).
    for (uint step = 1; step < xfb_sum_threads; step <<= 1) {
        threadgroup_barrier(mem_flags::mem_threadgroup);
        const uint before = t >= step ? sums[t - step] : 0u;
        threadgroup_barrier(mem_flags::mem_threadgroup);
        sums[t] += before;
    }
    uint at = sums[t] - sum;
    for (uint k = first; k < last; ++k) {
        const uint here = counts[k];
        counts[k] = at;
        at += here;
    }
    if (t == xfb_sum_threads - 1)
        all[p.y * stride + stream] = sums[t];
}
// A draw from a transform feedback counter (vkCmdDrawIndirectByteCountEXT): its VkDrawIndirectCommand (as
// MTLDrawPrimitivesIndirectArguments lays it out), its vertices the counter less the bias over the stride. p: instances,
// first instance, bias, stride.
kernel void tezhip_xfb_byte_count(device const uint *counter [[buffer(0)]], device uint *out [[buffer(1)]], constant uint4 &p [[buffer(2)]],
                                  uint i [[thread_position_in_grid]]) {
    if (i != 0) return;
    const uint bytes = counter[0];
    out[0] = bytes > p.z ? (bytes - p.z) / max(p.w, 1u) : 0u;
    out[1] = p.x;
    out[2] = 0;
    out[3] = p.y;
}
// A tessellation pipeline's capture: its threadgroups of 64 threads, a thread a corner or invocation (p.x a
// primitive) of each primitive Tezhip's tessellator made (its totals' [1]), at most p.y threads, as
// dispatchThreadgroupsWithIndirectBuffer reads them.
kernel void tezhip_xfb_groups(device const uint *totals [[buffer(0)]], device uint *groups [[buffer(1)]], constant uint2 &p [[buffer(2)]],
                              uint i [[thread_position_in_grid]]) {
    if (i != 0) return;
    groups[0] = uint((min(ulong(totals[1]) * p.x, ulong(p.y)) + 63) / 64);
    groups[1] = 1;
    groups[2] = 1;
}
kernel void tezhip_mesh_tasks_split(device const uchar *args [[buffer(0)]], device uint *out [[buffer(1)]], constant uint4 &p [[buffer(2)]],
                                   uint i [[thread_position_in_grid]]) {
    if (i >= p.x * p.z) return;
    const uint d = i / p.z, k = i % p.z;
    device const uint *a = (device const uint *)(args + ulong(d) * p.y);
    const ulong total = min(ulong(a[0]) * ulong(a[1]) * ulong(a[2]), ulong(p.z) * ulong(p.w));
    const ulong first = ulong(k) * ulong(p.w);
    device uint *o = out + 8 * i;
    o[0] = a[0];
    o[1] = a[1];
    o[2] = a[2];
    o[3] = uint(first);
    o[4] = total > first ? uint(min(total - first, ulong(p.w))) : 0u;
    o[5] = 1;
    o[6] = 1;
    o[7] = 0;
}
// An indirect ray tracing launch (tezhip_mtl_trace_rays): its RumiLaunch at `out` (the binding
// table's regions, p's first 24 words, then the VkTraceRaysIndirectCommandKHR's width, height and
// depth at `args`, none past maxRayDispatchInvocationCount, 2^30 rays; then p's word 24, the ray
// flags its traces add), and at 112 bytes the threadgroups covering it, each of p's last 3 words'
// threads.
//
// With p's word 28 2 (vkCmdTraceRaysIndirect2KHR), the regions are the command's too
// (VkTraceRaysIndirectCommand2KHR: raygen's address and size, then miss, hit and callable's
// address, size and stride, then width, height and depth; read a word at a time, the command being
// 4-byte aligned).
kernel void tezhip_trace_indirect(device const uint *args [[buffer(0)]], device uint *out [[buffer(1)]],
                                 constant uint *p [[buffer(2)]]) {
    uint3 size;
    if (p[28] == 2) {
        // Each region's address, stride and size (RumiLaunch's order) from the command's words.
        const uint from[12] = {0, 1, 1, 2, 4, 3, 5, 7, 6, 8, 10, 9};
        for (uint k = 0; k < 12; ++k) {
            out[2 * k] = args[2 * from[k]];
            out[2 * k + 1] = args[2 * from[k] + 1];
        }
        size = uint3(args[22], args[23], args[24]);
    } else {
        for (uint k = 0; k < 24; ++k) out[k] = p[k];
        size = uint3(args[0], args[1], args[2]);
    }
    if (ulong(size.x) * ulong(size.y) * ulong(size.z) > (1ul << 30)) size = uint3(0);
    const uint3 local = uint3(p[25], p[26], p[27]);
    out[24] = size.x;
    out[25] = size.y;
    out[26] = size.z;
    out[27] = p[24];
    out[28] = size.x / local.x + (size.x % local.x != 0);
    out[29] = size.y / local.y + (size.y % local.y != 0);
    out[30] = size.z / local.z + (size.z % local.z != 0);
}
)";
struct Utilities { id<MTLDevice> device; id<MTLComputePipelineState> fill, update, queries, sums, meshIndirect, tessIndirect, traceIndirect, indirectArgs, predicateArgs, taskSplit, countCopy, widenIndices, rotateIndices, rotateRestart, xfbClear, xfbCopy, xfbAdvance, xfbQuery, xfbSum, xfbGroups, xfbUnroll, xfbByteCount, conditionCopy; id<MTLFunction> discard, silent, unrun; };
static std::mutex utilities_mutex;
// A deque, so a pointer handed out stays valid when another device's entry is added.
static std::deque<Utilities> utilities;
static const Utilities *utility_pipelines(id<MTLDevice> device) {
    std::lock_guard<std::mutex> lock(utilities_mutex);
    for (const auto &u : utilities)
        if (u.device == device) return &u;
    @autoreleasepool {
        NSError *error = nil;
        id<MTLLibrary> library = tezhip_metal_library(device, @(utility_source), &error);
        if (!library) return nullptr;
        id<MTLComputePipelineState> fill =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_fill"] error:&error];
        id<MTLComputePipelineState> update =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_update"] error:&error];
        id<MTLComputePipelineState> queries =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_copy_queries"] error:&error];
        id<MTLComputePipelineState> sums =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_sum_queries"] error:&error];
        id<MTLComputePipelineState> meshIndirect =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_mesh_indirect"] error:&error];
        id<MTLComputePipelineState> tessIndirect =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_tess_indirect"] error:&error];
        id<MTLComputePipelineState> traceIndirect =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_trace_indirect"] error:&error];
        id<MTLComputePipelineState> indirectArgs =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_indirect_args"] error:&error];
        id<MTLComputePipelineState> predicateArgs =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_predicate_args"] error:&error];
        id<MTLComputePipelineState> taskSplit =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_mesh_tasks_split"] error:&error];
        id<MTLComputePipelineState> countCopy =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_count_copy"] error:&error];
        id<MTLComputePipelineState> widenIndices =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_widen_indices"] error:&error];
        id<MTLComputePipelineState> rotateIndices =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_rotate_indices"] error:&error];
        id<MTLComputePipelineState> rotateRestart =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_rotate_restart"] error:&error];
        id<MTLComputePipelineState> xfbClear =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_xfb_clear"] error:&error];
        id<MTLComputePipelineState> xfbCopy =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_xfb_copy"] error:&error];
        id<MTLComputePipelineState> xfbAdvance =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_xfb_advance"] error:&error];
        id<MTLComputePipelineState> xfbQuery =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_xfb_query"] error:&error];
        id<MTLComputePipelineState> xfbSum =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_xfb_sum"] error:&error];
        id<MTLComputePipelineState> xfbGroups =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_xfb_groups"] error:&error];
        id<MTLComputePipelineState> xfbUnroll =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_xfb_unroll"] error:&error];
        id<MTLComputePipelineState> xfbByteCount =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_xfb_byte_count"] error:&error];
        id<MTLComputePipelineState> conditionCopy =
            [device newComputePipelineStateWithFunction:[library newFunctionWithName:@"tezhip_condition_copy"] error:&error];
        id<MTLFunction> discard = [library newFunctionWithName:@"tezhip_discard"];
        id<MTLFunction> silent = [library newFunctionWithName:@"tezhip_silent"], unrun = [library newFunctionWithName:@"tezhip_unrun"];
        if (!fill || !update || !queries || !sums || !meshIndirect || !tessIndirect || !traceIndirect || !indirectArgs || !predicateArgs || !taskSplit ||
            !countCopy || !widenIndices || !rotateIndices || !rotateRestart || !xfbClear || !xfbCopy || !xfbAdvance || !xfbQuery || !xfbSum || !xfbGroups || !xfbUnroll || !xfbByteCount || !conditionCopy || !discard || !silent || !unrun)
            return nullptr;
        utilities.push_back({device, fill, update, queries, sums, meshIndirect, tessIndirect, traceIndirect, indirectArgs, predicateArgs, taskSplit, countCopy,
            widenIndices, rotateIndices, rotateRestart, xfbClear, xfbCopy, xfbAdvance, xfbQuery, xfbSum, xfbGroups, xfbUnroll, xfbByteCount, conditionCopy, discard,
            silent, unrun});
        return &utilities.back();
    }
}
id<MTLFunction> tezhip_discard_function(id<MTLDevice> device) {
    const Utilities *u = utility_pipelines(device);
    return u ? u->discard : nil;
}
id<MTLFunction> tezhip_silent_function(id<MTLDevice> device) {
    const Utilities *u = utility_pipelines(device);
    return u ? u->silent : nil;
}
id<MTLFunction> tezhip_unrun_function(id<MTLDevice> device) {
    const Utilities *u = utility_pipelines(device);
    return u ? u->unrun : nil;
}
// Clears of a pass's attachments within a rectangle (vkCmdClearAttachments), drawn as one
// triangle over a viewport that is the rectangle: the vertex stage writes the depth as z,
// and the fragment stage the color's words to every color slot as that slot's numbers,
// of which the pipeline's write masks keep the slot cleared. A pipeline's attachment
// formats must be the pass's, so pipelines are made per device for each pass's formats,
// cleared slot and depth-stencil writes, on first use, with a library for each pattern
// of float, signed and unsigned slots, and depth-stencil states for each choice of depth
// and stencil writes.
// As the shaders' ClearValues (the layered clear's first layer after the depth), which
// uint4's 16-byte alignment pads to 32 bytes.
struct ClearValues { uint32_t color[4]; float depth; uint32_t layer; uint32_t padding[2]; };
static_assert(sizeof(ClearValues) == 32, "ClearValues must match the clear shaders' struct");
// The clear shaders for `kinds`, one character per color slot: 'f' float, 'i' signed,
// 'u' unsigned, '-' unused.
static std::string clear_source(const std::string &kinds) {
    std::string source = R"(#include <metal_stdlib>
using namespace metal;
struct ClearValues { uint4 color; float depth; uint layer; };
struct ClearVertex { float4 position [[position]]; };
vertex ClearVertex tezhip_clear_vertex(uint id [[vertex_id]], constant ClearValues &v [[buffer(0)]]) {
    const float2 corner = float2((id << 1) & 2, id & 2);
    return { float4(corner * 2.0 - 1.0, v.depth, 1.0) };
}
// In a layered pass, an instance per layer from v.layer.
struct LayeredClearVertex { float4 position [[position]]; uint layer [[render_target_array_index]]; };
vertex LayeredClearVertex tezhip_clear_layered_vertex(uint id [[vertex_id]], uint instance [[instance_id]],
                                                     constant ClearValues &v [[buffer(0)]]) {
    const float2 corner = float2((id << 1) & 2, id & 2);
    return { float4(corner * 2.0 - 1.0, v.depth, 1.0), v.layer + instance };
}
)";
    if (kinds.find_first_not_of('-') == std::string::npos)
        return source;
    std::string fields, writes;
    for (size_t i = 0; i < kinds.size(); ++i) {
        if (kinds[i] == '-')
            continue;
        const char *type = kinds[i] == 'f' ? "float4" : kinds[i] == 'i' ? "int4" : "uint4";
        const std::string n = std::to_string(i);
        fields += std::string("    ") + type + " c" + n + " [[color(" + n + ")]];\n";
        writes += "    o.c" + n + " = as_type<" + type + ">(v.color);\n";
    }
    return source + "struct ClearColors {\n" + fields + "};\n" +
           "fragment ClearColors tezhip_clear_fragment(constant ClearValues &v [[buffer(0)]]) {\n    ClearColors o;\n" + writes +
           "    return o;\n}\n";
}
struct Clears {
    id<MTLDevice> device;
    std::unordered_map<std::string, id<MTLLibrary>> libraries;
    std::unordered_map<std::string, id<MTLRenderPipelineState>> pipelines;
    // Indexed by depth write (bit 0) and stencil write (bit 1).
    id<MTLDepthStencilState> states[4];
};
static std::mutex clears_mutex;
static std::deque<Clears> clears;
// The clear pipeline for an encoder's pass writing color slot `slot` (8 for none), and the
// depth-stencil state for `writes`; false on failure.
static bool clear_objects(const Encoder *e, uint32_t slot, uint32_t writes, id<MTLRenderPipelineState> *pipeline,
                          id<MTLDepthStencilState> *state) {
    id<MTLDevice> device = e->command.device;
    std::string kinds, key;
    for (uint32_t i = 0; i < e->colorCount; ++i) {
        const MTLPixelFormat format = e->colorFormats[i];
        const TzColorFormat kind = tezhip_color_format(format);
        kinds += format == MTLPixelFormatInvalid ? '-' : !kind.integer ? 'f' : kind.sign ? 'i' : 'u';
        key += std::to_string(uint32_t(format)) + ",";
    }
    // Layered passes take the layered vertex function.
    const bool layered = e->layers > 1;
    key += "|" + std::to_string(uint32_t(e->depthFormat)) + "|" + std::to_string(slot) + "|" + std::to_string(e->samples) +
           (layered ? "|layered" : "");
    std::lock_guard<std::mutex> lock(clears_mutex);
    Clears *entry = nullptr;
    for (auto &c : clears)
        if (c.device == device) entry = &c;
    @autoreleasepool {
        if (!entry) {
            clears.push_back({device, {}, {}, {}});
            entry = &clears.back();
        }
        if (!entry->states[writes]) {
            auto desc = [MTLDepthStencilDescriptor new];
            desc.depthCompareFunction = MTLCompareFunctionAlways;
            desc.depthWriteEnabled = (writes & 1) != 0;
            if (writes & 2) {
                auto face = [MTLStencilDescriptor new];
                face.stencilCompareFunction = MTLCompareFunctionAlways;
                face.depthStencilPassOperation = MTLStencilOperationReplace;
                face.stencilFailureOperation = MTLStencilOperationReplace;
                face.depthFailureOperation = MTLStencilOperationReplace;
                face.readMask = face.writeMask = 0xff;
                desc.frontFaceStencil = desc.backFaceStencil = face;
            }
            entry->states[writes] = [device newDepthStencilStateWithDescriptor:desc];
            if (!entry->states[writes]) return false;
        }
        auto found = entry->pipelines.find(key);
        if (found == entry->pipelines.end()) {
            auto library = entry->libraries.find(kinds);
            if (library == entry->libraries.end()) {
                NSError *error = nil;
                id<MTLLibrary> made = tezhip_metal_library(device, @(clear_source(kinds).c_str()), &error);
                if (!made) return false;
                library = entry->libraries.emplace(kinds, made).first;
            }
            auto desc = [MTLRenderPipelineDescriptor new];
            desc.vertexFunction = [library->second newFunctionWithName:layered ? @"tezhip_clear_layered_vertex" : @"tezhip_clear_vertex"];
            if (layered)
                desc.inputPrimitiveTopology = MTLPrimitiveTopologyClassTriangle;
            desc.fragmentFunction = [library->second newFunctionWithName:@"tezhip_clear_fragment"];
            for (uint32_t i = 0; i < e->colorCount; ++i) {
                desc.colorAttachments[i].pixelFormat = e->colorFormats[i];
                desc.colorAttachments[i].writeMask = i == slot ? MTLColorWriteMaskAll : MTLColorWriteMaskNone;
            }
            if (tezhip_has_depth(e->depthFormat))
                desc.depthAttachmentPixelFormat = e->depthFormat;
            if (tezhip_has_stencil(e->depthFormat))
                desc.stencilAttachmentPixelFormat = e->depthFormat;
            desc.rasterSampleCount = e->samples;
            NSError *error = nil;
            id<MTLRenderPipelineState> made = [device newRenderPipelineStateWithDescriptor:desc error:&error];
            if (!made) return false;
            found = entry->pipelines.emplace(key, made).first;
        }
        *pipeline = found->second;
        *state = entry->states[writes];
        return true;
    }
}
// Clears the open pass's attachments within `rect`: `aspects` bit 0 color attachment
// `slot`, to the words values[0..3]; bit 1 the depth, to values[4]'s bits; bit 2 the
// stencil, to values[5]; in the layers bits 8-19 and 20-31 of `aspects` name (the first,
// and the count less one), which a pass of one layer has as layer 0. It leaves the encoder's pipeline, depth-stencil state, stencil
// reference, cull mode, viewport, scissor and buffer 0 of both stages changed: replay
// binds its own again before the next draw. The encoder's tracked depth-stencil state, fill
// mode and depth bias (filled, without bias for the clear) are updated, so binding restores
// the pipeline's; replay sets dynamic depth bias, blend constants and stencil references
// again itself. A conditional clear (VK_EXT_conditional_rendering) draws as `indirect` says: its prepared copy of {3, the
// layer count, 0, 0} (tezhip_mtl_condition_copy), zeros where the predicate failed; null for any other clear.
extern "C" uint32_t tezhip_mtl_clear_attachments(Encoder *e, const uint32_t *values, uint32_t packed, const TzRect *rect,
                                              uint32_t slot, const TzBuffer *indirect) {
    const uint32_t aspects = packed & 0xff, first_layer = (packed >> 8) & 0xfff, layer_count = (packed >> 20) + 1;
    const bool color = aspects & 1;
    if (!e->render || aspects == 0 || aspects > 7 || first_layer >= e->layers || layer_count > e->layers - first_layer ||
        (color && (slot >= e->colorCount || e->colorFormats[slot] == MTLPixelFormatInvalid)) ||
        ((aspects & 2) && !tezhip_has_depth(e->depthFormat)) || ((aspects & 4) && !tezhip_has_stencil(e->depthFormat)))
        return 0;
    id<MTLRenderPipelineState> pipeline = nil;
    id<MTLDepthStencilState> state = nil;
    if (!clear_objects(e, color ? slot : 8, (aspects >> 1) & 3, &pipeline, &state))
        return 0;
    ClearValues clear = {};
    memcpy(clear.color, values, sizeof clear.color);
    memcpy(&clear.depth, &values[4], sizeof clear.depth);
    clear.depth = tezhip_depth_clear(e->depthFormat, clear.depth);
    clear.layer = first_layer;
    id<MTLRenderCommandEncoder> r = e->render;
    [r setRenderPipelineState:pipeline];
    [r setDepthStencilState:state];
    e->depthStencil = state;
    [r setStencilReferenceValue:values[5] & 0xff];
    [r setCullMode:MTLCullModeNone];
    if (e->fill != MTLTriangleFillModeFill) {
        [r setTriangleFillMode:MTLTriangleFillModeFill];
        e->fill = MTLTriangleFillModeFill;
    }
    const float no_bias[3] = {0, 0, 0};
    if (memcmp(e->depthBias, no_bias, sizeof no_bias) != 0)
        set_depth_bias(e, no_bias);
    set_depth_bounds(e, 0, 1);
    e->rasterDefault = raster_default(e);
    [r setViewport:{double(rect->x), double(rect->y), double(rect->width), double(rect->height), 0.0, 1.0}];
    [r setScissorRect:{NSUInteger(rect->x), NSUInteger(rect->y), NSUInteger(rect->width), NSUInteger(rect->height)}];
    [r setVertexBytes:&clear length:sizeof clear atIndex:0];
    [r setFragmentBytes:&clear length:sizeof clear atIndex:0];
    // An attachment clear is no draw of the application's: an open occlusion query leaves it
    // out, and counts on in a slot of its own after it.
    const bool counting = e->visibilityMode != MTLVisibilityResultModeDisabled;
    if (counting && e->visibilityNext >= e->visibilityCapacity)
        return 0;
    if (counting)
        [r setVisibilityResultMode:MTLVisibilityResultModeDisabled offset:0];
    if (indirect) [[unlikely]]
        [r drawPrimitives:MTLPrimitiveTypeTriangle indirectBuffer:indirect->storage indirectBufferOffset:indirect->offset];
    else if (e->layers > 1)
        [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3 instanceCount:layer_count];
    else
        [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    if (counting) next_slot(e);
    return 1;
}
// Blits (vkCmdBlitImage) draw one triangle over a viewport that is the destination
// rectangle, in a pass of their own on the destination's level and slice. The fragment
// stage maps its pixel centre back into the source rectangle, in texels, and reads a view
// of the source's level and slice there: the texel it falls in (nearest, and integer
// formats), or a pixel-coordinate sample clamped to the edge (linear). Reads decode sRGB
// and attachment writes encode it, as Vulkan's blits convert. Pipelines are made per
// device for each destination pixel format and fragment function, on first use.
static const char *blit_source = R"(#include <metal_stdlib>
using namespace metal;
// The destination rectangle's top left corner, the source texel coordinate there, the
// source texels per destination pixel along each axis (negative to mirror), and the
// source level's size; for a 3D source, the depth this pass samples and the level's depth.
struct BlitMap { float2 origin; float2 start; float2 scale; float2 size; float z; float depth; };
struct BlitVertex { float4 position [[position]]; };
vertex BlitVertex tezhip_blit_vertex(uint id [[vertex_id]]) {
    const float2 corner = float2((id << 1) & 2, id & 2);
    return { float4(corner * 2.0 - 1.0, 0.0, 1.0) };
}
static float2 source_at(float2 pixel, constant BlitMap &m) { return m.start + (pixel - m.origin) * m.scale; }
static uint2 texel_at(float2 pixel, constant BlitMap &m) { return uint2(clamp(floor(source_at(pixel, m)), float2(0), m.size - 1)); }
fragment float4 tezhip_blit_nearest(BlitVertex in [[stage_in]], texture2d<float> source [[texture(0)]],
                                   constant BlitMap &m [[buffer(0)]]) {
    return source.read(texel_at(in.position.xy, m));
}
fragment float4 tezhip_blit_linear(BlitVertex in [[stage_in]], texture2d<float> source [[texture(0)]],
                                  constant BlitMap &m [[buffer(0)]]) {
    constexpr sampler edge(coord::pixel, filter::linear, address::clamp_to_edge);
    return source.sample(edge, source_at(in.position.xy, m));
}
fragment int4 tezhip_blit_signed(BlitVertex in [[stage_in]], texture2d<int> source [[texture(0)]], constant BlitMap &m [[buffer(0)]]) {
    return source.read(texel_at(in.position.xy, m));
}
fragment uint4 tezhip_blit_unsigned(BlitVertex in [[stage_in]], texture2d<uint> source [[texture(0)]],
                                   constant BlitMap &m [[buffer(0)]]) {
    return source.read(texel_at(in.position.xy, m));
}
// From a 3D level: the slice the pass's depth falls in, or a linear sample at normalized
// coordinates (Metal takes pixel coordinates only in 2D), clamped to the edge.
static uint3 texel3_at(float2 pixel, constant BlitMap &m) {
    return uint3(texel_at(pixel, m), uint(clamp(floor(m.z), 0.0, m.depth - 1)));
}
fragment float4 tezhip_blit3d_nearest(BlitVertex in [[stage_in]], texture3d<float> source [[texture(0)]],
                                     constant BlitMap &m [[buffer(0)]]) {
    return source.read(texel3_at(in.position.xy, m));
}
fragment float4 tezhip_blit3d_linear(BlitVertex in [[stage_in]], texture3d<float> source [[texture(0)]],
                                    constant BlitMap &m [[buffer(0)]]) {
    constexpr sampler edge(filter::linear, address::clamp_to_edge);
    return source.sample(edge, float3(source_at(in.position.xy, m) / m.size, m.z / m.depth));
}
fragment int4 tezhip_blit3d_signed(BlitVertex in [[stage_in]], texture3d<int> source [[texture(0)]],
                                  constant BlitMap &m [[buffer(0)]]) {
    return source.read(texel3_at(in.position.xy, m));
}
fragment uint4 tezhip_blit3d_unsigned(BlitVertex in [[stage_in]], texture3d<uint> source [[texture(0)]],
                                     constant BlitMap &m [[buffer(0)]]) {
    return source.read(texel3_at(in.position.xy, m));
}
// A resolve (vkCmdResolveImage) of part of a multisampled image: the mean of the samples of
// the source texel the pixel maps to, one to one.
fragment float4 tezhip_resolve(BlitVertex in [[stage_in]], texture2d_ms<float> source [[texture(0)]],
                              constant BlitMap &m [[buffer(0)]]) {
    const uint2 at = uint2(source_at(in.position.xy, m));
    const uint samples = source.get_num_samples();
    float4 sum = float4(0.0);
    for (uint i = 0; i < samples; ++i) sum += source.read(at, i);
    return sum / float(samples);
}
// An emulated 8x image's resolve (D3D11's 8x MSAA): the mean of the eight samples of a pair of 4x
// layers, layer 0 holding samples 0 to 3 and layer 1 the rest.
fragment float4 tezhip_resolve_pair(BlitVertex in [[stage_in]], texture2d_ms_array<float> source [[texture(0)]],
                                   constant BlitMap &m [[buffer(0)]]) {
    const uint2 at = uint2(source_at(in.position.xy, m));
    const uint samples = source.get_num_samples();
    float4 sum = float4(0.0);
    for (uint layer = 0; layer < 2; ++layer)
        for (uint i = 0; i < samples; ++i) sum += source.read(at, layer, i);
    return sum / float(2 * samples);
}
// An integer format's resolve takes one sample (sample 0), as Vulkan specifies.
fragment int4 tezhip_resolve_signed(BlitVertex in [[stage_in]], texture2d_ms<int> source [[texture(0)]],
                                   constant BlitMap &m [[buffer(0)]]) {
    return source.read(uint2(source_at(in.position.xy, m)), 0);
}
fragment uint4 tezhip_resolve_unsigned(BlitVertex in [[stage_in]], texture2d_ms<uint> source [[texture(0)]],
                                      constant BlitMap &m [[buffer(0)]]) {
    return source.read(uint2(source_at(in.position.xy, m)), 0);
}
// Depth and stencil blits (nearest; GL's depth-stencil blits): the source texel's depth
// written as the fragment's, its stencil (a stencil view's red) exported as the stencil
// reference the pass replaces with; a multisampled source gives its sample 0.
struct BlitDepth { float depth [[depth(any)]]; };
struct BlitStencil { uint stencil [[stencil]]; };
struct BlitDepthStencil { float depth [[depth(any)]]; uint stencil [[stencil]]; };
fragment BlitDepth tezhip_blit_depth(BlitVertex in [[stage_in]], depth2d<float> source [[texture(0)]], constant BlitMap &m [[buffer(0)]]) {
    return { source.read(texel_at(in.position.xy, m)) };
}
fragment BlitStencil tezhip_blit_stencil(BlitVertex in [[stage_in]], texture2d<uint> stencil [[texture(1)]],
                                        constant BlitMap &m [[buffer(0)]]) {
    return { stencil.read(texel_at(in.position.xy, m)).r };
}
fragment BlitDepthStencil tezhip_blit_depth_stencil(BlitVertex in [[stage_in]], depth2d<float> source [[texture(0)]],
                                                   texture2d<uint> stencil [[texture(1)]], constant BlitMap &m [[buffer(0)]]) {
    const uint2 at = texel_at(in.position.xy, m);
    return { source.read(at), stencil.read(at).r };
}
fragment BlitDepth tezhip_blit_depth_ms(BlitVertex in [[stage_in]], depth2d_ms<float> source [[texture(0)]],
                                       constant BlitMap &m [[buffer(0)]]) {
    return { source.read(texel_at(in.position.xy, m), 0) };
}
fragment BlitStencil tezhip_blit_stencil_ms(BlitVertex in [[stage_in]], texture2d_ms<uint> stencil [[texture(1)]],
                                           constant BlitMap &m [[buffer(0)]]) {
    return { stencil.read(texel_at(in.position.xy, m), 0).r };
}
fragment BlitDepthStencil tezhip_blit_depth_stencil_ms(BlitVertex in [[stage_in]], depth2d_ms<float> source [[texture(0)]],
                                                      texture2d_ms<uint> stencil [[texture(1)]], constant BlitMap &m [[buffer(0)]]) {
    const uint2 at = texel_at(in.position.xy, m);
    return { source.read(at, 0), stencil.read(at, 0).r };
}
)";
struct BlitMap { float origin[2], start[2], scale[2], size[2], z, depth; };
struct Blits {
    id<MTLDevice> device;
    id<MTLLibrary> library;
    // Keyed by destination pixel format << 16 | its sample count << 8 | fragment function (see blit_functions).
    std::unordered_map<uint64_t, id<MTLRenderPipelineState>> pipelines;
    // The depth and stencil blits' states, by aspects written less one (depth, stencil, both).
    id<MTLDepthStencilState> writes[3];
};
// Nearest, linear, signed and unsigned blits from 2D (0-3), the resolve (4), the blits from
// 3D (5-8), the signed and unsigned integer resolves (9, 10), and the depth, stencil and
// depth-stencil blits from single-sampled (11-13) and multisampled (14-16) sources, and an emulated 8x pair's resolve (17).
static const uint32_t blit_depth_functions = 11, blit_resolve_pair = 17;
// A blit pipeline's key bit (with its function) for a color write mask without alpha (GL's RGB formats stored with alpha).
static const uint32_t blit_keep_alpha = 0x80;
static const char *const blit_functions[18] = {"tezhip_blit_nearest", "tezhip_blit_linear", "tezhip_blit_signed", "tezhip_blit_unsigned",
                                               "tezhip_resolve", "tezhip_blit3d_nearest", "tezhip_blit3d_linear", "tezhip_blit3d_signed",
                                               "tezhip_blit3d_unsigned", "tezhip_resolve_signed", "tezhip_resolve_unsigned",
                                               "tezhip_blit_depth", "tezhip_blit_stencil", "tezhip_blit_depth_stencil",
                                               "tezhip_blit_depth_ms", "tezhip_blit_stencil_ms", "tezhip_blit_depth_stencil_ms", "tezhip_resolve_pair"};
static std::mutex blits_mutex;
static std::deque<Blits> blits;
static id<MTLRenderPipelineState> blit_pipeline(id<MTLDevice> device, MTLPixelFormat format, uint32_t function, NSUInteger samples = 1) {
    std::lock_guard<std::mutex> lock(blits_mutex);
    Blits *entry = nullptr;
    for (auto &b : blits)
        if (b.device == device) entry = &b;
    @autoreleasepool {
        if (!entry) {
            NSError *error = nil;
            id<MTLLibrary> library = tezhip_metal_library(device, @(blit_source), &error);
            if (!library) {
                NSLog(@"Tezhip Metal blit library: %@", error);
                return nil;
            }
            blits.push_back({device, library, {}, {}});
            entry = &blits.back();
        }
        const uint64_t key = uint64_t(format) << 16 | uint64_t(samples & 0xff) << 8 | function;
        auto found = entry->pipelines.find(key);
        if (found != entry->pipelines.end())
            return found->second;
        const bool keep_alpha = (function & blit_keep_alpha) != 0;
        function &= ~blit_keep_alpha;
        auto desc = [MTLRenderPipelineDescriptor new];
        // A multisampled destination (GL core's blits into one) takes each value in every sample.
        desc.rasterSampleCount = samples;
        desc.vertexFunction = [entry->library newFunctionWithName:@"tezhip_blit_vertex"];
        desc.fragmentFunction = [entry->library newFunctionWithName:@(blit_functions[function])];
        // A depth or stencil blit's pass attaches both aspects its destination has.
        if (function >= blit_depth_functions && function < blit_resolve_pair) {
            if (format != MTLPixelFormatStencil8)
                desc.depthAttachmentPixelFormat = format;
            if (tezhip_has_stencil(format))
                desc.stencilAttachmentPixelFormat = format;
        } else {
            desc.colorAttachments[0].pixelFormat = format;
            if (keep_alpha)
                desc.colorAttachments[0].writeMask = MTLColorWriteMaskRed | MTLColorWriteMaskGreen | MTLColorWriteMaskBlue;
        }
        NSError *error = nil;
        id<MTLRenderPipelineState> made = [device newRenderPipelineStateWithDescriptor:desc error:&error];
        if (!made) {
            NSLog(@"Tezhip Metal blit pipeline: %@", error);
            return nil;
        }
        entry->pipelines.emplace(key, made);
        return made;
    }
}
// The state a depth or stencil blit writes with (`aspects` bit 0 depth, bit 1 stencil):
// every fragment passes and replaces what it writes, leaving the other aspect.
static id<MTLDepthStencilState> blit_writes(id<MTLDevice> device, uint32_t aspects) {
    std::lock_guard<std::mutex> lock(blits_mutex);
    Blits *entry = nullptr;
    for (auto &b : blits)
        if (b.device == device) entry = &b;
    if (!entry || aspects == 0 || aspects > 3)
        return nil;
    if (entry->writes[aspects - 1])
        return entry->writes[aspects - 1];
    @autoreleasepool {
        auto desc = [MTLDepthStencilDescriptor new];
        desc.depthCompareFunction = MTLCompareFunctionAlways;
        desc.depthWriteEnabled = (aspects & 1) != 0;
        if (aspects & 2) {
            auto face = [MTLStencilDescriptor new];
            face.stencilCompareFunction = MTLCompareFunctionAlways;
            face.depthStencilPassOperation = MTLStencilOperationReplace;
            face.readMask = 0xff;
            face.writeMask = 0xff;
            desc.frontFaceStencil = face;
            desc.backFaceStencil = face;
        }
        entry->writes[aspects - 1] = [device newDepthStencilStateWithDescriptor:desc];
        return entry->writes[aspects - 1];
    }
}
// A depth or stencil blit (nearest): as tezhip_mtl_blit_image's, `aspects` of `src`'s level
// and layer `from` drawn into the same aspects of `dst`'s `to`, both having them (formats
// may differ: GL's depth copies convert); a multisampled source gives each texel's sample
// 0 (GL's depth-stencil resolve). A source shaders cannot read (a renderbuffer's) is first
// copied whole into a readable texture.
static uint32_t blit_depth_stencil(Encoder *e, const TzImage *src, const TzImage *dst, const float *edges, const uint32_t *rect, uint32_t from,
                                   uint32_t to, uint32_t aspects) {
    id<MTLTexture> source = src->texture, target = dst->texture;
    const MTLPixelFormat format = target.pixelFormat, source_format = source.pixelFormat;
    const bool stencil_only = format == MTLPixelFormatStencil8, has_stencil = tezhip_has_stencil(format);
    const bool source_stencil_only = source_format == MTLPixelFormatStencil8, source_stencil = tezhip_has_stencil(source_format);
    const bool ms = source.textureType == MTLTextureType2DMultisample || source.textureType == MTLTextureType2DMultisampleArray;
    if (!tezhip_has_depth(source_format) && !source_stencil)
        return 0;
    if (target.textureType == MTLTextureType3D || ((aspects & 1) && (stencil_only || source_stencil_only)) ||
        ((aspects & 2) && (!has_stencil || !source_stencil)))
        return 0;
    const uint32_t level = ms ? 0 : from & 0xffff, slice = from >> 16, target_level = to & 0xffff;
    if (level >= source.mipmapLevelCount || target_level >= target.mipmapLevelCount)
        return 0;
    const NSUInteger width_at = std::max<NSUInteger>(source.width >> level, 1), height_at = std::max<NSUInteger>(source.height >> level, 1);
    const bool combined = source_stencil && !source_stencil_only;
    id<MTLRenderPipelineState> pipeline =
        blit_pipeline(e->command.device, format, blit_depth_functions + (aspects - 1) + (ms ? 3 : 0), target.sampleCount);
    id<MTLDepthStencilState> writes = pipeline ? blit_writes(e->command.device, aspects) : nil;
    if (!pipeline || !writes)
        return 0;
    @autoreleasepool {
        // The source level and layer as a 2D (or 2D multisample) texture shaders read.
        id<MTLTexture> readable = nil;
        NSUInteger readable_slice = slice, readable_level = level;
        if (!(source.usage & MTLTextureUsageShaderRead) || ((aspects & 2) && combined && !(source.usage & MTLTextureUsagePixelFormatView))) {
            auto desc = [MTLTextureDescriptor new];
            desc.textureType = ms ? MTLTextureType2DMultisample : MTLTextureType2D;
            desc.pixelFormat = source_format;
            desc.width = width_at;
            desc.height = height_at;
            desc.sampleCount = source.sampleCount;
            desc.storageMode = MTLStorageModePrivate;
            desc.usage = MTLTextureUsageShaderRead | ((aspects & 2) && combined ? MTLTextureUsagePixelFormatView : 0);
            readable = [e->command.device newTextureWithDescriptor:desc];
            id<MTLBlitCommandEncoder> b = readable ? [e->command blitCommandEncoder] : nil;
            if (!b)
                return 0;
            serial_wait_blit(e, b);
            [b copyFromTexture:source sourceSlice:slice sourceLevel:level sourceOrigin:MTLOriginMake(0, 0, 0)
                    sourceSize:MTLSizeMake(width_at, height_at, 1) toTexture:readable destinationSlice:0 destinationLevel:0
             destinationOrigin:MTLOriginMake(0, 0, 0)];
            serial_update_blit(e, b);
            [b endEncoding];
            readable_slice = 0;
            readable_level = 0;
        } else {
            readable = source;
        }
        const MTLTextureType view_type = ms ? MTLTextureType2DMultisample : MTLTextureType2D;
        id<MTLTexture> depth_view = (aspects & 1)
            ? [readable newTextureViewWithPixelFormat:source_format textureType:view_type levels:NSMakeRange(readable_level, 1)
                                               slices:NSMakeRange(readable_slice, 1)]
            : nil;
        id<MTLTexture> stencil_view = (aspects & 2)
            ? [readable newTextureViewWithPixelFormat:source_stencil_only ? MTLPixelFormatStencil8 : MTLPixelFormatX32_Stencil8 textureType:view_type
                                               levels:NSMakeRange(readable_level, 1) slices:NSMakeRange(readable_slice, 1)]
            : nil;
        if (((aspects & 1) && !depth_view) || ((aspects & 2) && !stencil_view))
            return 0;
        const uint32_t x = std::min(rect[4], rect[6]), y = std::min(rect[5], rect[7]);
        const uint32_t width = std::max(rect[4], rect[6]) - x, height = std::max(rect[5], rect[7]) - y;
        const float left = rect[4] < rect[6] ? edges[0] : edges[2], right = rect[4] < rect[6] ? edges[2] : edges[0];
        const float top = rect[5] < rect[7] ? edges[1] : edges[3], bottom = rect[5] < rect[7] ? edges[3] : edges[1];
        const BlitMap map = {{float(x), float(y)}, {left, top}, {(right - left) / float(width), (bottom - top) / float(height)},
                             {float(width_at), float(height_at)}, 0.0f, 1.0f};
        MTLRenderPassDescriptor *desc = [MTLRenderPassDescriptor renderPassDescriptor];
        const NSUInteger level_width = std::max<NSUInteger>(target.width >> target_level, 1),
                         level_height = std::max<NSUInteger>(target.height >> target_level, 1);
        const bool whole = x == 0 && y == 0 && width == level_width && height == level_height;
        // An aspect the blit writes over its whole level need not be loaded; the other keeps its contents.
        if (!stencil_only) {
            desc.depthAttachment.texture = target;
            desc.depthAttachment.level = target_level;
            desc.depthAttachment.slice = to >> 16;
            desc.depthAttachment.loadAction = whole && (aspects & 1) ? MTLLoadActionDontCare : MTLLoadActionLoad;
            desc.depthAttachment.storeAction = MTLStoreActionStore;
        }
        if (has_stencil) {
            desc.stencilAttachment.texture = target;
            desc.stencilAttachment.level = target_level;
            desc.stencilAttachment.slice = to >> 16;
            desc.stencilAttachment.loadAction = whole && (aspects & 2) ? MTLLoadActionDontCare : MTLLoadActionLoad;
            desc.stencilAttachment.storeAction = MTLStoreActionStore;
        }
        id<MTLRenderCommandEncoder> r = [e->command renderCommandEncoderWithDescriptor:desc];
        if (!r)
            return 0;
        serial_wait_render(e, r);
        [r setRenderPipelineState:pipeline];
        [r setDepthStencilState:writes];
        [r setViewport:{double(x), double(y), double(width), double(height), 0.0, 1.0}];
        [r setScissorRect:{x, y, width, height}];
        if (depth_view)
            [r setFragmentTexture:depth_view atIndex:0];
        if (stencil_view)
            [r setFragmentTexture:stencil_view atIndex:1];
        [r setFragmentBytes:&map length:sizeof map atIndex:0];
        [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        serial_update_render(e, r);
        [r endEncoding];
    }
    return 1;
}
// Scales the rectangle from (rect[0], rect[1]) to (rect[2], rect[3]) of `src`'s level and
// layer `from` (level | layer << 16) onto the one from (rect[4], rect[5]) to (rect[6],
// rect[7]) of `dst`'s `to`, and the depth range depths[0] to depths[1] onto depths[2] to
// depths[3] (within a 3D level, whose layer is 0, else 0 to 1), mirroring an axis whose ends
// are in the other order, with `filter` 0 nearest or 1 linear. A pass per destination slice
// samples the source at that slice's depth. Both are color textures, or with `aspects`
// (bit 0 depth, bit 1 stencil) depth or stencil textures of one format blitted nearest
// (blit_depth_stencil); the rectangles lie within their levels and have area. No other
// encoder is open. `flags`: bit 0, rect[0] to rect[3] are the source's edges in 1/256 texels
// (i32 bits; GL's exact scaled mappings, recording.blit_subtexel); bit 1, the destination's
// alpha is not written (recording.blit_keeps_alpha).
extern "C" uint32_t tezhip_mtl_blit_image(Encoder *e, const TzImage *src, const TzImage *dst, const uint32_t *rect, uint32_t from,
                                       uint32_t to, uint32_t filter, const uint32_t *depths, uint32_t aspects, uint32_t flags) {
    if (!src || !dst || !src->texture || !dst->texture || e->render || e->blit || e->compute || filter > 1 || aspects > 3)
        return 0;
    float edges[4];
    for (int k = 0; k < 4; ++k)
        edges[k] = (flags & 1) ? float(int32_t(rect[k])) / 256.0f : float(rect[k]);
    if (aspects != 0)
        return filter == 0 ? blit_depth_stencil(e, src, dst, edges, rect, from, to, aspects) : 0;
    // A block-format source reads as floats.
    const TzColorFormat source = tezhip_block_bytes(src->texture.pixelFormat) ? TzColorFormat{16, 0, 0}
        : tezhip_color_format(src->texture.pixelFormat), target = tezhip_color_format(dst->texture.pixelFormat);
    if (source.bytes == 0 || target.bytes == 0 || source.integer != target.integer ||
        (source.integer && source.sign != target.sign) || (source.integer && filter != 0))
        return 0;
    const uint32_t level = from & 0xffff, target_level = to & 0xffff;
    const bool three = src->texture.textureType == MTLTextureType3D, three_target = dst->texture.textureType == MTLTextureType3D;
    if (level >= src->texture.mipmapLevelCount || target_level >= dst->texture.mipmapLevelCount)
        return 0;
    const uint32_t source_depth = three ? uint32_t(std::max<NSUInteger>(src->texture.depth >> level, 1)) : 1;
    const uint32_t target_depth = three_target ? uint32_t(std::max<NSUInteger>(dst->texture.depth >> target_level, 1)) : 1;
    if (depths[0] == depths[1] || depths[2] == depths[3] || std::max(depths[0], depths[1]) > source_depth ||
        std::max(depths[2], depths[3]) > target_depth || (three && from >> 16 != 0) || (three_target && to >> 16 != 0))
        return 0;
    const uint32_t function = (source.integer ? (source.sign ? 2 : 3) : filter) + (three ? 5 : 0);
    id<MTLRenderPipelineState> pipeline = blit_pipeline(e->command.device, dst->texture.pixelFormat, function | ((flags & 2) ? blit_keep_alpha : 0),
                                                        dst->texture.sampleCount);
    if (!pipeline)
        return 0;
    // A BC1 RGB source reads alpha as 1; a B4G4R4A4 one (held as ABGR4) red and blue swapped.
    id<MTLTexture> view = src->opaque || src->swapped
        ? [src->texture newTextureViewWithPixelFormat:src->texture.pixelFormat
                                          textureType:three ? MTLTextureType3D : MTLTextureType2D
                                               levels:NSMakeRange(level, 1) slices:NSMakeRange(three ? 0 : from >> 16, 1)
                                              swizzle:src->opaque
                                                  ? MTLTextureSwizzleChannelsMake(MTLTextureSwizzleRed, MTLTextureSwizzleGreen,
                                                                                  MTLTextureSwizzleBlue, MTLTextureSwizzleOne)
                                                  : MTLTextureSwizzleChannelsMake(MTLTextureSwizzleBlue, MTLTextureSwizzleGreen,
                                                                                  MTLTextureSwizzleRed, MTLTextureSwizzleAlpha)]
        : [src->texture newTextureViewWithPixelFormat:src->texture.pixelFormat
                                          textureType:three ? MTLTextureType3D : MTLTextureType2D
                                               levels:NSMakeRange(level, 1) slices:NSMakeRange(three ? 0 : from >> 16, 1)];
    if (!view)
        return 0;
    // The destination rectangle, its corner nearest the origin, and the source coordinate
    // at that corner: each axis's source end that its destination end there maps from.
    const uint32_t x = std::min(rect[4], rect[6]), y = std::min(rect[5], rect[7]);
    const uint32_t width = std::max(rect[4], rect[6]) - x, height = std::max(rect[5], rect[7]) - y;
    const float left = rect[4] < rect[6] ? edges[0] : edges[2], right = rect[4] < rect[6] ? edges[2] : edges[0];
    const float top = rect[5] < rect[7] ? edges[1] : edges[3], bottom = rect[5] < rect[7] ? edges[3] : edges[1];
    const uint32_t near = std::min(depths[2], depths[3]), slices = std::max(depths[2], depths[3]) - near;
    const float front = float(depths[2] < depths[3] ? depths[0] : depths[1]), back = float(depths[2] < depths[3] ? depths[1] : depths[0]);
    BlitMap map = {{float(x), float(y)}, {left, top}, {(right - left) / float(width), (bottom - top) / float(height)},
                   {float(view.width), float(view.height)}, 0.0f, float(source_depth)};
    const NSUInteger level_width = std::max<NSUInteger>(dst->texture.width >> target_level, 1),
                     level_height = std::max<NSUInteger>(dst->texture.height >> target_level, 1);
    for (uint32_t slice = 0; slice < slices; ++slice) {
        // The source depth at the destination slice's centre.
        map.z = front + (float(slice) + 0.5f) * (back - front) / float(slices);
        MTLRenderPassDescriptor *desc = [MTLRenderPassDescriptor renderPassDescriptor];
        auto attachment = desc.colorAttachments[0];
        attachment.texture = dst->texture;
        attachment.level = target_level;
        attachment.slice = three_target ? 0 : to >> 16;
        attachment.depthPlane = three_target ? near + slice : 0;
        // A blit over the whole level need not load what it replaces (unless it keeps the alpha).
        attachment.loadAction = !(flags & 2) && x == 0 && y == 0 && width == level_width && height == level_height ? MTLLoadActionDontCare
                                                                                                                    : MTLLoadActionLoad;
        attachment.storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> r = [e->command renderCommandEncoderWithDescriptor:desc];
        if (!r)
            return 0;
        serial_wait_render(e, r);
        [r setRenderPipelineState:pipeline];
        [r setViewport:{double(x), double(y), double(width), double(height), 0.0, 1.0}];
        [r setScissorRect:{x, y, width, height}];
        [r setFragmentTexture:view atIndex:0];
        [r setFragmentBytes:&map length:sizeof map atIndex:0];
        [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        serial_update_render(e, r);
        [r endEncoding];
    }
    return 1;
}
// Resolves the `width` by `height` rectangle at (sx, sy) of multisampled `src`'s slice `from`
// into the one at (x, y) of `dst`'s `level` and `slice` by drawing it, in a pass of its own:
// each texel the mean of its samples, or for an integer format its sample 0 (Metal's resolve
// store action takes no integer formats). A multisample array is read through a view of the
// slice. No other encoder is open.
// `pair`: an emulated 8x image's layers `from` and `from` + 1 resolve together (tezhip_resolve_pair).
static uint32_t resolve_drawn(Encoder *e, id<MTLTexture> src, uint32_t from, id<MTLTexture> dst, uint32_t level, uint32_t slice,
                              uint32_t sx, uint32_t sy, uint32_t x, uint32_t y, uint32_t width, uint32_t height, bool pair) {
    if (pair) {
        if (src.textureType != MTLTextureType2DMultisampleArray || from + 2 > src.arrayLength)
            return 0;
        src = [src newTextureViewWithPixelFormat:src.pixelFormat textureType:MTLTextureType2DMultisampleArray levels:NSMakeRange(0, 1)
                                          slices:NSMakeRange(from, 2)];
        if (!src)
            return 0;
    } else if (src.textureType == MTLTextureType2DMultisampleArray) {
        src = [src newTextureViewWithPixelFormat:src.pixelFormat textureType:MTLTextureType2DMultisample levels:NSMakeRange(0, 1)
                                          slices:NSMakeRange(from, 1)];
        if (!src)
            return 0;
    }
    const TzColorFormat kind = tezhip_color_format(dst.pixelFormat);
    const uint32_t function = pair && !kind.integer ? blit_resolve_pair : !kind.integer ? 4 : kind.sign ? 9 : 10;
    id<MTLRenderPipelineState> pipeline = blit_pipeline(e->command.device, dst.pixelFormat, function);
    if (!pipeline)
        return 0;
    const NSUInteger level_width = std::max<NSUInteger>(dst.width >> level, 1),
                     level_height = std::max<NSUInteger>(dst.height >> level, 1);
    const BlitMap map = {{float(x), float(y)}, {float(sx), float(sy)}, {1.0f, 1.0f}, {float(src.width), float(src.height)}};
    MTLRenderPassDescriptor *desc = [MTLRenderPassDescriptor renderPassDescriptor];
    auto attachment = desc.colorAttachments[0];
    attachment.texture = dst;
    attachment.level = level;
    // A 3D destination's slice is a depth plane.
    if (dst.textureType == MTLTextureType3D)
        attachment.depthPlane = slice;
    else
        attachment.slice = slice;
    attachment.loadAction = x == 0 && y == 0 && width == level_width && height == level_height ? MTLLoadActionDontCare
                                                                                                : MTLLoadActionLoad;
    attachment.storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> r = [e->command renderCommandEncoderWithDescriptor:desc];
    if (!r)
        return 0;
    serial_wait_render(e, r);
    [r setRenderPipelineState:pipeline];
    [r setViewport:{double(x), double(y), double(width), double(height), 0.0, 1.0}];
    [r setScissorRect:{x, y, width, height}];
    [r setFragmentTexture:src atIndex:0];
    [r setFragmentBytes:&map length:sizeof map atIndex:0];
    [r drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    serial_update_render(e, r);
    [r endEncoding];
    return 1;
}
// Resolves the rect[4] by rect[5] rectangle at (rect[0], rect[1]) of multisampled `src`'s
// layer rect[6] into the one at (rect[2], rect[3]) of `dst`'s level and slice `to` (level |
// layer << 16), of the same format, in a pass of its own: a rectangle covering both images
// whole resolves as the pass stores its source (which keeps its samples), anything else is
// drawn as the mean of each texel's samples over the destination rectangle. The rectangles
// lie within the images. No other encoder is open.
extern "C" uint32_t tezhip_mtl_resolve_image(Encoder *e, const TzImage *src, const TzImage *dst, const uint32_t *rect, uint32_t to,
                                             uint32_t format) {
    if (!src || !dst || !src->texture || !dst->texture || e->render || e->blit || e->compute ||
        (src->texture.textureType != MTLTextureType2DMultisample &&
         src->texture.textureType != MTLTextureType2DMultisampleArray) ||
        rect[6] >= src->texture.arrayLength || dst->texture.sampleCount != 1)
        return 0;
    // Another format of the source's class resolves drawn (GL core's resolves convert).
    const TzColorFormat from = tezhip_color_format(src->texture.pixelFormat), into = tezhip_color_format(dst->texture.pixelFormat);
    const bool same = src->texture.pixelFormat == dst->texture.pixelFormat;
    if (!same && (from.bytes == 0 || into.bytes == 0 || from.integer != into.integer || (from.integer && from.sign != into.sign)))
        return 0;
    const uint32_t level = to & 0xffff;
    const NSUInteger level_width = std::max<NSUInteger>(dst->texture.width >> level, 1),
                     level_height = std::max<NSUInteger>(dst->texture.height >> level, 1);
    const uint32_t x = rect[2], y = rect[3], width = rect[4], height = rect[5];
    MTLRenderPassDescriptor *desc = [MTLRenderPassDescriptor renderPassDescriptor];
    auto attachment = desc.colorAttachments[0];
    // rect[7] bit 0: an emulated 8x image's pair of layers from rect[6], resolved drawn together.
    if (rect[7] & 1) {
        id<MTLTexture> read = src->texture, written = dst->texture;
        const MTLPixelFormat pixels = format ? tezhip_pixel_format(format) : MTLPixelFormatInvalid;
        if (format && read.pixelFormat != pixels) read = [read newTextureViewWithPixelFormat:pixels];
        if (format && written.pixelFormat != pixels) written = [written newTextureViewWithPixelFormat:pixels];
        if (!read || !written)
            return 0;
        return resolve_drawn(e, read, rect[6], written, level, to >> 16, rect[0], rect[1], x, y, width, height, true);
    }
    // Integer formats resolve drawn (resolve_drawn), as Metal's store action takes none.
    if (same && !from.integer && rect[0] == 0 && rect[1] == 0 && x == 0 && y == 0 &&
        width == src->texture.width && height == src->texture.height && width == level_width && height == level_height) {
        attachment.texture = src->texture;
        attachment.slice = rect[6];
        attachment.loadAction = MTLLoadActionLoad;
        attachment.storeAction = MTLStoreActionStoreAndMultisampleResolve;
        attachment.resolveTexture = dst->texture;
        attachment.resolveLevel = level;
        // A 3D destination's slice is a depth plane.
        if (dst->texture.textureType == MTLTextureType3D)
            attachment.resolveDepthPlane = to >> 16;
        else
            attachment.resolveSlice = to >> 16;
        id<MTLRenderCommandEncoder> r = [e->command renderCommandEncoderWithDescriptor:desc];
        if (!r)
            return 0;
        serial_wait_render(e, r);
        serial_update_render(e, r);
        [r endEncoding];
        return 1;
    }
    return resolve_drawn(e, src->texture, rect[6], dst->texture, level, to >> 16, rect[0], rect[1], x, y, width, height);
}
// Writes `count` words at byte `offset` of `buffer` in the open compute encoder: each the
// word `value`, or with `data` non-null the words it holds.
extern "C" uint32_t tezhip_mtl_write_words(Encoder *e, const TzBuffer *buffer, uint64_t offset, uint64_t count, uint32_t value,
                                          const uint32_t *data) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !e->compute)
        return 0;
    id<MTLComputeCommandEncoder> c = e->compute;
    [c setComputePipelineState:data ? u->update : u->fill];
    // setBytes takes at most 4 KiB, so updates go in chunks of 1,024 words.
    const uint64_t chunk = data ? 1024 : count;
    for (uint64_t done = 0; done < count; done += chunk) {
        const uint32_t words = uint32_t(std::min(chunk, count - done));
        [c setBuffer:buffer->storage offset:buffer->offset + offset + 4 * done atIndex:0];
        if (data) [c setBytes:data + done length:4 * words atIndex:1];
        else [c setBytes:&value length:4 atIndex:1];
        [c setBytes:&words length:4 atIndex:2];
        [c dispatchThreads:MTLSizeMake(words, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(words, 256u), 1, 1)];
    }
    return 1;
}
// Occlusion queries. Begin counts later draws' samples (precisely, or whether any passed)
// into the query's result, in an open pass with queries of its pool's device. Others may be open. `precise`
// bit 1: the count starts over, its result needing no reset (recording's begin_query).
extern "C" uint32_t tezhip_mtl_begin_query(Encoder *e, const TzQueries *pool, uint32_t query, uint32_t precise) {
    if (!e->render || !pool || !e->visibilityPool || pool->visibility != e->visibilityPool->visibility || query >= pool->count ||
        e->visibilityNext >= e->visibilityCapacity)
        return 0;
    if (!e->visibilityOpen.empty()) e->visibilityShared = true;
    e->visibilityPrecise += precise & 1;
    e->visibilityMode = e->visibilityPrecise ? MTLVisibilityResultModeCounting : MTLVisibilityResultModeBoolean;
    e->visibilityOpen.push_back(uint32_t(e->visibilityQueries.size()));
    // Bit 3: precise, for its end.
    e->visibilityQueries.push_back({query, e->visibilityNext, 1, (precise & 2) | (precise & 1) << 3});
    e->visibilityPools.push_back(pool);
    next_slot(e);
    return 1;
}
// Ends query `query` of `pool`; those still open count on in the next slot. 0 when it is not open, or the pass has no
// slot left for them.
extern "C" uint32_t tezhip_mtl_end_query(Encoder *e, const TzQueries *pool, uint32_t query) {
    size_t at = e->visibilityOpen.size();
    while (at > 0 && (e->visibilityQueries[e->visibilityOpen[at - 1]].query != query || e->visibilityPools[e->visibilityOpen[at - 1]] != pool)) --at;
    if (at == 0) return 0;
    const uint32_t k = e->visibilityOpen[at - 1];
    e->visibilityOpen.erase(e->visibilityOpen.begin() + (at - 1));
    close_slots(e, k);
    e->visibilityQueries[k].ends |= 1;
    e->visibilityPrecise -= e->visibilityQueries[k].ends >> 3 & 1;
    if (e->visibilityOpen.empty()) {
        e->visibilityMode = MTLVisibilityResultModeDisabled;
        [e->render setVisibilityResultMode:MTLVisibilityResultModeDisabled offset:0];
        return 1;
    }
    if (e->visibilityNext >= e->visibilityCapacity) return 0;
    e->visibilityMode = e->visibilityPrecise ? MTLVisibilityResultModeCounting : MTLVisibilityResultModeBoolean;
    next_slot(e);
    return 1;
}
// With the blit encoder open: queries first to first + count - 1 unavailable with zero results
// (`reset`), or available (a query begun outside passes ended; its passes added its count).
extern "C" uint32_t tezhip_mtl_query_words(Encoder *e, const TzQueries *pool, uint32_t first, uint32_t count, uint32_t reset) {
    if (!e->blit || !pool || first > pool->count || count > pool->count - first)
        return 0;
    if (count == 0)
        return 1;
    if (reset)
        [e->blit fillBuffer:pool->buffer range:NSMakeRange(8ull * first, 8ull * count) value:0];
    [e->blit fillBuffer:pool->buffer range:NSMakeRange(8ull * (pool->count + first), 8ull * count) value:reset ? 0 : 1];
    return 1;
}
// With the compute encoder open, after a pass with queries: once its fragments are done, each
// query's scratch slots are added to its count (a reset zeroed it), and a query that ended in
// the pass is available.
extern "C" uint32_t tezhip_mtl_finish_queries(Encoder *e) {
    const TzQueries *pool = e->visibilityPool;
    if (!pool || e->visibilityQueries.empty()) {
        e->visibilityPool = nullptr;
        e->visibilityQueries.clear();
        e->visibilityPools.clear();
        return 1;
    }
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !e->compute || !e->visibility)
        return 0;
    id<MTLComputeCommandEncoder> c = e->compute;
    [c waitForFence:e->visibilityFence];
    [c setComputePipelineState:u->sums];
    [c setBuffer:e->visibility offset:0 atIndex:0];
    // Slots counted for two are zeroed after every sum.
    if (e->visibilityShared)
        for (auto &q : e->visibilityQueries) q.ends |= 4;
    // setBytes takes at most 4 KiB: 256 queries' slots at a time, all of one pool, most often the pass's only one.
    constexpr size_t chunk = 4096 / sizeof(Encoder::QuerySlots);
    Encoder::QuerySlots slots[chunk];
    std::vector<const TzQueries *> &pools = e->visibilityPools;
    for (size_t left = 0; left < pools.size();) {
        pool = pools[left];
        [c useResource:pool->buffer usage:MTLResourceUsageRead | MTLResourceUsageWrite];
        [c setBuffer:pool->buffer offset:0 atIndex:1];
        [c setBytes:&pool->count length:4 atIndex:3];
        size_t at = left, next = pools.size();
        while (at < pools.size()) {
            uint32_t n = 0;
            for (; at < pools.size() && n < chunk; ++at) {
                if (pools[at] == pool) {
                    slots[n++] = e->visibilityQueries[at];
                    pools[at] = nullptr;
                } else if (pools[at] && next == pools.size())
                    next = at;
            }
            if (n == 0) break;
            [c setBytes:slots length:n * sizeof(Encoder::QuerySlots) atIndex:2];
            [c setBytes:&n length:4 atIndex:4];
            [c dispatchThreads:MTLSizeMake(n, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(n, 64u), 1, 1)];
        }
        left = next;
    }
    if (e->visibilityShared) {
        const uint32_t zero = 0, words = 2 * e->visibilityNext;
        [c setComputePipelineState:u->fill];
        [c setBytes:&zero length:4 atIndex:1];
        [c setBytes:&words length:4 atIndex:2];
        [c dispatchThreads:MTLSizeMake(words, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(words, 256u), 1, 1)];
        e->visibilityShared = false;
    }
    [c updateFence:e->visibilityFence];
    e->visibilityQueries.clear();
    e->visibilityPools.clear();
    e->visibilityPool = nullptr;
    return 1;
}
// With the compute encoder open: vkCmdCopyQueryPoolResults into `dst` at `offset`, which the
// caller checked holds every query's words.
extern "C" uint32_t tezhip_mtl_copy_queries(Encoder *e, const TzQueries *pool, uint32_t first, uint32_t count, const TzBuffer *dst,
                                         uint64_t offset, uint32_t stride, uint32_t flags) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !e->compute || !pool || first > pool->count || count > pool->count - first || count == 0)
        return 0;
    id<MTLComputeCommandEncoder> c = e->compute;
    [c setComputePipelineState:u->queries];
    [c useResource:pool->buffer usage:MTLResourceUsageRead];
    [c setBuffer:pool->buffer offset:0 atIndex:0];
    [c setBuffer:dst->storage offset:dst->offset + offset atIndex:1];
    const uint32_t p[4] = {first, count, stride, flags};
    [c setBytes:p length:sizeof p atIndex:2];
    [c setBytes:&pool->count length:4 atIndex:3];
    [c dispatchThreads:MTLSizeMake(count, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(count, 64u), 1, 1)];
    return 1;
}

// Samples the GPU's time into timestamp `index` of `pool` once the work before completes: the start of a compute encoder
// ordered after it, whose one-thread dispatch sets the timestamp's availability word (Metal merges empty encoders and drops
// their samples). No other encoder is open.
//
// D3D12's encoders are ordered by the serial fence, and a blit encoder of one fill goes first: on the M2 Pro a sampling
// encoder right after an encoder of its own kind (a compute encoder after a dispatch or a buffer fill, a blit encoder after
// a copy) fails its command buffer as out of memory (kIOGPUCommandBufferCallbackErrorOutOfMemory, probed 2026-12-12 through
// the CTS's timestamp cases), while one after an encoder of the other kind samples.
//
// Other frontends' encoders are ordered by the resources they share, and the timestamp's shares none: it was taken while
// earlier render passes still ran (64 blended full-target draws read 0.07 ms of their 1.5). An event signaled after the
// work so far, and waited for, orders it after that work and later work after it. It needs no blit: 60 timestamps cost
// 0.5 ms of GPU time so, 1.6 with one (probed 2026-12-21, no sample lost or command buffer failed in 160 of 61 each).
static TzLanding &landing_of(Encoder *e, const TzTimestamps *pool) {
    if (!e->landing) {
        e->landing = std::make_unique<TzLanding>();
        e->landing->landings = pool->turns->landings;
    }
    return *e->landing;
}
extern "C" uint32_t tezhip_mtl_write_timestamp(Encoder *e, const TzTimestamps *pool, uint32_t index) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !pool || index >= pool->count || e->render || e->blit || e->compute)
        return 0;
    const uint32_t slot = pool->turns ? tezhip_turn_take(landing_of(e, pool), pool->turns, index) : index;
    NSArray<id<MTLCounterSampleBuffer>> *samples = pool->turns ? pool->turns->samples : pool->samples;
    if (e->serial) {
        id<MTLBlitCommandEncoder> b = [e->command blitCommandEncoder];
        if (!b)
            return 0;
        serial_wait_blit(e, b);
        [b fillBuffer:pool->scratch range:NSMakeRange(0, 4) value:0];
        serial_update_blit(e, b);
        [b endEncoding];
    } else {
        if (!e->stampOrder && !(e->stampOrder = [e->command.device newEvent]))
            return 0;
        [e->command encodeSignalEvent:e->stampOrder value:++e->stampValue];
        [e->command encodeWaitForEvent:e->stampOrder value:e->stampValue];
    }
    MTLComputePassDescriptor *desc = [MTLComputePassDescriptor computePassDescriptor];
    desc.sampleBufferAttachments[0].sampleBuffer = samples[slot / tezhip_samples_each];
    desc.sampleBufferAttachments[0].startOfEncoderSampleIndex = slot % tezhip_samples_each;
    desc.sampleBufferAttachments[0].endOfEncoderSampleIndex = MTLCounterDontSample;
    id<MTLComputeCommandEncoder> c = [e->command computeCommandEncoderWithDescriptor:desc];
    if (!c)
        return 0;
    serial_wait_compute(e, c);
    // The dispatch sets the timestamp's availability word (Vulkan's; its low half, the reset or the
    // pool's making having zeroed the word).
    const uint32_t value = 1, words = 1;
    [c setComputePipelineState:u->fill];
    [c useResource:pool->results usage:MTLResourceUsageWrite];
    [c setBuffer:pool->results offset:8ull * (pool->count + index) atIndex:0];
    [c setBytes:&value length:4 atIndex:1];
    [c setBytes:&words length:4 atIndex:2];
    [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
    serial_update_compute(e, c);
    [c endEncoding];
    return 1;
}
// With the blit encoder open: `count` timestamps of `pool` from `first` reset (Vulkan's
// vkCmdResetQueryPool): their values and availability words zeroed.
extern "C" uint32_t tezhip_mtl_timestamp_words(Encoder *e, const TzTimestamps *pool, uint32_t first, uint32_t count) {
    if (!e->blit || !pool || first > pool->count || count > pool->count - first)
        return 0;
    if (count == 0)
        return 1;
    [e->blit fillBuffer:pool->results range:NSMakeRange(8ull * first, 8ull * count) value:0];
    [e->blit fillBuffer:pool->results range:NSMakeRange(8ull * (pool->count + first), 8ull * count) value:0];
    return 1;
}
// Vulkan's vkCmdCopyQueryPoolResults for `count` timestamps of `pool` from `first`: the samples
// resolved into the pool's results in an encoder of their own, then the occlusion queries' copy (tezhip_copy_queries) from those results into `dst`
// at `offset`, `stride` bytes apart, as VkQueryResultFlags `flags` say. No encoder is open.
extern "C" uint32_t tezhip_mtl_copy_timestamp_results(Encoder *e, const TzTimestamps *pool, uint32_t first, uint32_t count,
                                                    const TzBuffer *dst, uint64_t offset, uint32_t stride, uint32_t flags) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !pool || !dst || !dst->storage || first > pool->count || count > pool->count - first || count == 0 || e->render ||
        e->blit || e->compute)
        return 0;
    // The samples land as Metal finishes their command buffer, after the GPU has run on (a resolve in
    // the same command buffer, or in the next, read some as 0: the CTS's timestamp copies and
    // tests/vulkan/timestamps.c, 2026-12-12). So the command buffer so far is committed, and the
    // batch goes on in a new one that waits for an event its completion signals once every sample
    // the copy reads whose word is set has landed (up to 10 ms each), before resolving.
    id<MTLSharedEvent> gate = [e->command.device newSharedEvent];
    id<MTLCommandBuffer> next = gate ? [e->command.commandQueue commandBuffer] : nil;
    if (!next)
        return 0;
    NSArray<id<MTLCounterSampleBuffer>> *samples = pool->samples;
    id<MTLBuffer> results = pool->results;
    const uint32_t total = pool->count;
    [e->command addCompletedHandler:^(id<MTLCommandBuffer>) {
        @autoreleasepool {
            const uint64_t *words = static_cast<const uint64_t *>(results.contents) + total + first;
            for (uint32_t attempt = 0; attempt < 200; ++attempt) {
                bool landing = false;
                tezhip_each_samples(samples, first, count, [&](id<MTLCounterSampleBuffer> buffer, NSRange range, uint32_t done) {
                    NSData *data = [buffer resolveCounterRange:range];
                    const MTLCounterResultTimestamp *values = data ? static_cast<const MTLCounterResultTimestamp *>(data.bytes) : nullptr;
                    landing |= !values;
                    for (uint32_t k = 0; values && k < range.length; ++k)
                        landing |= words[done + k] != 0 && (values[k].timestamp == 0 || values[k].timestamp == MTLCounterErrorValue);
                });
                if (!landing)
                    break;
                usleep(50);
            }
        }
        gate.signaledValue = 1;
    }];
    [e->command commit];
    e->command = next;
    [next encodeWaitForEvent:gate value:1];
    id<MTLBlitCommandEncoder> b = [e->command blitCommandEncoder];
    if (!b)
        return 0;
    serial_wait_blit(e, b);
    tezhip_each_samples(samples, first, count, [&](id<MTLCounterSampleBuffer> buffer, NSRange range, uint32_t done) {
        [b resolveCounters:buffer inRange:range destinationBuffer:results destinationOffset:8ull * (first + done)];
    });
    serial_update_blit(e, b);
    [b endEncoding];
    id<MTLComputeCommandEncoder> c = [e->command computeCommandEncoder];
    if (!c)
        return 0;
    serial_wait_compute(e, c);
    [c setComputePipelineState:u->queries];
    [c useResource:pool->results usage:MTLResourceUsageRead];
    [c setBuffer:pool->results offset:0 atIndex:0];
    [c setBuffer:dst->storage offset:dst->offset + offset atIndex:1];
    const uint32_t p[4] = {first, count, stride, flags | 0x10000u};
    [c setBytes:p length:sizeof p atIndex:2];
    [c setBytes:&pool->count length:4 atIndex:3];
    [c dispatchThreads:MTLSizeMake(count, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(count, 64u), 1, 1)];
    serial_update_compute(e, c);
    [c endEncoding];
    return 1;
}
// D3D12's indirect arguments (recording's indirect_args, whose eight values the replay checked
// against the buffer): an encoder of its own, after the work before it (the copies filling its
// inputs) and before the work after it (the draws and dispatches reading its outputs).
extern "C" uint32_t tezhip_mtl_indirect_args(Encoder *e, const TzBuffer *buffer, const uint32_t *values, const TzQueries *pool) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !buffer || !buffer->storage || e->render || e->blit || e->compute)
        return 0;
    id<MTLComputeCommandEncoder> c = [e->command computeCommandEncoder];
    if (!c)
        return 0;
    serial_wait_compute(e, c);
    [c setComputePipelineState:pool ? u->predicateArgs : u->indirectArgs];
    if (pool) {
        [c useResource:pool->buffer usage:MTLResourceUsageRead];
        [c setBuffer:pool->buffer offset:0 atIndex:2];
        [c setBytes:&pool->count length:4 atIndex:3];
    }
    [c useResource:buffer->storage usage:MTLResourceUsageRead | MTLResourceUsageWrite];
    [c setBuffer:buffer->storage offset:buffer->offset atIndex:0];
    [c setBytes:values length:32 atIndex:1];
    const uint32_t commands = values[4];
    [c dispatchThreads:MTLSizeMake(commands, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(commands, 64u), 1, 1)];
    serial_update_compute(e, c);
    [c endEncoding];
    return 1;
}
// Draws reading their push constants from `buffer` at `offset` (recording's push_buffer), for the
// stages that read some, until words are pushed again.
extern "C" uint32_t tezhip_mtl_push_buffer(Encoder *e, const TzBuffer *buffer, uint64_t offset, uint32_t vertexBytes,
                                          uint32_t fragmentBytes) {
    if (!e->render || !buffer || !buffer->storage)
        return 0;
    if (vertexBytes) [e->render setVertexBuffer:buffer->storage offset:buffer->offset + offset atIndex:0];
    if (fragmentBytes) [e->render setFragmentBuffer:buffer->storage offset:buffer->offset + offset atIndex:0];
    return 1;
}
// As tezhip_mtl_push_buffer, for a pipeline whose first stages are mesh functions (a mesh shading
// pipeline's mesh and object functions, or a geometry pipeline's mesh function), which take the
// block as tezhip_mtl_push_mesh gives it.
extern "C" uint32_t tezhip_mtl_push_buffer_mesh(Encoder *e, const TzBuffer *buffer, uint64_t offset, uint32_t meshBytes,
                                               uint32_t fragmentBytes) {
    if (!e->render || !buffer || !buffer->storage)
        return 0;
    if (meshBytes) [e->render setMeshBuffer:buffer->storage offset:buffer->offset + offset atIndex:0];
    if (meshBytes && e->object) [e->render setObjectBuffer:buffer->storage offset:buffer->offset + offset atIndex:0];
    if (fragmentBytes) [e->render setFragmentBuffer:buffer->storage offset:buffer->offset + offset atIndex:0];
    return 1;
}
// Writes `count` timestamps of a D3D12 pool from `first` as 64-bit values to `dst` at `offset`, once they land (landing.mm).
// Into a readback buffer (`host`), which only the CPU reads, that is the CPU's, and the GPU waits for nothing. Work after it
// may read any other on the GPU: the command buffer so far is committed, and the batch goes on in one that waits for the
// values and copies them. No encoder is open.
extern "C" uint32_t tezhip_mtl_land_timestamps(Encoder *e, const TzTimestamps *pool, uint32_t first, uint32_t count,
                                             const TzBuffer *dst, uint64_t offset, uint32_t host) {
    if (e->render || e->blit || e->compute || !pool || !pool->turns || !dst || !dst->storage || first > pool->count ||
        count > pool->count - first || count == 0 || offset % 8 != 0 || offset > dst->length || 8ull * count > dst->length - offset)
        return 0;
    TzLanding &landing = landing_of(e, pool);
    if (host && dst->storage.storageMode == MTLStorageModeShared) {
        tezhip_landing_read(landing, pool->turns, first, count, dst->storage, dst->offset + offset);
        return 1;
    }
    id<MTLCommandBuffer> next = [e->command.commandQueue commandBuffer];
    if (!next)
        return 0;
    tezhip_landing_read(landing, pool->turns, first, count, pool->results, 8ull * first);
    const uint64_t number = tezhip_landing_push(std::move(e->landing), e->command);
    [e->command commit];
    e->command = next;
    [next encodeWaitForEvent:pool->turns->landings->event value:number];
    id<MTLBlitCommandEncoder> b = [next blitCommandEncoder];
    if (!b)
        return 0;
    serial_wait_blit(e, b);
    [b copyFromBuffer:pool->results sourceOffset:8ull * first toBuffer:dst->storage destinationOffset:dst->offset + offset size:8ull * count];
    serial_update_blit(e, b);
    [b endEncoding];
    return 1;
}

extern "C" uint32_t tezhip_mtl_begin_compute(Encoder *e) {
    e->compute = [e->command computeCommandEncoder];
    serial_wait_compute(e, e->compute);
    if (e->addressedCount && e->compute) [[unlikely]]
        [e->compute useResources:e->addressed count:e->addressedCount usage:MTLResourceUsageRead | MTLResourceUsageWrite];
    e->pass = next_pass.fetch_add(1, std::memory_order_relaxed);
    return e->compute != nil;
}
extern "C" void tezhip_mtl_end_compute(Encoder *e) {
    serial_update_compute(e, e->compute);
    [e->compute endEncoding];
    e->compute = nil;
}
// Runs `groups` workgroups of `pipeline` in the open compute encoder, with each set the
// kernel reads at buffer 26 + n (`offsets[n]` into a uniform set's range), the push
// constants at buffer 0, and a zero base workgroup at buffer 30. Resources the sets
// name are declared once per encoder, storage buffers for writing, so Metal orders this
// work against the encoders around it (Tezhip's resources are hazard-tracked).
// With `indirect`, the workgroup counts are the three words at `indirect_offset` of that
// buffer when the dispatch runs, as Metal's indirect dispatch arguments hold them too.
// `dynamic` holds each set slot's compute_set values (thirteen words a slot: the slot, then up
// to twelve dynamic offsets), of which a kernel moving dynamic uniform buffers reads its
// layout's.
// The compute state a dispatch or a ray tracing launch binds: the pipeline, its sets (resident),
// push constants and dynamic offsets. False when a set is missing or misplaced.
static inline bool bind_compute(Encoder *e, const TzComputePipeline *pipeline, TzSet *const *sets, const uint64_t *offsets,
                                const uint32_t *push, const uint32_t *dynamic) {
    id<MTLComputeCommandEncoder> c = e->compute;
    [c setComputePipelineState:pipeline->made()];
    for (uint32_t n = 0; n < 4; ++n) {
        if (!(pipeline->sets & (1u << n)))
            continue;
        TzSet *set = sets[n];
        if (!set)
            return 0;
        const NSUInteger slot = 26 + n;
        if (set->kind == TzBinding::Uniform) {
            if (!set->buffer)
                return 0;
            [c setBuffer:set->buffer offset:set->offset + offsets[n] atIndex:slot];
            continue;
        }
        if (!set->arguments || offsets[n])
            return 0;
        if (__atomic_load_n(&set->resident, __ATOMIC_RELAXED) != e->pass) {
            if (set->kind == TzBinding::Table) {
                const TzTable &table = *set->table;
                for (uint32_t bits = table.resident; bits; bits &= bits - 1) {
                    const uint32_t b = __builtin_ctz(bits);
                    const auto usage = (table.writable >> b) & 1u ? MTLResourceUsageRead | MTLResourceUsageWrite
                                                                  : MTLResourceUsageRead;
                    [c useResource:table.resources[b] usage:usage];
                }
                // Descriptor arrays' and wide bindings' elements, by owner (TzElements::owners).
                if (TzElements *elements = set->elements.get()) {
                    os_unfair_lock_lock(&elements->lock);
                    for (const auto &owner : elements->owners) {
                        if (owner.heap)
                            [c useHeap:owner.object];
                        else
                            [c useResource:owner.object
                                     usage:owner.writable ? MTLResourceUsageRead | MTLResourceUsageWrite : MTLResourceUsageRead];
                    }
                    os_unfair_lock_unlock(&elements->lock);
                }
            } else {
                if (set->buffer) [c useResource:set->buffer usage:MTLResourceUsageRead];
                if (set->texture) [c useResource:set->texture usage:MTLResourceUsageRead];
            }
            __atomic_store_n(&set->resident, e->pass, __ATOMIC_RELAXED);
        }
        [c setBuffer:set->arguments offset:set->argument_offset atIndex:slot];
    }
    if (pipeline->push)
        [c setBytes:push length:pipeline->push atIndex:0];
    if (pipeline->dynamic) {
        // The offsets in the layout's order of dynamic bindings, by set and then binding, an
        // array's one an element (as many as dynamicStarts gives it).
        uint32_t words[16] = {};
        uint32_t k = 0, starts = pipeline->dynamicStarts;
        for (uint32_t n = 0; n < 4; ++n) {
            uint32_t j = 0;
            for (uint32_t bits = uint32_t(pipeline->dynamic >> (16 * n)) & 0xffff; bits; bits &= bits - 1) {
                uint32_t count = 1;
                if (starts) {
                    const uint32_t here = __builtin_ctz(starts);
                    starts &= starts - 1;
                    count = starts ? __builtin_ctz(starts) - here : 1;
                }
                for (uint32_t e = 0; e < count; ++e, ++j, ++k)
                    if (k < 16 && j < 12) words[k] = dynamic[13 * n + 1 + j];
            }
        }
        [c setBytes:words length:sizeof words atIndex:17];
    }
    return true;
}

static id<MTLBuffer> condition_copy(Encoder *e, const TzBuffer *predicate, uint64_t predicate_offset, uint32_t inverted, const TzBuffer *args,
                                    uint64_t offset, const uint32_t *record, const TzBuffer *counts, uint64_t count_offset, uint32_t most,
                                    uint32_t stride, uint32_t words, uint64_t &base);
// A conditional dispatch (VK_EXT_conditional_rendering), as tezhip_mtl_dispatch's: its workgroup counts (`groups`, or the
// three `indirect` holds at `indirect_offset`) copied into scratch, zeros where the predicate fails (condition_copy), then
// dispatched from the copy, from the base workgroup groups[3..5] (an indirect dispatch's 0).
extern "C" uint32_t tezhip_mtl_condition_dispatch(Encoder *e, const TzComputePipeline *pipeline, TzSet *const *sets, const uint64_t *offsets,
                                               const uint32_t *push, const uint32_t *groups, const TzBuffer *indirect,
                                               uint64_t indirect_offset, const uint32_t *dynamic, const TzBuffer *predicate,
                                               uint64_t predicate_offset, uint32_t inverted) {
    if (!pipeline || !e->compute)
        return 0;
    if (!indirect && (!groups[0] || !groups[1] || !groups[2]))
        return 1;
    if (pipeline->pending && !pipeline->made())
        return 1; // refused by Metal, as its creation logged
    uint64_t at = 0;
    id<MTLBuffer> copy = condition_copy(e, predicate, predicate_offset, inverted, indirect, indirect_offset, indirect ? nullptr : groups,
                                        nullptr, 0, 1, 0, 3, at);
    if (!copy || !bind_compute(e, pipeline, sets, offsets, push, dynamic))
        return 0;
    id<MTLComputeCommandEncoder> c = e->compute;
    const uint32_t base[4] = {indirect ? 0 : groups[3], indirect ? 0 : groups[4], indirect ? 0 : groups[5], 0};
    [c setBytes:base length:sizeof base atIndex:30];
    [c dispatchThreadgroupsWithIndirectBuffer:copy indirectBufferOffset:at threadsPerThreadgroup:pipeline->local];
    return 1;
}
extern "C" uint32_t tezhip_mtl_dispatch(Encoder *e, const TzComputePipeline *pipeline, TzSet *const *sets,
                                      const uint64_t *offsets, const uint32_t *push, const uint32_t *groups,
                                      const TzBuffer *indirect, uint64_t indirect_offset, const uint32_t *dynamic) {
    if (!pipeline || !e->compute)
        return 0;
    if (!indirect && (!groups[0] || !groups[1] || !groups[2]))
        return 1;
    if (pipeline->pending && !pipeline->made())
        return 1; // refused by Metal, as its creation logged
    if (!bind_compute(e, pipeline, sets, offsets, push, dynamic))
        return 0;
    id<MTLComputeCommandEncoder> c = e->compute;
    // The base workgroup (vkCmdDispatchBase; zero otherwise), which Rumi's kernels add to
    // their workgroup and global ids. An indirect dispatch has none.
    const uint32_t base[4] = {indirect ? 0 : groups[3], indirect ? 0 : groups[4], indirect ? 0 : groups[5], 0};
    [c setBytes:base length:sizeof base atIndex:30];
    if (indirect)
        [c dispatchThreadgroupsWithIndirectBuffer:indirect->storage indirectBufferOffset:indirect->offset + indirect_offset
                            threadsPerThreadgroup:pipeline->local];
    else
        [c dispatchThreadgroups:MTLSizeMake(groups[0], groups[1], groups[2]) threadsPerThreadgroup:pipeline->local];
    return 1;
}

// A ray tracing launch (Rumi's kir_to_msl_raypipe): the pipeline's kernel over the launch's
// width, height and depth (the last four words of its 112 bytes, after the binding table's
// regions), threads past them returning, with the launch at buffer 19. An indirect launch's record
// holds its VkTraceRaysIndirectCommandKHR's device address after those 112 bytes (0 for a direct
// one): tezhip_trace_indirect writes its launch and threadgroups into pass scratch, which the
// kernel's dispatch then reads.
static id<MTLBuffer> pass_scratch(Encoder *e, uint64_t bytes, uint64_t &base);
static uint32_t trace_rays_indirect(Encoder *e, const TzComputePipeline *pipeline, TzSet *const *sets, const uint64_t *offsets,
                                    const uint32_t *push, const uint32_t *dynamic, const void *launch, uint64_t address) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !e->registry)
        return 0;
    id<MTLBuffer> args = nil;
    uint64_t at = 0;
    {
        std::lock_guard<std::mutex> held(e->registry->lock);
        args = e->registry->find(address, at);
    }
    uint32_t kind = 0;
    memcpy(&kind, static_cast<const uint8_t *>(launch) + 120, sizeof kind);
    if (!args || at > args.length || args.length - at < (kind == 2 ? 100 : 12))
        return 0;
    uint64_t base = 0;
    id<MTLBuffer> scratch = pass_scratch(e, 128, base);
    if (!scratch)
        return 0;
    uint32_t p[29];
    memcpy(p, launch, 96);
    memcpy(&p[24], static_cast<const uint8_t *>(launch) + 108, 4);
    p[25] = uint32_t(pipeline->local.width);
    p[26] = uint32_t(pipeline->local.height);
    p[27] = uint32_t(pipeline->local.depth);
    p[28] = kind;
    id<MTLComputeCommandEncoder> c = e->compute;
    [c setComputePipelineState:u->traceIndirect];
    [c setBuffer:args offset:at atIndex:0];
    [c setBuffer:scratch offset:base atIndex:1];
    [c setBytes:p length:sizeof p atIndex:2];
    [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
    [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
    if (!bind_compute(e, pipeline, sets, offsets, push, dynamic))
        return 0;
    [c setBuffer:scratch offset:base atIndex:19];
    [c dispatchThreadgroupsWithIndirectBuffer:scratch indirectBufferOffset:base + 112 threadsPerThreadgroup:pipeline->local];
    return 1;
}
extern "C" uint32_t tezhip_mtl_trace_rays(Encoder *e, const TzComputePipeline *pipeline, TzSet *const *sets, const uint64_t *offsets,
                                        const uint32_t *push, const uint32_t *dynamic, const void *launch) {
    if (!pipeline || !e->compute || !launch)
        return 0;
    uint64_t indirect = 0;
    memcpy(&indirect, static_cast<const uint8_t *>(launch) + 112, sizeof indirect);
    if (indirect)
        return trace_rays_indirect(e, pipeline, sets, offsets, push, dynamic, launch, indirect);
    const auto *size = reinterpret_cast<const uint32_t *>(static_cast<const uint8_t *>(launch) + 96);
    if (!size[0] || !size[1] || !size[2])
        return 1;
    if (!bind_compute(e, pipeline, sets, offsets, push, dynamic))
        return 0;
    id<MTLComputeCommandEncoder> c = e->compute;
    [c setBytes:launch length:112 atIndex:19];
    [c dispatchThreads:MTLSizeMake(size[0], size[1], size[2]) threadsPerThreadgroup:pipeline->local];
    return 1;
}
// Acceleration structure work outside passes (no encoder open): a build or update
// (tz::BuildHeader), a copy (`mode` 0 clone, 1 compact), and a compacted size written as query
// `query` of `pool`, made available.
extern "C" uint32_t tezhip_mtl_build_acceleration(Encoder *e, const void *build) {
    return tezhip_acceleration_build(TzWork{e->command, e->serial}, e->registry, build, e->addressed, e->addressedCount) ? 1 : 0;
}
// `mode` 0 clone, 1 compact; 2 serialize `source` into the blob at `address`, 3 deserialize the blob
// at `address` into `destination`.
extern "C" uint32_t tezhip_mtl_copy_acceleration(Encoder *e, void *destination, void *source, uint32_t mode, uint64_t address) {
    if (mode == 2)
        return tezhip_acceleration_serialize(TzWork{e->command, e->serial}, e->registry, static_cast<TzAcceleration *>(source), address, e->addressed, e->addressedCount) ? 1 : 0;
    if (mode == 3)
        return tezhip_acceleration_deserialize(TzWork{e->command, e->serial}, e->registry, static_cast<TzAcceleration *>(destination), address, e->addressed,
                                              e->addressedCount) ? 1 : 0;
    return tezhip_acceleration_copy(TzWork{e->command, e->serial}, static_cast<TzAcceleration *>(destination), static_cast<TzAcceleration *>(source), mode) ? 1 : 0;
}
extern "C" uint32_t tezhip_mtl_acceleration_size(Encoder *e, void *structure, const TzQueries *pool, uint32_t query, uint32_t kind,
                                             const TzBuffer *buffer, uint64_t offset) {
    // D3D12's go to a buffer of the frontend's, as a 64-bit word at byte `offset`, and take no pool.
    if (buffer)
        return offset % 8 == 0 && offset <= buffer->length && buffer->length - offset >= 8 &&
            tezhip_acceleration_property(TzWork{e->command, e->serial}, static_cast<TzAcceleration *>(structure), buffer->storage, buffer->offset + offset, kind);
    if (!pool || query >= pool->count ||
        !tezhip_acceleration_property(TzWork{e->command, e->serial}, static_cast<TzAcceleration *>(structure), pool->buffer, 8ull * query, kind))
        return 0;
    id<MTLBlitCommandEncoder> b = [e->command blitCommandEncoder];
    serial_wait_blit(e, b);
    [b fillBuffer:pool->buffer range:NSMakeRange(8ull * (pool->count + query), 8) value:1];
    serial_update_blit(e, b);
    [b endEncoding];
    return 1;
}
extern "C" uint32_t tezhip_mtl_begin_blit(Encoder *e) {
    e->blit = [e->command blitCommandEncoder];
    serial_wait_blit(e, e->blit);
    return e->blit != nil;
}
// Passed by value to what makes blocks: a block captures a reference as one, to a variable that is gone when it runs.
using TzPending = std::shared_ptr<TzPresenter::Pending>;
// Asks to be told when `drawable` is shown. macOS drops what a covered window presents at times, and says so by a time of
// 0; the window then shows an older frame when it is uncovered. If `drawable` holds the newest frame, that is presented
// again from it, in `wait` milliseconds and then less often, until it is shown or a newer one is there.
static void watch_shown(TzPending pending, CAMetalLayer *layer, id<MTLCommandQueue> queue, id<CAMetalDrawable> drawable, uint64_t frame, int64_t wait) {
    [drawable addPresentedHandler:^(id<MTLDrawable> shown) {
        if (shown.presentedTime != 0 || pending->frame.load() != frame)
            return;
        id<MTLTexture> newest = static_cast<id<CAMetalDrawable>>(shown).texture;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, wait * int64_t(NSEC_PER_MSEC)), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
            @autoreleasepool {
                if (pending->frame.load() != frame)
                    return;
                id<CAMetalDrawable> next = [layer nextDrawable];
                std::lock_guard<std::mutex> held(pending->lock);
                id<MTLTexture> target = next.texture;
                if (!next || pending->frame.load() != frame || target.width != newest.width || target.height != newest.height || target.pixelFormat != newest.pixelFormat)
                    return;
                id<MTLCommandBuffer> commands = [queue commandBuffer];
                if (target != newest) {
                    id<MTLBlitCommandEncoder> copy = [commands blitCommandEncoder];
                    [copy copyFromTexture:newest toTexture:target];
                    [copy endEncoding];
                }
                watch_shown(pending, layer, queue, next, frame, std::min<int64_t>(2 * wait, 500));
                [commands presentDrawable:next];
                [commands commit];
            }
        });
    }];
}
// Shows the last dropped frame in the drawable that came late, once there are both (the lock held).
static void show_kept(TzPending pending, CAMetalLayer *layer) {
    id<CAMetalDrawable> drawable = pending->drawable;
    if (!pending->queue || !drawable)
        return;
    id<MTLTexture> kept = pending->kept, target = drawable.texture;
    id<MTLCommandQueue> queue = pending->queue;
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    pending->queue = nil;
    if (!commands || target.width != kept.width || target.height != kept.height || target.pixelFormat != kept.pixelFormat)
        return;
    pending->drawable = nil;
    id<MTLBlitCommandEncoder> copy = [commands blitCommandEncoder];
    [copy copyFromTexture:kept toTexture:target];
    [copy endEncoding];
    watch_shown(pending, layer, queue, drawable, pending->frame.load(), 100);
    [commands presentDrawable:drawable];
    [commands commit];
}
// The presenter's next drawable, nil when none comes in time. The layer's own nextDrawable waits up to a second, and does
// when a window has just been covered, or draws faster than the display: macOS keeps presented drawables that long, also
// ones it says it has shown. So for a layer in a window another thread asks, and this waits a tenth of a second for it
// (many refreshes), and one refresh at 60 Hz once a present has got none. What comes later shows the frame dropped last,
// or is the next present's. A layer that does not sync to the display waits 1 ms, enough for the other thread to answer
// when a drawable is free: its program asked not to be held to the display's rate, and the display takes the newest frame.
static id<CAMetalDrawable> next_drawable(TzPresenter *presenter) {
    auto pending = presenter->pending;
    CAMetalLayer *layer = presenter->layer;
    std::unique_lock<std::mutex> held(pending->lock);
    ++pending->frame;
    pending->queue = nil;
    if (!pending->asked && !pending->drawable) {
        if (!layer.superlayer && !layer.delegate) {
            held.unlock();
            return [layer nextDrawable];
        }
        pending->asked = true;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
            @autoreleasepool {
                id<CAMetalDrawable> drawable = [layer nextDrawable];
                std::lock_guard<std::mutex> answer(pending->lock);
                pending->drawable = drawable;
                pending->asked = false;
                show_kept(pending, layer);
                pending->answered.notify_one();
            }
        });
    }
    pending->answered.wait_for(held, std::chrono::milliseconds(!layer.displaySyncEnabled ? 1 : presenter->late ? 16 : 100), [&] { return !pending->asked; });
    id<CAMetalDrawable> drawable = pending->drawable;
    pending->drawable = nil;
    presenter->late = !drawable;
    return drawable;
}
// Where a present draws: `drawable`, or for a dropped frame the texture that keeps it. nil without memory.
static id<MTLTexture> present_target(Encoder *e, TzPresenter *presenter, id<CAMetalDrawable> drawable) {
    if (drawable)
        return drawable.texture;
    auto &pending = *presenter->pending;
    std::lock_guard<std::mutex> held(pending.lock);
    if (!pending.kept) {
        auto d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:presenter->layer.pixelFormat width:presenter->width
            height:presenter->height mipmapped:NO];
        d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        d.storageMode = MTLStorageModePrivate;
        pending.kept = [e->command.device newTextureWithDescriptor:d];
    }
    return pending.kept;
}
// Presents `drawable` once the command buffer is scheduled (Metal then shows it after the buffer's work), as Apple
// recommends over presentDrawable:. A dropped frame may be shown from then on. 1, or 2 for a dropped one.
static uint32_t finish_present(Encoder *e, TzPresenter *presenter, id<CAMetalDrawable> drawable) {
    auto pending = presenter->pending;
    CAMetalLayer *layer = presenter->layer;
    if (drawable) {
        watch_shown(pending, layer, e->command.commandQueue, drawable, pending->frame.load(), 100);
        [e->command addScheduledHandler:^(id<MTLCommandBuffer>) { [drawable present]; }];
        return 1;
    }
    ++presenter->dropped;
    const uint64_t frame = pending->frame.load();
    [e->command addScheduledHandler:^(id<MTLCommandBuffer> scheduled) {
        std::lock_guard<std::mutex> held(pending->lock);
        if (pending->frame.load() != frame)
            return;
        pending->queue = scheduled.commandQueue;
        show_kept(pending, layer);
    }];
    return 2;
}
// Copies `image` into the presenter's next drawable with the open blit encoder, and
// presents the drawable when the command buffer completes. 1 when presented, 2 when the
// layer gave no drawable in time (the frame is dropped, or shown late), 0 when the image or
// drawable does not have the presenter's size and format.
extern "C" uint32_t tezhip_mtl_present(Encoder *e, TzPresenter *presenter, const TzImage *image) {
    if (!presenter || !image || !image->texture || !e->blit || image->texture.width != presenter->width ||
        image->texture.height != presenter->height || image->texture.pixelFormat != presenter->layer.pixelFormat)
        return 0;
    id<CAMetalDrawable> drawable = next_drawable(presenter);
    id<MTLTexture> target = present_target(e, presenter, drawable);
    if (target.width != presenter->width || target.height != presenter->height || target.pixelFormat != image->texture.pixelFormat)
        return 0;
    [e->blit copyFromTexture:image->texture sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
        sourceSize:MTLSizeMake(presenter->width, presenter->height, 1) toTexture:target destinationSlice:0 destinationLevel:0
        destinationOrigin:MTLOriginMake(0, 0, 0)];
    return finish_present(e, presenter, drawable);
}
// A mirrored present (recording's present_mirrored): `image` drawn into the layer's next drawable with its rows
// reversed and its format converted to the drawable's (tezhip_mtl_blit_image's pass), presented once the command
// buffer is scheduled. No other encoder is open. 1, 2 for a frame dropped as no drawable came, or 0.
extern "C" uint32_t tezhip_mtl_present_mirrored(Encoder *e, TzPresenter *presenter, const TzImage *image) {
    if (!presenter || !image || !image->texture || e->render || e->blit || e->compute || image->texture.width != presenter->width ||
        image->texture.height != presenter->height)
        return 0;
    id<CAMetalDrawable> drawable = next_drawable(presenter);
    TzImage target;
    target.texture = present_target(e, presenter, drawable);
    if (target.texture.width != presenter->width || target.texture.height != presenter->height)
        return 0;
    const uint32_t rect[8] = {0, 0, presenter->width, presenter->height, 0, presenter->height, presenter->width, 0};
    const uint32_t depths[4] = {0, 1, 0, 1};
    if (!tezhip_mtl_blit_image(e, image, &target, rect, 0, 0, 0, depths, 0, 0))
        return 0;
    return finish_present(e, presenter, drawable);
}
extern "C" void tezhip_mtl_end_blit(Encoder *e) {
    serial_update_blit(e, e->blit);
    [e->blit endEncoding];
    e->blit = nil;
}

extern "C" uint32_t tezhip_mtl_buffer_size(const TzBuffer *buffer, uint64_t *length) {
    if (!buffer || !buffer->storage)
        return 0;
    *length = buffer->length;
    return 1;
}
// The texels of a block of `format`: 4 by 4 for BC, ETC2 and EAC, an ASTC format's own; one for a format of texels.
TzExtent tezhip_block_size(MTLPixelFormat format) {
    switch (format) {
    case MTLPixelFormatASTC_4x4_LDR: case MTLPixelFormatASTC_4x4_sRGB: return {4, 4};
    case MTLPixelFormatASTC_5x4_LDR: case MTLPixelFormatASTC_5x4_sRGB: return {5, 4};
    case MTLPixelFormatASTC_5x5_LDR: case MTLPixelFormatASTC_5x5_sRGB: return {5, 5};
    case MTLPixelFormatASTC_6x5_LDR: case MTLPixelFormatASTC_6x5_sRGB: return {6, 5};
    case MTLPixelFormatASTC_6x6_LDR: case MTLPixelFormatASTC_6x6_sRGB: return {6, 6};
    case MTLPixelFormatASTC_8x5_LDR: case MTLPixelFormatASTC_8x5_sRGB: return {8, 5};
    case MTLPixelFormatASTC_8x6_LDR: case MTLPixelFormatASTC_8x6_sRGB: return {8, 6};
    case MTLPixelFormatASTC_8x8_LDR: case MTLPixelFormatASTC_8x8_sRGB: return {8, 8};
    case MTLPixelFormatASTC_10x5_LDR: case MTLPixelFormatASTC_10x5_sRGB: return {10, 5};
    case MTLPixelFormatASTC_10x6_LDR: case MTLPixelFormatASTC_10x6_sRGB: return {10, 6};
    case MTLPixelFormatASTC_10x8_LDR: case MTLPixelFormatASTC_10x8_sRGB: return {10, 8};
    case MTLPixelFormatASTC_10x10_LDR: case MTLPixelFormatASTC_10x10_sRGB: return {10, 10};
    case MTLPixelFormatASTC_12x10_LDR: case MTLPixelFormatASTC_12x10_sRGB: return {12, 10};
    case MTLPixelFormatASTC_12x12_LDR: case MTLPixelFormatASTC_12x12_sRGB: return {12, 12};
    default: return tezhip_block_bytes(format) ? TzExtent{4, 4} : TzExtent{1, 1};
    }
}
uint32_t tezhip_block_bytes(MTLPixelFormat format) {
    // ASTC's, each 16 bytes (the sRGB formats, then the LDR ones; HDR ones lie past them).
    if (format >= MTLPixelFormatASTC_4x4_sRGB && format <= MTLPixelFormatASTC_12x12_LDR)
        return 16;
    switch (format) {
    case MTLPixelFormatBC1_RGBA: case MTLPixelFormatBC1_RGBA_sRGB: case MTLPixelFormatBC4_RUnorm: case MTLPixelFormatBC4_RSnorm:
    case MTLPixelFormatETC2_RGB8: case MTLPixelFormatETC2_RGB8_sRGB: case MTLPixelFormatETC2_RGB8A1: case MTLPixelFormatETC2_RGB8A1_sRGB:
    case MTLPixelFormatEAC_R11Unorm: case MTLPixelFormatEAC_R11Snorm:
        return 8;
    case MTLPixelFormatBC2_RGBA: case MTLPixelFormatBC2_RGBA_sRGB: case MTLPixelFormatBC3_RGBA: case MTLPixelFormatBC3_RGBA_sRGB:
    case MTLPixelFormatBC5_RGUnorm: case MTLPixelFormatBC5_RGSnorm: case MTLPixelFormatBC6H_RGBUfloat: case MTLPixelFormatBC6H_RGBFloat:
    case MTLPixelFormatBC7_RGBAUnorm: case MTLPixelFormatBC7_RGBAUnorm_sRGB:
    case MTLPixelFormatEAC_RGBA8: case MTLPixelFormatEAC_RGBA8_sRGB: case MTLPixelFormatEAC_RG11Unorm: case MTLPixelFormatEAC_RG11Snorm:
        return 16;
    default: return 0;
    }
}
TzColorFormat tezhip_color_format(MTLPixelFormat format) {
    switch (format) {
    case MTLPixelFormatR8Unorm: case MTLPixelFormatR8Snorm: return {1, 0, 0};
    case MTLPixelFormatR8Uint: return {1, 1, 0};
    case MTLPixelFormatR8Sint: return {1, 1, 1};
    case MTLPixelFormatRG8Unorm: case MTLPixelFormatRG8Snorm: case MTLPixelFormatR16Unorm: case MTLPixelFormatR16Snorm:
    case MTLPixelFormatR16Float: return {2, 0, 0};
    case MTLPixelFormatB5G6R5Unorm: case MTLPixelFormatBGR5A1Unorm: case MTLPixelFormatA1BGR5Unorm: case MTLPixelFormatABGR4Unorm:
        return {2, 0, 0};
    case MTLPixelFormatRG8Uint: case MTLPixelFormatR16Uint: return {2, 1, 0};
    case MTLPixelFormatRG8Sint: case MTLPixelFormatR16Sint: return {2, 1, 1};
    case MTLPixelFormatRGBA8Unorm: case MTLPixelFormatRGBA8Unorm_sRGB: case MTLPixelFormatRGBA8Snorm:
    case MTLPixelFormatBGRA8Unorm: case MTLPixelFormatBGRA8Unorm_sRGB: case MTLPixelFormatRGB10A2Unorm:
    case MTLPixelFormatRG16Unorm: case MTLPixelFormatRG16Snorm: case MTLPixelFormatRG16Float: case MTLPixelFormatR32Float:
    case MTLPixelFormatRG11B10Float: case MTLPixelFormatRGB9E5Float: return {4, 0, 0};
    // Direct3D's R10G10B10_XR_BIAS_A2_UNORM (neutral.format_bgr10_xr): extended-range floats.
    case MTLPixelFormatBGR10_XR: return {4, 0, 0};
    case MTLPixelFormatRGBA8Uint: case MTLPixelFormatRGB10A2Uint: case MTLPixelFormatRG16Uint: case MTLPixelFormatR32Uint:
        return {4, 1, 0};
    case MTLPixelFormatRGBA8Sint: case MTLPixelFormatRG16Sint: case MTLPixelFormatR32Sint: return {4, 1, 1};
    case MTLPixelFormatRGBA16Unorm: case MTLPixelFormatRGBA16Snorm: case MTLPixelFormatRGBA16Float: case MTLPixelFormatRG32Float:
        return {8, 0, 0};
    case MTLPixelFormatRGBA16Uint: case MTLPixelFormatRG32Uint: return {8, 1, 0};
    case MTLPixelFormatRGBA16Sint: case MTLPixelFormatRG32Sint: return {8, 1, 1};
    case MTLPixelFormatRGBA32Float: return {16, 0, 0};
    case MTLPixelFormatRGBA32Uint: return {16, 1, 0};
    case MTLPixelFormatRGBA32Sint: return {16, 1, 1};
    default: return {0, 0, 0};
    }
}
// A clear color from its four 32-bit words: floats, or for an integer format integers of
// its signedness.
static MTLClearColor clear_color(MTLPixelFormat format, const uint32_t *words) {
    const TzColorFormat kind = tezhip_color_format(format);
    if (kind.integer && kind.sign)
        return MTLClearColorMake(int32_t(words[0]), int32_t(words[1]), int32_t(words[2]), int32_t(words[3]));
    if (kind.integer)
        return MTLClearColorMake(words[0], words[1], words[2], words[3]);
    float rgba[4];
    memcpy(rgba, words, sizeof rgba);
    return MTLClearColorMake(rgba[0], rgba[1], rgba[2], rgba[3]);
}
// The bytes a texel of `image`'s `aspect` (0 color, 1 depth, 2 stencil) takes in a buffer
// copy, or 0 when the image has no such aspect; see neutral.copy_texel_bytes.
extern "C" uint32_t tezhip_mtl_image_copy_texel(const TzImage *image, uint32_t aspect) {
    if (!image || !image->texture)
        return 0;
    switch (image->texture.pixelFormat) {
    case MTLPixelFormatDepth16Unorm: return aspect == 1 ? 2 : 0;
    case MTLPixelFormatDepth32Float: return aspect == 1 ? 4 : 0;
    case MTLPixelFormatDepth32Float_Stencil8: return aspect == 1 ? 4 : aspect == 2 ? 1 : 0;
    case MTLPixelFormatStencil8: return aspect == 2 ? 1 : 0;
    default:
        if (aspect != 0)
            return 0;
        // A block format's copies move whole blocks.
        if (const uint32_t block = tezhip_block_bytes(image->texture.pixelFormat))
            return block;
        return tezhip_color_format(image->texture.pixelFormat).bytes;
    }
}
// The extent of `image`'s level `level`, when it has that level and layer `layer`.
extern "C" uint32_t tezhip_mtl_image_subresource(const TzImage *image, uint32_t level, uint32_t layer, TzExtent *extent) {
    if (!image || !image->texture || level >= image->texture.mipmapLevelCount)
        return 0;
    const MTLTextureType type = image->texture.textureType;
    const NSUInteger layers = type == MTLTextureType3D ? std::max<NSUInteger>(1, image->texture.depth >> level)
        : image->texture.arrayLength * (type == MTLTextureTypeCube || type == MTLTextureTypeCubeArray ? 6 : 1);
    if (layer >= layers)
        return 0;
    *extent = {uint32_t(std::max<NSUInteger>(1, image->texture.width >> level)),
               uint32_t(std::max<NSUInteger>(1, image->texture.height >> level))};
    return 1;
}
extern "C" uint32_t tezhip_mtl_image_extent(const TzImage *image, TzExtent *extent) {
    if (!image || !image->texture)
        return 0;
    *extent = {uint32_t(image->texture.width), uint32_t(image->texture.height)};
    return 1;
}
// What replay reads of `pipeline`, waiting for one still being made in the background; 0 for one Metal refused.
extern "C" uint32_t tezhip_mtl_pipeline_state(const TzPipeline *pipeline, PipelineState *state) {
    if (!pipeline->settled()) [[unlikely]]
        return 0;
    const auto &rect = pipeline->scissor;
    *state = {pipeline->stageSets, pipeline->dynamicViewport, pipeline->dynamicScissor,
              {rect.x, rect.y, rect.width, rect.height}, pipeline->vertexSets, pipeline->vertexBase,
              pipeline->vertexPush, pipeline->fragmentPush, pipeline->dynamicStages ? pipeline->dynamicBindings : 0,
              pipeline->dynamicStages, (pipeline->pullsVertices ? 1u : 0u) | (pipeline->dynamicStrides ? 2u : 0u) | (pipeline->mesh ? 4u : 0u) |
              (pipeline->tess ? 8u : 0u) | (pipeline->object ? 16u : 0u) | (pipeline->provokingLast ? 32u : 0u),
              pipeline->dynamicStages ? pipeline->dynamicStarts : 0};
    return 1;
}
// Whether the encoder fills, clips and has no depth bias, as a new one does.
static bool raster_default(const Encoder *e) {
    return e->fill == MTLTriangleFillModeFill && e->clip == MTLDepthClipModeClip && e->depthBias[0] == 0 &&
           e->depthBias[1] == 0 && e->depthBias[2] == 0 && e->encoderBounds[0] == 0 && e->encoderBounds[1] == 1;
}
// Sets the encoder's depth bounds: 0 and 1 test nothing.
static void set_depth_bounds(Encoder *e, float least, float most) {
    if (least == e->encoderBounds[0] && most == e->encoderBounds[1])
        return;
    if (@available(macOS 26.0, *))
        [e->render setDepthTestMinBound:least maxBound:most];
    e->encoderBounds[0] = least;
    e->encoderBounds[1] = most;
}
// Sets the encoder's depth bias: constant factor, slope factor, clamp.
static void set_depth_bias(Encoder *e, const float *bias) {
    [e->render setDepthBias:bias[0] slopeScale:bias[1] clamp:bias[2]];
    memcpy(e->depthBias, bias, sizeof e->depthBias);
    e->rasterDefault = raster_default(e);
}
// The depth-stencil state of `pipeline` for depth key `key`, made on first use; nil when it
// cannot be made.
static id<MTLDepthStencilState> keyed_state(Encoder *e, const TzPipeline *pipeline, uint64_t key) {
    TzDepthStates &cache = *pipeline->depthStates;
    std::lock_guard<std::mutex> lock(cache.lock);
    auto found = cache.states.find(key);
    if (found != cache.states.end())
        return found->second;
    @autoreleasepool {
        id<MTLDepthStencilState> state =
            [e->command.device newDepthStencilStateWithDescriptor:tezhip_depth_descriptor(key, pipeline->hasDepth, pipeline->hasStencil)];
        if (state)
            cache.states.emplace(key, state);
        return state;
    }
}
// Sets the depth-stencil state `pipeline` takes, when it differs from the encoder's; Metal
// takes no nil state, so the device's no-test state restores the encoder's default. Key bits
// that packets set in this pass replace the pipeline's own.
static void apply_depth_stencil(Encoder *e, const TzPipeline *pipeline) {
    id<MTLDepthStencilState> state = pipeline->depthStencil;
    if (const uint64_t set = pipeline->depthKeyMask & e->depthKeySet) {
        id<MTLDepthStencilState> keyed = keyed_state(e, pipeline, (pipeline->depthKey & ~set) | (e->depthKey & set));
        if (keyed) state = keyed;
    }
    if (state != e->depthStencil) {
        [e->render setDepthStencilState:state ? state : pipeline->noDepthStencil];
        e->depthStencil = state;
    }
}
// The depth bias of a pipeline whose bias enable packets set: its factors (or those depth
// bias packets set, when it leaves them to packets) when on, none when off.
static void apply_bias(Encoder *e, const TzPipeline *pipeline) {
    const bool enabled = (e->rasterSet & 16) ? e->biasEnable != 0 : pipeline->biasStatic;
    const float *factors = (pipeline->dynamicDepthBias && e->dynamicBiasSet) ? e->dynamicBias : pipeline->biasFactors;
    const float none[3] = {0, 0, 0};
    const float *bias = enabled ? factors : none;
    if (memcmp(bias, e->depthBias, sizeof e->depthBias) != 0)
        set_depth_bias(e, bias);
}
// The cull mode, front face and topology of `pipeline`, with those raster state packets set in
// this pass in place of its own; culling both faces of triangles, or discarding, binds its
// discard variant; and the depth bias when packets enable it.
// The fill and depth clip modes `pipeline` draws with: its own, or those raster state packets set
// where it takes them from commands (extended dynamic state 3's polygon mode and depth clamp).
static void raster_modes(const Encoder *e, const TzPipeline *pipeline, MTLTriangleFillMode &fill, MTLDepthClipMode &clip) {
    const uint32_t set = pipeline->dynamicRaster & e->rasterSet;
    fill = (set & 64) ? (e->linesSet ? MTLTriangleFillModeLines : MTLTriangleFillModeFill) : pipeline->fill;
    clip = (set & 128) ? (e->clampSet ? MTLDepthClipModeClamp : MTLDepthClipModeClip) : pipeline->clip;
}
static void set_raster_modes(Encoder *e, MTLTriangleFillMode fill, MTLDepthClipMode clip) {
    if (fill != e->fill) {
        [e->render setTriangleFillMode:fill];
        e->fill = fill;
    }
    if (clip != e->clip) {
        [e->render setDepthClipMode:clip];
        e->clip = clip;
    }
    e->rasterDefault = raster_default(e);
}
static void apply_raster(Encoder *e, const TzPipeline *pipeline) {
    const uint32_t set = pipeline->dynamicRaster & e->rasterSet;
    MTLCullMode cull = pipeline->cull;
    bool discard = false;
    if (set & 1) {
        const MTLCullMode modes[] = {MTLCullModeNone, MTLCullModeFront, MTLCullModeBack, MTLCullModeNone};
        cull = modes[e->cullMode & 3];
        discard = e->cullMode == 3 && pipeline->triangles;
    }
    if ((set & 8) && e->discardEnable)
        discard = true;
    discard = discard && pipeline->discardState;
    if (discard != e->discarding) {
        [e->render setRenderPipelineState:discard ? pipeline->discardState : pipeline->state];
        e->discarding = discard;
    }
    [e->render setCullMode:cull];
    // A tessellation domain origin at the lower left (commands') mirrors the tessellated triangles'
    // orientation, which the front face then mirrors back.
    MTLWinding winding = (set & 2) ? (e->frontFace == 0 ? MTLWindingCounterClockwise : MTLWindingClockwise) : pipeline->winding;
    if ((set & 256) && e->lowerLeftSet)
        winding = winding == MTLWindingClockwise ? MTLWindingCounterClockwise : MTLWindingClockwise;
    [e->render setFrontFacingWinding:winding];
    e->topology = (set & 4) ? e->dynamicTopology : pipeline->topology;
    if (pipeline->dynamicRaster & 16)
        apply_bias(e, pipeline);
    if (pipeline->dynamicRaster & 0xc0) {
        MTLTriangleFillMode fill;
        MTLDepthClipMode clip;
        raster_modes(e, pipeline, fill, clip);
        set_raster_modes(e, fill, clip);
    }
}
// The pass's first geometry pipeline: argument sets are declared resident again, for the mesh
// stage too (a new identity for the encoder, TzSet::resident), as is the device's addressable
// memory.
// The pass's first mesh shading pipeline with a task stage adds the object stage the same way.
[[gnu::cold]] static void first_mesh(Encoder *e, bool object) {
    const MTLRenderStages added = MTLRenderStageMesh | (object ? MTLRenderStageObject : MTLRenderStages(0));
    e->residentStages |= added;
    e->pass = next_pass.fetch_add(1, std::memory_order_relaxed);
    if (e->addressedCount)
        [e->render useResources:e->addressed count:e->addressedCount usage:MTLResourceUsageRead | MTLResourceUsageWrite
                         stages:added];
}
// A pipeline reading state commands give (TzPipeline::commanded): a vertex function fetching as the
// draw lays out takes the layout at buffer 22, and zeros at the vertex buffer slots the pass has not
// bound (Metal wants a buffer at each it declares; their bytes are 0, so the function reads none); a
// fragment function applying the draw's sample mask takes it at buffer 19.
[[gnu::cold]] [[gnu::noinline]] static void bind_commanded(Encoder *e, uint32_t commanded) {
    if (commanded & 1) {
        static const uint32_t zeros[4] = {};
        stage_bytes(e, e->vertexLayout, sizeof e->vertexLayout, 22);
        for (uint32_t slot = 1; slot <= 16; ++slot)
            if (!(e->vertexBound & (1u << slot))) {
                stage_bytes(e, zeros, sizeof zeros, slot);
                e->vertexBound |= 1u << slot;
            }
    }
    if (commanded & 2)
        [e->render setFragmentBytes:&e->sampleMask length:sizeof e->sampleMask atIndex:19];
}
// Dynamic vertex input (vkCmdSetVertexInputEXT): locations `first` and `first + 1`'s words, or 8 binding
// strides from binding `first` (`strides`); sent again to a pipeline reading them.
// The vertex layout the encoder holds, into `out` (80 words), where a pass's preparing scan starts.
extern "C" void tezhip_mtl_current_vertex_layout(const Encoder *e, uint32_t *out) {
    memcpy(out, e->vertexLayout, sizeof e->vertexLayout);
}
extern "C" void tezhip_mtl_vertex_layout(Encoder *e, uint32_t first, const uint32_t *words, uint32_t strides) {
    if (strides) {
        if (first > 8)
            return;
        memcpy(&e->vertexLayout[64 + first], words, 8 * sizeof(uint32_t));
    } else {
        if (first > 14)
            return;
        memcpy(&e->vertexLayout[4 * first], words, 8 * sizeof(uint32_t));
    }
    if (e->render && e->pipeline && (e->pipeline->commanded & 1))
        stage_bytes(e, e->vertexLayout, sizeof e->vertexLayout, 22);
}
// The sample mask the draw gives (extended dynamic state 3's), for fragment functions applying it.
extern "C" void tezhip_mtl_sample_mask(Encoder *e, uint32_t mask) {
    e->sampleMask = mask;
    if (e->render && e->pipeline && (e->pipeline->commanded & 2))
        [e->render setFragmentBytes:&e->sampleMask length:sizeof e->sampleMask atIndex:19];
}
extern "C" void tezhip_mtl_bind_pipeline(Encoder *e, const TzPipeline *pipeline) {
    [e->render setRenderPipelineState:pipeline->state];
    // A switch between vertex and mesh functions: the pass words go to the new stage (replay
    // binds the rest again, Encoder::set_pipeline).
    if (pipeline->mesh != e->mesh || pipeline->object != e->object) [[unlikely]] {
        if ((pipeline->mesh && !(e->residentStages & MTLRenderStageMesh)) ||
            (pipeline->object && !(e->residentStages & MTLRenderStageObject)))
            first_mesh(e, pipeline->object);
        e->mesh = pipeline->mesh;
        e->object = pipeline->object;
        e->wordsSent = 0;
    }
    if (pipeline->dynamicRaster) [[unlikely]] {
        e->discarding = false;
        apply_raster(e, pipeline);
    } else {
        [e->render setCullMode:pipeline->cull];
        [e->render setFrontFacingWinding:pipeline->winding];
        e->topology = pipeline->topology;
    }
    if (pipeline->depthKeyMask) {
        apply_depth_stencil(e, pipeline);
    } else if (pipeline->depthStencil != e->depthStencil) {
        [e->render setDepthStencilState:pipeline->depthStencil ? pipeline->depthStencil : pipeline->noDepthStencil];
        e->depthStencil = pipeline->depthStencil;
    }
    e->pipeline = pipeline;
    if (pipeline->commanded) [[unlikely]]
        bind_commanded(e, pipeline->commanded);
    // The pass's view, for stages that read it and have not had it in this pass, and a draw
    // index of 0 (tezhip_mtl_draw_indirect leaves 0 there after its draws).
    if (const uint32_t stages = pipeline->wordStages & ~e->wordsSent) [[unlikely]] {
        if (stages & 1) stage_bytes(e, &e->view, sizeof e->view, 24);
        if (stages & 2) [e->render setFragmentBytes:&e->view length:sizeof e->view atIndex:24];
        if (stages & 4) {
            const uint32_t zero = 0;
            stage_bytes(e, &zero, sizeof zero, 23);
        }
        e->wordsSent |= stages;
    }
    if (pipeline->depthStencil && !pipeline->dynamicStencilReference)
        [e->render setStencilFrontReferenceValue:pipeline->stencilFront backReferenceValue:pipeline->stencilBack];
    if (pipeline->blendConstants && !pipeline->dynamicBlendConstants)
        [e->render setBlendColorRed:pipeline->blendColor[0] green:pipeline->blendColor[1] blue:pipeline->blendColor[2]
                              alpha:pipeline->blendColor[3]];
    // Most pipelines and encoders fill, clip and have no bias: nothing to set.
    if (pipeline->rasterDefault && e->rasterDefault)
        return;
    // A pipeline taking its polygon mode or depth clamp from commands is never rasterDefault.
    MTLTriangleFillMode fill = pipeline->fill;
    MTLDepthClipMode clip = pipeline->clip;
    if (pipeline->dynamicRaster & 0xc0) [[unlikely]]
        raster_modes(e, pipeline, fill, clip);
    if (fill != e->fill) {
        [e->render setTriangleFillMode:fill];
        e->fill = fill;
    }
    if (clip != e->clip) {
        [e->render setDepthClipMode:clip];
        e->clip = clip;
    }
    if (!pipeline->dynamicDepthBias && !(pipeline->dynamicRaster & 16) &&
        memcmp(pipeline->depthBias, e->depthBias, sizeof e->depthBias) != 0)
        set_depth_bias(e, pipeline->depthBias);
    if (pipeline->depthBounds)
        set_depth_bounds(e, e->bounds[0], e->bounds[1]);
    else
        set_depth_bounds(e, 0, 1);
    e->rasterDefault = raster_default(e);
}
// Dynamic state from packets, for a bound pipeline that reads it: the depth bias (constant
// factor, clamp, slope factor, as Vulkan orders them), the blend constants, and each
// face's stencil reference.
extern "C" void tezhip_mtl_depth_bias(Encoder *e, const float *values) {
    const float bias[3] = {values[0], values[2], values[1]};
    memcpy(e->dynamicBias, bias, sizeof bias);
    e->dynamicBiasSet = true;
    if (e->pipeline && (e->pipeline->dynamicRaster & 16))
        apply_bias(e, e->pipeline);
    else
        set_depth_bias(e, bias);
}
// The bound pipeline's dynamic buffer offsets, sixteen words at buffer 17 for the stages in
// `stages` (1 vertex, 2 fragment).
extern "C" void tezhip_mtl_dynamic_offsets(Encoder *e, const uint32_t *offsets, uint32_t stages) {
    if (stages & 1) [e->render setVertexBytes:offsets length:16 * sizeof(uint32_t) atIndex:17];
    if (stages & 4) [[unlikely]] [e->render setMeshBytes:offsets length:16 * sizeof(uint32_t) atIndex:17];
    if (stages & 8) [[unlikely]] [e->render setObjectBytes:offsets length:16 * sizeof(uint32_t) atIndex:17];
    if (stages & 2) [e->render setFragmentBytes:offsets length:16 * sizeof(uint32_t) atIndex:17];
}
extern "C" void tezhip_mtl_blend_constants(Encoder *e, const float *rgba) {
    [e->render setBlendColorRed:rgba[0] green:rgba[1] blue:rgba[2] alpha:rgba[3]];
}
extern "C" void tezhip_mtl_stencil_reference(Encoder *e, uint32_t front, uint32_t back) {
    [e->render setStencilFrontReferenceValue:front & 0xff backReferenceValue:back & 0xff];
}
// Stencil masks (front and back compare, front and back write) for the pass's pipelines
// that leave them to packets, applied now when the bound one does.
extern "C" void tezhip_mtl_stencil_masks(Encoder *e, const uint32_t *masks) {
    const uint64_t bits = uint64_t(masks[0] & 0xff) << 30 | uint64_t(masks[1] & 0xff) << 38 | uint64_t(masks[2] & 0xff) << 46 |
                          uint64_t(masks[3] & 0xff) << 54;
    const uint64_t field = 0xffffffffull << 30;
    e->depthKey = (e->depthKey & ~field) | bits;
    e->depthKeySet |= field;
    if (e->pipeline && e->pipeline->depthKeyMask)
        apply_depth_stencil(e, e->pipeline);
}
// Extended dynamic state (VK_EXT_extended_dynamic_state) for the pass's pipelines that leave it
// to packets, applied now when the bound one does: the raster state (values[0] Vulkan's cull
// mode, [1] front face, [2] topology, [3] which of them) and the depth and stencil tests
// (values[0..2] depth test, write and compare, [3] stencil test, [4] and [5] the front and back
// stencil ops, fail | pass << 4 | depth fail << 8 | compare << 12, [6] which of them).
extern "C" void tezhip_mtl_raster_state(Encoder *e, const uint32_t *values) {
    if (values[3] & 1) e->cullMode = values[0];
    if (values[3] & 2) e->frontFace = values[1];
    if (values[3] & 4) {
        e->dynamicTopology = MTLPrimitiveType(std::min<uint32_t>(values[2], 4));   // VkPrimitiveTopology 0-4 is Metal's numbering
        e->dynamicVkTopology = values[2];
    }
    if (values[3] & 8) e->discardEnable = values[4];
    if (values[3] & 16) e->biasEnable = values[5];
    if (values[3] & 32) e->restartEnable = values[6];
    if (values[3] & 64) e->linesSet = (values[7] & 1) != 0;
    if (values[3] & 128) e->clampSet = (values[7] & 2) != 0;
    if (values[3] & 256) e->lowerLeftSet = (values[7] & 4) != 0;
    e->rasterSet |= values[3];
    if (e->pipeline && e->pipeline->dynamicRaster)
        apply_raster(e, e->pipeline);
}
extern "C" void tezhip_mtl_depth_stencil_state(Encoder *e, const uint32_t *values) {
    // neutral.packet_depth_bounds.
    if (values[6] == 32) [[unlikely]] {
        memcpy(e->bounds, values, sizeof e->bounds);
        if (e->pipeline && e->pipeline->depthBounds) {
            set_depth_bounds(e, e->bounds[0], e->bounds[1]);
            e->rasterDefault = raster_default(e);
        }
        return;
    }
    uint64_t bits = 0, field = 0;
    if (values[6] & 1) { bits |= values[0] ? 1 : 0; field |= 1; }
    if (values[6] & 2) { bits |= values[1] ? 2 : 0; field |= 2; }
    if (values[6] & 4) { bits |= uint64_t(values[2] & 7) << 2; field |= 0x1c; }
    if (values[6] & 8) { bits |= values[3] ? 0x20 : 0; field |= 0x20; }
    if (values[6] & 16) {
        for (int f = 0; f < 2; ++f) {
            const uint32_t ops = values[4 + f];
            bits |= tezhip_face_ops(ops & 15, (ops >> 4) & 15, (ops >> 8) & 15, (ops >> 12) & 15) << (6 + 12 * f);
        }
        field |= 0xffffffull << 6;
    }
    e->depthKey = (e->depthKey & ~field) | bits;
    e->depthKeySet |= field;
    if (e->pipeline && e->pipeline->depthKeyMask)
        apply_depth_stencil(e, e->pipeline);
}
// The stride `pipeline` names for vertex binding `binding`, for a bind that gave none.
extern "C" uint32_t tezhip_mtl_pipeline_stride(const TzPipeline *pipeline, uint32_t binding) {
    return binding < 16 ? pipeline->strides[binding] : 0;
}
// A vertex buffer bound with its binding's stride, for a pipeline whose vertex binds give them.
extern "C" void tezhip_mtl_bind_vertex_strided(Encoder *e, uint32_t slot, const TzBuffer *buffer, uint64_t offset, uint32_t stride) {
    [e->render setVertexBuffer:buffer->storage offset:buffer->offset + offset attributeStride:stride atIndex:slot];
}
// A geometry pipeline's mesh function pulls its attributes, so its vertex buffers bind through
// tezhip_mtl_bind_vertex_bounded.
extern "C" void tezhip_mtl_bind_vertex(Encoder *e, uint32_t slot, const TzBuffer *buffer, uint64_t offset) {
    [e->render setVertexBuffer:buffer->storage offset:buffer->offset + offset atIndex:slot];
}
// A vertex buffer for a pipeline that pulls its attributes (a robust device's): bound as
// tezhip_mtl_bind_vertex binds it, with the bytes the binding has from its offset, which the
// vertex function bounds its fetches by, sent at buffer 18. Replay binds every vertex buffer
// this way again when such a pipeline is bound.
// No vertex buffer at `slot` (robustness2's null one): no bytes for a pulling vertex function's
// fetches, which then read zeros converted by their formats. Metal wants a buffer at every index
// a function declares, so a few inline zero bytes stand there (never read).
extern "C" void tezhip_mtl_bind_vertex_null(Encoder *e, uint32_t slot) {
    static const uint32_t zeros[4] = {};
    stage_bytes(e, zeros, sizeof zeros, slot);
    if (slot >= 17)
        return;
    e->vertexBound |= 1u << slot;
    e->vertexBytes[slot] = 0;
    e->vertexBytes[16 + slot] = 0;
    stage_bytes(e, &e->vertexBytes[1], 32 * sizeof(uint32_t), 18);
}
// `size`, when not 0, bounds the bytes from the offset further (a vkCmdBindVertexBuffers2EXT
// size under robustBufferAccess2); `stride` is the binding's for a pipeline whose vertex binds
// give strides (Rumi reads it 16 entries past the bytes).
extern "C" void tezhip_mtl_bind_vertex_bounded(Encoder *e, uint32_t slot, const TzBuffer *buffer, uint64_t offset, uint32_t size,
                                              uint32_t stride) {
    stage_buffer(e, buffer->storage, buffer->offset + offset, slot);
    if (slot >= 17)
        return;
    e->vertexBound |= 1u << slot;
    uint64_t bytes = offset <= buffer->length ? std::min<uint64_t>(buffer->length - offset, UINT32_MAX) : 0;
    if (size) bytes = std::min<uint64_t>(bytes, size);
    e->vertexBytes[slot] = uint32_t(bytes);
    e->vertexBytes[16 + slot] = stride;
    stage_bytes(e, &e->vertexBytes[1], 32 * sizeof(uint32_t), 18);
}
// Binds a set at `slot` for the stages in `stages` (1 vertex, 2 fragment, 4 mesh). A uniform
// set's binding may start `offset` bytes into its range, which replay checks against
// tezhip_mtl_set_range. Other sets take offset 0.
extern "C" uint32_t tezhip_mtl_bind_set(Encoder *e, uint32_t slot, TzSet *set, uint64_t offset, uint32_t stages) {
    if (!set)
        return 0;
    if (set->kind == TzBinding::Uniform) {
        if (!set->buffer)
            return 0;
        // Directly bound buffers need no residency declaration.
        if (stages & 1) [e->render setVertexBuffer:set->buffer offset:set->offset + offset atIndex:slot];
        if (stages & 4) [[unlikely]] [e->render setMeshBuffer:set->buffer offset:set->offset + offset atIndex:slot];
        if (stages & 8) [[unlikely]] [e->render setObjectBuffer:set->buffer offset:set->offset + offset atIndex:slot];
        if (stages & 2) [e->render setFragmentBuffer:set->buffer offset:set->offset + offset atIndex:slot];
        return 1;
    }
    if (!set->arguments || offset)
        return 0;
    // A declaration covers every later draw in the encoder, so declare once per pass,
    // for both stages, whichever pipeline reads the set next.
    if (__atomic_load_n(&set->resident, __ATOMIC_RELAXED) != e->pass) {
        const auto both = e->residentStages;
        if (set->kind == TzBinding::Table) {
            const TzTable &table = *set->table;
            for (uint32_t bits = table.resident; bits; bits &= bits - 1) {
                // Storage buffers and images, which shaders may write, are declared written.
                const uint32_t b = __builtin_ctz(bits);
                const auto usage = (table.writable >> b) & 1u ? MTLResourceUsageRead | MTLResourceUsageWrite : MTLResourceUsageRead;
                [e->render useResource:table.resources[b] usage:usage stages:both];
            }
            // Descriptor arrays' and wide bindings' elements, by owner (TzElements::owners).
            if (TzElements *elements = set->elements.get()) {
                os_unfair_lock_lock(&elements->lock);
                for (const auto &owner : elements->owners) {
                    if (owner.heap)
                        [e->render useHeap:owner.object stages:both];
                    else
                        [e->render useResource:owner.object
                                         usage:owner.writable ? MTLResourceUsageRead | MTLResourceUsageWrite : MTLResourceUsageRead
                                        stages:both];
                }
                os_unfair_lock_unlock(&elements->lock);
            }
        } else {
            if (set->buffer) [e->render useResource:set->buffer usage:MTLResourceUsageRead stages:both];
            if (set->texture) [e->render useResource:set->texture usage:MTLResourceUsageRead stages:both];
        }
        __atomic_store_n(&set->resident, e->pass, __ATOMIC_RELAXED);
    }
    if (stages & 1) [e->render setVertexBuffer:set->arguments offset:set->argument_offset atIndex:slot];
    if (stages & 4) [[unlikely]] [e->render setMeshBuffer:set->arguments offset:set->argument_offset atIndex:slot];
    if (stages & 8) [[unlikely]] [e->render setObjectBuffer:set->arguments offset:set->argument_offset atIndex:slot];
    if (stages & 2) [e->render setFragmentBuffer:set->arguments offset:set->argument_offset atIndex:slot];
    return 1;
}
// Sets the push constants each stage reads, from the start of `words`.
extern "C" void tezhip_mtl_push(Encoder *e, const uint32_t *words, uint32_t vertexBytes, uint32_t fragmentBytes) {
    if (vertexBytes) [e->render setVertexBytes:words length:vertexBytes atIndex:0];
    if (fragmentBytes) [e->render setFragmentBytes:words length:fragmentBytes atIndex:0];
}
// A geometry pipeline's push constants: its mesh function's and its fragment function's.
extern "C" void tezhip_mtl_push_mesh(Encoder *e, const uint32_t *words, uint32_t meshBytes, uint32_t fragmentBytes) {
    if (meshBytes) [e->render setMeshBytes:words length:meshBytes atIndex:0];
    if (meshBytes && e->object) [e->render setObjectBytes:words length:meshBytes atIndex:0];
    if (fragmentBytes) [e->render setFragmentBytes:words length:fragmentBytes atIndex:0];
}
// Moves a bound uniform set to `offset` bytes into its range, for the stages it is
// bound for.
extern "C" void tezhip_mtl_set_offset(Encoder *e, uint32_t slot, const TzSet *set, uint64_t offset, uint32_t stages) {
    if (stages & 1) [e->render setVertexBufferOffset:set->offset + offset atIndex:slot];
    if (stages & 4) [[unlikely]] [e->render setMeshBufferOffset:set->offset + offset atIndex:slot];
    if (stages & 8) [[unlikely]] [e->render setObjectBufferOffset:set->offset + offset atIndex:slot];
    if (stages & 2) [e->render setFragmentBufferOffset:set->offset + offset atIndex:slot];
}
// A uniform set's range and the bytes its buffer holds past that range's start,
// so replay can validate a binding offset. Other sets report no range.
extern "C" uint32_t tezhip_mtl_set_range(const TzSet *set, uint64_t *length, uint64_t *available) {
    if (!set || set->kind != TzBinding::Uniform || !set->buffer)
        return 0;
    *length = set->length;
    *available = set->buffer.length - set->offset;
    return 1;
}
extern "C" void tezhip_mtl_viewport(Encoder *e, const TzPipeline *pipeline, const float *values) {
    MTLViewport viewport = values ? MTLViewport{values[0], values[1], values[2], values[3], values[4], values[5]}
                                 : pipeline->viewport;
    [e->render setViewport:viewport];
}
extern "C" void tezhip_mtl_scissor(Encoder *e, const TzRect *rect) {
    MTLScissorRect scissor{rect->x, rect->y, rect->width, rect->height};
    [e->render setScissorRect:scissor];
}
// Viewports 0 to `count` (at most 16, multiViewport): six floats each.
extern "C" void tezhip_mtl_viewports(Encoder *e, uint32_t count, const float *values) {
    MTLViewport viewports[16];
    count = std::min<uint32_t>(count, 16);
    for (uint32_t i = 0; i < count; ++i)
        viewports[i] = MTLViewport{values[6 * i], values[6 * i + 1], values[6 * i + 2], values[6 * i + 3], values[6 * i + 4], values[6 * i + 5]};
    [e->render setViewports:viewports count:count];
}
// Scissors 0 to `count` (at most 16), each within the attachments.
extern "C" void tezhip_mtl_scissors(Encoder *e, uint32_t count, const TzRect *rects) {
    MTLScissorRect scissors[16];
    count = std::min<uint32_t>(count, 16);
    for (uint32_t i = 0; i < count; ++i)
        scissors[i] = MTLScissorRect{rects[i].x, rects[i].y, rects[i].width, rects[i].height};
    [e->render setScissorRects:scissors count:count];
}
// Before a draw of `instances` instances while a query counts: its next slot when the current
// one's draws could pass visibility_slot_samples, while the pass has slots left.
static constexpr uint64_t visibility_slot_samples = 1ull << 31;
static inline void visibility_draw(Encoder *e, uint64_t instances) {
    if (e->visibilityMode == MTLVisibilityResultModeDisabled) [[likely]]
        return;
    const uint64_t covered = e->visibilityDrawSamples * std::max<uint64_t>(instances, 1);
    if (e->visibilityCounted != 0 && e->visibilityCounted + covered > visibility_slot_samples &&
        e->visibilityNext < e->visibilityCapacity)
        next_slot(e);
    e->visibilityCounted += covered;
}
// Draws a run of identical draws. Each remains a separate native draw so
// instance and primitive IDs restart as the API requires.
// An 8-bit index buffer's width (recording.index_narrow): its draws take 16-bit copies of their
// indices, widened before the pass began (tezhip_mtl_widen_indices).
static constexpr uint32_t narrow_indices = 3;
// Whether a draw with `pipeline` restarts strips at 0xFF: as raster state packets set it where the
// pipeline takes primitive restart dynamically (`raster_set` bit 5), else as the pipeline does.
static inline bool restarts_strips(const TzPipeline *pipeline, uint32_t raster_set, uint32_t restart) {
    return (pipeline->dynamicRaster & 32) && (raster_set & 32) ? restart != 0 : pipeline->meshRestart;
}
// The widened copy of `count` 8-bit indices of `index` from byte `offset` that a draw with the bound
// pipeline and raster state takes (its indices from the copy's start): the first queued copy from
// the next of the same source, bytes, count and restart, skipping those of draws replay left
// undrawn (empty or scissored away); nullptr when the pass prepared none.
__attribute__((cold, noinline)) static const TzBuffer *widened_index(Encoder *e, const TzBuffer *index, uint64_t offset,
                                                                    uint32_t count) {
    if (!e->pipeline)
        return nullptr;
    const bool restarts = restarts_strips(e->pipeline, e->rasterSet, e->restartEnable);
    const uint64_t at = index->offset + offset;
    for (size_t i = e->widenNext; i < e->widened.size(); ++i) {
        const auto &w = e->widened[i];
        if (w.queued && w.source == index->storage && w.at == at && w.count == count && w.restarts == restarts) {
            e->widenNext = i + 1;
            return &w.copy;
        }
    }
    return nullptr;
}
// The indices an indirect draw with 8-bit indices may read: the bound buffer's from its offset.
static inline uint32_t narrow_range(const TzBuffer *index, uint64_t offset) {
    return offset < index->length ? uint32_t(std::min<uint64_t>(index->length - offset, UINT32_MAX)) : 0;
}
// Before a pass, `count` 8-bit indices of `index` from byte `offset` widened to 16 bits in its
// scratch, for its draw with `pipeline` (8-bit indices: Metal draws take 16- and 32-bit ones alone).
// 0xFF becomes the restart index 0xFFFF where the draw restarts strips: as `restart` says where the
// pipeline takes primitive restart dynamically and raster state packets set it (`raster_set` bit
// 5), else as the pipeline does. Queued (`queued`), the pass's draws with 8-bit indices take the
// copies in order (widened_index); else the copy is only returned, for a tessellated or geometry
// draw prepared from it. nullptr on failure.
extern "C" const TzBuffer *tezhip_mtl_widen_indices(Encoder *e, const TzPipeline *pipeline, uint32_t raster_set, uint32_t restart,
                                                  const TzBuffer *index, uint64_t offset, uint32_t count, uint32_t queued) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !pipeline || !index || !e->compute || !count)
        return nullptr;
    uint64_t base = 0;
    id<MTLBuffer> scratch = pass_scratch(e, 2ull * count, base);
    if (!scratch)
        return nullptr;
    const bool restarts = restarts_strips(pipeline, raster_set, restart);
    // The source bound at a word boundary, the first index's byte within it.
    const uint64_t at = index->offset + offset;
    const uint32_t params[4] = {count, uint32_t(at & 3), restarts ? 1u : 0u, 0};
    id<MTLComputeCommandEncoder> c = e->compute;
    [c setComputePipelineState:u->widenIndices];
    [c setBuffer:index->storage offset:at & ~uint64_t(3) atIndex:0];
    [c setBuffer:scratch offset:base atIndex:1];
    [c setBytes:params length:sizeof params atIndex:2];
    [c dispatchThreads:MTLSizeMake(count, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(count, 256u), 1, 1)];
    [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
    e->widened.push_back(Encoder::Widened{index->storage, at, count, restarts, queued != 0, TzBuffer{scratch, base, 2ull * count}});
    return &e->widened.back().copy;
}

extern "C" void tezhip_mtl_draw(Encoder *e, const TzBuffer *index,
                            uint32_t wide, uint64_t offset, const TzDraw *draw, uint32_t repeats) {
    if (wide == narrow_indices) [[unlikely]] {
        index = widened_index(e, index, offset, draw->indices);
        if (!index)
            return;
        wide = 0;
        offset = 0;
    }
    MTLIndexType type = wide ? MTLIndexTypeUInt32 : MTLIndexTypeUInt16;
    for (uint32_t i = 0; i < repeats; ++i) {
        visibility_draw(e, draw->instances);
        [e->render drawIndexedPrimitives:e->topology indexCount:draw->indices indexType:type
            indexBuffer:index->storage indexBufferOffset:index->offset + offset instanceCount:draw->instances
            baseVertex:draw->baseVertex baseInstance:draw->firstInstance];
    }
}

// `count` indirect draws whose parameters `storage` holds from `from`, `stride` bytes apart, in
// the layouts Vulkan and Metal share; indexed ones (with `index`) read the index buffer from
// `index_offset`.
static inline void draw_records(Encoder *e, const TzPipeline *pipeline, const TzBuffer *index, uint32_t wide, uint64_t index_offset,
                                id<MTLBuffer> storage, uint64_t from, uint32_t count, uint32_t stride) {
    const MTLIndexType type = wide ? MTLIndexTypeUInt32 : MTLIndexTypeUInt16;
    // A vertex function reading the draw index has each draw's (DrawIndex), and 0 again after
    // them, as binding the pipeline left it.
    const bool numbered = pipeline->wordStages & 4;
    for (uint32_t i = 0; i < count; ++i) {
        if (numbered && i > 0) [e->render setVertexBytes:&i length:sizeof i atIndex:23];
        const NSUInteger at = from + uint64_t(i) * stride;
        visibility_draw(e, 1);
        if (index)
            [e->render drawIndexedPrimitives:e->topology indexType:type indexBuffer:index->storage
                indexBufferOffset:index->offset + index_offset indirectBuffer:storage indirectBufferOffset:at];
        else
            [e->render drawPrimitives:e->topology indirectBuffer:storage indirectBufferOffset:at];
    }
    if (numbered && count > 1) {
        const uint32_t zero = 0;
        [e->render setVertexBytes:&zero length:sizeof zero atIndex:23];
    }
}
// The draw index (DrawIndex) the draws after it read, a multi-draw's (recording's set_draw_index), where the bound
// pipeline's vertex or mesh stage reads it (TzPipeline::wordStages bit 2): the word at buffer 23, as draw_records binds
// each indirect draw's. Binding a pipeline sets 0 there.
extern "C" void tezhip_mtl_draw_index(Encoder *e, uint32_t index) {
    if (e->pipeline && (e->pipeline->wordStages & 4))
        stage_bytes(e, &index, sizeof index, 23);
}
// `count` indirect draws whose parameters `buffer` holds from `offset`, `stride` bytes apart.
extern "C" void tezhip_mtl_draw_indirect(Encoder *e, const TzPipeline *pipeline, const TzBuffer *index, uint32_t wide,
                                     uint64_t index_offset, const TzBuffer *buffer, uint64_t offset, uint32_t count,
                                     uint32_t stride) {
    // 8-bit indices: the copy of the binding's, from its offset (so the commands' first indices hold).
    if (index && wide == narrow_indices) [[unlikely]] {
        index = widened_index(e, index, index_offset, narrow_range(index, index_offset));
        if (!index)
            return;
        wide = 0;
        index_offset = 0;
    }
    draw_records(e, pipeline, index, wide, index_offset, buffer->storage, buffer->offset + offset, count, stride);
}
static uint32_t split_mesh_tasks(Encoder *e, const Utilities *u, const TzPipeline *p, id<MTLBuffer> args, uint64_t at, uint32_t count,
                                 uint32_t stride);
// Before a pass, its indirect draws counted by a buffer (vkCmdDrawIndirectCount,
// vkCmdDrawMeshTasksIndirectCountEXT): `most` records of `args` from `offset`, `stride` bytes apart,
// copied into the pass's scratch, those from the count `counts` holds at `count_offset` on zeroed
// (tezhip_count_copy): for tezhip_mtl_count_draw, records of `kind` 0 (draws) or 1 (indexed draws);
// for tezhip_mtl_mesh_count_draw, those of kind 2 (mesh tasks draws of `pipeline`), split into
// parts as their pipeline takes them (split_mesh_tasks). 0 when it cannot (no compute encoder, no
// scratch).
extern "C" uint32_t tezhip_mtl_count_prepare(Encoder *e, const TzPipeline *pipeline, const TzBuffer *args, uint64_t offset,
                                          const TzBuffer *counts, uint64_t count_offset, uint32_t most, uint32_t stride, uint32_t kind) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !args || !counts || !e->compute || !most || kind > 2)
        return 0;
    // A mesh tasks draw of another pipeline is refused as it draws.
    if (kind == 2 && (!pipeline || !pipeline->meshlet))
        return 1;
    const uint32_t words = kind == 2 ? 3 : kind == 1 ? 5 : 4;
    uint64_t base = 0;
    id<MTLBuffer> scratch = pass_scratch(e, 4ull * words * most, base);
    if (!scratch)
        return 0;
    const uint32_t params[4] = {most, stride, words, 0};
    id<MTLComputeCommandEncoder> c = e->compute;
    [c setComputePipelineState:u->countCopy];
    [c setBuffer:args->storage offset:args->offset + offset atIndex:0];
    [c setBuffer:counts->storage offset:counts->offset + count_offset atIndex:1];
    [c setBuffer:scratch offset:base atIndex:2];
    [c setBytes:params length:sizeof params atIndex:3];
    [c dispatchThreads:MTLSizeMake(most, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(most, 64u), 1, 1)];
    if (kind == 2) {
        // Split as mesh tasks draws are, from the copy (12 bytes a draw), once it is written.
        [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        return split_mesh_tasks(e, u, pipeline, scratch, base, most, 12);
    }
    e->countJobs.push_back({scratch, base, most});
    return 1;
}
// Before a pass, a geometry or tessellation pipeline's counted draws (vkCmdDrawIndirectCount): `most`
// records of `args` from `offset`, `stride` bytes apart, copied as `words` words each into the pass's
// scratch, those from the count `counts` holds at `count_offset` on zeroed (tezhip_count_copy, then a
// barrier), as a buffer the pipeline's prepare (tezhip_mtl_mesh_prepare, tezhip_mtl_tess_prepare_indirect)
// reads `most` draws from, 4 * `words` bytes apart; the zeroed ones draw nothing. Null when it cannot.
extern "C" const TzBuffer *tezhip_mtl_count_copy(Encoder *e, const TzBuffer *args, uint64_t offset, const TzBuffer *counts,
                                              uint64_t count_offset, uint32_t most, uint32_t stride, uint32_t words) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !args || !counts || !e->compute || !most || (words != 4 && words != 5))
        return nullptr;
    uint64_t base = 0;
    id<MTLBuffer> scratch = pass_scratch(e, 4ull * words * most, base);
    if (!scratch)
        return nullptr;
    const uint32_t params[4] = {most, stride, words, 0};
    id<MTLComputeCommandEncoder> c = e->compute;
    [c setComputePipelineState:u->countCopy];
    [c setBuffer:args->storage offset:args->offset + offset atIndex:0];
    [c setBuffer:counts->storage offset:counts->offset + count_offset atIndex:1];
    [c setBuffer:scratch offset:base atIndex:2];
    [c setBytes:params length:sizeof params atIndex:3];
    [c dispatchThreads:MTLSizeMake(most, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(most, 64u), 1, 1)];
    [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
    e->countCopies.push_back(TzBuffer{scratch, base, 4ull * words * most});
    return &e->countCopies.back();
}
// Conditional rendering (VK_EXT_conditional_rendering): a command's arguments copied into scratch, zeroed unless the 32-bit
// predicate `predicate` holds at `predicate_offset` (is not zero; is zero where `inverted`) (tezhip_condition_copy, then a
// barrier): `most` records of `words` words (3 to 5) from `args` at `offset`, `stride` bytes apart, or each the words
// `record` holds (`args` null); with `counts`, those from the count it holds at `count_offset` on zeroed too. The copy is
// at `base` of the buffer returned; nil when it cannot (no compute encoder, the predicate past its buffer, no scratch).
static id<MTLBuffer> condition_copy(Encoder *e, const TzBuffer *predicate, uint64_t predicate_offset, uint32_t inverted, const TzBuffer *args,
                                    uint64_t offset, const uint32_t *record, const TzBuffer *counts, uint64_t count_offset, uint32_t most,
                                    uint32_t stride, uint32_t words, uint64_t &base) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !e->compute || !predicate || predicate_offset % 4 || predicate_offset > predicate->length ||
        predicate->length - predicate_offset < 4 || !most || words < 3 || words > 5 || (!args && !record))
        return nil;
    id<MTLBuffer> scratch = pass_scratch(e, 4ull * words * most, base);
    if (!scratch)
        return nil;
    uint32_t words_held[5] = {};
    if (!args)
        memcpy(words_held, record, 4 * words);
    const uint32_t params[4] = {most, args ? stride : 0u, words, (args ? 0u : 1u) | (inverted ? 2u : 0u) | (counts ? 4u : 0u)};
    // Buffers the kernel leaves unread are bound to the predicate's, which is bound in any case.
    const TzBuffer *source = args ? args : predicate, *count = counts ? counts : predicate;
    id<MTLComputeCommandEncoder> c = e->compute;
    [c setComputePipelineState:u->conditionCopy];
    [c setBuffer:source->storage offset:source->offset + (args ? offset : predicate_offset) atIndex:0];
    [c setBuffer:count->storage offset:count->offset + (counts ? count_offset : predicate_offset) atIndex:1];
    [c setBuffer:scratch offset:base atIndex:2];
    [c setBytes:params length:sizeof params atIndex:3];
    [c setBuffer:predicate->storage offset:predicate->offset + predicate_offset atIndex:4];
    [c setBytes:words_held length:sizeof words_held atIndex:5];
    [c dispatchThreads:MTLSizeMake(most, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(most, 64u), 1, 1)];
    [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
    return scratch;
}
// Before a pass, a conditional draw's or clear's arguments copied as condition_copy says, returned as a buffer of `most`
// records 4 * `words` bytes apart that stays until the pass ends, which the pass's conditional commands take in order
// (tezhip_mtl_condition_take) where `queue`. Null when it cannot.
extern "C" const TzBuffer *tezhip_mtl_condition_copy(Encoder *e, const TzBuffer *predicate, uint64_t predicate_offset, uint32_t inverted,
                                                  const TzBuffer *args, uint64_t offset, const uint32_t *record, const TzBuffer *counts,
                                                  uint64_t count_offset, uint32_t most, uint32_t stride, uint32_t words, uint32_t queue) {
    uint64_t base = 0;
    id<MTLBuffer> scratch = condition_copy(e, predicate, predicate_offset, inverted, args, offset, record, counts, count_offset, most, stride,
                                           words, base);
    if (!scratch)
        return nullptr;
    e->countCopies.push_back(TzBuffer{scratch, base, 4ull * words * most});
    if (queue)
        e->conditionJobs.push_back(&e->countCopies.back());
    return &e->countCopies.back();
}
// A pass's next conditional command's copy (tezhip_mtl_condition_copy): null without one of `most` records of `words` words.
extern "C" const TzBuffer *tezhip_mtl_condition_take(Encoder *e, uint32_t most, uint32_t words) {
    if (e->conditionNext >= e->conditionJobs.size())
        return nullptr;
    const TzBuffer *copy = e->conditionJobs[e->conditionNext++];
    return copy->length == 4ull * words * most ? copy : nullptr;
}
// Before a pass, a draw from a transform feedback counter (recording.counted_byte_count): its arguments made into
// the pass's scratch (tezhip_xfb_byte_count, then a barrier) from the 32-bit counter `counter` holds at `offset`, for the
// pass's tezhip_mtl_count_draw to take as a counted draw of one (with `queue`; a geometry or tessellation pipeline's
// draw takes its conversion as an indirect draw); returned as a buffer a capture or that conversion reads them from.
// Null when it cannot (the counter past its buffer, no scratch).
extern "C" const TzBuffer *tezhip_mtl_byte_count_prepare(Encoder *e, const TzBuffer *counter, uint64_t offset, uint32_t instances,
                                                      uint32_t first_instance, uint32_t bias, uint32_t stride, uint32_t queue) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !counter || !e->compute || offset % 4 || offset > counter->length || counter->length - offset < 4 || !stride)
        return nullptr;
    uint64_t base = 0;
    id<MTLBuffer> scratch = pass_scratch(e, 16, base);
    if (!scratch)
        return nullptr;
    const uint32_t params[4] = {instances, first_instance, bias, stride};
    id<MTLComputeCommandEncoder> c = e->compute;
    [c setComputePipelineState:u->xfbByteCount];
    [c setBuffer:counter->storage offset:counter->offset + offset atIndex:0];
    [c setBuffer:scratch offset:base atIndex:1];
    [c setBytes:params length:sizeof params atIndex:2];
    [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
    [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
    // A geometry or tessellation pipeline's (`queue` 0) is converted as its indirect draws are instead.
    if (queue)
        e->countJobs.push_back({scratch, base, 1});
    e->countCopies.push_back(TzBuffer{scratch, base, 16});
    return &e->countCopies.back();
}
// A pass's next indirect draws counted by a buffer, from their prepared copy: its `most` records,
// those past the count drawing nothing; taken without drawing unless `draw`. 0 without a prepared
// copy of that many records.
extern "C" uint32_t tezhip_mtl_count_draw(Encoder *e, const TzPipeline *pipeline, const TzBuffer *index, uint32_t wide,
                                       uint64_t index_offset, uint32_t most, uint32_t draw) {
    if (e->countNext >= e->countJobs.size() || !pipeline)
        return 0;
    const auto &job = e->countJobs[e->countNext++];
    if (job.count != most)
        return 0;
    if (index && wide == narrow_indices) [[unlikely]] {
        index = widened_index(e, index, index_offset, narrow_range(index, index_offset));
        if (!index)
            return 0;
        wide = 0;
        index_offset = 0;
    }
    if (draw)
        draw_records(e, pipeline, index, wide, index_offset, job.scratch, job.base, most, index ? 20 : 16);
    return 1;
}

extern "C" void tezhip_mtl_draw_vertices(Encoder *e, uint32_t vertices, uint32_t instances,
                                      uint32_t first_vertex, uint32_t first_instance, uint32_t repeats) {
    for (uint32_t i = 0; i < repeats; ++i) {
        visibility_draw(e, instances);
        [e->render drawPrimitives:e->topology vertexStart:first_vertex vertexCount:vertices
            instanceCount:instances baseInstance:first_instance];
    }
}

// The indices a rotated draw of `count` source indices or vertices drawn as `type` writes: whole primitives, as lists.
static uint32_t rotated_indices(uint32_t type, uint32_t count) {
    if (type == MTLPrimitiveTypeTriangle) return count / 3 * 3;
    if (type == MTLPrimitiveTypeTriangleStrip) return count >= 3 ? 3 * (count - 2) : 0;
    if (type == MTLPrimitiveTypeLine) return count / 2 * 2;
    if (type == MTLPrimitiveTypeLineStrip) return count >= 2 ? 2 * (count - 1) : 0;
    return 0;
}
// Before a pass, a draw of `pipeline` (TzPipeline.provokingLast) rotated so each primitive's last vertex comes first,
// which Metal's flat inputs take: `count` indices of `index` from byte `offset` (`wide` 0 16-bit, 1 32-bit, 3 8-bit),
// or without `index` vertices from `first`, written as a 32-bit list in the pass's scratch (tezhip_rotate_indices),
// queued for the draw to take as it replays (rotated_draw_of). Its type is the raster state packets' topology where
// they set it (`raster_set` bit 2), else the pipeline's; indexed strips restart as widening's do (restarts_strips),
// their list then counted by the GPU (tezhip_rotate_restart). 0 on failure.
extern "C" uint32_t tezhip_mtl_rotate(Encoder *e, const TzPipeline *pipeline, uint32_t raster_set, uint32_t topology, uint32_t restart,
                                    const TzBuffer *index, uint32_t wide, uint64_t offset, uint32_t count, uint32_t first,
                                    uint32_t instances, int32_t base_vertex, uint32_t first_instance) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !pipeline || !e->compute || !count)
        return 0;
    const uint32_t type = (raster_set & 4) ? std::min<uint32_t>(topology, 4) : uint32_t(pipeline->topology);
    const uint32_t width = !index ? 0 : wide == 0 ? 2 : wide == 1 ? 4 : 1;
    const bool restarts = index && (type == MTLPrimitiveTypeTriangleStrip || type == MTLPrimitiveTypeLineStrip) &&
                          restarts_strips(pipeline, raster_set, restart);
    const uint64_t at = index ? index->offset + offset : 0;
    Encoder::Rotated r{index ? index->storage : nil, at, width, count, first, type, restarts, instances, base_vertex, first_instance,
                       TzBuffer{}, rotated_indices(type, count), nil, 0};
    if (r.listed) {
        uint64_t base = 0;
        id<MTLBuffer> scratch = pass_scratch(e, 4ull * r.listed, base);
        if (!scratch)
            return 0;
        r.copy = TzBuffer{scratch, base, 4ull * r.listed};
        // The kernels' RotateParams.
        const uint32_t params[8] = {count, uint32_t(at & 3), width, type, first, instances, uint32_t(base_vertex), first_instance};
        id<MTLComputeCommandEncoder> c = e->compute;
        if (index)
            [c setBuffer:index->storage offset:at & ~uint64_t(3) atIndex:0];
        else
            [c setBuffer:scratch offset:base atIndex:0];
        [c setBuffer:scratch offset:base atIndex:1];
        [c setBytes:params length:sizeof params atIndex:2];
        if (restarts) {
            r.args = pass_scratch(e, 20, r.argsBase);
            if (!r.args)
                return 0;
            [c setComputePipelineState:u->rotateRestart];
            [c setBuffer:r.args offset:r.argsBase atIndex:3];
            [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        } else {
            const uint32_t primitives = r.listed / (type >= MTLPrimitiveTypeTriangle ? 3 : 2);
            [c setComputePipelineState:u->rotateIndices];
            [c dispatchThreads:MTLSizeMake(primitives, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(primitives, 256u), 1, 1)];
        }
        [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
    }
    e->rotated.push_back(r);
    return 1;
}
// The rotated copy (tezhip_mtl_rotate) a draw with the bound pipeline and raster state takes: the first queued from the
// next made from the same indices or vertices, type, restart and instances, skipping those of draws replay left undrawn.
__attribute__((cold, noinline)) static const Encoder::Rotated *rotated_draw_of(Encoder *e, const TzBuffer *index, uint32_t wide,
                                                                              uint64_t offset, uint32_t count, uint32_t first,
                                                                              uint32_t instances, int32_t base_vertex,
                                                                              uint32_t first_instance) {
    if (!e->pipeline)
        return nullptr;
    const uint32_t type = uint32_t(e->topology), width = !index ? 0 : wide == 0 ? 2 : wide == 1 ? 4 : 1;
    const bool restarts = index && (type == MTLPrimitiveTypeTriangleStrip || type == MTLPrimitiveTypeLineStrip) &&
                          restarts_strips(e->pipeline, e->rasterSet, e->restartEnable);
    const id<MTLBuffer> source = index ? index->storage : nil;
    const uint64_t at = index ? index->offset + offset : 0;
    for (size_t i = e->rotateNext; i < e->rotated.size(); ++i) {
        const auto &r = e->rotated[i];
        if (r.source == source && r.at == at && r.width == width && r.count == count && r.first == first && r.type == type &&
            r.restarts == restarts && r.instances == instances && r.baseVertex == base_vertex && r.firstInstance == first_instance) {
            e->rotateNext = i + 1;
            return &r;
        }
    }
    return nullptr;
}
// A draw of a pipeline taking the last provoking vertex, as its rotated copy lists it: indexed (`index`, `wide`, from byte
// `offset`, with `base_vertex`) or of vertices from `first`; nothing without a copy (none of its primitives whole).
extern "C" void tezhip_mtl_rotated_draw(Encoder *e, const TzBuffer *index, uint32_t wide, uint64_t offset, uint32_t count, uint32_t first,
                                       uint32_t instances, int32_t base_vertex, uint32_t first_instance, uint32_t repeats) {
    const Encoder::Rotated *r = rotated_draw_of(e, index, wide, offset, count, first, instances, base_vertex, first_instance);
    if (!r || !r->listed)
        return;
    const MTLPrimitiveType list = r->type >= MTLPrimitiveTypeTriangle ? MTLPrimitiveTypeTriangle : MTLPrimitiveTypeLine;
    for (uint32_t i = 0; i < repeats; ++i) {
        visibility_draw(e, instances);
        if (r->args)
            [e->render drawIndexedPrimitives:list indexType:MTLIndexTypeUInt32 indexBuffer:r->copy.storage indexBufferOffset:r->copy.offset
                indirectBuffer:r->args indirectBufferOffset:r->argsBase];
        else
            [e->render drawIndexedPrimitives:list indexCount:r->listed indexType:MTLIndexTypeUInt32 indexBuffer:r->copy.storage
                indexBufferOffset:r->copy.offset instanceCount:instances baseVertex:index ? base_vertex : 0 baseInstance:first_instance];
    }
}

extern "C" void tezhip_mtl_copy_buffer(Encoder *e, const TzBuffer *src, const TzBuffer *dst,
                                   uint64_t srcOffset, uint64_t dstOffset, uint64_t length) {
    [e->blit copyFromBuffer:src->storage sourceOffset:src->offset + srcOffset toBuffer:dst->storage
        destinationOffset:dst->offset + dstOffset size:length];
}
// `aspect` as tezhip_mtl_image_copy_texel takes it; a combined depth-stencil texture moves
// one of its aspects at a time.
// A block format's rows are rows of blocks, `pitch` bytes apart.
extern "C" void tezhip_mtl_image_block(const TzImage *image, TzExtent *size) {
    *size = image && image->texture ? tezhip_block_size(image->texture.pixelFormat) : TzExtent{1, 1};
}
extern "C" void tezhip_mtl_copy_buffer_image(Encoder *e, const TzBuffer *buffer, const TzImage *image,
                                         uint64_t offset, uint64_t pitch, const TzRect *rect, uint32_t upload,
                                         uint32_t aspect, uint32_t level, uint32_t layer) {
    MTLSize size = MTLSizeMake(rect->width, rect->height, 1);
    const NSUInteger down = tezhip_block_size(image->texture.pixelFormat).height, rows = (rect->height + down - 1) / down;
    NSUInteger slice, z;
    slice_of(image->texture, layer, &slice, &z);
    MTLOrigin origin = MTLOriginMake(rect->x, rect->y, z);
    MTLBlitOption options = MTLBlitOptionNone;
    if (image->texture.pixelFormat == MTLPixelFormatDepth32Float_Stencil8)
        options = aspect == 2 ? MTLBlitOptionStencilFromDepthStencil : MTLBlitOptionDepthFromDepthStencil;
    if (upload)
        [e->blit copyFromBuffer:buffer->storage sourceOffset:buffer->offset + offset
            sourceBytesPerRow:pitch sourceBytesPerImage:pitch * rows sourceSize:size toTexture:image->texture
            destinationSlice:slice destinationLevel:level destinationOrigin:origin options:options];
    else
        [e->blit copyFromTexture:image->texture sourceSlice:slice sourceLevel:level sourceOrigin:origin sourceSize:size
            toBuffer:buffer->storage destinationOffset:buffer->offset + offset
            destinationBytesPerRow:pitch destinationBytesPerImage:pitch * rows options:options];
}
// `from` and `to` name the source's and destination's subresources: level | layer << 16.
// Copies `rect` of `src`'s level and layer (`from`, level | layer << 16) to (x, y) of
// `dst`'s (`to`): every aspect (`aspect` 0), or a D32S8 image's depth (1) or stencil (2)
// alone. Textures of one pixel format copy every aspect directly. Color formats of one
// texel size, which Vulkan copies bit for bit, and one aspect of a depth-stencil texture
// go through a temporary buffer the command buffer keeps until it completes: Metal blits
// between textures only of one pixel format and only whole, and a reinterpreting view
// would need pixel-format-view usage, and so may lose lossless compression, on every
// texture. Returns 0 for other formats or a failed allocation.
// The bytes of a texel a whole-image copy moves through a buffer: a color format's, or a depth-only
// format's depth (D3D12 copies D32_FLOAT and R32_FLOAT, D16_UNORM and R16 formats, as texels of one
// size); 0 for anything else.
static uint32_t tezhip_copy_texel_bytes(MTLPixelFormat format) {
    if (format == MTLPixelFormatDepth32Float)
        return 4;
    if (format == MTLPixelFormatDepth16Unorm)
        return 2;
    return tezhip_color_format(format).bytes;
}

extern "C" uint32_t tezhip_mtl_copy_image(Encoder *e, const TzImage *src, const TzImage *dst, const TzRect *rect,
                                       uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t from, uint32_t to,
                                       uint32_t aspect) {
    NSUInteger src_slice, src_z, dst_slice, dst_z;
    slice_of(src->texture, from >> 16, &src_slice, &src_z);
    slice_of(dst->texture, to >> 16, &dst_slice, &dst_z);
    const MTLOrigin source = MTLOriginMake(rect->x, rect->y, src_z), target = MTLOriginMake(x, y, dst_z);
    const MTLSize size = MTLSizeMake(rect->width, rect->height, 1);
    const MTLPixelFormat format = src->texture.pixelFormat;
    // A stencil image's stencil is all of it.
    if (aspect == 2 && format == MTLPixelFormatStencil8)
        aspect = 0;
    if (aspect > 2 || (aspect != 0 && (format != MTLPixelFormatDepth32Float_Stencil8 || dst->texture.pixelFormat != format)))
        return 0;
    // One format, one extent: a blit. A block format's copy whose extents differ (its blocks reaching past one level's
    // edge and not the other's) goes through the buffer below, block for block.
    if (aspect == 0 && format == dst->texture.pixelFormat && rect->width == width && rect->height == height) {
        [e->blit copyFromTexture:src->texture sourceSlice:src_slice sourceLevel:from & 0xffff sourceOrigin:source
                      sourceSize:size toTexture:dst->texture destinationSlice:dst_slice destinationLevel:to & 0xffff
               destinationOrigin:target];
        return 1;
    }
    // Blocks of block formats (or texels of color or depth-only formats) of one size: each source
    // block or texel becomes a destination one (`width` by `height` destination texels).
    const uint32_t source_block = tezhip_block_bytes(format), target_block = tezhip_block_bytes(dst->texture.pixelFormat);
    const TzExtent block = tezhip_block_size(format);
    uint32_t texel = source_block ? source_block : tezhip_copy_texel_bytes(format);
    MTLBlitOption options = MTLBlitOptionNone;
    if (aspect != 0) {
        texel = aspect == 1 ? 4 : 1;
        options = aspect == 1 ? MTLBlitOptionDepthFromDepthStencil : MTLBlitOptionStencilFromDepthStencil;
    } else if (texel == 0 || texel != (target_block ? target_block : tezhip_copy_texel_bytes(dst->texture.pixelFormat))) {
        return 0;
    }
    const NSUInteger row = (NSUInteger(rect->width) + block.width - 1) / block.width * texel, bytes = row * ((rect->height + block.height - 1) / block.height);
    id<MTLBuffer> temporary = [e->command.device newBufferWithLength:bytes options:MTLResourceStorageModePrivate];
    if (!temporary)
        return 0;
    [e->blit copyFromTexture:src->texture sourceSlice:src_slice sourceLevel:from & 0xffff sourceOrigin:source sourceSize:size
                    toBuffer:temporary destinationOffset:0 destinationBytesPerRow:row destinationBytesPerImage:bytes
                     options:options];
    [e->blit copyFromBuffer:temporary sourceOffset:0 sourceBytesPerRow:row sourceBytesPerImage:bytes
                 sourceSize:MTLSizeMake(width, height, 1) toTexture:dst->texture destinationSlice:dst_slice
           destinationLevel:to & 0xffff destinationOrigin:target options:options];
    return 1;
}

void tezhip_color_attachment(MTLRenderPipelineDescriptor *desc,uint32_t mask,MTLPixelFormat format) {
    desc.colorAttachments[0].pixelFormat=format;
    desc.colorAttachments[0].writeMask = MTLColorWriteMask(tezhip_mtl_color_mask(mask));
}
// A geometry pipeline's descriptor: `desc`'s attachments, samples and rasterization, with the
// mesh function `mesh` in its vertex function's place.
MTLMeshRenderPipelineDescriptor *tezhip_mesh_descriptor(MTLRenderPipelineDescriptor *desc, id<MTLFunction> mesh, NSUInteger threads,
                                                       id<MTLFunction> object, NSUInteger objectThreads, NSUInteger payload) {
    auto result = [MTLMeshRenderPipelineDescriptor new];
    result.meshFunction = mesh;
    // A task stage's object function, built for its workgroup, with its payload's bytes.
    if (object) {
        result.objectFunction = object;
        result.maxTotalThreadsPerObjectThreadgroup = objectThreads;
        result.payloadMemoryLength = payload;
    }
    // The compiler fits the function's registers to the threadgroup Tezhip draws it with.
    result.maxTotalThreadsPerMeshThreadgroup = threads;
    result.fragmentFunction = desc.fragmentFunction;
    for (NSUInteger i = 0; i < 8; ++i) {
        MTLRenderPipelineColorAttachmentDescriptor *from = desc.colorAttachments[i];
        MTLRenderPipelineColorAttachmentDescriptor *to = result.colorAttachments[i];
        to.pixelFormat = from.pixelFormat;
        to.writeMask = from.writeMask;
        to.blendingEnabled = from.blendingEnabled;
        to.rgbBlendOperation = from.rgbBlendOperation;
        to.alphaBlendOperation = from.alphaBlendOperation;
        to.sourceRGBBlendFactor = from.sourceRGBBlendFactor;
        to.destinationRGBBlendFactor = from.destinationRGBBlendFactor;
        to.sourceAlphaBlendFactor = from.sourceAlphaBlendFactor;
        to.destinationAlphaBlendFactor = from.destinationAlphaBlendFactor;
    }
    result.depthAttachmentPixelFormat = desc.depthAttachmentPixelFormat;
    result.stencilAttachmentPixelFormat = desc.stencilAttachmentPixelFormat;
    result.rasterSampleCount = desc.rasterSampleCount;
    result.alphaToCoverageEnabled = desc.alphaToCoverageEnabled;
    result.alphaToOneEnabled = desc.alphaToOneEnabled;
    result.rasterizationEnabled = desc.rasterizationEnabled;
    return result;
}
bool tezhip_build_pipeline(id<MTLDevice> gpu,MTLRenderPipelineDescriptor *desc,TzPipeline &pipeline,id<MTLFunction> mesh) {
    NSError *error=nil; MTLRenderPipelineReflection *reflection=nil;
    if (mesh) [[unlikely]] {
        pipeline.state=[gpu newRenderPipelineStateWithMeshDescriptor:tezhip_mesh_descriptor(desc, mesh, pipeline.meshGroup,
            pipeline.objectFunction, pipeline.objectGroup, pipeline.payloadBytes)
            options:MTLPipelineOptionBindingInfo reflection:&reflection error:&error];
        if (!pipeline.state) { NSLog(@"Tezhip Metal mesh pipeline: %@",error); return false; }
        // A mesh function whose threadgroup cannot hold its invocations is refused (its code counts them).
        if (pipeline.state.maxTotalThreadsPerMeshThreadgroup < pipeline.meshGroup) {
            NSLog(@"Tezhip Metal mesh pipeline: %lu threads a threadgroup, %u wanted", (unsigned long)pipeline.state.maxTotalThreadsPerMeshThreadgroup,
                  pipeline.meshGroup);
            return false;
        }
        // The mesh function takes the vertex stage's resources at their indices (Encoder::mesh).
        for (id<MTLBinding> b in reflection.fragmentBindings)
            if (b.type == MTLBindingTypeBuffer) {
                pipeline.stageSets |= tezhip_mtl_fragment_set(uint32_t(b.index));
                if (b.index == 17) pipeline.dynamicStages |= 2;
                if (b.index == 24) pipeline.wordStages |= 2;
                if (b.index == 19) pipeline.commanded |= 2;
            }
        if (pipeline.objectFunction &&
            pipeline.state.maxTotalThreadsPerObjectThreadgroup < pipeline.objectGroup) {
            NSLog(@"Tezhip Metal mesh pipeline: %lu threads an object threadgroup, %u wanted",
                  (unsigned long)pipeline.state.maxTotalThreadsPerObjectThreadgroup, pipeline.objectGroup);
            return false;
        }
        // A task stage's object function takes the same resources, bound to both stages.
        for (NSArray<id<MTLBinding>> *bindings in pipeline.objectFunction ? @[reflection.meshBindings, reflection.objectBindings]
                                                                         : @[reflection.meshBindings])
            for (id<MTLBinding> b in bindings)
                if (b.type == MTLBindingTypeBuffer) {
                    pipeline.vertexSets |= tezhip_mtl_fragment_set(uint32_t(b.index));
                    if (b.index == 17) pipeline.dynamicStages |= 1;
                    if (b.index == 24) pipeline.wordStages |= 1;
                    if (b.index == 23 && [b.name isEqualToString:@"rumi_draw"]) pipeline.wordStages |= 4;
                    if (b.index == 22) pipeline.commanded |= 1;
                }
        pipeline.object = pipeline.objectFunction != nil;
        pipeline.pullsVertices = true;
        return true;
    }
    pipeline.state=[gpu newRenderPipelineStateWithDescriptor:desc options:MTLPipelineOptionBindingInfo reflection:&reflection error:&error];
    if (!pipeline.state) { NSLog(@"Tezhip Metal pipeline: %@",error); return false; }
    // Buffer 17 holds the dynamic uniform buffers' offsets (rumi.msl.kir_msl_dynamic_buffer).
    for (id<MTLBinding> b in reflection.fragmentBindings)
        if (b.type == MTLBindingTypeBuffer) {
            pipeline.stageSets |= tezhip_mtl_fragment_set(uint32_t(b.index));
            if (b.index == 17) pipeline.dynamicStages |= 2;
            if (b.index == 24) pipeline.wordStages |= 2;
            if (b.index == 19) pipeline.commanded |= 2;
        }
    for (id<MTLBinding> b in reflection.vertexBindings)
        if (b.type == MTLBindingTypeBuffer) {
            pipeline.vertexSets |= tezhip_mtl_fragment_set(uint32_t(b.index));
            if (b.index == 17) pipeline.dynamicStages |= 1;
            if (b.index == 24) pipeline.wordStages |= 1;
            if (b.index == 23 && [b.name isEqualToString:@"rumi_draw"]) pipeline.wordStages |= 4;
            if (b.index == 18) pipeline.pullsVertices = true;
            if (b.index == 22) pipeline.commanded |= 1;
        }
    return true;
}

// Geometry pipelines' draws, after the hot paths (their code kept out of the way of the
// functions every draw runs).
// A geometry pipeline's draw (rumi.msl's RumiMeshDraw at mesh buffer 19, the index buffer
// at 20): a mesh thread for each input primitive's geometry invocation of each instance,
// `meshGroup` a threadgroup. `first` is the first vertex, or for an indexed draw (`index`, its
// indices `width` bytes each from `offset`) the first index's place past `offset`, 0.
struct MeshDraw { uint32_t first, count; int32_t baseVertex; uint32_t firstInstance, instances, primitives, topology, indexWidth, indexBytes, restart; };
static_assert(sizeof(MeshDraw) == 40, "MeshDraw must match rumi.msl's RumiMeshDraw");
// The primitives `count` vertices make in VkPrimitiveTopology `topology` (adjacency included).
static uint32_t input_primitives(uint32_t topology, uint32_t count) {
    switch (topology) {
    case 0: return count;
    case 1: return count / 2;
    case 2: return count >= 2 ? count - 1 : 0;
    case 3: return count / 3;
    case 4: case 5: return count >= 3 ? count - 2 : 0;
    case 6: return count / 4;
    case 7: return count >= 4 ? count - 3 : 0;
    case 8: return count / 6;
    case 9: return count >= 6 ? (count - 4) / 2 : 0;
    default: return 0;
    }
}
// The windows a draw's mesh function looks at: its primitives, but one at every vertex of a restarting triangle strip with
// adjacency, whose strips can start at any (rumi_strip_window).
static uint32_t input_windows(uint32_t topology, uint32_t count, bool restarts) {
    return restarts && topology == 9 ? (count >= 6 ? count - 5 : 0) : input_primitives(topology, count);
}
[[gnu::noinline]] static void mesh_draw(Encoder *e, const TzBuffer *index, uint32_t width, uint64_t offset, uint32_t first,
                                        uint32_t count, int32_t base_vertex, uint32_t first_instance, uint32_t instances,
                                        uint32_t repeats) {
    const TzPipeline *p = e->pipeline;
    const uint32_t topology = (p->dynamicRaster & 4) && (e->rasterSet & 4) ? e->dynamicVkTopology : p->vkTopology;
    const bool restarts = index && restarts_strips(p, e->rasterSet, e->restartEnable);
    MeshDraw draw = {first, count, base_vertex, first_instance, instances, input_windows(topology, count, restarts), topology, 0, 0, 0};
    const uint64_t items = uint64_t(draw.primitives) * p->meshInvocations * instances;
    if (!items || !p->meshGroup || p->unrun)
        return;
    if (index) {
        draw.indexWidth = width;
        draw.restart = restarts;
        const uint64_t at = index->offset + offset;
        draw.indexBytes = offset <= index->length ? uint32_t(std::min<uint64_t>(index->length - offset, UINT32_MAX)) : 0;
        [e->render setMeshBuffer:index->storage offset:at atIndex:20];
    } else {
        static const uint32_t none = 0;
        [e->render setMeshBytes:&none length:sizeof none atIndex:20];
    }
    [e->render setMeshBytes:&draw length:sizeof draw atIndex:19];
    const MTLSize groups = MTLSizeMake(NSUInteger((items + p->meshGroup - 1) / p->meshGroup), 1, 1);
    for (uint32_t i = 0; i < repeats; ++i)
        [e->render drawMeshThreadgroups:groups threadsPerObjectThreadgroup:MTLSizeMake(1, 1, 1)
                threadsPerMeshThreadgroup:MTLSizeMake(p->meshGroup, 1, 1)];
}

// `bytes` of the next pass's private scratch (Encoder::scratchBlock), 256-byte aligned, at `base`:
// from its block, or, when it is full, a block of at least 64 KiB and twice the last one's, from
// the device's pool (ScratchPool) or new.
static id<MTLBuffer> pass_scratch(Encoder *e, uint64_t bytes, uint64_t &base) {
    bytes = (bytes + 255) & ~uint64_t(255);
    if (!e->scratchBlock || e->scratchUsed + bytes > e->scratchBlock.length) {
        const uint64_t size = std::max<uint64_t>({bytes, uint64_t(64) << 10, e->scratchBlock ? 2 * uint64_t(e->scratchBlock.length) : 0});
        if (!e->scratchPool)
            e->scratchPool = scratch_pool(e->command.device);
        id<MTLBuffer> block = take_scratch(e->scratchPool, size);
        if (!block)
            block = [e->command.device newBufferWithLength:size options:MTLResourceStorageModePrivate];
        if (!block)
            return nil;
        e->scratchTaken.push_back(block);
        e->scratchBlock = block;
        e->scratchUsed = 0;
    }
    base = e->scratchUsed;
    e->scratchUsed += bytes;
    return e->scratchBlock;
}
// Draws a run of identical draws. Each remains a separate native draw so
// instance and primitive IDs restart as the API requires.
// Before a pass (in the open compute encoder): `count` indirect draws of geometry pipeline `p`
// whose parameters `args` holds from `offset`, `stride` bytes apart, converted to the mesh
// function's draws and their threadgroups (tezhip_mesh_indirect), which the pass's
// tezhip_mtl_mesh_draw_indirect draws in the order they were prepared. The topology and restart
// enable are the pipeline's, or those raster state packets set (`raster_set`, from the pass's
// packets before the draw); an indexed draw's indices are `index`'s from `index_offset`.
extern "C" uint32_t tezhip_mtl_mesh_prepare(Encoder *e, const TzPipeline *p, uint32_t raster_set, uint32_t topology,
                                           uint32_t restart, const TzBuffer *index, uint32_t wide, uint64_t index_offset,
                                           const TzBuffer *args, uint64_t offset, uint32_t count, uint32_t stride) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !p || !p->mesh || !e->compute || !count)
        return 0;
    @autoreleasepool {
        uint64_t base = 0;
        id<MTLBuffer> scratch = pass_scratch(e, 256ull * count, base);
        if (!scratch)
            return 0;
        struct { uint32_t count, stride, indexed, width, indexBytes, restart, topology, group, invocations, cap; } params = {
            count, stride, index ? 1u : 0u, wide ? 4u : 2u, 0, 0,
            (p->dynamicRaster & 4) && (raster_set & 4) ? topology : p->vkTopology, p->meshGroup, p->meshInvocations, ~0u};
        if (index) {
            params.indexBytes = index_offset <= index->length ? uint32_t(std::min<uint64_t>(index->length - index_offset, UINT32_MAX)) : 0;
            params.restart = (p->dynamicRaster & 32) && (raster_set & 32) ? restart != 0 : p->meshRestart;
        }
        id<MTLComputeCommandEncoder> c = e->compute;
        [c setComputePipelineState:u->meshIndirect];
        [c setBuffer:args->storage offset:args->offset + offset atIndex:0];
        [c setBuffer:scratch offset:base atIndex:1];
        [c setBytes:&params length:sizeof params atIndex:2];
        [c dispatchThreads:MTLSizeMake(count, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min<uint32_t>(count, 64), 1, 1)];
        e->meshJobs.push_back({scratch, base, count, index, index_offset});
    }
    return 1;
}
// The next prepared indirect draws (tezhip_mtl_mesh_prepare), each with its converted parameters
// at mesh buffer 19 and its threadgroups from them; taken without drawing unless `draw`. A vertex
// stage reading the draw index has each draw's, and 0 after them.
extern "C" uint32_t tezhip_mtl_mesh_draw_indirect(Encoder *e, uint32_t draw) {
    const TzPipeline *p = e->pipeline;
    if (e->meshNext >= e->meshJobs.size() || !p || !p->mesh)
        return 0;
    const auto &job = e->meshJobs[e->meshNext++];
    if (!draw || p->unrun)
        return 1;
    if (job.index) {
        [e->render setMeshBuffer:job.index->storage offset:job.index->offset + job.indexOffset atIndex:20];
    } else {
        static const uint32_t none = 0;
        [e->render setMeshBytes:&none length:sizeof none atIndex:20];
    }
    const bool numbered = p->wordStages & 4;
    for (uint32_t d = 0; d < job.count; ++d) {
        if (numbered && d > 0) [e->render setMeshBytes:&d length:sizeof d atIndex:23];
        [e->render setMeshBuffer:job.scratch offset:job.base + 256ull * d atIndex:19];
        [e->render drawMeshThreadgroupsWithIndirectBuffer:job.scratch indirectBufferOffset:job.base + 256ull * d + 64
                              threadsPerObjectThreadgroup:MTLSizeMake(1, 1, 1)
                                threadsPerMeshThreadgroup:MTLSizeMake(p->meshGroup, 1, 1)];
    }
    if (numbered && job.count > 1) {
        const uint32_t zero = 0;
        [e->render setMeshBytes:&zero length:sizeof zero atIndex:23];
    }
    return 1;
}
// A mesh shading pipeline's draw (vkCmdDrawMeshTasksEXT), `repeats` times: x by y by z workgroups
// of its mesh stage, or of its task stage, which emits its mesh workgroups itself. 0 when the
// bound pipeline shades no meshes.
// The most threadgroups a Metal mesh draw runs, its grid's total (probed on an M2 Pro, macOS 26:
// a larger draw is dropped whole, without an error; with an object function too).
static constexpr uint64_t metal_mesh_grid_limit = uint64_t(1) << 21;
// An object threadgroup launches at most 1,024 mesh threadgroups (Rumi's metal_object_meshes),
// so a draw of this many task workgroups stays within metal_mesh_grid_limit whatever they launch.
static constexpr uint64_t metal_object_grid_limit = metal_mesh_grid_limit / 1024;
// The words of the first stage's rumi_grid (buffer 30): 0 for a draw Metal runs whole; with a
// task stage, the mesh stage's are always 0 (its ids are the object function's launch).
static void mesh_grid_whole(Encoder *e) {
    const uint32_t zero[4] = {};
    if (e->meshGrid != 1) [[unlikely]] {
        [e->render setMeshBytes:zero length:sizeof zero atIndex:30];
        e->meshGrid = 1;
    }
    if (e->object && e->objectGrid != 1) [[unlikely]] {
        [e->render setObjectBytes:zero length:sizeof zero atIndex:30];
        e->objectGrid = 1;
    }
}
// A mesh shading pipeline's draw of x by y by z workgroups of its first stage (at most 2^22,
// recording checks): a grid past what one Metal draw may run (metal_mesh_grid_limit mesh
// threadgroups, metal_object_grid_limit task workgroups) in one-dimensional parts, in order, each
// with its Vulkan grid and first workgroup (Rumi's rumi_group_id).
extern "C" uint32_t tezhip_mtl_mesh_tasks(Encoder *e, uint32_t x, uint32_t y, uint32_t z, uint32_t repeats) {
    const TzPipeline *p = e->pipeline;
    if (!p || !p->meshlet)
        return 0;
    if (!x || !y || !z)
        return 1;
    const uint64_t total = uint64_t(x) * y * z;
    const uint64_t part = p->object ? metal_object_grid_limit : metal_mesh_grid_limit;
    mesh_grid_whole(e);
    if (total <= part) [[likely]] {
        for (uint32_t i = 0; i < repeats; ++i)
            [e->render drawMeshThreadgroups:MTLSizeMake(x, y, z) threadsPerObjectThreadgroup:p->objectThreads threadsPerMeshThreadgroup:p->meshThreads];
        return 1;
    }
    if (total > uint64_t(1) << 22)
        return 0;
    if (p->object) e->objectGrid = 2; else e->meshGrid = 2;
    for (uint32_t i = 0; i < repeats; ++i) {
        for (uint64_t first = 0; first < total; first += part) {
            const uint32_t grid[4] = {x, y, z, uint32_t(first)};
            if (p->object)
                [e->render setObjectBytes:grid length:sizeof grid atIndex:30];
            else
                [e->render setMeshBytes:grid length:sizeof grid atIndex:30];
            [e->render drawMeshThreadgroups:MTLSizeMake(std::min(total - first, part), 1, 1)
                threadsPerObjectThreadgroup:p->objectThreads threadsPerMeshThreadgroup:p->meshThreads];
        }
    }
    return 1;
}
// The parts a mesh shading pipeline's indirect draw splits into (tezhip_mtl_mesh_tasks_prepare), and
// each one's workgroups at most: a pipeline with an object stage 64 of metal_object_grid_limit
// (131,072 task workgroups a draw, those past them clamped), else 2 of metal_mesh_grid_limit (2^22,
// Vulkan's maxMeshWorkGroupTotalCount).
static constexpr uint32_t task_draw_parts = 64;
static constexpr uint32_t mesh_draw_parts = 2;
// `count` mesh tasks draws' workgroup counts at `at` in `args`, `stride` bytes apart, split into
// their parts (tezhip_mesh_tasks_split) for the pass's next mesh tasks job.
static uint32_t split_mesh_tasks(Encoder *e, const Utilities *u, const TzPipeline *p, id<MTLBuffer> args, uint64_t at, uint32_t count,
                                 uint32_t stride) {
    const uint32_t parts = p->object ? task_draw_parts : mesh_draw_parts;
    uint64_t base = 0;
    id<MTLBuffer> scratch = pass_scratch(e, 32ull * parts * count, base);
    if (!scratch)
        return 0;
    const uint32_t params[4] = {count, stride, parts, uint32_t(p->object ? metal_object_grid_limit : metal_mesh_grid_limit)};
    const uint32_t threads = parts * count;
    id<MTLComputeCommandEncoder> c = e->compute;
    [c setComputePipelineState:u->taskSplit];
    [c setBuffer:args offset:at atIndex:0];
    [c setBuffer:scratch offset:base atIndex:1];
    [c setBytes:params length:sizeof params atIndex:2];
    [c dispatchThreads:MTLSizeMake(threads, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min(threads, 64u), 1, 1)];
    e->taskJobs.push_back({scratch, base, count, parts});
    return 1;
}
// A pass's mesh shading pipeline's indirect draws, split before it begins (prepare_pass, in the
// compute encoder open): `count` draws' workgroup counts at `offset` plus `stride` bytes a draw of
// `args`, each into its parts' grid words and threadgroups (tezhip_mesh_tasks_split), which its draw
// takes (tezhip_mtl_mesh_tasks_indirect). Nothing for another pipeline, whose draw replay refuses.
extern "C" uint32_t tezhip_mtl_mesh_tasks_prepare(Encoder *e, const TzPipeline *p, const TzBuffer *args, uint64_t offset, uint32_t count,
                                                uint32_t stride) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !p || !args || !e->compute || !count)
        return 0;
    if (!p->meshlet)
        return 1;
    return split_mesh_tasks(e, u, p, args->storage, args->offset + offset, count, stride);
}
// The pass's next split mesh tasks draws (split_mesh_tasks), `count` of them, each's parts in order
// with their grid words at buffer 30; taken without drawing unless `draw`. 0 when the next job
// holds another count.
static uint32_t draw_mesh_tasks_job(Encoder *e, const TzPipeline *p, uint32_t count, uint32_t draw) {
    const auto &job = e->taskJobs[e->taskNext++];
    if (job.count != count)
        return 0;
    if (!draw)
        return 1;
    const bool numbered = p->wordStages & 4;
    // Both stages' grid words whole, then the split stage's each part's.
    mesh_grid_whole(e);
    for (uint32_t d = 0; d < count; ++d) {
        if (numbered && d > 0) stage_bytes(e, &d, sizeof d, 23);
        for (uint32_t k = 0; k < job.parts; ++k) {
            const uint64_t at = job.base + 32ull * (uint64_t(d) * job.parts + k);
            if (p->object)
                [e->render setObjectBuffer:job.scratch offset:at atIndex:30];
            else
                [e->render setMeshBuffer:job.scratch offset:at atIndex:30];
            [e->render drawMeshThreadgroupsWithIndirectBuffer:job.scratch indirectBufferOffset:at + 16
                                  threadsPerObjectThreadgroup:p->objectThreads threadsPerMeshThreadgroup:p->meshThreads];
        }
    }
    if (p->object) e->objectGrid = 2; else e->meshGrid = 2;
    if (numbered && count > 1) {
        const uint32_t zero = 0;
        stage_bytes(e, &zero, sizeof zero, 23);
    }
    return 1;
}
// A pass's next mesh tasks draws counted by a buffer (vkCmdDrawMeshTasksIndirectCountEXT): `most`
// of them, copied and split as the pass began (tezhip_mtl_count_prepare), those past the count
// running no workgroups. 0 without a prepared split of that many.
extern "C" uint32_t tezhip_mtl_mesh_count_draw(Encoder *e, uint32_t most, uint32_t draw) {
    const TzPipeline *p = e->pipeline;
    if (!p || !p->meshlet || e->taskNext >= e->taskJobs.size())
        return 0;
    return draw_mesh_tasks_job(e, p, most, draw);
}
// A mesh shading pipeline's indirect draws (vkCmdDrawMeshTasksIndirectEXT): `count` of them, each's
// workgroup counts at `offset` plus `stride` bytes a draw of `args` (MTLDispatchThreadgroupsIndirect-
// Arguments' layout), a stage reading the draw index given each draw's, and 0 after them. Split
// before the pass began (tezhip_mtl_mesh_tasks_prepare), each draw runs its parts in order, each
// with its grid words at buffer 30; taken without drawing unless `draw`. Without a prepared split
// (a secondary's pass), each draw runs whole as Metal takes it.
extern "C" uint32_t tezhip_mtl_mesh_tasks_indirect(Encoder *e, const TzBuffer *args, uint64_t offset, uint32_t count, uint32_t stride,
                                                 uint32_t draw) {
    const TzPipeline *p = e->pipeline;
    if (!p || !p->meshlet || !args)
        return 0;
    const bool numbered = p->wordStages & 4;
    if (e->taskNext < e->taskJobs.size())
        return draw_mesh_tasks_job(e, p, count, draw);
    if (!draw)
        return 1;
    mesh_grid_whole(e);
    for (uint32_t d = 0; d < count; ++d) {
        if (numbered && d > 0) stage_bytes(e, &d, sizeof d, 23);
        [e->render drawMeshThreadgroupsWithIndirectBuffer:args->storage indirectBufferOffset:args->offset + offset + uint64_t(d) * stride
                              threadsPerObjectThreadgroup:p->objectThreads threadsPerMeshThreadgroup:p->meshThreads];
    }
    if (numbered && count > 1) {
        const uint32_t zero = 0;
        stage_bytes(e, &zero, sizeof zero, 23);
    }
    return 1;
}
// A geometry pipeline's draws (replay calls these while one is bound): tezhip_mtl_draw's and
// tezhip_mtl_draw_vertices's.
extern "C" void tezhip_mtl_mesh_draw(Encoder *e, const TzBuffer *index, uint32_t wide, uint64_t offset, const TzDraw *draw,
                                    uint32_t repeats) {
    if (index && wide == narrow_indices) [[unlikely]] {
        index = widened_index(e, index, offset, draw->indices);
        if (!index)
            return;
        wide = 0;
        offset = 0;
    }
    mesh_draw(e, index, wide ? 4 : 2, offset, 0, draw->indices, draw->baseVertex, draw->firstInstance, draw->instances, repeats);
}
extern "C" void tezhip_mtl_mesh_draw_vertices(Encoder *e, uint32_t vertices, uint32_t instances, uint32_t first_vertex,
                                             uint32_t first_instance, uint32_t repeats) {
    mesh_draw(e, nullptr, 0, 0, first_vertex, vertices, int32_t(first_vertex), first_instance, instances, repeats);
}

// Tessellation pipelines' draws.
static_assert(sizeof(Encoder::TessDraw) == 64, "TessDraw must match rumi.msl's RumiTessDraw");
// A vertex buffer binding as replay holds it for a draw (TzTessVertex in replay.yugo).
struct TzTessVertex { const TzBuffer *buffer; uint64_t offset; uint32_t size, stride; };
// Binds a set to a compute encoder at buffer 26 + n, declaring its resources resident once a pass
// (as tezhip_mtl_dispatch does).
static bool compute_set(Encoder *e, id<MTLComputeCommandEncoder> c, uint32_t n, TzSet *set, uint64_t offset) {
    if (!set)
        return false;
    const NSUInteger slot = 26 + n;
    if (set->kind == TzBinding::Uniform) {
        if (!set->buffer)
            return false;
        [c setBuffer:set->buffer offset:set->offset + offset atIndex:slot];
        return true;
    }
    if (!set->arguments || offset)
        return false;
    if (__atomic_load_n(&set->resident, __ATOMIC_RELAXED) != e->pass) {
        if (set->kind == TzBinding::Table) {
            const TzTable &table = *set->table;
            for (uint32_t bits = table.resident; bits; bits &= bits - 1) {
                const uint32_t b = __builtin_ctz(bits);
                [c useResource:table.resources[b]
                         usage:(table.writable >> b) & 1u ? MTLResourceUsageRead | MTLResourceUsageWrite : MTLResourceUsageRead];
            }
            if (TzElements *elements = set->elements.get()) {
                os_unfair_lock_lock(&elements->lock);
                for (const auto &owner : elements->owners) {
                    if (owner.heap)
                        [c useHeap:owner.object];
                    else
                        [c useResource:owner.object
                                 usage:owner.writable ? MTLResourceUsageRead | MTLResourceUsageWrite : MTLResourceUsageRead];
                }
                os_unfair_lock_unlock(&elements->lock);
            }
        } else {
            if (set->buffer) [c useResource:set->buffer usage:MTLResourceUsageRead];
            if (set->texture) [c useResource:set->texture usage:MTLResourceUsageRead];
        }
        __atomic_store_n(&set->resident, e->pass, __ATOMIC_RELAXED);
    }
    [c setBuffer:set->arguments offset:set->argument_offset atIndex:slot];
    return true;
}
// A tessellation pipeline's kernel bound in compute encoder `c` with the bindings replay holds for
// a draw: its sets and their offsets, each set's dynamic offsets as bind packets carry them (13
// words a set), the push constants, the vertex buffers, and the index buffer from `index_offset`;
// its draw (19) and records (21) are the caller's.
// A kernel calling a pipeline's vertex stage before the pass (a tessellation pipeline's tessKernel, a capture kernel):
// itself, the sets it reads (bit n), its push bytes, and whether it reads dynamic offsets, pulls vertex buffers and
// takes a dynamic vertex layout.
struct StageKernel { id<MTLComputePipelineState> kernel; uint32_t sets, push; bool dynamic, pulls, layout; };
static bool bind_stage_kernel(Encoder *e, id<MTLComputeCommandEncoder> c, const TzPipeline *p, const StageKernel &k, TzSet *const *sets,
                              const uint64_t *offsets, const uint32_t *dynamic, const uint32_t *push, const TzTessVertex *vertices,
                              const TzBuffer *index, uint64_t index_offset, const uint32_t *layout) {
    [c setComputePipelineState:k.kernel];
    // The vertex layout the draw gives (dynamic vertex input), as the preparing scan follows it.
    if (k.layout) {
        if (!layout)
            return false;
        [c setBytes:layout length:80 * sizeof(uint32_t) atIndex:22];
    }
    for (uint32_t n = 0; n < 4; ++n)
        if ((k.sets >> n) & 1 && !compute_set(e, c, n, sets[n], offsets[n]))
            return false;
    if (k.push)
        [c setBytes:push length:k.push atIndex:0];
    if (k.dynamic) {
        // The layout's dynamic offsets in order (as tezhip_mtl_dispatch takes them).
        uint32_t words[16] = {};
        uint32_t k = 0, starts = p->dynamicStarts;
        for (uint32_t n = 0; n < 4; ++n) {
            uint32_t j = 0;
            for (uint32_t bits = uint32_t(p->dynamicBindings >> (16 * n)) & 0xffff; bits; bits &= bits - 1) {
                uint32_t count = 1;
                if (starts) {
                    const uint32_t here = __builtin_ctz(starts);
                    starts &= starts - 1;
                    count = starts ? __builtin_ctz(starts) - here : 1;
                }
                for (uint32_t q = 0; q < count; ++q, ++j, ++k)
                    if (k < 16 && j < 12) words[k] = dynamic[13 * n + 1 + j];
            }
        }
        [c setBytes:words length:sizeof words atIndex:17];
    }
    // The vertex buffers, and each one's bytes and stride for the pulled fetches.
    uint32_t table[32] = {};
    for (uint32_t b = 0; b < 16; ++b) {
        const TzTessVertex &v = vertices[b];
        if (!v.buffer) {
            static const uint32_t zeros[4] = {};
            [c setBytes:zeros length:sizeof zeros atIndex:1 + b];
            continue;
        }
        [c setBuffer:v.buffer->storage offset:v.buffer->offset + v.offset atIndex:1 + b];
        uint64_t bytes = v.offset <= v.buffer->length ? std::min<uint64_t>(v.buffer->length - v.offset, UINT32_MAX) : 0;
        if (v.size) bytes = std::min<uint64_t>(bytes, v.size);
        table[b] = uint32_t(bytes);
        table[16 + b] = v.stride;
    }
    if (k.pulls)
        [c setBytes:&table[0] length:sizeof table atIndex:18];
    const uint32_t zero = 0;
    [c setBytes:&e->kernelDraw length:sizeof e->kernelDraw atIndex:23];
    [c setBytes:&zero length:sizeof zero atIndex:24];
    if (index)
        [c setBuffer:index->storage offset:index->offset + index_offset atIndex:20];
    else
        [c setBytes:&zero length:sizeof zero atIndex:20];
    return true;
}
static bool bind_tess_kernel(Encoder *e, id<MTLComputeCommandEncoder> c, const TzPipeline *p, TzSet *const *sets,
                             const uint64_t *offsets, const uint32_t *dynamic, const uint32_t *push, const TzTessVertex *vertices,
                             const TzBuffer *index, uint64_t index_offset, const uint32_t *layout) {
    return bind_stage_kernel(e, c, p, {p->tessKernel, p->tessSets, p->tessPush, p->tessDynamic, p->tessPulls, p->tessLayout}, sets, offsets,
                             dynamic, push, vertices, index, index_offset, layout);
}
// A direct draw's draw index (DrawIndex, its draw words' sixth: a multi-draw's, recording's set_draw_index) for the kernels
// running its vertex stage, for one call (Encoder::kernelDraw): indirect draws bind each of theirs after the kernel.
struct KernelDraw {
    Encoder *e;
    KernelDraw(Encoder *e, uint32_t index) : e(e) { e->kernelDraw = index; }
    ~KernelDraw() { e->kernelDraw = 0; }
};
// An index buffer's bytes from `offset`, at most 4 GiB.
static uint32_t index_bytes(const TzBuffer *index, uint64_t offset) {
    return index && offset <= index->length ? uint32_t(std::min<uint64_t>(index->length - offset, UINT32_MAX)) : 0;
}
// Transform feedback: before a pass, its session begins, its counters zeroed in the pass's scratch (each slot's
// written bytes, then the primitives generated and written). 0 on failure.
extern "C" uint32_t tezhip_mtl_xfb_begin(Encoder *e) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !e->compute)
        return 0;
    uint64_t base = 0;
    id<MTLBuffer> scratch = pass_scratch(e, 32, base);
    if (!scratch)
        return 0;
    e->xfbCounters = TzBuffer{scratch, base, 32};
    id<MTLComputeCommandEncoder> c = e->compute;
    [c setComputePipelineState:u->xfbClear];
    [c setBuffer:scratch offset:base atIndex:0];
    [c dispatchThreads:MTLSizeMake(8, 1, 1) threadsPerThreadgroup:MTLSizeMake(8, 1, 1)];
    [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
    return 1;
}
// A session's slot `slot` counter (its written bytes) loaded from `buffer` at `offset` (Vulkan's counter buffers at
// vkCmdBeginTransformFeedbackEXT), or stored there (at vkCmdEndTransformFeedbackEXT). 0 on failure.
extern "C" uint32_t tezhip_mtl_xfb_counter(Encoder *e, uint32_t slot, const TzBuffer *buffer, uint64_t offset, uint32_t load) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !e->compute || !e->xfbCounters.storage || slot > 3 || !buffer || offset % 4 || offset > buffer->length || buffer->length - offset < 4)
        return 0;
    id<MTLComputeCommandEncoder> c = e->compute;
    [c setComputePipelineState:u->xfbCopy];
    const uint64_t counter = e->xfbCounters.offset + 4ull * slot;
    [c setBuffer:load ? buffer->storage : e->xfbCounters.storage offset:load ? buffer->offset + offset : counter atIndex:0];
    [c setBuffer:load ? e->xfbCounters.storage : buffer->storage offset:load ? counter : buffer->offset + offset atIndex:1];
    [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
    [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
    return 1;
}
// A transform feedback stream query `query` of `pool` (`words` 2: its primitives written and generated) or a
// primitives-generated query (`words` 1) begins (its words zeroed) or ends (made available), in the open compute
// encoder: outside passes, or before the pass whose work it counts. 0 on failure.
extern "C" uint32_t tezhip_mtl_xfb_query(Encoder *e, const TzQueries *pool, uint32_t query, uint32_t begin, uint32_t words) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !e->compute || !pool || (words != 1 && words != 2) || uint64_t(words) * query + words > pool->count)
        return 0;
    id<MTLComputeCommandEncoder> c = e->compute;
    const uint32_t params[4] = {words * query, pool->count, begin, words};
    [c setComputePipelineState:u->xfbQuery];
    [c useResource:pool->buffer usage:MTLResourceUsageRead | MTLResourceUsageWrite];
    [c setBuffer:pool->buffer offset:0 atIndex:0];
    [c setBytes:params length:sizeof params atIndex:1];
    [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
    [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
    return 1;
}
// The primitives `count` vertices or indices make for VkPrimitiveTopology `type` (0-9), as though strips never restart.
static uint32_t topology_primitives(uint32_t type, uint32_t count) {
    switch (type) {
        case 0: return count;
        case 1: return count / 2;
        case 2: return count >= 2 ? count - 1 : 0;
        case 3: return count / 3;
        case 4: case 5: return count >= 3 ? count - 2 : 0;
        case 6: return count / 4;
        case 7: return count >= 4 ? count - 3 : 0;
        case 8: return count / 6;
        case 9: return count >= 6 ? (count - 4) / 2 : 0;
        default: return 0;
    }
}
// Before a pass, a draw while transform feedback is active: pipeline `p`'s capture kernel over its primitives'
// vertices over its instances (`draw`: first vertex or 0, vertex or index count, base vertex, first instance,
// instances, draw index), with the bindings replay holds for it (as tezhip_mtl_tess_prepare takes them; indices from
// `index_offset`), writing to `buffers` from `xfb_offsets`, `sizes` bytes each; then tezhip_xfb_advance. Its type is
// the raster state packets' topology where they set it (`raster_set` bit 2), else the pipeline's. A vertex stage's
// restarting strips and fans are unrolled first (tezhip_xfb_unroll), and its kernel dispatched by the list's records. A tessellation pipeline's capture reads the draw
// tezhip_mtl_tess_prepare just prepared (its last job, with Tezhip's tessellator's output), dispatched by the primitives
// the tessellator made (tezhip_xfb_groups). Without `session`, or a capture kernel, nothing is written: the draw's
// primitives are counted alone, for each stream's open primitives-generated query (`query_pools` and `queries` 4 to 7;
// 0 to 3 the stream queries a session counts): a vertex stage's the draw's (an unrolled list's records), a tessellation
// pipeline's those its preparation's tessellator made, a geometry stage's its kernel's count pass's (the kernel
// attached for counting where the stage declares no Xfb). 0 on failure.
// What Tezhip's tessellator writes for a patch at most (levels to 64): a quad's (64 + 1)^2 points
// and 2 * 64^2 triangles (a triangle's, an isoline's and point output's are fewer); and what a
// draw's output holds at most, `tess_output_cap` points and as many primitives (8 bytes each, 16
// MiB each): 4,096 quad patches at level 16, say (1.2 million points, 2.1 million triangles).
static const uint64_t tess_max_points = 4225, tess_max_primitives = 8192, tess_output_cap = uint64_t(1) << 21;
// Rumi's RumiCapture: each bound buffer's GPU address from its offset and bytes, the session's counters; a geometry
// stage's counts (an invocation's primitives on each stream, then its first; each stream's total after them all) and
// pass, and the counts' stride (`items`). Filled for the buffers bound (made resident in the compute encoder); none when
// counting alone (`buffers` nil).
// (Its pass: 0 counts, 1 writes records and the stage's stores and atomics, 2 records alone, the pass's mesh function running
// the stage again: write_pass.)
struct XfbCaptureArgs { uint64_t buffers[4]; uint64_t counters; uint32_t sizes[4]; uint64_t counts; uint32_t pass, items; };
static uint32_t write_pass(const TzPipeline *p) { return p->unrun ? 1 : 2; }
static XfbCaptureArgs xfb_capture_args(Encoder *e, id<MTLComputeCommandEncoder> c, const TzBuffer *const *buffers, const uint64_t *xfb_offsets,
                                       const uint64_t *sizes) {
    XfbCaptureArgs capture = {};
    for (uint32_t b = 0; buffers && b < 4; ++b) {
        const TzBuffer *buffer = buffers[b];
        if (!buffer || xfb_offsets[b] > buffer->length)
            continue;
        capture.buffers[b] = buffer->storage.gpuAddress + buffer->offset + xfb_offsets[b];
        capture.sizes[b] = uint32_t(std::min<uint64_t>({sizes[b], buffer->length - xfb_offsets[b], UINT32_MAX}));
        [c useResource:buffer->storage usage:MTLResourceUsageRead | MTLResourceUsageWrite];
    }
    capture.counters = e->xfbCounters.storage.gpuAddress + e->xfbCounters.offset;
    [c useResource:e->xfbCounters.storage usage:MTLResourceUsageRead | MTLResourceUsageWrite];
    return capture;
}
// What a draw's capture counts into: writing (`writes`: a transform feedback session, and the pipeline's capture
// kernel), the buffers that kernel writes and each stream's open stream query (`pools`[s] and `queries`[s]); else the
// draw's primitives are counted alone, for each stream's open primitives-generated query (`pools`[4 + s] and
// `queries`[4 + s]), which counts them while writing too. A nil pool for none.
struct XfbCounting { const TzQueries *const *pools; const uint32_t *queries; bool writes; };
// Whether a primitives-generated query is open on any stream: else counting alone has nothing to count.
static bool generated_open(const XfbCounting &counting) {
    return counting.pools[4] || counting.pools[5] || counting.pools[6] || counting.pools[7];
}
// The counters a capture binds: a session's (tezhip_mtl_xfb_begin), or counting alone outside one, 32 bytes of the
// pass's scratch, which nothing writes (no buffer is written). False when the scratch runs out.
static bool xfb_counters(Encoder *e) {
    if (e->xfbCounters.storage)
        return true;
    uint64_t base = 0;
    id<MTLBuffer> scratch = pass_scratch(e, 32, base);
    if (!scratch)
        return false;
    e->xfbCounters = TzBuffer{scratch, base, 32};
    return true;
}
// After a capture: tezhip_xfb_advance over `streams` streams of `n`-vertex primitives, `primitives` of them, or with
// `total` (not nil) each stream's from GPU memory there; each stream's open queries counting them.
static void xfb_advance(Encoder *e, const Utilities *u, id<MTLComputeCommandEncoder> c, const TzPipeline *p, uint32_t n, uint32_t primitives,
                        uint32_t streams, const XfbCaptureArgs &capture, const XfbCounting &counting, id<MTLBuffer> total,
                        uint64_t total_offset) {
    uint32_t params[21] = {n, total ? ~0u : primitives, counting.writes ? p->captureBuffers : 0u, streams, p->captureBufferStreams,
                           ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u,
                           p->captureStrides[0], p->captureStrides[1], p->captureStrides[2], p->captureStrides[3],
                           capture.sizes[0], capture.sizes[1], capture.sizes[2], capture.sizes[3]};
    [c setComputePipelineState:u->xfbAdvance];
    [c setBuffer:e->xfbCounters.storage offset:e->xfbCounters.offset atIndex:0];
    // Each stream's open queries: a stream query's pool at 4 + s (while writing alone; two words a query), a
    // primitives-generated query's at 8 + s (one word); the counters where none is, never written.
    for (uint32_t k = 0; k < 8; ++k) {
        const uint32_t s = k & 3, words = k < 4 ? 2 : 1;
        const TzQueries *pool = k < 4 && !counting.writes ? nullptr : counting.pools[k];
        if (s < streams && pool && uint64_t(words) * counting.queries[k] + words <= pool->count) {
            params[5 + k] = words * counting.queries[k];
            [c useResource:pool->buffer usage:MTLResourceUsageRead | MTLResourceUsageWrite];
            [c setBuffer:pool->buffer offset:0 atIndex:4 + k];
        } else
            [c setBuffer:e->xfbCounters.storage offset:e->xfbCounters.offset atIndex:4 + k];
    }
    [c setBytes:params length:sizeof params atIndex:1];
    if (total)
        [c setBuffer:total offset:total_offset atIndex:3];
    else
        [c setBuffer:e->xfbCounters.storage offset:e->xfbCounters.offset atIndex:3];
    [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
    [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
}
extern "C" uint32_t tezhip_mtl_xfb_capture(Encoder *e, const TzPipeline *p, TzSet *const *sets, const uint64_t *offsets,
                                         const uint32_t *dynamic, const uint32_t *push, const TzTessVertex *vertices, const TzBuffer *index,
                                         uint32_t wide, uint64_t index_offset, const uint32_t *draw, uint32_t raster_set, uint32_t topology,
                                         uint32_t restart, const TzBuffer *const *buffers, const uint64_t *xfb_offsets, const uint64_t *sizes,
                                         const uint32_t *layout, const TzQueries *const *query_pools, const uint32_t *queries,
                                         uint32_t session) {
    const KernelDraw numbered(e, draw[5]);
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !p || !e->compute || !xfb_counters(e))
        return 0;
    const bool writes = session && p->captureKernel;
    const XfbCounting counting = {query_pools, queries, writes};
    if (!writes && !generated_open(counting))
        return 1;
    const bool tess = p->tess;
    const uint32_t type = tess ? 0 : (raster_set & 4) ? topology : p->mesh ? p->vkTopology : uint32_t(p->topology);
    const bool strip = type == 2 || type == 4 || type == 5 || type == 7 || type == 9;
    // A geometry stage reads restarting strips itself (rumi_strip_window); a vertex stage's capture unrolls line and
    // triangle strips (below).
    const bool unroll = !tess && !p->captureGeometry && index && strip && restarts_strips(p, raster_set, restart);
    if (!tess && type > 9)
        return 0;
    const uint32_t n = p->captureGeometry || tess ? p->captureCorners : type == 0 ? 1 : (type <= 2 || type == 6 || type == 7) ? 2 : 3;
    const uint32_t primitives = tess ? 0 : p->captureGeometry && index && restarts_strips(p, raster_set, restart)
                                               ? input_windows(type, draw[1], true) : topology_primitives(type, draw[1]);
    // A geometry stage's threads are its invocations (of each input primitive of each instance); a vertex stage's its
    // records; a tessellation pipeline's the GPU counts (below).
    const uint64_t total = uint64_t(primitives) * draw[4],
                   threads = p->captureGeometry ? total * std::max<uint32_t>(p->meshInvocations, 1) : total * n;
    if (total > UINT32_MAX || threads > UINT32_MAX)
        return 0;
    const uint32_t width = !index ? 0 : wide == 0 ? 2 : wide == 1 ? 4 : 1;
    // Rumi's RumiMeshDraw (an indexed draw's first index folded into the index buffer's offset) and RumiCapture.
    const bool restarts = index && strip && restarts_strips(p, raster_set, restart);
    const uint32_t mesh_draw[10] = {draw[0], draw[1], draw[2], draw[3], draw[4], primitives, type, width,
                                    index ? index_bytes(index, index_offset) : 0, restarts ? 1u : 0u};
    id<MTLComputeCommandEncoder> c = e->compute;
    XfbCaptureArgs capture = xfb_capture_args(e, c, writes ? buffers : nullptr, xfb_offsets, sizes);
    // A tessellation pipeline's: its draw's tessellated primitives, a thread a corner, their total from the tessellator
    // (which its preparation ran: its totals' place set).
    TzBuffer tessellated = {};
    if (tess && !p->captureGeometry) {
        if (e->tessJobs.empty())
            return 0;
        const Encoder::TessJob &job = e->tessJobs.back();
        if (job.scratch && job.total && !job.draw.totalsOffset)
            return 0;
        if (job.scratch && job.total && writes) {
            uint64_t base = 0;
            id<MTLBuffer> groups = pass_scratch(e, 16, base);
            if (!groups)
                return 0;
            const uint32_t per[2] = {n, ~0u};
            [c setComputePipelineState:u->xfbGroups];
            [c setBuffer:job.scratch offset:job.base + job.draw.totalsOffset atIndex:0];
            [c setBuffer:groups offset:base atIndex:1];
            [c setBytes:per length:sizeof per atIndex:2];
            [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
            [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
            if (!bind_stage_kernel(e, c, p, {p->captureKernel, p->captureSets, p->capturePush, p->captureDynamic, p->capturePulls, p->captureLayout},
                                   sets, offsets, dynamic, push, vertices, nullptr, 0, layout))
                return 0;
            [c useResource:job.scratch usage:MTLResourceUsageRead];
            [c setBytes:&job.draw length:sizeof job.draw atIndex:19];
            [c setBytes:&capture length:sizeof capture atIndex:20];
            [c setBuffer:job.scratch offset:job.base atIndex:21];
            [c dispatchThreadgroupsWithIndirectBuffer:groups indirectBufferOffset:base threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
            [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        }
        if (job.scratch && job.total)
            tessellated = TzBuffer{job.scratch, job.base + job.draw.totalsOffset, 32};
    }
    // A vertex stage's restarting strips: their list (tezhip_xfb_unroll), captured as an indexed list it describes (its
    // records counted alone without writing).
    TzBuffer unrolled = {};
    if (unroll && draw[1] && draw[4]) {
        const uint64_t at = index->offset + index_offset, listed = 64 + 12ull * draw[1];
        uint64_t base = 0;
        id<MTLBuffer> scratch = pass_scratch(e, listed, base);
        if (!scratch)
            return 0;
        const uint32_t params[8] = {draw[1], uint32_t(at & 3), width, type == 4 && p->captureGlOrder ? 10 : type, 0, draw[4], draw[2], draw[3]};
        [c setComputePipelineState:u->xfbUnroll];
        [c setBuffer:index->storage offset:at & ~uint64_t(3) atIndex:0];
        [c setBuffer:scratch offset:base atIndex:1];
        [c setBytes:params length:sizeof params atIndex:2];
        [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        const TzBuffer list = {scratch, base + 64, listed - 64};
        if (writes) {
            if (!bind_stage_kernel(e, c, p, {p->captureKernel, p->captureSets, p->capturePush, p->captureDynamic, p->capturePulls,
                                             p->captureLayout}, sets, offsets, dynamic, push, vertices, &list, 0, layout))
                return 0;
            [c setBuffer:scratch offset:base atIndex:19];
            [c setBytes:&capture length:sizeof capture atIndex:21];
            [c dispatchThreadgroupsWithIndirectBuffer:scratch indirectBufferOffset:base + 40 threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
            [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        }
        unrolled = TzBuffer{scratch, base + 52, 4};
    }
    TzBuffer counts = {};
    const uint32_t streams = p->captureGeometry ? p->captureStreams : 1;
    // A geometry stage after tessellation: its invocations of each primitive the tessellator made, a thread each,
    // counted, summed and written as a geometry stage's are, dispatched by the tessellator's total (tezhip_xfb_groups).
    // Its counts are a capacity's (the tessellator's primitives at most, times the invocations, 16 MiB of counts at
    // most, a multiple of 64): past it, a prefix of the draw is captured, as the tessellator itself draws a prefix past
    // its own capacity. Counting alone, its first pass and the sums alone.
    TzBuffer tess_counts = {};
    if (tess && p->captureGeometry && !e->tessJobs.empty() && e->tessJobs.back().scratch && e->tessJobs.back().total) {
        const Encoder::TessJob &job = e->tessJobs.back();
        const uint32_t invocations = std::max<uint32_t>(p->meshInvocations, 1);
        const uint64_t limit = (uint64_t(1) << 22) / streams,
                       capacity = (std::min(std::min(uint64_t(job.total) * tess_max_primitives, tess_output_cap) * invocations, limit) + 63) & ~uint64_t(63);
        uint64_t base = 0, groups_base = 0;
        id<MTLBuffer> scratch = pass_scratch(e, 4 * streams * (capacity + 1), base);
        id<MTLBuffer> groups = pass_scratch(e, 16, groups_base);
        if (!scratch || !groups)
            return 0;
        tess_counts = TzBuffer{scratch, base, 4 * streams * (capacity + 1)};
        capture.counts = scratch.gpuAddress + base;
        capture.items = uint32_t(capacity);
        [c useResource:scratch usage:MTLResourceUsageRead | MTLResourceUsageWrite];
        const uint32_t per[2] = {invocations, uint32_t(capacity)};
        [c setComputePipelineState:u->xfbGroups];
        [c setBuffer:job.scratch offset:job.base + job.draw.totalsOffset atIndex:0];
        [c setBuffer:groups offset:groups_base atIndex:1];
        [c setBytes:per length:sizeof per atIndex:2];
        [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        if (!bind_stage_kernel(e, c, p, {p->captureKernel, p->captureSets, p->capturePush, p->captureDynamic, p->capturePulls, p->captureLayout},
                               sets, offsets, dynamic, push, vertices, nullptr, 0, layout))
            return 0;
        [c useResource:job.scratch usage:MTLResourceUsageRead];
        for (uint32_t pass = 0; pass < 2; ++pass) {
            capture.pass = pass ? write_pass(p) : 0;
            if (pass) {
                // Each stream's counts summed (the invocations that ran), then the second pass writing where they say.
                const uint32_t items[4] = {uint32_t(capacity), streams, 1, invocations};
                [c setComputePipelineState:u->xfbSum];
                [c setBuffer:scratch offset:base atIndex:21];
                [c setBytes:items length:sizeof items atIndex:19];
                [c setBuffer:job.scratch offset:job.base + job.draw.totalsOffset atIndex:20];
                [c dispatchThreadgroups:MTLSizeMake(streams, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
                [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
                if (!writes)
                    break;
                [c setComputePipelineState:p->captureKernel];
            }
            [c setBytes:&job.draw length:sizeof job.draw atIndex:19];
            [c setBytes:&capture length:sizeof capture atIndex:20];
            [c setBuffer:job.scratch offset:job.base atIndex:21];
            [c dispatchThreadgroupsWithIndirectBuffer:groups indirectBufferOffset:groups_base threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
            [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        }
        counts = TzBuffer{scratch, base + 4 * streams * capacity, 4 * streams};
    }
    if (p->captureGeometry && !tess) {
        uint64_t base = 0;
        id<MTLBuffer> scratch = pass_scratch(e, 4 * streams * (threads + 1), base);
        if (!scratch)
            return 0;
        counts = TzBuffer{scratch, base, 4 * streams * (threads + 1)};
        capture.counts = scratch.gpuAddress + base;
        capture.items = uint32_t(threads);
        [c useResource:scratch usage:MTLResourceUsageRead | MTLResourceUsageWrite];
    }
    // A vertex stage's kernel writing, a geometry stage's counting (and writing after its counts are summed).
    if (threads && !unroll && (writes || p->captureGeometry)) {
        if (!bind_stage_kernel(e, c, p, {p->captureKernel, p->captureSets, p->capturePush, p->captureDynamic, p->capturePulls, p->captureLayout},
                               sets, offsets, dynamic, push, vertices, index, index_offset, layout))
            return 0;
        [c setBytes:mesh_draw length:sizeof mesh_draw atIndex:19];
        [c setBytes:&capture length:sizeof capture atIndex:21];
        const NSUInteger group = std::min<NSUInteger>(64, p->captureKernel.maxTotalThreadsPerThreadgroup);
        [c dispatchThreads:MTLSizeMake(NSUInteger(threads), 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min<NSUInteger>(group, threads), 1, 1)];
        [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        // A geometry stage: its counts summed, then its second pass writing at the places they give.
        if (p->captureGeometry) {
            const uint32_t items[4] = {uint32_t(threads), streams, 0, 0};
            [c setComputePipelineState:u->xfbSum];
            [c setBuffer:counts.storage offset:counts.offset atIndex:21];
            [c setBytes:items length:sizeof items atIndex:19];
            [c setBuffer:counts.storage offset:counts.offset atIndex:20];
            // A threadgroup of the kernel's xfb_sum_threads a stream.
            [c dispatchThreadgroups:MTLSizeMake(streams, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
            [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        }
        if (p->captureGeometry && writes) {
            capture.pass = write_pass(p);
            [c setComputePipelineState:p->captureKernel];
            [c setBytes:mesh_draw length:sizeof mesh_draw atIndex:19];
            [c setBytes:&capture length:sizeof capture atIndex:21];
            // The sum bound its counts at 20, the indices' place (bind_stage_kernel): an indexed draw's second pass read
            // the sums as its indices.
            const uint32_t no_index = 0;
            if (index)
                [c setBuffer:index->storage offset:index->offset + index_offset atIndex:20];
            else
                [c setBytes:&no_index length:sizeof no_index atIndex:20];
            [c dispatchThreads:MTLSizeMake(NSUInteger(threads), 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min<NSUInteger>(group, threads), 1, 1)];
            [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        }
    }
    // The primitives: a geometry stage's, a tessellation pipeline's and an unrolled strip's from GPU memory (0 where
    // nothing ran), a vertex stage's the draw's.
    if (tessellated.storage)
        xfb_advance(e, u, c, p, n, 0, streams, capture, counting, tessellated.storage, tessellated.offset + 4);
    else if (tess_counts.storage)
        xfb_advance(e, u, c, p, n, 0, streams, capture, counting, counts.storage, counts.offset);
    else if (unrolled.storage)
        xfb_advance(e, u, c, p, n, 0, streams, capture, counting, unrolled.storage, unrolled.offset);
    else if (p->captureGeometry && threads)
        xfb_advance(e, u, c, p, n, 0, streams, capture, counting, counts.storage, counts.offset + 4 * streams * threads);
    else
        xfb_advance(e, u, c, p, n, p->captureGeometry || tess || unroll ? 0 : uint32_t(total), streams, capture, counting, nil, 0);
    return 1;
}
// A tessellation pipeline's capture of the indirect draws tezhip_mtl_tess_prepare_indirect just prepared (the last
// tessellation job: each draw's RumiTessDraw 256 bytes apart from its base, its region of records and Tezhip's
// tessellator's output after them, the totals at `totals` in it), each in turn: an evaluation stage's, a thread a
// corner of each tessellated primitive (tezhip_xfb_groups); a geometry stage's after it, its invocations of each, within
// a capacity of counts (2^20 over the streams, a multiple of 64), counted, summed and written as a direct draw's are.
// Counting alone (as tezhip_mtl_xfb_capture's), an evaluation stage's primitives are the tessellator's totals, and a
// geometry stage's the sums of its first pass's counts.
static uint32_t xfb_capture_tess_indirect(Encoder *e, const Utilities *u, id<MTLComputeCommandEncoder> c, const TzPipeline *p,
                                          const StageKernel &kernel, TzSet *const *sets, const uint64_t *offsets, const uint32_t *dynamic,
                                          const uint32_t *push, const TzTessVertex *vertices, const uint32_t *layout, XfbCaptureArgs &capture,
                                          const XfbCounting &counting) {
    if (e->tessJobs.empty())
        return 0;
    const Encoder::TessJob &job = e->tessJobs.back();
    if (!job.scratch || !job.count || !job.totals)
        return 0;
    const bool geometry = p->captureGeometry;
    const uint32_t streams = geometry ? p->captureStreams : 1, invocations = std::max<uint32_t>(p->meshInvocations, 1), n = p->captureCorners;
    const uint64_t capacity = geometry ? ((uint64_t(1) << 20) / streams) & ~uint64_t(63) : 0;
    uint64_t counts_base = 0, groups_base = 0;
    id<MTLBuffer> counts = geometry ? pass_scratch(e, 4 * streams * (capacity + 1), counts_base) : nil;
    id<MTLBuffer> groups = pass_scratch(e, 16, groups_base);
    if ((geometry && !counts) || !groups)
        return 0;
    if (geometry) {
        capture.counts = counts.gpuAddress + counts_base;
        capture.items = uint32_t(capacity);
        [c useResource:counts usage:MTLResourceUsageRead | MTLResourceUsageWrite];
    }
    [c useResource:job.scratch usage:MTLResourceUsageRead];
    const uint64_t regions = job.base + 256ull * job.count;
    for (uint32_t d = 0; d < job.count; ++d) {
        const uint64_t draw = job.base + 256ull * d, region = regions + job.region * d, totals = region + job.totals;
        if (!geometry && !counting.writes) {
            xfb_advance(e, u, c, p, n, 0, 1, capture, counting, job.scratch, totals + 4);
            continue;
        }
        const uint32_t per[2] = {geometry ? invocations : n, geometry ? uint32_t(capacity) : ~0u};
        [c setComputePipelineState:u->xfbGroups];
        [c setBuffer:job.scratch offset:totals atIndex:0];
        [c setBuffer:groups offset:groups_base atIndex:1];
        [c setBytes:per length:sizeof per atIndex:2];
        [c dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        for (uint32_t pass = 0; pass < (geometry ? 2u : 1u); ++pass) {
            capture.pass = pass ? write_pass(p) : 0;
            if (pass) {
                const uint32_t items[4] = {uint32_t(capacity), streams, 1, invocations};
                [c setComputePipelineState:u->xfbSum];
                [c setBuffer:counts offset:counts_base atIndex:21];
                [c setBytes:items length:sizeof items atIndex:19];
                [c setBuffer:job.scratch offset:totals atIndex:20];
                [c dispatchThreadgroups:MTLSizeMake(streams, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
                [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
                if (!counting.writes)
                    break;
            }
            if (!bind_stage_kernel(e, c, p, kernel, sets, offsets, dynamic, push, vertices, nullptr, 0, layout))
                return 0;
            [c setBuffer:job.scratch offset:draw atIndex:19];
            [c setBytes:&capture length:sizeof capture atIndex:20];
            [c setBuffer:job.scratch offset:region atIndex:21];
            [c dispatchThreadgroupsWithIndirectBuffer:groups indirectBufferOffset:groups_base threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
            [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        }
        if (geometry)
            xfb_advance(e, u, c, p, n, 0, streams, capture, counting, counts, counts_base + 4 * streams * capacity);
        else
            xfb_advance(e, u, c, p, n, 0, 1, capture, counting, job.scratch, totals + 4);
    }
    return 1;
}
// Before a pass, `count` indirect draws (their parameters at `offset` of `args`, `stride` bytes apart) while transform
// feedback is active: a vertex stage's capture of each, its parameters converted on the GPU first
// (tezhip_mesh_indirect: each draw's RumiMeshDraw, its threadgroups of 64 threads a record and its primitives over its
// instances, 256 bytes a draw), then each draw's capture, dispatched by them, and advance in turn. The other arguments
// as tezhip_mtl_xfb_capture takes them (an indexed draw's first index its own). A geometry stage's capture runs its count
// and write passes over each draw; a tessellation pipeline's reads the draws its preparation just converted
// (xfb_capture_tess_indirect). A vertex stage's restarting strips are not captured (or counted) indirectly yet (0).
// Without `session` or a capture kernel, the draws' primitives are counted alone (as tezhip_mtl_xfb_capture's): a vertex
// stage's from their converted parameters, a geometry stage's by its count pass.
extern "C" uint32_t tezhip_mtl_xfb_capture_indirect(Encoder *e, const TzPipeline *p, TzSet *const *sets, const uint64_t *offsets,
                                                  const uint32_t *dynamic, const uint32_t *push, const TzTessVertex *vertices,
                                                  const TzBuffer *index, uint32_t wide, uint64_t index_offset, uint32_t raster_set,
                                                  uint32_t topology, uint32_t restart, const TzBuffer *const *buffers,
                                                  const uint64_t *xfb_offsets, const uint64_t *sizes, const uint32_t *layout,
                                                  const TzQueries *const *query_pools, const uint32_t *queries, const TzBuffer *args,
                                                  uint64_t offset, uint32_t count, uint32_t stride, uint32_t session) {
    const Utilities *u = utility_pipelines(e->command.device);
    if (!u || !p || !e->compute || !args || !xfb_counters(e))
        return 0;
    const bool writes = session && p->captureKernel;
    const XfbCounting counting = {query_pools, queries, writes};
    if (!count || (!writes && !generated_open(counting)))
        return 1;
    id<MTLComputeCommandEncoder> c = e->compute;
    XfbCaptureArgs capture = xfb_capture_args(e, c, writes ? buffers : nullptr, xfb_offsets, sizes);
    const StageKernel kernel = {p->captureKernel, p->captureSets, p->capturePush, p->captureDynamic, p->capturePulls, p->captureLayout};
    // A tessellation pipeline's: the indirect draws its preparation just converted and tessellated (the last tessellation
    // job, tezhip_mtl_tess_prepare_indirect's `capture`), each draw's from its region.
    if (p->tess)
        return xfb_capture_tess_indirect(e, u, c, p, kernel, sets, offsets, dynamic, push, vertices, layout, capture, counting);
    const uint32_t type = (raster_set & 4) ? topology : p->mesh ? p->vkTopology : uint32_t(p->topology);
    const bool strip = type == 2 || type == 4 || type == 5 || type == 7 || type == 9;
    const bool restarts = index && strip && restarts_strips(p, raster_set, restart);
    // A vertex stage's restarting strips are not captured indirectly yet; a geometry stage reads them itself.
    if (type > 9 || (restarts && !p->captureGeometry))
        return 0;
    const uint32_t n = p->captureGeometry ? p->captureCorners : type == 0 ? 1 : (type <= 2 || type == 6 || type == 7) ? 2 : 3;
    const uint32_t width = !index ? 0 : wide == 0 ? 2 : wide == 1 ? 4 : 1;
    uint64_t base = 0;
    id<MTLBuffer> scratch = pass_scratch(e, 256ull * count, base);
    if (!scratch)
        return 0;
    // A geometry stage's: its invocations of each input primitive of each instance a thread, within a capacity of
    // counts (2^20 over the streams, a multiple of 64: past it a prefix of the draw is captured), counted, summed and
    // written as a direct draw's are, each draw in turn with the counts reused.
    if (p->captureGeometry) {
        const uint32_t streams = p->captureStreams, invocations = std::max<uint32_t>(p->meshInvocations, 1);
        const uint64_t capacity = ((uint64_t(1) << 20) / streams) & ~uint64_t(63);
        uint64_t counts_base = 0;
        id<MTLBuffer> counts = pass_scratch(e, 4 * streams * (capacity + 1), counts_base);
        if (!counts)
            return 0;
        capture.counts = counts.gpuAddress + counts_base;
        capture.items = uint32_t(capacity);
        [c useResource:counts usage:MTLResourceUsageRead | MTLResourceUsageWrite];
        const uint32_t params[10] = {count, stride, index ? 1u : 0u, width, index ? index_bytes(index, index_offset) : 0, restarts ? 1u : 0u, type,
                                     64, invocations, uint32_t(capacity)};
        [c setComputePipelineState:u->meshIndirect];
        [c setBuffer:args->storage offset:args->offset + offset atIndex:0];
        [c setBuffer:scratch offset:base atIndex:1];
        [c setBytes:params length:sizeof params atIndex:2];
        [c dispatchThreads:MTLSizeMake(count, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min<uint32_t>(count, 64), 1, 1)];
        [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        for (uint32_t d = 0; d < count; ++d) {
            const uint64_t draw = base + 256ull * d;
            for (uint32_t pass = 0; pass < 2; ++pass) {
                capture.pass = pass ? write_pass(p) : 0;
                // Each stream's counts summed (the invocations the draw has: its primitives over its instances at +80,
                // times the invocations), then the second pass writing where they say.
                if (pass) {
                    const uint32_t items[4] = {uint32_t(capacity), streams, 1, invocations};
                    [c setComputePipelineState:u->xfbSum];
                    [c setBuffer:counts offset:counts_base atIndex:21];
                    [c setBytes:items length:sizeof items atIndex:19];
                    [c setBuffer:scratch offset:draw + 76 atIndex:20];
                    [c dispatchThreadgroups:MTLSizeMake(streams, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
                    [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
                    if (!writes)
                        break;
                }
                if (!bind_stage_kernel(e, c, p, kernel, sets, offsets, dynamic, push, vertices, index, index_offset, layout))
                    return 0;
                [c setBytes:&d length:sizeof d atIndex:23]; // the draw index, zero in bind_stage_kernel
                [c setBuffer:scratch offset:draw atIndex:19];
                [c setBytes:&capture length:sizeof capture atIndex:21];
                [c dispatchThreadgroupsWithIndirectBuffer:scratch indirectBufferOffset:draw + 64 threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
                [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
            }
            xfb_advance(e, u, c, p, n, 0, streams, capture, counting, counts, counts_base + 4 * streams * capacity);
        }
        return 1;
    }
    // tezhip_mesh_indirect's MeshIndirect: a thread a record, 64 a threadgroup.
    const uint32_t params[10] = {count, stride, index ? 1u : 0u, width, index ? index_bytes(index, index_offset) : 0, 0, type, 64, n, ~0u};
    [c setComputePipelineState:u->meshIndirect];
    [c setBuffer:args->storage offset:args->offset + offset atIndex:0];
    [c setBuffer:scratch offset:base atIndex:1];
    [c setBytes:params length:sizeof params atIndex:2];
    [c dispatchThreads:MTLSizeMake(count, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min<uint32_t>(count, 64), 1, 1)];
    [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
    for (uint32_t d = 0; d < count; ++d) {
        if (writes) {
            if (!bind_stage_kernel(e, c, p, kernel, sets, offsets, dynamic, push, vertices, index, index_offset, layout))
                return 0;
            [c setBytes:&d length:sizeof d atIndex:23]; // the draw index, zero in bind_stage_kernel
            [c setBuffer:scratch offset:base + 256ull * d atIndex:19];
            [c setBytes:&capture length:sizeof capture atIndex:21];
            [c dispatchThreadgroupsWithIndirectBuffer:scratch indirectBufferOffset:base + 256ull * d + 64
                                threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
            [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        }
        xfb_advance(e, u, c, p, n, 0, 1, capture, counting, scratch, base + 256ull * d + 80);
    }
    return 1;
}
// Tezhip's tessellator (tessellator_msl.h) for a geometry stage after tessellation: its kernels,
// compiled once a device (with IEEE float rules, though its factors' tests read bits), apart from
// the utility library so devices that never tessellate this way do not compile them.
struct Tessellators { id<MTLDevice> device; id<MTLComputePipelineState> kernels[3]; };
static std::mutex tessellators_mutex;
static std::deque<Tessellators> tessellators;
bool tezhip_tessellator_pipelines(id<MTLDevice> device, id<MTLComputePipelineState> __strong *out) {
    std::lock_guard<std::mutex> lock(tessellators_mutex);
    for (const auto &t : tessellators)
        if (t.device == device) {
            for (int k = 0; k < 3; ++k) out[k] = t.kernels[k];
            return true;
        }
    @autoreleasepool {
        MTLCompileOptions *options = [MTLCompileOptions new];
        tezhip_metal_safe_math(options);
        NSError *error = nil;
        id<MTLLibrary> library = [device newLibraryWithSource:@(tezhip_tessellator_msl) options:options error:&error];
        if (!library) {
            NSLog(@"Tezhip tessellator: %@", error);
            return false;
        }
        Tessellators t = {device, {nil, nil, nil}};
        NSString *names[3] = {@"tezhip_tess_count", @"tezhip_tess_scan", @"tezhip_tess_emit"};
        for (int k = 0; k < 3; ++k) {
            t.kernels[k] = [device newComputePipelineStateWithFunction:[library newFunctionWithName:names[k]] error:&error];
            if (!t.kernels[k])
                return false;
        }
        tessellators.push_back(t);
        for (int k = 0; k < 3; ++k) out[k] = t.kernels[k];
        return true;
    }
}
// Tezhip's tessellator's parameters (tessellator_msl.h's TessParams).
struct TessParams { uint32_t domain, spacing, output, stride, patchCap, capacityPoints, capacityPrimitives, group, invocations, reserved; };
// Where a draw's tessellator output lies after its records (`records` bytes), for `patches` patches
// and at most `points` points and `primitives` primitives: its totals (32 bytes), each patch's
// first point and primitive, the points and the primitives; returns its end.
static uint64_t tess_output_layout(Encoder::TessDraw &d, uint64_t records, uint64_t patches, uint64_t points, uint64_t primitives) {
    const uint64_t totals = (records + 15) & ~uint64_t(15), places = totals + 32, coords = (places + patches * 8 + 15) & ~uint64_t(15),
                   prims = (coords + points * 8 + 15) & ~uint64_t(15);
    // Primitives of 8 bytes (tessellator_msl.h's tezhip_tess_pack).
    d.totalsOffset = uint32_t(totals);
    d.placesOffset = uint32_t(places);
    d.coordsOffset = uint32_t(coords);
    d.primitivesOffset = uint32_t(prims);
    return prims + primitives * 8;
}
// Tezhip's tessellator's kernel `k` of `kernels` (0 count, 1 scan, 2 emit) for a draw (its RumiTessDraw bound at
// 1 and its records at 2 by the caller), over `patches` patches, or by the threadgroups `grid`
// holds at `grid_offset` (an indirect draw's).
static void tessellate(id<MTLComputeCommandEncoder> c, id<MTLComputePipelineState> __strong const *kernels, int k, uint32_t patches,
                       id<MTLBuffer> grid, uint64_t grid_offset) {
    [c setComputePipelineState:kernels[k]];
    if (k == 1) {
        const NSUInteger threads = std::min<NSUInteger>(tezhip_tess_scan_threads, kernels[k].maxTotalThreadsPerThreadgroup);
        [c dispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(threads, 1, 1)];
    }
    else if (grid)
        [c dispatchThreadgroupsWithIndirectBuffer:grid indirectBufferOffset:grid_offset threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
    else
        [c dispatchThreads:MTLSizeMake(patches, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min<uint32_t>(patches, 32), 1, 1)];
}
// What a tessellated draw's preparation runs of Tezhip's tessellator (tezhip_mtl_tess_prepare's `capture`): nothing; all
// of it (a geometry stage after tessellation, or a capture writing: its points and primitives, within the output's
// capacities); or its count and scan alone (counting its primitives for primitives-generated queries, without limits
// but the patches': its totals' primitives).
enum class TessRun { none, output, count };
static TessRun tess_run(const TzPipeline *p, uint32_t capture) {
    if (p->mesh || (capture == 1 && p->captureTess && p->captureKernel))
        return TessRun::output;
    return capture ? TessRun::count : TessRun::none;
}
// Tezhip's tessellator's kernels for pipeline `p`: its own (a geometry stage after tessellation's, or a capture's), else
// the device's (compiled once a device, as a pipeline counting primitives is made: tezhip_mtl_attach_tessellator). False
// when they cannot be had, or the pipeline's domain is unknown.
static bool tess_kernels(Encoder *e, const TzPipeline *p, id<MTLComputePipelineState> __strong *out) {
    if (p->tessellator[0]) {
        for (int k = 0; k < 3; ++k) out[k] = p->tessellator[k];
        return true;
    }
    return p->tessShaped && tezhip_tessellator_pipelines(e->command.device, out);
}
// Before a pass (in the open compute encoder): a tessellated draw's kernel, with the bindings
// replay holds for the draw (bind_tess_kernel's), over `draw`'s patches of each instance (`draw`:
// the first vertex or index, their count, the vertex offset, the first instance, the instances, the draw index KernelDraw
// binds):
// a threadgroup a patch, a thread an output control point, writing its records and factors to the
// pass's scratch (pass_scratch). With a geometry stage after tessellation (`mesh`), Tezhip's
// tessellator then divides each patch (count, scan, emit) into the domain points and primitives
// the mesh function reads, at most tess_output_cap of each. The pass's tezhip_mtl_tess_draw draws
// the prepared draws in order.
// A pipeline whose patches the draw sizes (vkCmdSetPatchControlPointsEXT; its tessInputs 0) takes
// `patch_points`, which raster state packets set before the draw (the kernel reads RumiTessDraw's
// control_points). With `capture` (1 transform feedback active; 2 counting primitives alone), a
// pipeline capturing its evaluation stage (TzPipeline::captureTess) takes Tezhip's tessellator's
// output too, which its capture (tezhip_mtl_xfb_capture, above) reads; one counting alone, its
// totals (tess_run).
extern "C" uint32_t tezhip_mtl_tess_prepare(Encoder *e, const TzPipeline *p, TzSet *const *sets, const uint64_t *offsets,
                                           const uint32_t *dynamic, const uint32_t *push, const TzTessVertex *vertices,
                                           const TzBuffer *index, uint32_t wide, uint64_t index_offset, const uint32_t *draw,
                                           uint32_t patch_points, const uint32_t *vertex_layout, uint32_t capture) {
    const KernelDraw numbered(e, draw[5]);
    const uint32_t inputs = p && p->tessInputs ? p->tessInputs : patch_points;
    if (!p || !p->tess || !e->compute || !inputs || inputs > 32)
        return 0;
    Encoder::TessDraw d = {draw[0], draw[1], int32_t(draw[2]), draw[3], draw[4], draw[1] / inputs, 0, 0, 0, 0, 0, 0, 0, 0, 0, inputs};
    const uint64_t total = uint64_t(d.patches) * d.instances;
    if (!total || total > UINT32_MAX) {
        e->tessJobs.push_back({nil, 0, d, 0, 0, 0});
        return 1;
    }
    const uint64_t points = total * p->tessPoints * p->tessPointWords * 16, patches = total * p->tessPatchWords * 16,
                   factors = total * (p->tessQuads ? 12 : 8);
    uint64_t bytes = points + patches + factors;
    d.pointsOffset = 0;
    d.patchesOffset = uint32_t(points);
    d.factorsOffset = uint32_t(points + patches);
    const TessRun run = tess_run(p, capture);
    const bool tessellated = run != TessRun::none, output = run == TessRun::output;
    id<MTLComputePipelineState> kernels[3] = {nil, nil, nil};
    if (tessellated && !tess_kernels(e, p, kernels))
        return 0;
    const uint64_t out_points = output ? std::min(total * tess_max_points, tess_output_cap) : 0,
                   out_primitives = output ? std::min(total * tess_max_primitives, tess_output_cap) : 0;
    if (tessellated)
        bytes = tess_output_layout(d, bytes, total, out_points, out_primitives);
    if (bytes > UINT32_MAX)
        return 0;
    if (index) {
        d.indexWidth = wide ? 4 : 2;
        d.indexBytes = index_bytes(index, index_offset);
    }
    @autoreleasepool {
        uint64_t base = 0;
        id<MTLBuffer> scratch = pass_scratch(e, bytes, base);
        if (!scratch)
            return 0;
        id<MTLComputeCommandEncoder> c = e->compute;
        if (!bind_tess_kernel(e, c, p, sets, offsets, dynamic, push, vertices, index, index_offset, vertex_layout))
            return 0;
        [c setBytes:&d length:sizeof d atIndex:19];
        [c setBuffer:scratch offset:base atIndex:21];
        [c dispatchThreadgroups:MTLSizeMake(NSUInteger(total), 1, 1) threadsPerThreadgroup:MTLSizeMake(p->tessPoints, 1, 1)];
        if (tessellated) {
            // Counting alone, no output's capacity limits the totals (the emit kernel does not run).
            const TessParams params = {p->tessDomain, p->tessSpacing, p->tessOutput, p->tessPatchWords * 4,
                                       uint32_t(std::min<uint64_t>(total, tezhip_tess_max_patches)), output ? uint32_t(out_points) : ~0u,
                                       output ? uint32_t(out_primitives) : ~0u, p->meshGroup, p->meshInvocations, 0};
            [c setBytes:&params length:sizeof params atIndex:0];
            [c setBytes:&d length:sizeof d atIndex:1];
            [c setBuffer:scratch offset:base atIndex:2];
            for (int k = 0; k < (output ? 3 : 2); ++k) {
                [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
                tessellate(c, kernels, k, uint32_t(total), nil, 0);
            }
        }
        e->tessJobs.push_back({scratch, base, d, uint32_t(total), 0, 0});
    }
    return 1;
}
// An indirect tessellated command's scratch: at most tess_indirect_budget bytes of records and
// factors over its draws, and at most tess_indirect_patches patches a draw (over its instances);
// with a geometry stage after tessellation, Tezhip's tessellator's output beside, at most
// tess_output_cap points and primitives over its draws.
static const uint64_t tess_indirect_budget = uint64_t(32) << 20, tess_indirect_patches = 65536;
// Before a pass (in the open compute encoder): `count` indirect draws of tessellation pipeline `p`,
// whose parameters `args` holds from `offset`, `stride` bytes apart, with the bindings replay holds
// for them (as tezhip_mtl_tess_prepare takes them; an indexed draw's indices from `index_offset`).
// tezhip_tess_indirect converts each draw's parameters (256 bytes a draw); then each draw's kernel
// runs over its patches, every instance's as one range, as many as its share of the pass's
// scratch holds (tess_indirect_budget, tess_indirect_patches), dispatched by the converted
// threadgroups, and with a geometry stage after tessellation, Tezhip's tessellator over them. The
// pass's tezhip_mtl_tess_draw_indirect draws them in order.
extern "C" uint32_t tezhip_mtl_tess_prepare_indirect(Encoder *e, const TzPipeline *p, TzSet *const *sets, const uint64_t *offsets,
                                                    const uint32_t *dynamic, const uint32_t *push, const TzTessVertex *vertices,
                                                    const TzBuffer *index, uint32_t wide, uint64_t index_offset,
                                                    const TzBuffer *args, uint64_t offset, uint32_t count, uint32_t stride,
                                                    uint32_t patch_points, const uint32_t *vertex_layout, uint32_t capture) {
    const Utilities *u = utility_pipelines(e->command.device);
    const uint32_t inputs = p && p->tessInputs ? p->tessInputs : patch_points;
    if (!u || !p || !p->tess || !e->compute || !inputs || inputs > 32 || !args || !count)
        return 0;
    const uint64_t factor = p->tessQuads ? 12 : 8;
    // A pipeline capturing its evaluation stage takes Tezhip's tessellator's output too, as a geometry stage after
    // tessellation does; one counting alone, its totals (as tezhip_mtl_tess_prepare's `capture`).
    const TessRun run = tess_run(p, capture);
    const bool tessellated = run != TessRun::none, output = run == TessRun::output;
    id<MTLComputePipelineState> kernels[3] = {nil, nil, nil};
    if (tessellated && !tess_kernels(e, p, kernels))
        return 0;
    const uint64_t per_patch = uint64_t(p->tessPoints) * p->tessPointWords * 16 + uint64_t(p->tessPatchWords) * 16 + factor + (tessellated ? 8 : 0);
    const uint64_t capacity = std::clamp<uint64_t>(tess_indirect_budget / (uint64_t(count) * per_patch), 1, tess_indirect_patches);
    // A draw's range: its factors, then its patch records, then its control point records, then
    // the tessellator's output.
    const uint64_t factors = (capacity * factor + 15) & ~uint64_t(15), patches = capacity * p->tessPatchWords * 16;
    Encoder::TessDraw layout = {};
    uint64_t used = factors + patches + capacity * p->tessPoints * p->tessPointWords * 16;
    const uint64_t share = std::max<uint64_t>(tess_output_cap / count, 1);
    const uint64_t out_points = output ? std::min(capacity * tess_max_points, share) : 0,
                   out_primitives = output ? std::min(capacity * tess_max_primitives, share) : 0;
    if (tessellated)
        used = tess_output_layout(layout, used, capacity, out_points, out_primitives);
    const uint64_t region = (used + 255) & ~uint64_t(255);
    if (region > UINT32_MAX)
        return 0;
    struct { uint32_t count, stride, indexed, inputs, capacity, indexWidth, indexBytes, pointsOffset, patchesOffset, factorsOffset,
             totalsOffset, placesOffset, coordsOffset, primitivesOffset; } params = {
        count, stride, index ? 1u : 0u, inputs, uint32_t(capacity), wide ? 4u : 2u, index_bytes(index, index_offset),
        uint32_t(factors + patches), uint32_t(factors), 0, layout.totalsOffset, layout.placesOffset, layout.coordsOffset, layout.primitivesOffset};
    @autoreleasepool {
        uint64_t base = 0;
        id<MTLBuffer> scratch = pass_scratch(e, (256 + region) * count, base);
        if (!scratch)
            return 0;
        id<MTLComputeCommandEncoder> c = e->compute;
        [c setComputePipelineState:u->tessIndirect];
        [c setBuffer:args->storage offset:args->offset + offset atIndex:0];
        [c setBuffer:scratch offset:base atIndex:1];
        [c setBytes:&params length:sizeof params atIndex:2];
        [c dispatchThreads:MTLSizeMake(count, 1, 1) threadsPerThreadgroup:MTLSizeMake(std::min<uint32_t>(count, 64), 1, 1)];
        // The kernels' dispatches read what the conversion wrote, in this encoder.
        [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
        if (!bind_tess_kernel(e, c, p, sets, offsets, dynamic, push, vertices, index, index_offset, vertex_layout))
            return 0;
        const uint64_t regions = base + 256ull * count;
        for (uint32_t d = 0; d < count; ++d) {
            // Each draw's index for a vertex stage reading it.
            if (d > 0) [c setBytes:&d length:sizeof d atIndex:23];
            [c setBuffer:scratch offset:base + 256ull * d atIndex:19];
            [c setBuffer:scratch offset:regions + region * d atIndex:21];
            [c dispatchThreadgroupsWithIndirectBuffer:scratch indirectBufferOffset:base + 256ull * d + 64
                                threadsPerThreadgroup:MTLSizeMake(p->tessPoints, 1, 1)];
        }
        if (tessellated) {
            const TessParams tess = {p->tessDomain, p->tessSpacing, p->tessOutput, p->tessPatchWords * 4,
                                     uint32_t(std::min<uint64_t>(capacity, tezhip_tess_max_patches)), output ? uint32_t(out_points) : ~0u,
                                     output ? uint32_t(out_primitives) : ~0u, p->meshGroup, p->meshInvocations, 0};
            [c setBytes:&tess length:sizeof tess atIndex:0];
            for (int k = 0; k < (output ? 3 : 2); ++k) {
                [c memoryBarrierWithScope:MTLBarrierScopeBuffers];
                for (uint32_t d = 0; d < count; ++d) {
                    [c setBuffer:scratch offset:base + 256ull * d atIndex:1];
                    [c setBuffer:scratch offset:regions + region * d atIndex:2];
                    tessellate(c, kernels, k, 0, scratch, base + 256ull * d + 192);
                }
            }
        }
        e->tessJobs.push_back({scratch, base, {}, 0, count, region, layout.totalsOffset});
    }
    return 1;
}
// A geometry stage after tessellation draws the mesh function's threadgroups the tessellator's
// scan counted (its totals' [2..4]) for a draw whose RumiTessDraw `draw` and records are bound
// (mesh buffers 19 and 21).
static void tess_mesh_draw(Encoder *e, const TzPipeline *p, id<MTLBuffer> scratch, uint64_t totals) {
    [e->render drawMeshThreadgroupsWithIndirectBuffer:scratch indirectBufferOffset:totals + 8
                          threadsPerObjectThreadgroup:MTLSizeMake(1, 1, 1)
                            threadsPerMeshThreadgroup:MTLSizeMake(p->meshGroup, 1, 1)];
}
// The next prepared tessellated draw (tezhip_mtl_tess_prepare), `repeats` times: its records and
// draw for the post-tessellation vertex function, its factors (an instance's patches' after the
// previous instance's), and its patches over its instances, whose primitive ids restart at each
// (the function reads each patch's own records by instance and patch); with a geometry stage after
// tessellation, its mesh function's threadgroups over the tessellator's primitives. Taken without
// drawing unless `draw`.
extern "C" uint32_t tezhip_mtl_tess_draw(Encoder *e, uint32_t draw, uint32_t repeats) {
    const TzPipeline *p = e->pipeline;
    if (e->tessNext >= e->tessJobs.size() || !p || !p->tess)
        return 0;
    const auto &job = e->tessJobs[e->tessNext++];
    if (job.count)
        return 0;
    if (!draw || !job.total || p->unrun)
        return 1;
    if (p->mesh) {
        [e->render setMeshBytes:&job.draw length:sizeof job.draw atIndex:19];
        [e->render setMeshBuffer:job.scratch offset:job.base atIndex:21];
        for (uint32_t i = 0; i < repeats; ++i)
            tess_mesh_draw(e, p, job.scratch, job.base + job.draw.totalsOffset);
        return 1;
    }
    [e->render setVertexBytes:&job.draw length:sizeof job.draw atIndex:19];
    [e->render setVertexBuffer:job.scratch offset:job.base atIndex:21];
    [e->render setTessellationFactorBuffer:job.scratch offset:job.base + job.draw.factorsOffset
                            instanceStride:NSUInteger(job.draw.patches) * (p->tessQuads ? 12 : 8)];
    for (uint32_t i = 0; i < repeats; ++i)
        [e->render drawPatches:p->tessPoints patchStart:0 patchCount:job.draw.patches patchIndexBuffer:nil patchIndexBufferOffset:0
                 instanceCount:job.draw.instances baseInstance:0];
    return 1;
}
// The next prepared indirect tessellated draws (tezhip_mtl_tess_prepare_indirect): each draw's
// converted RumiTessDraw, records and factors, and its patches from its converted arguments,
// every instance's as one range (so the fragment stage's primitive ids of later instances count on
// from the earlier ones', as MoltenVK's do; the evaluation stage's restart); with a geometry stage
// after tessellation, each draw's mesh function's threadgroups. Taken without drawing unless `draw`.
extern "C" uint32_t tezhip_mtl_tess_draw_indirect(Encoder *e, uint32_t draw) {
    const TzPipeline *p = e->pipeline;
    if (e->tessNext >= e->tessJobs.size() || !p || !p->tess)
        return 0;
    const auto &job = e->tessJobs[e->tessNext++];
    if (!job.count)
        return 0;
    if (!draw || p->unrun)
        return 1;
    const uint64_t regions = job.base + 256ull * job.count;
    for (uint32_t d = 0; d < job.count; ++d) {
        if (p->mesh) {
            [e->render setMeshBuffer:job.scratch offset:job.base + 256ull * d atIndex:19];
            [e->render setMeshBuffer:job.scratch offset:regions + job.region * d atIndex:21];
            tess_mesh_draw(e, p, job.scratch, regions + job.region * d + job.totals);
            continue;
        }
        [e->render setVertexBuffer:job.scratch offset:job.base + 256ull * d atIndex:19];
        [e->render setVertexBuffer:job.scratch offset:regions + job.region * d atIndex:21];
        // One instance, so the stride, which Metal wants non-zero with the pipeline's step function and a multiple of a
        // patch's factors, is never applied.
        [e->render setTessellationFactorBuffer:job.scratch offset:regions + job.region * d
                                instanceStride:p->tessQuads ? 12 : 8];
        [e->render drawPatches:p->tessPoints patchIndexBuffer:nil patchIndexBufferOffset:0 indirectBuffer:job.scratch
                indirectBufferOffset:job.base + 256ull * d + 128];
    }
    return 1;
}
