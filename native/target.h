#pragma once
#include <stdint.h>

// Tezhip-neutral object descriptions the Yugo target layer passes to the native
// backends (src/conversion/target/descriptions.yugo mirrors them). They carry no
// graphics API structures, so any frontend can describe its objects with them.
namespace tz {

// Filters: 0 nearest, 1 linear. Address modes: 0 repeat, 1 mirrored repeat, 2 clamp
// to edge, 3 clamp to the border color. Level-of-detail limits are in mip levels. The
// border color is numbered as VkBorderColor: transparent black, opaque black and opaque
// white, each as float then integer (0-5). Anisotropic filtering takes up to `anisotropy`
// samples (1 for none, at most 16).
struct SamplerDesc {
    uint32_t min_filter, mag_filter, mip_filter;
    uint32_t address[3];
    float min_lod, max_lod;
    uint32_t border, anisotropy;
    // Depth comparison: 0 off, else a VkCompareOp plus 1 (MTLCompareFunction's order).
    uint32_t compare;
    // Unnormalized coordinates (1): texel coordinates rather than [0, 1].
    uint32_t unnormalized;
    // Filtering's reduction: 0 the weighted average, 1 the minimum, 2 the maximum of the texels
    // filtered (Direct3D's MINIMUM_ and MAXIMUM_ filters; Metal's on macOS 26).
    uint32_t reduction;
    // The bias added to every level of detail its samples compute ([-16, 16]): host Vulkan's sampler
    // applies it, Metal's stages (a sampler binding's part 0; conversion.neutral.SamplerDesc).
    float lod_bias;
};
static_assert(sizeof(SamplerDesc) == 56, "SamplerDesc must match conversion.neutral.SamplerDesc");

// A vertex buffer binding: bytes between elements, and how they advance (per_instance): its low
// byte 0 per vertex, 1 per instance, 2 constant (stride 0: every vertex and instance reads the
// first element), 3 the draw's first instance's element for every instance (Vulkan's divisor 0);
// for per-instance bindings bits 8-31 the instance divisor (0 and 1 alike: every instance). A
// stride of 0 with another step leaves the binding unused.
struct VertexBinding { uint32_t stride, per_instance; };

// The input at one shader location: the binding and byte offset it reads, the
// shader's scalar kind (Rumi's: 0 float, 1 signed, 2 unsigned) and component count,
// and the VkFormat of the buffer's data. A count of 0 leaves the location unused.
struct VertexInput { uint32_t binding, offset, components, kind, format; };

constexpr uint32_t vertex_bindings = 16;

// One color attachment of a pipeline: its VkFormat (0 for a slot the pass leaves unused),
// write mask (red in bit 0), and blending: enable; VkBlendFactor source, destination and
// VkBlendOp for color and alpha.
struct ColorTarget { uint32_t format, mask, blend, blend_color[3], blend_alpha[3]; };
constexpr uint32_t color_targets = 8;
// The push-constant block a stage may read: D3D12's root block, 64 words (neutral.push_block_bytes);
// the Vulkan frontend's stages read at most 128 bytes of it.
constexpr uint32_t push_block_bytes = 256;

// A graphics pipeline. Cull: 0 none, 1 front, 2 back. Viewport and scissor are always
// dynamic; a frontend lowers static state to state packets when it binds the pipeline.
// Each stage reads `*_push` bytes of push constants. On Metal they sit at buffer 0, so
// vertex binding b reads buffer 1 + b. Fragment output n writes color attachment n.
struct PipelineDesc {
    VertexBinding bindings[vertex_bindings];
    VertexInput inputs[vertex_bindings];
    uint32_t cull, counter_clockwise;
    uint32_t vertex_push, fragment_push;
    // The color attachments: `color_count` of them (0 for a depth-only pipeline).
    uint32_t color_count;
    ColorTarget colors[color_targets];
    // The depth attachment's format (D16 124, D32 126, D32 S8 130) or 0; depth test, write
    // and VkCompareOp; stencil test and each face (front, back), as Vulkan numbers them.
    uint32_t depth_format, depth_test, depth_write, depth_compare;
    uint32_t stencil_test;
    struct StencilFace { uint32_t fail, pass, depth_fail, compare, compare_mask, write_mask, reference; } stencil[2];
    // The constant color blending reads.
    float blend_constants[4];
    // VkPrimitiveTopology (point list 0 to triangle strip 4) and primitive restart.
    uint32_t topology, primitive_restart;
    // Polygons filled (0) or as edges (1); depth clamped instead of clipped; depth bias
    // and its constant factor, clamp and slope factor.
    uint32_t polygon_mode, depth_clamp, depth_bias;
    float depth_bias_factors[3];
    // State packets set instead of the pipeline: 1 depth bias, 2 blend constants, 4 stencil
    // reference, 8 stencil compare masks, 16 stencil write masks.
    uint32_t dynamic_states;
    // The pipeline layout's dynamic uniform and storage buffers outside directly bound sets,
    // bit 16n + b for binding b of set n, as low and high words: the order Metal stages read
    // their offsets in, as sixteen words at buffer 17.
    uint32_t dynamic_bindings[2];
    // Rasterization samples, alpha to coverage and alpha to one.
    uint32_t samples, alpha_to_coverage, alpha_to_one;
    // Sample shading's minimum fraction of samples shaded, as float bits; 0 for none.
    uint32_t min_sample_shading;
    // The multiview subpass's view mask, 0 for none.
    uint32_t views;
    // Where each dynamic binding's offsets start among them, when one is an array (bit k for
    // offset k, and one after the last), else 0.
    uint32_t dynamic_starts;
    // The static sample mask, all ones for none (applied in the fragment stage on Metal).
    uint32_t sample_mask;
    // A geometry stage (Metal: run with the vertex stage as one mesh function): the invocations
    // a mesh threadgroup runs (0 without a geometry stage), the stage's invocations a primitive,
    // and its input primitive's vertices.
    uint32_t geometry[3];
    // Tessellation stages (Metal: a kernel before the pass and a post-tessellation vertex function,
    // rumi.spirv_tess_stage's local_size): the output control points (0 without tessellation),
    // the words of a control point's and a patch's records, and the input control points with the
    // domain, spacing and winding.
    uint32_t tessellation[3];
    // Viewports and scissors (1 to 16), 0 when commands set the count (host Vulkan's pipelines).
    uint32_t viewports;
    uint32_t clip_half;
    // Mesh shading (Metal's mesh and object functions): the mesh stage's workgroup size (x, y, z in
    // bits 0-7, 8-15, 16-23; 0 without a mesh stage), the task stage's (0 without one), and the
    // mesh's primitives (0 points, 1 lines, 2 triangles) with the task payload's bytes in bits 8-31.
    uint32_t mesh[3];
    // 1 when its primitives' last vertex provokes their flat inputs (VK_EXT_provoking_vertex's last, GL's convention), set
    // where the fragment stage reads one flat: Metal rotates its draws (tezhip_mtl_rotate); host Vulkan's pipeline takes
    // the host's provoking vertex state.
    uint32_t provoking;
    // Host Vulkan's forced sample count, logic operation and conservative rasterization; Metal's stages do that work.
    uint32_t raster_samples, logic, conservative;
    // Host Vulkan's viewport made part of the pipeline; Metal takes it from packets.
    uint32_t fixed_viewport;
    float viewport[6];
};
// neutral.pipeline_desc_bytes, which described pipelines also check at run time.
static_assert(sizeof(PipelineDesc) == 1008, "PipelineDesc must match src/conversion/neutral/descriptions.yugo");

// A framebuffer's attachments as backend images (null for an unused color slot), each at
// a level and layer: `count` color slots, then the depth image, whose level and layer are
// the arrays' last entries. Every attachment is `width` by `height` at its level.
struct Attachments {
    void *colors[color_targets];
    uint32_t levels[9], layers[9];
    uint32_t count;
    void *depth;
    uint32_t width, height;
    // Each color slot's single-sampled resolve image (null for none), at a level and layer.
    void *resolves[color_targets];
    uint32_t resolve_levels[color_targets], resolve_layers[color_targets];
    // The multiview subpass's view mask, 0 for none.
    uint32_t views;
    // The framebuffer's layers (1 for one): a layered pass renders into each attachment's
    // that many layers from its own.
    uint32_t framebuffer_layers;
    // The format (VkFormat) each color slot and each resolve renders in, 0 for its image's.
    uint32_t formats[color_targets];
    uint32_t resolve_formats[color_targets];
    // The depth attachment's single-sampled resolve image (null for none) at a level and
    // layer, and its depth (bits 0-7) and stencil (8-15) resolve modes, as
    // VkResolveModeFlagBits values (0 none, 1 sample zero, 4 min, 8 max).
    void *depth_resolve;
    uint32_t depth_resolve_level, depth_resolve_layer;
    uint32_t depth_resolve_modes;
    // The samples a framebuffer without attachments rasterizes at (GL's default samples); 1 otherwise.
    uint32_t raster_samples;
    uint32_t read_only; /* the depth attachment's aspects passes only read: host Vulkan's */
};
static_assert(sizeof(Attachments) == 392, "Attachments must match src/conversion/neutral/descriptions.yugo");

// An acceleration structure's build or update (VK_KHR_acceleration_structure; Metal's build or
// refit), as a frontend records it: a BuildHeader, then its `count` BuildGeometry records. Size
// queries take the same with no addresses.
struct BuildGeometry {
    // 0 triangles, 1 axis-aligned boxes, 2 instances.
    uint32_t kind;
    // VkGeometryFlagsKHR: bit 0 opaque, bit 1 one any-hit invocation a primitive.
    uint32_t flags;
    // Its triangles, boxes or instances.
    uint32_t count;
    // Triangles: the vertices' VkFormat; instances: 1 when `data` holds instances' addresses.
    uint32_t format;
    // The device addresses of its first vertex, box or instance (each range's offsets applied),
    // of the first index (0 without indices), and of its 3x4 row-major transform (0 without).
    uint64_t data, index, transform;
    // Bytes between vertices or boxes.
    uint64_t stride;
    // 0 two-byte indices, 1 four-byte, 2 none; the highest vertex index.
    uint32_t index_type, max_vertex;
};
static_assert(sizeof(BuildGeometry) == 56, "BuildGeometry must match src/conversion/neutral/descriptions.yugo");
struct BuildHeader {
    // The structures (the target's TzAcceleration): built, and for an update its source.
    void *destination, *source;
    // The scratch's device address.
    uint64_t scratch;
    // 0 top level (instances), 1 bottom level; VkBuildAccelerationStructureFlagsKHR; 1 to update
    // `source` into `destination`; the geometries after the header.
    uint32_t type, flags, update, count;
};
static_assert(sizeof(BuildHeader) == 40, "BuildHeader must match src/conversion/neutral/descriptions.yugo");

// Tiled resources (D3D12's reserved resources), in 64 KiB tiles. One mapping
// update of a reserved image's region at `level` and `slice`: its first tile (x, y, z) and its
// width by height by depth tiles (a level of the mip tail: x its first tile of the slice's tail,
// y 0 and height 1); or of a reserved buffer's tiles x to x + width (level, slice, y and z 0,
// height and depth 1). Its tiles, in X, Y, then Z order, take the memory's tiles from
// `memory_tile` on, or none (no_tile: unmapped).
struct TileOperation { uint32_t level, slice, x, y, z, width, height, depth; uint64_t memory_tile; };
static_assert(sizeof(TileOperation) == 40, "TileOperation must match src/conversion/neutral/descriptions.yugo");
constexpr uint64_t no_tile = UINT64_MAX;
// One copy of a region's mappings to another reserved resource of the same kind and tile shape:
// the source region (as TileOperation's), and the destination's level, slice and first tile.
struct TileCopy { uint32_t level, slice, x, y, z, width, height, depth, to_level, to_slice, to_x, to_y, to_z, reserved; };
static_assert(sizeof(TileCopy) == 56, "TileCopy must match src/conversion/neutral/descriptions.yugo");

} // namespace tz
