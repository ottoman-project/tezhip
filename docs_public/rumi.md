# Rumi: The Shader Compiler

Every graphics API uses its own shader language or bytecode format, and every GPU backend expects something different:

- Vulkan applications hand in **SPIR-V**.
- Direct3D 10, 11, and older 12 applications hand in **DXBC** (Shader Models 4–5.1).
- Modern Direct3D 12 applications hand in **DXIL** (Shader Models 6.0–6.6, based on LLVM 3.7 bitcode).
- Direct3D 8 and 9 applications hand in **Shader Model 1–3 bytecode**—or no shader at all when using the fixed-function pipeline.
- OpenGL and OpenGL ES applications hand in **GLSL source text** (or fixed-function state in older compatibility-profile games).

Meanwhile, **Apple Metal** wants **Metal Shading Language (MSL)**, and **host Vulkan** wants **Vulkan SPIR-V**.

**Rumi** (`src/rumi/`, `src/dxil/`) is Tezhip's built-in shader compiler, written in Yugo. It bridges all of those formats through one shared pipeline.

## How Rumi works

```text
  Inputs                         Middle (Shared)                     Outputs
  ┌───────────────────┐
  │ SPIR-V (1.0–1.6)  │──┐
  ├───────────────────┤  │       ┌──────────────────────┐       ┌─────────────────┐
  │ DXBC (SM 4–5.1)   │──┼──────►│         KIR          ├──────►│ Metal Shading   │
  ├───────────────────┤  │       │  (Shared IR, Passes, │       │ Language (MSL)  │
  │ DXIL (SM 6.0–6.6) │──┼──────►│   Structurizer,      │       └─────────────────┘
  ├───────────────────┤  │       │   Bounds Guards,     │       ┌─────────────────┐
  │ D3D8/9 + FixedFn  │──┼──────►│   Validation)        ├──────►│ Vulkan SPIR-V   │
  ├───────────────────┤  │       └──────────────────────┘       └─────────────────┘
  │ GLSL (ES & Core)  │──┘
  └───────────────────┘
```

### 1. Front ends decode each input format

Each input format has its own decoder that turns bytes or text into **KIR** (Rumi's shared intermediate representation):

- **SPIR-V** (`src/rumi/spirv/`): Reads SPIR-V 1.0 through 1.6 (used by Vulkan and OpenGL 4.6).
- **DXBC** (`src/rumi/dxbc/`): Decodes Direct3D 10/11/12 bytecode containers and shader reflection signatures.
- **DXIL** (`src/dxil/`, `src/rumi/dxil/`): Parses LLVM 3.7 bitcode and `dx.op` intrinsics up to Shader Model 6.6—including wave operations, 16-bit and 64-bit types, mesh/amplification shaders, and ray tracing.
- **Direct3D 9 / 8** (`src/rumi/d3d9/`): Decodes Shader Model 1–3 bytecode and also *generates* KIR shaders directly from fixed-function state keys (transforms, up to 8 lights, fog, texture stages, point sprites).
- **GLSL** (`src/rumi/glsl/`): Full preprocessor, parser, type checker, and linker for GLSL ES 1.00–3.20 and desktop GLSL 1.10–4.60 (including compatibility built-ins, geometry/tessellation stages, and compute shaders).

### 2. KIR normalizes the tricky differences between APIs

Before generating output code, Rumi runs shared lowering and validation passes on KIR so the backends don't have to worry about source-API quirks:

- **Control-flow structurization**: DXIL (LLVM bitcode) can contain arbitrary unstructured jumps (`goto`-like branches), while Metal Shading Language requires clean structured `if` / `loop` / `switch` blocks. Rumi's structurizer recovers clean structured control flow automatically.
- **Coordinate systems and clip space**: Direct3D, OpenGL, Vulkan, and Metal disagree on which way Y points and whether depth goes from `0..1` or `-1..1`. Rumi adjusts clip-space math and vertex/fragment conventions at the right stage so pixels land in the exact same places.
- **Resource binding layouts**: Rumi rewrites each API's binding model into what the backend expects:
  - For **Metal**, Vulkan descriptor sets map cleanly onto fixed-offset argument buffers (each binding at a predictable slot so every shader stage agrees on the layout), while simple single-uniform-buffer sets bind directly for speed.
  - For **Direct3D 12**, root signatures become push-constant root blocks pointing into bindless descriptor heaps.
  - For **Direct3D 11**, per-stage constant buffers, textures, samplers, and UAVs pack tightly into cached argument tables.
- **Safety and robustness**: Direct3D and robust Vulkan modes require out-of-bounds buffer reads to return zero and out-of-bounds writes to be ignored instead of crashing the GPU. Rumi inserts bounds checks where required and validates every KIR module before emitting output.
- **Feature emulation**: When Metal lacks a feature an API needs—such as 64-bit floating-point `double` math in OpenGL 4.x, subpass input attachments, sample masks, logic ops via framebuffer fetch, or LOD bias—Rumi lowers it into equivalent shader code.

### 3. Back ends emit native shader code

- **MSL emitter (`src/rumi/msl/`)**: Produces clean, human-readable Metal Shading Language source code, which Apple's Metal framework compiles for the GPU.
- **SPIR-V emitter (`src/rumi/spirv/`)**: Produces validated Vulkan SPIR-V binaries (checked against Khronos's `spirv-val` in Tezhip's validation suite).

## Using `rumic` from the command line

Tezhip builds a standalone command-line tool called `rumic` (`build/release/rumic`, installed to `bin/rumic`). It is handy for inspecting translated shaders or debugging shader issues without running a full app.

Translate DXIL or DXBC to Metal Shading Language or SPIR-V:

```sh
build/release/rumic dxil msl tests/scene/tile.frag.dxil /tmp/tile.metal
build/release/rumic dxbc spirv tests/scene/tile.vert.dxbc /tmp/tile.spv
```

Translate a Vulkan SPIR-V shader the same way Tezhip's Vulkan driver does (and print its reflected entry point, push-constant size, descriptor bindings, and vertex inputs):

```sh
build/release/rumic stage msl tests/scene/material.frag.spv /tmp/material.metal 0
```

Check a GLSL shader with Rumi's GLSL front end:

```sh
build/release/rumic glsl-check frag path/to/shader.frag
```

## Using Rumi as a C library

If you want to embed Rumi in another program, Tezhip installs `libtezhip_shader.dylib` (or `.so` on Linux, `tezhip_shader.dll` on Windows) along with its versioned C header [`include/tezhip/shader.h`](../include/tezhip/shader.h).

Key entry points:

- `tezhip_compile_shader_v1`: Translates SPIR-V, DXBC, or DXIL into MSL or Vulkan SPIR-V inside a caller-provided buffer.
- `tezhip_emit_stage_v1` / `tezhip_emit_d3d_stage_v1`: Translates a shader stage and passes the output (plus reflected bindings and D3D vertex input semantics) to a callback without extra copies.
- `tezhip_visit_vertex_inputs_v1`: Parses D3D input signatures (`ISGN` / `ISG1`).

Input size limits are bounded for safety (up to 2 MiB for DXIL, 1 MiB for DXBC and standalone SPIR-V C entry points; `rumic` accepts up to 4 MiB SPIR-V with debug info).

## Next steps

- See how Rumi fits into the rest of Tezhip in [How Tezhip Works](how-it-works.md).
- Build `rumic` and the rest of Tezhip in [Building and Installing Tezhip](building.md).
