#pragma once
// Tezhip's tessellator in MSL: a patch's domain points and the points, lines or triangles over them,
// as D3D11's fixed-function tessellator makes them, exactly as Microsoft's D3D11 tessellator
// reference computes them (its algorithm, ported step for step from Kente v1's Yugo tessellator,
// src/tessellator.yugo there; no reference text copied). Vulkan's tessellation is the same with
// the domain's origin at the upper left (its default): equal spacing is integer partitioning,
// the outer levels are the edges' factors in D3D's order (a triangle's u = 0, v = 0, w = 0; a
// quad's u = 0, v = 0, u = 1, v = 1), the inner levels the inside factors, an isoline's first two
// outer levels its density and detail; the clamps and culling agree. tests/tessellator compares it
// with the reference over a deterministic sweep, point for point and index for index.
//
// The algorithm, as D3D11's functional specification (11.7) outlines it and the reference fixes:
// - Factors are clamped (the patch culled when an edge's is not above 0 or is NaN), rounded up
//   for integer partitioning, and converted to 16.16 fixed point, in which all placement is
//   computed. Each factor's parity says whether its edge has an odd or even number of segments.
// - Points lie in rings: the outside ring along the patch's edges, then inside rings spiralling
//   in to the centre, each side's points placed in one dimension. A side's points are symmetric
//   about its middle; a fractional factor between two whole ones moves its newest points from
//   their neighbours, split in "ruler function" order (the largest gaps first).
// - The outside ring is stitched to the first inside ring by a transition that follows the split
//   order on both rows; inside rings by regular rows of quads with mirrored diagonals; the centre
//   by a row of quads (a quad patch) or a triangle (a triangle patch).
// - Triangles are given clockwise and, for counter-clockwise output, with their last two
//   vertices swapped; point output lists every point, an isoline's line output each segment.
//
// Kernels (one thread a patch of all instances'), each taking TessParams (buffer 0), the draw
// (RumiTessDraw, buffer 1: its patches, instances and where its records and the tessellator's
// output lie) and its records buffer (buffer 2):
// - tezhip_tess_count: each patch's points and primitives (the places array, a uint2 a patch).
// - tezhip_tess_scan: one threadgroup (tezhip_tess_scan_threads threads at most, each a run of
//   consecutive patches): each patch's first point and primitive in patch order (in place of its
//   counts), and the totals, at most the capacities: the first patch past either and every patch
//   after it are dropped (0xffffffff), so a prefix of the draw is drawn. Totals: [0] points, [1]
//   primitives, then the geometry stage's mesh threadgroups ([2..4]) for `group` invocations a
//   threadgroup and `invocations` a primitive.
// - tezhip_tess_emit: each kept patch's points (float2 u, v: exact, at most 17 significant bits)
//   and primitives (8 bytes, tezhip_tess_primitive: its patch and its points' indices in the patch,
//   unused ones 0; a patch's first point is its place's x).
// A patch's factors are its patch record's first two words (kir_msl_tess: the outer levels' four
// floats, then the inner levels' two), `stride` floats a patch.
// The scan's threads at most (its threadgroup's prefix array).
static const unsigned tezhip_tess_scan_threads = 1024;
// The patches a draw's tessellation takes at most: a primitive holds its patch in 25 bits.
static const unsigned tezhip_tess_max_patches = 1u << 25;
static const char tezhip_tessellator_msl[] = R"(
#include <metal_stdlib>
using namespace metal;

struct TessParams {
    uint domain, spacing, output, stride, patch_cap, capacity_points, capacity_primitives, group, invocations, reserved;
};
struct TessDraw {
    uint first, count; int base_vertex; uint first_instance, instances, patches, index_width, index_bytes;
    uint points_offset, patches_offset, factors_offset, totals_offset, places_offset, coords_offset, primitives_offset, reserved;
};
// domain: 0 triangle, 1 quad, 2 isoline. spacing: 0 integer, 1 pow2, 2 fractional odd, 3 fractional
// even (the reference's order). output: 0 point, 1 line, 2 triangle clockwise, 3 counter-clockwise.

constant long tess_one = 65536;
constant long tess_half = 32768;
constant long tess_one_third = 0x5555;
constant long tess_two_thirds = 0xaaaa;
constant long tess_whole_mask = 0x7fff0000;
constant long tess_fraction_mask = 0xffff;

static bool tess_nan(float x) { uint b = as_type<uint>(x); return (b & 0x7f800000u) == 0x7f800000u && (b & 0x007fffffu) != 0u; }
// A factor clamped to [low, high], NaN taken as low (D3D11's IEEE 754r max and min).
static float tess_clamp(float x, float low, float high) {
    if (tess_nan(x) || x < low) return low;
    return x > high ? high : x;
}
static bool tess_even(float x) { return long(x) % 2 == 0; }
// A clamped factor (1 to 64) in 16.16, rounded to nearest, ties to even (exact: x has at most 24
// significant bits and is below 2^7).
static long tess_fixed(float x) {
    const float scaled = x * 65536.0f;
    const float whole = floor(scaled);
    const float rest = scaled - whole;
    long fixed = long(whole);
    if (rest > 0.5f || (rest == 0.5f && fixed % 2 == 1)) fixed += 1;
    return fixed;
}
static long tess_fixed_floor(long f) { return f & tess_whole_mask; }
static long tess_fixed_ceil(long f) { return (f & tess_fraction_mask) != 0 ? (f & tess_whole_mask) + tess_one : f; }
// 1 / n in 16.16, rounded to nearest (n from 1 to 64).
static long tess_reciprocal(long n) { return n <= 0 ? 0xffffffff : (2 * tess_one + n) / (2 * n); }
static long tess_without_top_bit(long value) {
    if (value <= 0) return 0;
    long bit = 1;
    while (bit * 2 <= value) bit *= 2;
    return value - bit;
}

struct TessContext { long inverse_floor, inverse_ceil, fraction, half_points, split; };
static TessContext tess_context(long factor, bool odd) {
    long middle = (factor + 1) / 2;
    if (odd || middle == tess_half) middle += tess_half;
    const long low = tess_fixed_floor(middle), high = tess_fixed_ceil(middle);
    const long half_points = high >> 16;
    long split = half_points + 1;
    if (high != low) {
        if (odd) split = low == tess_one ? 0 : (tess_without_top_bit((low >> 16) - 1) << 1) + 1;
        else split = (tess_without_top_bit(low >> 16) << 1) + 1;
    }
    long low_segments = (low * 2) >> 16, high_segments = (high * 2) >> 16;
    if (odd) { low_segments -= 1; high_segments -= 1; }
    TessContext c;
    c.inverse_floor = tess_reciprocal(low_segments);
    c.inverse_ceil = tess_reciprocal(high_segments);
    c.fraction = middle - low;
    c.half_points = half_points;
    c.split = split;
    return c;
}
static long tess_point_count(long factor, bool odd) {
    if (odd) return (tess_fixed_ceil(tess_half + (factor + 1) / 2) * 2) >> 16;
    return ((tess_fixed_ceil((factor + 1) / 2) * 2) >> 16) + 1;
}
static long tess_place(TessContext c, long point, bool odd) {
    long p = point;
    bool mirrored = false;
    if (p >= c.half_points) {
        p = (c.half_points << 1) - p;
        if (odd) p -= 1;
        mirrored = true;
    }
    if (p == c.half_points) return tess_half;
    const long on_high = p;
    const long on_low = p > c.split ? p - 1 : p;
    const long at_low = on_low * c.inverse_floor, at_high = on_high * c.inverse_ceil;
    const long location = (at_low * (tess_one - c.fraction) + at_high * c.fraction + tess_half) >> 16;
    return mirrored ? tess_one - location : location;
}

static int tess_split_position(int i) {
    if (i == 0) return 0;
    if (i == 1) return 32;
    if (i % 2 == 0) return 16 + i / 2 - 1;
    int m = (i - 1) / 2;
    int level = 8;
    while (m % 2 == 0) { m /= 2; level /= 2; }
    return level + (m - 1) / 2;
}
// Index maps: 0 direct, 1 wrapped (a ring's last side), 2 reflected (an even partitioning's middle row).
struct TessMap {
    int mapping;
    long inside_offset, inside_last, inside_first, outside_from, outside_offset, outside_last, outside_first;
    long reflect_from, reflect_end, corner, corner_to;
};
static TessMap tess_direct() {
    TessMap m;
    m.mapping = 0;
    m.inside_offset = 0; m.inside_last = -1; m.inside_first = 0;
    m.outside_from = 0; m.outside_offset = 0; m.outside_last = -1; m.outside_first = 0;
    m.reflect_from = 0; m.reflect_end = 0; m.corner = -1; m.corner_to = -1;
    return m;
}
static long tess_map(TessMap m, long index) {
    if (m.mapping == 1) {
        if (index >= m.outside_from) return index == m.outside_last ? m.outside_first : index + m.outside_offset;
        return index == m.inside_last ? m.inside_first : index + m.inside_offset;
    }
    if (m.mapping == 2) {
        if (index >= m.reflect_from) return index == m.corner ? m.corner_to : m.reflect_end - index;
        return index == m.corner ? m.corner_to : index;
    }
    return index;
}
// A patch being built: its point and index counts (and, writing, where they go), the output's
// winding and primitive size, and the index map in use.
struct TessBuild {
    bool write, clockwise;
    uint patch, arity;
    uint point_base, primitive_base;
    uint points, indices;
    device float2 *point_out;
    device uint2 *primitive_out;
    uint3 pending;
    TessMap map;
};
// A primitive in 8 bytes: its patch (25 bits, below 2^25) and its points' indices in the patch (13
// bits each: a patch has at most 4,225 points), the first's low 7 bits beside the patch.
static uint2 tezhip_tess_pack(uint patch, uint3 local) {
    return uint2(patch | (local.x << 25), (local.x >> 7) | (local.y << 6) | (local.z << 19));
}
static void tess_point(thread TessBuild &b, long u, long v) {
    if (b.write) b.point_out[b.point_base + b.points] = float2(float(u) / 65536.0f, float(v) / 65536.0f);
    b.points += 1;
}
// An index of the output (local to the patch), gathered into primitives of `arity`.
static void tess_index(thread TessBuild &b, long index) {
    const uint slot = b.indices % b.arity;
    if (b.write) {
        b.pending[slot] = uint(index);
        if (slot + 1 == b.arity) {
            b.primitive_out[b.primitive_base + b.indices / b.arity] = tezhip_tess_pack(b.patch, b.pending);
            b.pending = uint3(0);
        }
    }
    b.indices += 1;
}
static void tess_triangle(thread TessBuild &b, long a, long c, long d) {
    tess_index(b, tess_map(b.map, a));
    if (b.clockwise) { tess_index(b, tess_map(b.map, c)); tess_index(b, tess_map(b.map, d)); }
    else { tess_index(b, tess_map(b.map, d)); tess_index(b, tess_map(b.map, c)); }
}
// Diagonals: 0 inside to outside, 1 inside to outside but the middle, 2 mirrored.
static void tess_stitch_regular(thread TessBuild &b, bool trapezoid, int diagonals, long inside_count, long inside_from, long outside_from) {
    long inside = inside_from, outside = outside_from;
    if (trapezoid) { tess_triangle(b, outside, outside + 1, inside); outside += 1; }
    if (diagonals == 0) {
        for (long q = 0; q < max(0l, inside_count - 1); ++q) {
            tess_triangle(b, inside, outside, outside + 1);
            tess_triangle(b, inside, outside + 1, inside + 1);
            inside += 1; outside += 1;
        }
    } else if (diagonals == 1) {
        long p = 0;
        while (p < inside_count / 2 - 1) {
            tess_triangle(b, outside, outside + 1, inside);
            tess_triangle(b, inside, outside + 1, inside + 1);
            inside += 1; outside += 1; p += 1;
        }
        tess_triangle(b, outside, inside + 1, inside);
        tess_triangle(b, outside, outside + 1, inside + 1);
        inside += 1; outside += 1; p += 2;
        while (p < inside_count) {
            tess_triangle(b, outside, outside + 1, inside);
            tess_triangle(b, inside, outside + 1, inside + 1);
            inside += 1; outside += 1; p += 1;
        }
    } else {
        long p = 0;
        while (p < inside_count / 2) {
            tess_triangle(b, outside, inside + 1, inside);
            tess_triangle(b, outside, outside + 1, inside + 1);
            inside += 1; outside += 1; p += 1;
        }
        while (p < inside_count - 1) {
            tess_triangle(b, inside, outside, outside + 1);
            tess_triangle(b, inside, outside + 1, inside + 1);
            inside += 1; outside += 1; p += 1;
        }
    }
    if (trapezoid) tess_triangle(b, outside, outside + 1, inside);
}
static void tess_stitch_transition(thread TessBuild &b, long inside_from, long inside_half_points, bool inside_odd, long outside_from,
                                   long outside_half_points, bool outside_odd) {
    const long inside_half = inside_odd ? inside_half_points - 1 : inside_half_points;
    const long outside_half = outside_odd ? outside_half_points - 1 : outside_half_points;
    long inside = inside_from, outside = outside_from;
    if (outside_half > 0) { tess_triangle(b, outside, outside + 1, inside); outside += 1; }
    for (int i = 1; i < 33; ++i) {
        if (tess_split_position(i) < inside_half) { tess_triangle(b, inside, outside, inside + 1); inside += 1; }
        if (tess_split_position(i) < outside_half) { tess_triangle(b, outside, outside + 1, inside); outside += 1; }
    }
    if (inside_odd != outside_odd || inside_odd) {
        if (inside_odd == outside_odd) {
            tess_triangle(b, inside, outside, inside + 1);
            tess_triangle(b, inside + 1, outside, outside + 1);
            inside += 1; outside += 1;
        } else if (!inside_odd) {
            tess_triangle(b, inside, outside, outside + 1);
            outside += 1;
        } else {
            tess_triangle(b, inside, outside, inside + 1);
            inside += 1;
        }
    }
    for (int i = 32; i >= 1; --i) {
        if (tess_split_position(i) < outside_half) { tess_triangle(b, outside, outside + 1, inside); outside += 1; }
        if (tess_split_position(i) < inside_half) { tess_triangle(b, inside, outside, inside + 1); inside += 1; }
    }
    if (outside_half > 0) tess_triangle(b, outside, outside + 1, inside);
}

static float2 tess_bounds(uint p) { return p == 3 ? float2(2.0f, 64.0f) : p == 2 ? float2(1.0f, 63.0f) : float2(1.0f, 64.0f); }
static bool tess_integral(uint p) { return p == 0 || p == 1; }
constant float tess_epsilon = 0.0000152587890625f;
constant float tess_one_and_half_epsilon = 1.00000762939453125f;
// Not above 0, NaN included, by its bits: fast math may fold !(x > 0) into x <= 0 (NaN kept) and
// flush a positive denormal, which the reference keeps (clamped to 1).
static bool tess_culled(float x) { uint b = as_type<uint>(x); return (b & 0x80000000u) != 0u || b == 0u || tess_nan(x); }
static float tess_edge(float x, uint p) {
    const float2 b = tess_bounds(p);
    const float clamped = tess_clamp(x, b.x, b.y);
    return tess_integral(p) ? ceil(clamped) : clamped;
}
static float tess_inside(float x, uint p, bool framed) {
    float2 b = tess_bounds(p);
    if (p == 2 && framed) b.x = 1.0f + tess_epsilon;
    const float clamped = tess_clamp(x, b.x, b.y);
    return tess_integral(p) ? ceil(clamped) : clamped;
}
static bool tess_odd(float x, uint p, bool inside) {
    if (tess_integral(p)) return !(tess_even(x) || (inside && x == 1.0f));
    return p == 2;
}

static void tess_all_points(thread TessBuild &b) { for (uint q = 0; q < b.points; ++q) tess_index(b, long(q)); }

static void tess_isoline_domain(thread TessBuild &b, uint p, uint output, thread const float *f) {
    if (tess_culled(f[0]) || tess_culled(f[1])) return;
    const float2 bounds = tess_bounds(p);
    float density = tess_clamp(f[0], 1.0f, 64.0f);
    float detail = tess_clamp(f[1], bounds.x, bounds.y);
    if (tess_integral(p)) detail = ceil(detail);
    const bool detail_odd = tess_integral(p) ? !tess_even(detail) : p == 2;
    const long detail_fixed = tess_fixed(detail);
    const TessContext detail_context = tess_context(detail_fixed, detail_odd);
    const long per_line = tess_point_count(detail_fixed, detail_odd);
    density = ceil(density);
    const bool density_odd = !tess_even(density);
    const long density_fixed = tess_fixed(density);
    const TessContext density_context = tess_context(density_fixed, density_odd);
    const long count = tess_point_count(density_fixed, density_odd) - 1;
    for (long line = 0; line < count; ++line) {
        const long v = tess_place(density_context, line, density_odd);
        for (long point = 0; point < per_line; ++point) tess_point(b, tess_place(detail_context, point, detail_odd), v);
    }
    if (output == 0) { tess_all_points(b); return; }
    for (long line = 0; line < count; ++line)
        for (long point = 1; point < per_line; ++point) {
            tess_index(b, line * per_line + point - 1);
            tess_index(b, line * per_line + point);
        }
}

struct TessSides {
    long outside[4]; bool outside_odd[4]; TessContext outside_context[4]; long outside_points[4];
    long inside[2]; bool inside_odd[2]; TessContext inside_context[2]; long inside_points[2];
    long inside_from;
};

static void tess_triangle_points(thread TessBuild &b, thread const TessSides &s) {
    for (int e = 0; e < 3; ++e) {
        const long last = s.outside_points[e] - 1;
        for (long q0 = 0; q0 < last; ++q0) {
            const long q = e % 2 == 1 ? q0 : last - q0;
            const long t = tess_place(s.outside_context[e], q, s.outside_odd[e]);
            if (e == 0) tess_point(b, 0, t);
            else tess_point(b, t, e == 2 ? tess_one - t : 0);
        }
    }
    const bool odd = s.inside_odd[0];
    const long rings = s.inside_points[0] >> 1;
    for (long ring = 1; ring < max(1l, rings); ++ring) {
        const long start = ring;
        const long end = s.inside_points[0] - 1 - start;
        for (int e = 0; e < 3; ++e) {
            const long perpendicular = (tess_place(s.inside_context[0], start, odd) * tess_two_thirds + tess_half) >> 16;
            for (long q0 = start; q0 < end; ++q0) {
                const long q = e % 2 == 1 ? q0 : end - (q0 - start);
                const long t = tess_place(s.inside_context[0], q, odd);
                const long along = t - (perpendicular + 1) / 2;
                if (e == 0) tess_point(b, perpendicular, along);
                else if (e == 1) tess_point(b, along, perpendicular);
                else tess_point(b, along, tess_one - along - perpendicular);
            }
        }
    }
    if (!odd) tess_point(b, tess_one_third, tess_one_third);
}
static void tess_triangle_connect(thread TessBuild &b, thread const TessSides &s) {
    const long rings = (s.inside_points[0] + 1) >> 1;
    TessContext outside_context[3] = {s.outside_context[0], s.outside_context[1], s.outside_context[2]};
    bool outside_odd[3] = {s.outside_odd[0], s.outside_odd[1], s.outside_odd[2]};
    long outside_points[3] = {s.outside_points[0], s.outside_points[1], s.outside_points[2]};
    long inside_at = s.inside_from;
    long outside_at = 0;
    for (long ring = 1; ring < max(1l, rings); ++ring) {
        const long inside_count = s.inside_points[0] - 2 * ring;
        const long ring_inside = inside_at, ring_outside = outside_at;
        for (int e = 0; e < 3; ++e) {
            long inside_from = inside_at, outside_from = outside_at;
            if (e == 2) {
                b.map = tess_direct();
                b.map.mapping = 1;
                b.map.inside_offset = inside_at; b.map.inside_last = inside_count - 1; b.map.inside_first = ring_inside;
                b.map.outside_from = inside_count; b.map.outside_offset = outside_at - inside_count;
                b.map.outside_last = inside_count + outside_points[e] - 1; b.map.outside_first = ring_outside;
                inside_from = 0; outside_from = inside_count;
            }
            if (ring == 1)
                tess_stitch_transition(b, inside_from, s.inside_context[0].half_points, s.inside_odd[0], outside_from,
                                       outside_context[e].half_points, outside_odd[e]);
            else
                tess_stitch_regular(b, true, 2, inside_count, inside_from, outside_from);
            b.map = tess_direct();
            outside_at += outside_points[e] - 1;
            inside_at += inside_count - 1;
            outside_points[e] = inside_count;
        }
        if (ring == 1)
            for (int e = 0; e < 3; ++e) { outside_context[e] = s.inside_context[0]; outside_odd[e] = s.inside_odd[0]; }
    }
    if (s.inside_odd[0]) tess_triangle(b, outside_at, outside_at + 1, outside_at + 2);
}
static void tess_triangle_domain(thread TessBuild &b, uint p, uint output, thread const float *f) {
    if (tess_culled(f[0]) || tess_culled(f[1]) || tess_culled(f[2])) return;
    const float edges[3] = {tess_edge(f[0], p), tess_edge(f[1], p), tess_edge(f[2], p)};
    bool framed = false;
    for (int e = 0; e < 3; ++e) if (edges[e] > tess_one_and_half_epsilon) framed = true;
    const float inside_factor = tess_inside(f[3], p, framed);
    TessSides s;
    for (int e = 0; e < 3; ++e) { s.outside[e] = tess_fixed(edges[e]); s.outside_odd[e] = tess_odd(edges[e], p, false); }
    s.inside[0] = tess_fixed(inside_factor);
    s.inside_odd[0] = tess_odd(inside_factor, p, true);
    if ((tess_integral(p) || p == 2) && s.inside[0] == tess_one && s.outside[0] == tess_one && s.outside[1] == tess_one &&
        s.outside[2] == tess_one) {
        tess_point(b, 0, tess_one); tess_point(b, 0, 0); tess_point(b, tess_one, 0);
        if (output == 0) tess_all_points(b);
        else tess_triangle(b, 0, 1, 2);
        return;
    }
    long total = 0;
    for (int e = 0; e < 3; ++e) {
        s.outside_context[e] = tess_context(s.outside[e], s.outside_odd[e]);
        s.outside_points[e] = tess_point_count(s.outside[e], s.outside_odd[e]);
        total += s.outside_points[e];
    }
    s.inside_context[0] = tess_context(s.inside[0], s.inside_odd[0]);
    s.inside_points[0] = max(s.inside_odd[0] ? 4l : 3l, tess_point_count(s.inside[0], s.inside_odd[0]));
    s.inside_from = total - 3;
    tess_triangle_points(b, s);
    if (output == 0) { tess_all_points(b); return; }
    tess_triangle_connect(b, s);
}

static void tess_quad_points(thread TessBuild &b, thread const TessSides &s) {
    for (int e = 0; e < 4; ++e) {
        const long last = s.outside_points[e] - 1;
        for (long q0 = 0; q0 < last; ++q0) {
            const long q = (e == 1 || e == 2) ? q0 : last - q0;
            const long t = tess_place(s.outside_context[e], q, s.outside_odd[e]);
            if (e % 2 == 1) tess_point(b, t, e == 3 ? tess_one : 0);
            else tess_point(b, e == 2 ? tess_one : 0, t);
        }
    }
    const long rings = min(s.inside_points[0], s.inside_points[1]) >> 1;
    for (long ring = 1; ring < max(1l, rings); ++ring) {
        const long start = ring;
        const long end[2] = {s.inside_points[0] - 1 - start, s.inside_points[1] - 1 - start};
        for (int e = 0; e < 4; ++e) {
            const int across = e % 2, along = (e + 1) % 2;
            const long perpendicular_point = e < 2 ? start : end[across];
            const long perpendicular = tess_place(s.inside_context[across], perpendicular_point, s.inside_odd[across]);
            for (long q0 = start; q0 < end[along]; ++q0) {
                const long q = (e == 1 || e == 2) ? q0 : end[along] - (q0 - start);
                const long t = tess_place(s.inside_context[along], q, s.inside_odd[along]);
                if (along == 1) tess_point(b, perpendicular, t);
                else tess_point(b, t, perpendicular);
            }
        }
    }
    if (s.inside_points[0] > s.inside_points[1] && !s.inside_odd[1]) {
        const long start = rings;
        const long end = s.inside_points[0] - 1 - start;
        for (long q = start; q < end + 1; ++q) tess_point(b, tess_place(s.inside_context[0], q, s.inside_odd[0]), tess_half);
    } else if (s.inside_points[1] >= s.inside_points[0] && !s.inside_odd[0]) {
        const long start = rings;
        const long end = s.inside_points[1] - 1 - start;
        for (long q = end; q >= start; --q) tess_point(b, tess_half, tess_place(s.inside_context[1], q, s.inside_odd[1]));
    }
}
static void tess_quad_connect(thread TessBuild &b, thread const TessSides &s) {
    const long rows[2] = {(s.inside_points[0] + 1) >> 1, (s.inside_points[1] + 1) >> 1};
    const long rings = min(rows[0], rows[1]);
    const long degenerate[2] = {!s.inside_odd[1] ? rows[1] - 1 : -1, !s.inside_odd[0] ? rows[0] - 1 : -1};
    TessContext outside_context[4] = {s.outside_context[0], s.outside_context[1], s.outside_context[2], s.outside_context[3]};
    bool outside_odd[4] = {s.outside_odd[0], s.outside_odd[1], s.outside_odd[2], s.outside_odd[3]};
    long outside_points[4] = {s.outside_points[0], s.outside_points[1], s.outside_points[2], s.outside_points[3]};
    long inside_at = s.inside_from;
    long outside_at = 0;
    for (long ring = 1; ring < max(1l, rings); ++ring) {
        const long inside_count[2] = {s.inside_points[0] - 2 * ring, s.inside_points[1] - 2 * ring};
        const long ring_inside = inside_at, ring_outside = outside_at;
        for (int e = 0; e < 4; ++e) {
            const int axis = (e + 1) % 2;
            long inside_from = inside_at, outside_from = outside_at;
            b.map = tess_direct();
            if (e == 3) {
                if (ring == degenerate[axis]) {
                    b.map.mapping = 2;
                    b.map.reflect_from = inside_at + 1;
                    b.map.corner = outside_at + outside_points[e] - 1; b.map.corner_to = ring_outside;
                    b.map.reflect_end = (b.map.reflect_from << 1) - 1;
                    inside_from = b.map.reflect_from;
                } else {
                    b.map.mapping = 1;
                    b.map.inside_offset = inside_at; b.map.inside_last = inside_count[axis] - 1; b.map.inside_first = ring_inside;
                    b.map.outside_from = inside_count[axis]; b.map.outside_offset = outside_at - inside_count[axis];
                    b.map.outside_last = inside_count[axis] + outside_points[e] - 1; b.map.outside_first = ring_outside;
                    inside_from = 0; outside_from = inside_count[axis];
                }
            } else if (e == 2 && ring == degenerate[axis]) {
                b.map.mapping = 2;
                b.map.reflect_from = inside_at;
                b.map.reflect_end = inside_at << 1;
                inside_from = inside_at;
            }
            if (ring == 1)
                tess_stitch_transition(b, inside_from, s.inside_context[axis].half_points, s.inside_odd[axis], outside_from,
                                       outside_context[e].half_points, outside_odd[e]);
            else
                tess_stitch_regular(b, true, 2, inside_count[axis], inside_from, outside_from);
            b.map = tess_direct();
            outside_at += outside_points[e] - 1;
            if (e == 2 && ring == degenerate[axis]) inside_at -= inside_count[axis] - 1;
            else inside_at += inside_count[axis] - 1;
            outside_points[e] = inside_count[axis];
        }
        if (ring == 1)
            for (int e = 0; e < 4; ++e) { outside_context[e] = s.inside_context[e % 2]; outside_odd[e] = s.inside_odd[e % 2]; }
    }
    if (s.inside_points[0] > s.inside_points[1] && s.inside_odd[1]) {
        const long quads = (((s.inside_points[0] >> 1) - (s.inside_points[1] >> 1)) << 1) + (!s.inside_odd[0] ? 2 : 1);
        b.map = tess_direct();
        b.map.mapping = 2;
        b.map.reflect_from = outside_at + quads + 2;
        b.map.corner = b.map.reflect_from; b.map.corner_to = outside_at;
        b.map.reflect_end = b.map.reflect_from + b.map.reflect_from + quads;
        tess_stitch_regular(b, false, 0, quads + 1, b.map.reflect_from, outside_at + 1);
        b.map = tess_direct();
    } else if (s.inside_points[1] >= s.inside_points[0] && s.inside_odd[0]) {
        const long quads = (((s.inside_points[1] >> 1) - (s.inside_points[0] >> 1)) << 1) + (!s.inside_odd[1] ? 2 : 1);
        b.map = tess_direct();
        b.map.mapping = 2;
        b.map.reflect_from = outside_at + quads + 1;
        b.map.reflect_end = b.map.reflect_from + b.map.reflect_from + quads;
        tess_stitch_regular(b, false, !s.inside_odd[1] ? 0 : 1, quads + 1, b.map.reflect_from, outside_at);
        b.map = tess_direct();
    }
}
static void tess_quad_domain(thread TessBuild &b, uint p, uint output, thread const float *f) {
    if (tess_culled(f[0]) || tess_culled(f[1]) || tess_culled(f[2]) || tess_culled(f[3])) return;
    float edges[4];
    for (int e = 0; e < 4; ++e) edges[e] = tess_edge(f[e], p);
    bool framed = false;
    for (int e = 0; e < 4; ++e) if (edges[e] > tess_one_and_half_epsilon) framed = true;
    if (f[4] > tess_one_and_half_epsilon || f[5] > tess_one_and_half_epsilon) framed = true;
    const float inside[2] = {tess_inside(f[4], p, framed), tess_inside(f[5], p, framed)};
    TessSides s;
    for (int e = 0; e < 4; ++e) { s.outside[e] = tess_fixed(edges[e]); s.outside_odd[e] = tess_odd(edges[e], p, false); }
    for (int a = 0; a < 2; ++a) { s.inside[a] = tess_fixed(inside[a]); s.inside_odd[a] = tess_odd(inside[a], p, true); }
    if (tess_integral(p) || p == 2) {
        bool ones = s.inside[0] == tess_one && s.inside[1] == tess_one;
        for (int e = 0; e < 4; ++e) if (s.outside[e] != tess_one) ones = false;
        if (ones) {
            tess_point(b, 0, 0); tess_point(b, tess_one, 0); tess_point(b, tess_one, tess_one); tess_point(b, 0, tess_one);
            if (output == 0) tess_all_points(b);
            else { tess_triangle(b, 0, 1, 3); tess_triangle(b, 1, 2, 3); }
            return;
        }
    }
    long total = 0;
    for (int e = 0; e < 4; ++e) {
        s.outside_context[e] = tess_context(s.outside[e], s.outside_odd[e]);
        s.outside_points[e] = tess_point_count(s.outside[e], s.outside_odd[e]);
        total += s.outside_points[e];
    }
    for (int a = 0; a < 2; ++a) {
        s.inside_context[a] = tess_context(s.inside[a], s.inside_odd[a]);
        s.inside_points[a] = max(s.inside_odd[a] ? 4l : 3l, tess_point_count(s.inside[a], s.inside_odd[a]));
    }
    s.inside_from = total - 4;
    tess_quad_points(b, s);
    if (output == 0) { tess_all_points(b); return; }
    tess_quad_connect(b, s);
}

// A patch's factors in the reference's order: a triangle's Ueq0, Veq0, Weq0 and inside; a quad's
// Ueq0, Veq0, Ueq1, Veq1, inside U, inside V; an isoline's density and detail.
static void tess_factors(constant TessParams &p, constant TessDraw &d, device const uchar *out, uint patch, thread float *f) {
    device const float *w = (device const float *)(out + d.patches_offset) + ulong(patch) * p.stride;
    if (p.domain == 0) { f[0] = w[0]; f[1] = w[1]; f[2] = w[2]; f[3] = w[4]; f[4] = 1.0f; f[5] = 1.0f; }
    else if (p.domain == 1) { for (int k = 0; k < 4; ++k) f[k] = w[k]; f[4] = w[4]; f[5] = w[5]; }
    else { f[0] = w[0]; f[1] = w[1]; f[2] = 1.0f; f[3] = 1.0f; f[4] = 1.0f; f[5] = 1.0f; }
}
static void tess_run(thread TessBuild &b, constant TessParams &p, thread const float *f) {
    b.arity = p.output == 0 ? 1u : p.output == 1 ? 2u : 3u;
    b.clockwise = p.output != 3;
    b.map = tess_direct();
    b.points = 0;
    b.indices = 0;
    b.pending = uint3(0);
    // Lines are an isoline's alone, triangles a triangle's or a quad's.
    if ((p.domain == 2) != (p.output == 1) && p.output != 0) return;
    if (p.domain == 0) tess_triangle_domain(b, p.spacing, p.output, f);
    else if (p.domain == 1) tess_quad_domain(b, p.spacing, p.output, f);
    else tess_isoline_domain(b, p.spacing, p.output, f);
}
// The draw's patches over its instances, at most its capacity.
static uint tess_total(constant TessParams &p, constant TessDraw &d) { return uint(min(ulong(d.patches) * ulong(d.instances), ulong(p.patch_cap))); }

kernel void tezhip_tess_count(constant TessParams &p [[buffer(0)]], constant TessDraw &d [[buffer(1)]], device uchar *out [[buffer(2)]],
                             uint patch [[thread_position_in_grid]]) {
    if (patch >= tess_total(p, d)) return;
    float f[6];
    tess_factors(p, d, out, patch, f);
    TessBuild b;
    b.write = false;
    b.patch = patch;
    b.point_base = 0;
    b.primitive_base = 0;
    tess_run(b, p, f);
    ((device uint2 *)(out + d.places_offset))[patch] = uint2(b.points, b.indices / b.arity);
}
// Sums saturate at 2^30, past any capacity (2^21 at most), so no sum of two wraps.
constant uint tess_saturated = 0x40000000u;
kernel void tezhip_tess_scan(constant TessParams &p [[buffer(0)]], constant TessDraw &d [[buffer(1)]], device uchar *out [[buffer(2)]],
                            uint lane [[thread_index_in_threadgroup]], uint lanes [[threads_per_threadgroup]]) {
    threadgroup uint2 prefix[1024];
    threadgroup atomic_uint kept[2];
    device uint2 *places = (device uint2 *)(out + d.places_offset);
    const uint total = tess_total(p, d);
    // This thread's run of patches and their counts' sum.
    const uint run = (total + lanes - 1) / lanes;
    const uint first = min(lane * run, total), last = min(first + run, total);
    uint2 own = uint2(0);
    for (uint patch = first; patch < last; ++patch) own = min(own + places[patch], uint2(tess_saturated));
    prefix[lane] = own;
    if (lane < 2) atomic_store_explicit(&kept[lane], 0u, memory_order_relaxed);
    threadgroup_barrier(mem_flags::mem_threadgroup);
    // The runs' inclusive sums (Hillis and Steele).
    for (uint step = 1; step < lanes; step <<= 1) {
        const uint2 add = lane >= step ? prefix[lane - step] : uint2(0);
        threadgroup_barrier(mem_flags::mem_threadgroup);
        prefix[lane] = min(prefix[lane] + add, uint2(tess_saturated));
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    // Each patch's first point and primitive while the sums so far fit; a kept patch's end is the
    // totals' candidate (the sums only grow, so the kept patches are a prefix and the largest ends
    // are the last kept patch's).
    uint2 at = lane > 0 ? prefix[lane - 1] : uint2(0);
    for (uint patch = first; patch < last; ++patch) {
        const uint2 end = min(at + places[patch], uint2(tess_saturated));
        const bool fits = end.x <= p.capacity_points && end.y <= p.capacity_primitives;
        places[patch] = fits ? at : uint2(0xffffffffu);
        if (fits) {
            atomic_fetch_max_explicit(&kept[0], end.x, memory_order_relaxed);
            atomic_fetch_max_explicit(&kept[1], end.y, memory_order_relaxed);
        }
        at = end;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if (lane != 0) return;
    const uint points = atomic_load_explicit(&kept[0], memory_order_relaxed), primitives = atomic_load_explicit(&kept[1], memory_order_relaxed);
    device uint *totals = (device uint *)(out + d.totals_offset);
    totals[0] = points;
    totals[1] = primitives;
    const ulong items = ulong(primitives) * max(p.invocations, 1u);
    totals[2] = uint((items + max(p.group, 1u) - 1) / max(p.group, 1u));
    totals[3] = 1;
    totals[4] = 1;
}
kernel void tezhip_tess_emit(constant TessParams &p [[buffer(0)]], constant TessDraw &d [[buffer(1)]], device uchar *out [[buffer(2)]],
                            uint patch [[thread_position_in_grid]]) {
    if (patch >= tess_total(p, d)) return;
    const uint2 at = ((device const uint2 *)(out + d.places_offset))[patch];
    if (at.x == 0xffffffffu) return;
    float f[6];
    tess_factors(p, d, out, patch, f);
    TessBuild b;
    b.write = true;
    b.patch = patch;
    b.point_base = at.x;
    b.primitive_base = at.y;
    b.point_out = (device float2 *)(out + d.coords_offset);
    b.primitive_out = (device uint2 *)(out + d.primitives_offset);
    tess_run(b, p, f);
}
)";
