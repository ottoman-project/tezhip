# How Tezhip Works

Graphics applications speak many different APIs—Direct3D 8, 9, 10, 11, 12, Vulkan, OpenGL, OpenGL ES—while modern hardware wants either **Apple Metal** (on macOS) or **Vulkan** (on Linux and Windows).

A naive translator would write a separate converter for every pair of APIs (Direct3D 9 → Metal, Direct3D 9 → Vulkan, Direct3D 11 → Metal, Direct3D 11 → Vulkan, and so on). That quickly turns into a dozen parallel codebases that all have to solve the same hard problems.

Tezhip avoids that by putting **one shared engine in the middle**.

## The big picture

```text
  Apps / Games / Emulators
  ┌─────────┐ ┌─────────┐ ┌──────────┐ ┌────────┐ ┌────────┐
  │ D3D 8/9 │ │ D3D10/11│ │  D3D 12  │ │ Vulkan │ │ GL/EGL │   1. Frontends
  └────┬────┘ └────┬────┘ └────┬─────┘ └───┬────┘ └───┬────┘      (API rules, COM/ICD/WGL,
       │           │           │           │          │            state tracking)
       └───────────┴───────────┼───────────┴──────────┘
                               ▼
              ┌────────────────────────────────┐
              │    Shared Command Stream       │               2. Recording
              │       (src/recording/)         │                  (compact neutral packets)
              └────────────────┬───────────────┘
                               │         ┌───────────────────┐
                               │◄───────►│ Rumi Shader Comp. │ 3. Shaders
                               │         │   (src/rumi/)     │    (SPIR-V/DXBC/DXIL/GLSL
                               ▼         └───────────────────┘     → KIR → MSL / SPIR-V)
              ┌────────────────────────────────┐
              │   Target Layer & Conversion    │               4. Backends
              │     (src/conversion/target/)   │
              └───────┬────────────────┬───────┘
                      ▼                ▼
             ┌─────────────────┐ ┌──────────────┐
             │  Metal Backend  │ │ Host Vulkan  │
             │  (Yugo replay + │ │  (Pure Yugo  │
             │  native/metal/) │ │  via bindings)│
             └────────┬────────┘ └──────┬───────┘
                      ▼                 ▼
                 Apple Metal      Host GPU Driver
```

Almost everything in Tezhip—all the frontends, state tracking, command recording, shader compilation, and the entire host Vulkan backend—is written in **Yugo**. Native C / Objective-C++ code is kept small and used only where the OS requires it (calling Apple's Metal SDK, hooking into macOS or Linux windows, and exposing platform entry points).

---

## Layer 1: The API Frontends

Each frontend's job is to look and behave *exactly* like the graphics API the application expects:

- **Vulkan (`src/vulkan/`, `abi/vulkan.yugo`)**: Exports standard Vulkan ICD entry points (`vk_icdGetInstanceProcAddr`, etc.) with a manifest (`TezhipVulkan.json`) so the normal Vulkan loader picks it up automatically. Tracks handles, descriptor pools, command buffers, synchronization, and object lifetimes.
- **Direct3D 12 (`src/d3d12/`, `abi/d3d12.yugo`)**: Implements D3D12 COM interfaces, root signatures, command lists, fences, and **bindless descriptor heaps**. Because D3D12 lets apps write descriptors into a heap even after recording a command list, descriptors resolve on the GPU (via a GPU buffer of heap entries) rather than baking fixed descriptor sets per draw.
- **Direct3D 11 (`src/d3d11/`, `abi/d3d11.yugo`)**: Implements immediate and deferred contexts, constant buffer slot packing, dynamic `WRITE_DISCARD` renaming, queries, stream output, and `D3D11On12`.
- **Direct3D 10 & 10.1 (`src/d3d10/`, `abi/d3d10.yugo`)**: Uses the same "one object, two vtables" trick Windows itself uses. A Direct3D 10 resource or device *is* a Direct3D 11 object answering through a second set of method pointers—so `QueryInterface` between D3D10 and D3D11 works naturally and costs virtually nothing. `libtezhip_d3d10` adds D3D10's effects framework (`fx_4_0` / `fx_4_1`), state blocks, and reflection on top.
- **Direct3D 9 & 8 (`src/d3d9/`, `abi/d3d9.yugo`, `abi/d3d8.yugo`)**: Implements D3D9 / 9Ex state management, Shader Model 1–3, and the entire fixed-function pipeline (lighting, fog, 8 texture stages, point sprites—generated into shaders on the fly and cached). **Direct3D 8** sits on top of D3D9 in the same way D3D10 sits on D3D11: the same underlying objects answering through D3D8 vtables.
- **OpenGL, OpenGL ES, EGL, and WGL (`src/gl/`, `abi/gl.yugo`)**: Provides `libEGL` and `libGLESv2` on macOS/Linux and `opengl32.dll` (WGL) under Wine, covering OpenGL ES 2.0–3.2, OpenGL 3.3–4.6 core, and the legacy compatibility profile (display lists, `glBegin`, fixed-function lighting, evaluators, etc.).
- **Shared DXGI (`src/dxgi/`, `abi/dxgi.yugo`)**: Handles adapters, monitors, swap chains, windows, waitable frame-latency handles, and cross-API resource sharing (so D3D9Ex, D3D10, D3D11, and D3D12 devices in the same process can safely share textures, buffers, and fences).

---

## Layer 2: The Shared Command Stream

When an application calls `DrawIndexed`, `vkCmdDraw`, or `glDrawElements`, the frontend does **not** immediately call Metal or Vulkan. Instead, it writes compact, fixed-layout **packets** into a command stream (`src/recording/`).

Each packet represents a simple, API-neutral GPU operation:

- Begin or end a render pass
- Bind a pipeline, vertex buffer, index buffer, or resource set
- Update push constants, viewport, scissor, blend constants, or stencil state
- Draw, indirect draw, or compute dispatch
- Copy, clear, blit, or resolve buffers and images
- Present a finished image to a window

### Why record packets first?

1. **One implementation per backend**: Adding a new frontend (like Direct3D 9 or OpenGL) immediately works on both Metal and host Vulkan without duplicating backend code.
2. **Fast hot paths**: Recording writes straight into a flat buffer with minimal branching. Frontends track dirty state so redundant `Set*` calls emit zero packets, and consecutive identical indexed draws are compacted into a single repeated packet.
3. **Clean thread & process crossings**: Under Wine on macOS, all the recording happens on the Windows side with zero OS transitions—only the finished batch crosses into macOS Metal at submission time.

---

## Layer 3: Rumi (Shader Translation)

Every graphics API uses its own shader format—SPIR-V for Vulkan, DXBC for D3D10/11, DXIL for D3D12, older bytecode for D3D8/9, and GLSL text for OpenGL.

**Rumi** (`src/rumi/`) reads all of those into a single internal intermediate representation called **KIR**, normalizes differences between APIs (coordinate conventions, clip-space depth, out-of-bounds guards, resource bindings), validates the result, and compiles it out to either:

- **Metal Shading Language (MSL)** for Apple Metal, or
- **Vulkan SPIR-V** for host Vulkan.

For a deeper look at how Rumi works—and how to run it standalone with `rumic`—see [Rumi: The Shader Compiler](rumi.md).

---

## Layer 4: The Target Backends

`src/conversion/target/` sits right beneath the frontends and owns everything backend-agnostic: choosing Metal vs. Vulkan, caching compiled shaders and pipelines, describing resources without API-specific structs, and tracking when GPU submissions finish so resources can be freed safely.

From there, work goes to one of two backends:

### Apple Metal (`src/conversion/metal/`, `native/metal/`)

- `abi/metal_replay.yugo` walks the recorded packet stream and drives a thin Objective-C++ layer (`native/metal/`) that talks to Apple's Metal API.
- Uses **Tier 2 argument buffers** so binding a whole table of textures and samplers costs a fraction of binding them one by one.
- For Direct3D 12, uses macOS 15's **`MTLResidencySet`** so bindless descriptor heaps can reference any live resource without declaring each one per draw.
- Emulates features Apple GPUs or Metal do not natively expose:
  - Geometry and tessellation shaders run via Metal mesh shaders / compute pipelines.
  - Logic operations use framebuffer fetch.
  - Forced sample counts and conservative rasterization use shader/geometry emulation.
  - 8x MSAA on D3D11 is emulated with two 4x passes where needed.

### Host Vulkan (`src/conversion/vulkan/`)

- Written entirely in Yugo, calling the host Vulkan driver directly through bindings generated by `yugo-bindgen` (no C++ wrapper layer needed).
- On macOS, it typically targets **MoltenVK** (useful as a second backend and cross-check).
- On Linux, it targets native **NVIDIA, AMD, or Intel** Vulkan drivers—unlocking native geometry/tessellation shaders, transform feedback (`VK_EXT_transform_feedback`), descriptor heaps (`VK_EXT_descriptor_heap`), and compute-shader decoding for mobile compressed texture formats (ETC2 / ASTC) that desktop GPUs don't support natively.
- Includes a dedicated background **sender** path on Linux so recording and GPU submission/presentation can overlap smoothly.

---

## How Tezhip stays fast

Graphics translators live or die by CPU overhead—games can issue thousands of draw calls every 16 milliseconds. Tezhip uses several simple techniques to stay lean:

- **Zero allocations in steady state**: Once a scene warms up, frames reuse existing pipelines, descriptor tables, and upload buffers instead of creating new native objects. Automated benchmarks (`benchmark.py --steady`) fail if a warmed frame allocates native objects.
- **Upload rings**: When a game updates dynamic uniforms or maps a buffer with `WRITE_DISCARD` while the GPU is still reading the old version, Tezhip hands it a fresh slice from a pre-allocated ring buffer and lets the old slice retire automatically once the GPU finishes.
- **Lock-free single-threaded paths**: Direct3D 9 (without `D3DCREATE_MULTITHREADED`) and single-threaded Direct3D 10/11 devices use a separate vtable that skips mutex locking on every `Set*` call, saving several nanoseconds per API call.
- **Deferred retirement**: If an application destroys a texture or buffer while a submitted frame is still using it on the GPU, Tezhip keeps the underlying native handle alive until that submission's timeline serial completes.

---

## Embedding Tezhip in an emulator or host app

Beyond standard apps and Wine, Tezhip includes two small C ABIs for hosts that embed it directly (such as a virtual machine or emulator like Skopjemu):

- **`include/tezhip/embedding.h`** (`libtezhip_vulkan`): Lets a host allocate page-aligned, CPU/GPU-shared memory and **IOSurface-backed display textures** directly on Metal, with independent leases so display frames stay immutable while a compositor reads them.
- **`include/tezhip/session.h`** (`libtezhip_session`): Provides context-scoped submission tokens so a host can enqueue, poll, cancel, and retire guest GPU work safely without leaking guest memory.

---

## Repository map

If you want to explore the code, here is where each piece lives:

| Directory | What's inside |
| --- | --- |
| `src/d3d12/`, `d3d11/`, `d3d10/`, `d3d9/`, `dxgi/` | Direct3D and DXGI frontends |
| `src/vulkan/` | Vulkan ICD frontend and embedding ABI |
| `src/gl/` | OpenGL, OpenGL ES, EGL, and WGL frontend |
| `src/recording/` | Shared command packet format and recorder |
| `src/rumi/`, `src/dxil/` | Rumi shader compiler, KIR, DXIL/DXBC/SPIR-V/GLSL frontends, MSL/SPIR-V emitters |
| `src/conversion/target/` | Shared target abstraction, shader/pipeline caching, resource lifetimes |
| `src/conversion/metal/`, `native/metal/` | Metal replay and Objective-C++ Metal SDK bridge |
| `src/conversion/vulkan/` | Host Vulkan backend (in Yugo) |
| `abi/` | Exported C/COM/ICD/WGL/Windows entry points and 32-bit Wine shims |
| `include/tezhip/` | Public C/C++ headers |
| `native/wine/`, `native/linux/` | Platform window bridges (Wine `NSWindow`/Core Animation, Linux X11/Wayland) |
| `tools/` | `rumic`, Wine/Linux build scripts, game launchers, code generators |
| `tests/` | Unit tests, pixel-checked scene benchmarks, validation scripts, external suites |
