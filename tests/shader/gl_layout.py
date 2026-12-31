#!/usr/bin/env python3
"""rumi.gl_layout_stage through `rumic glsl-link`: GLSL ES 1.00 and 3.00 programs and desktop ones (tests/glsl/programs;
the es3_ ones 3.00, the desktop_ ones desktop GLSL, the compat_ ones GLSL 1.10, 1.20 and the compatibility profile's) linked, lowered and laid out for Tezhip's targets. Every stage's MSL must
compile (when the Metal compiler is present) and its SPIR-V validate; a program drawing points is laid out as a
points variant too. A program with a NAME.geom, or a NAME.tesc and a NAME.tese, links through `rumic glsl-link-geometry`: its vertex and geometry
stages one Metal mesh function (gl_layout_mesh), each its own SPIR-V. Some programs' reflection (stages, resources, inputs, uniforms and their offsets,
attributes, fragment outputs) is checked line by line, and their MSL for the qualifiers their interfaces need."""
import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("compiler", type=Path)
parser.add_argument("--spirv-val", default=shutil.which("spirv-val"))
args = parser.parse_args()
programs = Path(__file__).resolve().parent.parent / "glsl" / "programs"

# Policy variants a program is laid out in beside the default: a points draw, every clip distance enabled, four draw buffers.
VARIANTS = {"points": [["points"]], "desktop_outputs": [["clip"], ["colors"]], "desktop_blocks": [["clip"]], "geometry_lines": [["clip"]]}
EXPECTED = {
    "textured": [
        "stage vertex", "push 0", "direct 1", "resource set=0 binding=0 kind=6", "input location=0 kind=0 components=4",
        "input location=1 kind=0 components=2",
        "stage fragment", "push 0", "direct 1", "resource set=1 binding=0 kind=1", "resource set=0 binding=0 kind=6",
        "uniform transform type=35676 size=1 offset=0 stride=0", "uniform flip type=35670 size=1 offset=64 stride=0",
        "uniform tex type=35678 size=1 sampler=0", "uniform alpha type=5126 size=1 offset=68 stride=0",
        "attribute position type=35666 location=0", "attribute uv type=35664 location=1", "block 80",
    ],
    # Integer inputs keep their kinds (1 signed, 2 unsigned); integer outputs their types at their locations.
    "es3_integers": [
        "stage vertex", "push 16", "direct 0", "input location=0 kind=0 components=4", "input location=1 kind=2 components=2",
        "input location=2 kind=1 components=2", "stage fragment", "push 0", "direct 0",
        "uniform mask type=5125 size=1 offset=0 stride=0", "uniform shift type=5124 size=1 offset=4 stride=0",
        "attribute position type=35666 location=0", "attribute ids type=36294 location=1", "attribute offsets type=35667 location=2",
        "output color type=35666 size=1 location=0", "output bits type=36296 size=1 location=1", "output counts type=35667 size=1 location=2",
        "block 16",
    ],
    # A placed matrix input's columns, unplaced inputs in the first free locations; std140 non-square matrices.
    "es3_interface": [
        "stage vertex", "push 0", "direct 1", "resource set=0 binding=0 kind=6", "input location=3 kind=0 components=2",
        "input location=4 kind=0 components=2", "input location=0 kind=0 components=4", "input location=1 kind=2 components=1",
        "stage fragment", "push 0", "direct 0",
        "uniform frame type=35688 size=1 offset=0 stride=0", "uniform counts type=36295 size=1 offset=48 stride=0",
        "uniform sheet[0] type=35685 size=2 offset=64 stride=32", "attribute turn type=35674 location=3",
        "attribute position type=35666 location=0", "attribute tag type=5125 location=1", "output color type=35666 size=1 location=0",
        "block 128",
    ],
    # The compatibility profile's built-in state: gl_Vertex and gl_Color inputs in the first free locations, the
    # matrix a uniform of the default block.
    "compat_flat": [
        "stage vertex", "push 64", "direct 0", "input location=0 kind=0 components=4", "input location=1 kind=0 components=4",
        "stage fragment", "push 0", "direct 0", "uniform gl_ModelViewProjectionMatrix type=35676 size=1 offset=0 stride=0",
        "attribute gl_Vertex type=35666 location=0", "attribute gl_Color type=35666 location=1", "output o type=35666 size=1 location=0",
        "block 64",
    ],
    "es3_arrays": [
        "stage vertex", "push 0", "direct 0", "input location=0 kind=0 components=4", "stage fragment", "push 16", "direct 0",
        "uniform pick type=5124 size=1 offset=0 stride=0", "attribute position type=35666 location=0",
        "output colors type=35666 size=3 location=1", "block 16",
    ],
    # one mesh function of the vertex and geometry stages, its threadgroup's invocations (64 points: 256 vertices of
    # 4 a quad), one invocation a primitive, a point in and triangles out (2 << 8 | 1); its resources both stages', the
    # uniform block all three stages share (stages=7), the sampler the geometry stage reads, whose LOD bias is the default
    # block's 16 bytes, pushed.
    "geometry_sprites": [
        "stage mesh", "push 16", "direct 4", "local 64 1 513", "resource set=2 binding=0 kind=6", "resource set=1 binding=0 kind=1",
        "input location=0 kind=0 components=4", "input location=1 kind=0 components=1", "input location=2 kind=0 components=4",
        "stage fragment", "push 0", "direct 4", "resource set=2 binding=0 kind=6",
        "uniform ramp type=35678 size=1 sampler=0", "uniform view type=35676 size=1 offset=0 stride=0 block=0 matrix_stride=16",
        "uniform fade type=35666 size=1 offset=64 stride=0 block=0 matrix_stride=0", "uniform_block Shared size=80 binding=0 stages=7 uniforms=1+2",
        "attribute position type=35666 location=0", "attribute size type=5126 location=1", "attribute tint type=35666 location=2",
        "output color type=35666 size=1 location=0", "block 16",
    ],
    # Lines with adjacency (4 vertices) in, points out; a uniform the vertex and geometry stages each read.
    "geometry_lines": [
        "stage mesh", "push 0", "direct 1", "local 64 1 4", "resource set=0 binding=0 kind=6", "input location=0 kind=0 components=3",
        "input location=2 kind=1 components=1", "stage fragment", "push 0", "direct 0",
        "uniform transform type=35676 size=1 offset=0 stride=0", "uniform spread type=5126 size=1 offset=64 stride=0",
        "attribute position type=35665 location=0", "attribute id type=5124 location=2", "output color type=35666 size=1 location=0", "block 80",
    ],
}
# GLSL ES 3.00's sampler types reflect as GL's enums, and its uniform blocks as GL lists them: members by the block's
# name (or their own in a nameless block) with std140 offsets, strides and matrix orders, each element of an array of
# blocks a block (uniform and uniform_block lines alone: `UNIFORMS`).
UNIFORMS = {
    "es3_blocks": [
        "uniform Transform.model type=35676 size=1 offset=0 stride=0 block=0 matrix_stride=16 row_major",
        "uniform Transform.view type=35676 size=1 offset=64 stride=0 block=0 matrix_stride=16",
        "uniform Transform.skew type=35685 size=1 offset=128 stride=0 block=0 matrix_stride=16 row_major",
        "uniform Transform.weights[0] type=5126 size=3 offset=176 stride=16 block=0 matrix_stride=0",
        "uniform lights[0].direction type=35665 size=1 offset=0 stride=0 block=1 matrix_stride=0",
        "uniform lights[0].basis type=35675 size=1 offset=16 stride=0 block=1 matrix_stride=16 row_major",
        "uniform lights[0].enabled type=35670 size=1 offset=64 stride=0 block=1 matrix_stride=0",
        "uniform lights[1].direction type=35665 size=1 offset=80 stride=0 block=1 matrix_stride=0",
        "uniform lights[1].basis type=35675 size=1 offset=96 stride=0 block=1 matrix_stride=16 row_major",
        "uniform lights[1].enabled type=35670 size=1 offset=144 stride=0 block=1 matrix_stride=0",
        "uniform fill.direction type=35665 size=1 offset=160 stride=0 block=1 matrix_stride=0",
        "uniform fill.basis type=35675 size=1 offset=176 stride=0 block=1 matrix_stride=16",
        "uniform fill.enabled type=35670 size=1 offset=224 stride=0 block=1 matrix_stride=0",
        "uniform count type=5125 size=1 offset=240 stride=0 block=1 matrix_stride=0",
        "uniform Material.tint type=35666 size=1 offset=0 stride=0 block=2 matrix_stride=0",
        "uniform Material.uv_matrix type=35687 size=1 offset=16 stride=0 block=2 matrix_stride=16 row_major",
        "uniform fog type=35666 size=1 offset=0 stride=0 block=4 matrix_stride=0",
        "uniform Fragment.scale type=35666 size=1 offset=0 stride=0 block=5 matrix_stride=0",
        "uniform Fragment.flags type=35671 size=1 offset=16 stride=0 block=5 matrix_stride=0",
        "uniform_block Transform size=224 binding=0 stages=1 uniforms=0+4",
        "uniform_block Lights size=256 binding=1 stages=1 uniforms=4+10",
        "uniform_block Material[0] size=48 binding=2 stages=1 uniforms=14+2",
        "uniform_block Material[1] size=48 binding=3 stages=1 uniforms=14+2",
        "uniform_block Shared size=16 binding=4 stages=3 uniforms=16+1",
        "uniform_block Fragment size=32 binding=5 stages=2 uniforms=17+2",
    ],
    "es3_samplers": [
        "uniform vs_volume type=35679 size=1 sampler=0",
        "uniform vs_layers type=36303 size=1 sampler=1",
        "uniform vs_shadow type=35682 size=1 sampler=2",
        "uniform vs_ids type=36308 size=1 sampler=3",
        "uniform plain type=35678 size=1 sampler=4",
        "uniform cube type=35680 size=1 sampler=5",
        "uniform volume type=35679 size=1 sampler=6",
        "uniform cube_shadow type=36293 size=1 sampler=7",
        "uniform shadow type=35682 size=1 sampler=8",
        "uniform layers type=36289 size=1 sampler=9",
        "uniform layer_shadow type=36292 size=1 sampler=10",
        "uniform i2 type=36298 size=1 sampler=11",
        "uniform i3 type=36299 size=1 sampler=12",
        "uniform icube type=36300 size=1 sampler=13",
        "uniform iarray type=36303 size=1 sampler=14",
        "uniform u2 type=36306 size=1 sampler=15",
        "uniform u3 type=36307 size=1 sampler=16",
        "uniform ucube type=36308 size=1 sampler=17",
        "uniform uarray type=36311 size=1 sampler=18",
    ],
}
# Text the MSL must hold: the vertex position output, the block bound directly, the fragment's sample.
MSL_TEXT = {"textured": {"vert": ["[[position]]", "[[buffer(26)]]"], "frag": ["sample(", "[[color(0)]]"]},
            # #pragma STDGL invariant(all): an invariant position, which Metal keeps under preserveInvariance.
            "invariant_all": {"vert": ["[[position, invariant]]"]},
            # GLSL ES 3.00: flat inputs, integer color outputs, an output array's elements, centroid fragment inputs,
            # the vertex and instance indices, and a depth output.
            "es3_integers": {"frag": ["[[user(locn0), flat]]", "uint4 c1 [[color(1)]]", "int4 c2 [[color(2)]]"]},
            "es3_arrays": {"frag": ["[[color(1)]]", "[[color(3)]]"]},
            "es3_interface": {"frag": ["centroid_perspective", "[[user(locn0), flat]]"]},
            "es3_builtins": {"vert": ["[[vertex_id]]", "[[instance_id]]"], "frag": ["[[depth(any)]]"]},
            # Desktop GLSL 1.50's blocks: members at their own locations (a struct's members and an array's elements one each),
            # flat and no-perspective as declared.
            "desktop_blocks": {"frag": ["float3 i4 [[user(locn4)]]", "float i5 [[user(locn5)]]", "float4 i8 [[user(locn8)]]",
                                        "int i1 [[user(locn1), flat]]", "float i2 [[user(locn2), center_no_perspective]]"]},
            # Desktop GLSL 1.30: varyings (deprecated) and in/out paired, noperspective.
            "desktop_conversions": {"frag": ["float2 i0 [[user(locn0)]]", "float i1 [[user(locn1), center_no_perspective]]"]},
            # Depth textures compared, integer textures of their kinds, 3D and array textures.
            "es3_samplers": {"frag": ["depth2d_array<float>", "depthcube<float>", "depth2d<float>", "texture3d<int>", "texture2d_array<uint>",
                                      "sample_compare("]},
            # a mesh of triangles from points, its emits and the strip's cut; points out with their size, the
            # primitive's layer and id; a fragment input the geometry stage writes flat.
            "geometry_sprites": {"mesh": ["[[mesh]]", "topology::triangle", "rumi_emit(", "rumi_strip.run = 0u;"]},
            # a control kernel for patches of the draw's size and a post-tessellation vertex function; with a geometry stage,
            # a mesh function after Tezhip's tessellator.
            "tess_patch": {"mesh": ["namespace tezhip_tcs", "namespace tezhip_tes", "[[patch(triangle", "threadgroup_barrier(mem_flags::mem_threadgroup);"]},
            "tess_lines": {"mesh": ["namespace tezhip_tcs", "[[mesh]]", "topology::point"]},
            "geometry_lines": {"mesh": ["topology::point", "out.gl_PointSize = clamp(", "rumi_p.gl_Layer", "rumi_p.gl_PrimitiveID"],
                               "frag": ["[[user(locn0), flat]]", "center_no_perspective", "[[primitive_id]]"]}}

metal = shutil.which("xcrun") and subprocess.run(["xcrun", "-sdk", "macosx", "-f", "metal"], capture_output=True).returncode == 0
failures = []
# A NAME_lib.vert beside NAME.vert is another shader of NAME's vertex stage (desktop GL's several shaders a stage).
names = sorted(p.stem for p in programs.glob("*.vert") if not p.stem.endswith("_lib"))
with tempfile.TemporaryDirectory(prefix="tezhip-gl-layout-") as work:
    for name in names:
        vert, frag = programs / f"{name}.vert", programs / f"{name}.frag"
        lib = programs / f"{name}_lib.vert"
        if lib.exists():
            vert = f"{vert},{lib}"
        geom = programs / f"{name}.geom"
        # The stages between the vertex and fragment stages, in pipeline order: one module with the vertex stage on Metal.
        between = [p for p in (programs / f"{name}.tesc", programs / f"{name}.tese", geom) if p.exists()]
        command, stages = (["glsl-link-geometry"], [vert, ":".join(map(str, between)), frag]) if between else (["glsl-link"], [vert, frag])
        msl_stages = ("mesh", "frag") if between else ("vert", "frag")
        spirv_stages = ("vert", *(p.suffix[1:] for p in between), "frag")
        variants = [[]] + VARIANTS.get(name, [])
        for variant in variants:
            label = name + ("" if not variant else f" ({variant[0]})")
            out = Path(work) / (name + ("_" + variant[0] if variant else ""))
            run = subprocess.run([args.compiler, *command, "msl", *stages, out, *variant], capture_output=True, text=True, timeout=60)
            if run.returncode:
                failures.append(f"{label}: rumic failed: {run.stderr.strip()}")
                continue
            if not variant and name in EXPECTED:
                lines = [line for line in run.stdout.splitlines() if not line.startswith("entry ")]
                if lines != EXPECTED[name]:
                    failures.append(f"{label}: reflection\n  got      {lines}\n  expected {EXPECTED[name]}")
            if not variant and name in UNIFORMS:
                lines = [line for line in run.stdout.splitlines() if line.startswith("uniform ") or line.startswith("uniform_block ")]
                if lines != UNIFORMS[name]:
                    failures.append(f"{label}: uniforms\n  got      {lines}\n  expected {UNIFORMS[name]}")
            for stage in msl_stages:
                source = out.with_suffix("." + stage)
                msl = source.with_name(source.name.replace(".", "_") + ".metal")
                msl.write_text(source.read_text())
                for text in MSL_TEXT.get(name, {}).get(stage, []) if not variant else []:
                    if text not in msl.read_text():
                        failures.append(f"{label} {stage}: the MSL lacks {text!r}")
                if metal:
                    compiled = subprocess.run(["xcrun", "-sdk", "macosx", "metal", "-w", "-c", msl, "-o", msl.with_suffix(".air")],
                                              capture_output=True, text=True, timeout=120)
                    if compiled.returncode:
                        failures.append(f"{label} {stage}: the MSL does not compile:\n{compiled.stderr[:2000]}")
            spv = Path(work) / (name + "_spv" + ("_" + variant[0] if variant else ""))
            run = subprocess.run([args.compiler, *command, "spirv", *stages, spv, *variant], capture_output=True, text=True, timeout=60)
            if run.returncode:
                failures.append(f"{label}: rumic spirv failed: {run.stderr.strip()}")
            elif args.spirv_val:
                for stage in spirv_stages:
                    valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.1", spv.with_suffix("." + stage)], capture_output=True, text=True,
                                           timeout=30)
                    if valid.returncode:
                        failures.append(f"{label} {stage}: spirv-val: {(valid.stdout + valid.stderr).strip()}")
    # A program whose stages disagree does not link.
    bad_vert = Path(work) / "bad.vert"
    bad_vert.write_text("varying vec3 v; void main() { v = vec3(1.0); gl_Position = vec4(1.0); }")
    bad_frag = Path(work) / "bad.frag"
    bad_frag.write_text("precision mediump float; varying vec2 v; void main() { gl_FragColor = vec4(v, 0.0, 1.0); }")
    run = subprocess.run([args.compiler, "glsl-link", "msl", bad_vert, bad_frag, Path(work) / "bad"], capture_output=True, text=True, timeout=60)
    if run.returncode == 0 or "different types" not in run.stderr:
        failures.append(f"a varying of two types was linked: {run.stderr.strip()}")
    # GLSL ES 3.00: an output flat in one stage alone, and stages of two versions, do not link.
    for label, vert_text, frag_text, expected in [
        ("flat in one stage", "#version 300 es\nflat out float v; void main() { v = 1.0; gl_Position = vec4(1.0); }",
         "#version 300 es\nprecision mediump float; in float v; out vec4 c; void main() { c = vec4(v); }", "flat in one stage"),
        ("two versions", "#version 300 es\nout float v; void main() { v = 1.0; gl_Position = vec4(1.0); }",
         "precision mediump float; varying float v; void main() { gl_FragColor = vec4(v); }", "different versions"),
        ("several outputs unplaced", "#version 300 es\nvoid main() { gl_Position = vec4(1.0); }",
         "#version 300 es\nprecision mediump float; out vec4 a; layout(location = 1) out vec4 b; void main() { a = b = vec4(1.0); }",
         "needs a layout(location)"),
        ("block's matrix order differs", "#version 300 es\nlayout(row_major) uniform B { highp vec4 v; }; void main() { gl_Position = v; }",
         "#version 300 es\nprecision mediump float; layout(column_major) uniform B { highp vec4 v; }; out vec4 c; void main() { c = v; }",
         "uniform block differs")]:
        bad_vert.write_text(vert_text)
        bad_frag.write_text(frag_text)
        run = subprocess.run([args.compiler, "glsl-link", "msl", bad_vert, bad_frag, Path(work) / "bad"], capture_output=True, text=True, timeout=60)
        if run.returncode == 0 or expected not in run.stderr:
            failures.append(f"a program whose {label} was linked: {run.stderr.strip()}")
    # geometry programs that do not link (glslang's messages for the primitives), each with the stage it breaks.
    good_vert = "#version 150\nout vec3 v; void main() { v = vec3(1.0); gl_Position = vec4(1.0); }"
    good_geom = ("#version 150\nlayout(triangles) in; layout(triangle_strip, max_vertices = 3) out; in vec3 v[]; out vec3 g;\n"
                 "void main() { for (int i = 0; i < 3; ++i) { g = v[i]; gl_Position = gl_in[i].gl_Position; EmitVertex(); } }")
    good_frag = "#version 150\nin vec3 g; out vec4 c; void main() { c = vec4(g, 1.0); }"
    bad_geom = Path(work) / "bad.geom"
    for label, vert_text, geom_text, frag_text, expected in [
        ("geometry stage without its input primitive", good_vert, good_geom.replace("layout(triangles) in; ", "").replace("3; ++i", "1; ++i"), good_frag,
         "must specify an input layout primitive"),
        ("geometry stage without max_vertices", good_vert, good_geom.replace(", max_vertices = 3", ""), good_frag, "layout(max_vertices = value)"),
        ("vertex output and geometry input of two types", good_vert, good_geom.replace("in vec3 v[]", "in vec2 v[]").replace("g = v[i]", "g = v[i].xyy"),
         good_frag, "different types in the vertex and geometry shaders"),
        ("geometry input no vertex output writes", good_vert.replace("out vec3 v; ", "").replace("v = vec3(1.0); ", ""), good_geom, good_frag,
         "not written by the vertex shader"),
        ("fragment input the geometry stage does not write", good_vert, good_geom, good_frag.replace("in vec3 g", "in vec3 h").replace("vec4(g", "vec4(h"),
         "not declared by the geometry shader"),
        ("uniform of two types in the vertex and geometry stages", good_vert.replace("void main() { v = vec3(1.0)", "uniform float u; void main() { v = vec3(u)"),
         good_geom.replace("void main() {", "uniform int u; void main() { g = vec3(u);"), good_frag,
         "different types or precisions in the vertex and geometry shaders")]:
        bad_vert.write_text(vert_text)
        bad_geom.write_text(geom_text)
        bad_frag.write_text(frag_text)
        run = subprocess.run([args.compiler, "glsl-link-geometry", "msl", bad_vert, bad_geom, bad_frag, Path(work) / "bad"], capture_output=True,
                             text=True, timeout=60)
        if run.returncode == 0 or expected not in run.stderr:
            failures.append(f"a program whose {label} was linked: {run.stderr.strip()}")
    # tessellation stages that do not link.
    tess_vert = "#version 320 es\nout vec3 v; void main() { v = vec3(1.0); gl_Position = vec4(1.0); }"
    good_tesc = ("#version 320 es\nlayout(vertices = 3) out; in vec3 v[]; out vec3 c[]; patch out vec4 p;\n"
                 "void main() { c[gl_InvocationID] = v[gl_InvocationID]; p = vec4(1.0); gl_TessLevelOuter[0] = 1.0; }")
    good_tese = "#version 320 es\nlayout(triangles) in; in vec3 c[]; patch in vec4 p; out vec3 g; void main() { g = c[0] * p.x; gl_Position = p; }"
    tess_frag = "#version 320 es\nprecision mediump float; in vec3 g; out vec4 o; void main() { o = vec4(g, 1.0); }"
    bad_tesc, bad_tese = Path(work) / "bad.tesc", Path(work) / "bad.tese"
    for label, tesc_text, tese_text, expected in [
        ("nothing (a good program)", good_tesc, good_tese, None),
        ("control stage without its vertices", good_tesc.replace("layout(vertices = 3) out;", ""), good_tese, "layout(vertices"),
        ("evaluation stage without its domain", good_tesc, good_tese.replace("layout(triangles) in;", ""), "input layout primitive"),
        ("patch in one stage alone", good_tesc, good_tese.replace("patch in vec4 p;", "in vec4 p[];").replace("p.x", "p[0].x").replace("= p;", "= p[0];"), "different types"),
        ("control stage missing", None, good_tese, "tessellation"), ("evaluation stage missing", good_tesc, None, "tessellation")]:
        bad_vert.write_text(tess_vert)
        bad_frag.write_text(tess_frag)
        parts = []
        for path, text in ((bad_tesc, tesc_text), (bad_tese, tese_text)):
            if text is not None:
                path.write_text(text)
                parts.append(str(path))
        for target in ("msl", "spirv"):
            run = subprocess.run([args.compiler, "glsl-link-geometry", target, bad_vert, ":".join(parts), bad_frag, Path(work) / "tessellated"],
                                 capture_output=True, text=True, timeout=60)
            if expected is None:
                if run.returncode:
                    failures.append(f"a good tessellation program did not link for {target}: {run.stderr.strip()}")
            elif run.returncode == 0 or expected not in run.stderr:
                failures.append(f"a program whose {label} was linked for {target}: {run.stderr.strip()}")
    # A vertex stage that never writes gl_Position, and a points draw's that never writes gl_PointSize (GL leaves them
    # undefined), lay out on both targets.
    bad_frag.write_text("precision mediump float; void main() { gl_FragColor = vec4(1.0); }")
    for label, vert_text, variant in [("gl_Position", "void main() { }", []),
                                      ("gl_PointSize", "attribute vec4 p; void main() { gl_Position = p; }", ["points"])]:
        bad_vert.write_text(vert_text)
        for target in ("msl", "spirv"):
            out = Path(work) / f"unwritten_{target}"
            run = subprocess.run([args.compiler, "glsl-link", target, bad_vert, bad_frag, out, *variant], capture_output=True, text=True, timeout=60)
            if run.returncode:
                failures.append(f"a vertex stage without {label} did not lay out for {target}: {run.stderr.strip()}")
            elif target == "spirv" and args.spirv_val:
                valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.1", out.with_suffix(".vert")], capture_output=True, text=True, timeout=30)
                if valid.returncode:
                    failures.append(f"a vertex stage without {label}: spirv-val: {(valid.stdout + valid.stderr).strip()}")
    # A geometry stage that never writes gl_Position (GL leaves it undefined) lays out on both targets.
    bad_vert.write_text(good_vert)
    bad_geom.write_text("#version 150\nlayout(points) in; layout(points, max_vertices = 1) out; out vec3 g;\nvoid main() { g = vec3(1.0); EmitVertex(); }")
    bad_frag.write_text(good_frag)
    for target in ("msl", "spirv"):
        run = subprocess.run([args.compiler, "glsl-link-geometry", target, bad_vert, bad_geom, bad_frag, Path(work) / f"no_position_{target}"],
                             capture_output=True, text=True, timeout=60)
        if run.returncode:
            failures.append(f"a geometry stage without gl_Position did not lay out for {target}: {run.stderr.strip()}")
for failure in failures:
    print("FAIL:", failure)
print(f"{len(names)} programs, {len(failures)} failures")
raise SystemExit(1 if failures else 0)
