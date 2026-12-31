<img src="./assets/tezhip.png" width="256px"/>

Tezhip is a graphics API translation platform written in [Yugo](https://serjective.org/yugo).

It translates **Direct3D (8, 9, 10, 11, and 12)**, **Vulkan**, and **OpenGL / OpenGL ES / EGL** onto **Apple Metal** on macOS and **host Vulkan** on Linux and macOS. It also includes **Rumi**, a built-in shader compiler that converts shaders between SPIR-V, DXBC, DXIL, Direct3D 9 bytecode, GLSL, and Metal Shading Language (MSL).

Tezhip can be used in three main ways:

- **As native libraries** on macOS or Linux (including a standard Vulkan driver manifest, `TezhipVulkan.json`, and C/C++ headers).
- **Under Wine** to run 64-bit and 32-bit Windows games on macOS (Metal) or Linux (Vulkan), including integration with [Bottles](https://usebottles.com) on Linux.
- **Embedded inside a host app or emulator** (such as Skopjemu), using dedicated shared-memory and display-surface APIs.

## Supported APIs

| Source API | Backends | Shaders handled by Rumi |
| --- | --- | --- |
| **Vulkan** (up to 1.3 on Metal, 1.1 on host Vulkan) | Metal, host Vulkan | SPIR-V |
| **Direct3D 12** (up to FL 12_0 / 12_1 on Metal where supported, FL 11_1 on macOS 26.3, SM 6.6) | Metal, host Vulkan | DXBC (SM 4–5.1), DXIL (SM 6.0–6.6) |
| **Direct3D 11** (up to 11.4, FL 11_1, including D3D11On12) | Metal, host Vulkan | DXBC (SM 4–5.1) |
| **Direct3D 10 & 10.1** (including the FX effects framework) | Metal, host Vulkan | DXBC (SM 4), `fx_4_0` / `fx_4_1` |
| **Direct3D 9 & 9Ex** | Metal, host Vulkan | SM 1–3 bytecode, fixed-function pipeline |
| **Direct3D 8** (runs over the D3D9 frontend) | Metal, host Vulkan | SM 1 bytecode, fixed-function pipeline |
| **OpenGL / OpenGL ES / EGL / WGL** (ES 2.0–3.2, GL 3.3–4.6 core, and compatibility profile on Metal) | Metal, host Vulkan | GLSL ES 1.00–3.20, GLSL 1.10–4.60, SPIR-V, fixed-function |

## How it works in short

Instead of writing a separate translator for every combination of source API and GPU backend, Tezhip splits the job into four shared layers:

1. **Frontends** speak the API the app expects (Direct3D COM objects, Vulkan ICD entry points, or OpenGL/EGL/WGL functions) and track API state.
2. **A shared command recorder** turns draws, copies, and render passes into one compact, API-neutral packet stream.
3. **Rumi** translates shaders into a common intermediate form (KIR), validates them, and emits either Metal Shading Language (MSL) or Vulkan SPIR-V.
4. **Backends** replay the packet stream onto Apple Metal (via a thin Objective-C++ bridge) or directly onto a host Vulkan driver.

See [How Tezhip Works](docs_public/how-it-works.md) for a plain-English walkthrough of the architecture.

## Build and install

Follow the [Building and Installing Tezhip](docs_public/building.md) guide to install Yugo and the host dependencies (you can also hand that guide to an AI coding agent to speed up setup). Once Yugo is ready:

```sh
yugoc fetch --locked
yugoc build --release --frozen
yugoc test --release --frozen
yugoc install --release --frozen --prefix "$PWD/build/install"
```

Builds default to **live mode**, using whichever `yugoc` you invoke. If you are developing Yugo and Tezhip together—or building the Wine or Linux targets—you can pin an isolated compiler snapshot in `yugo.local.toml` as described in the [build guide](docs_public/building.md).

### Quick examples

Translate a shader from the command line using `rumic`:

```sh
build/release/rumic dxil msl tests/scene/tile.frag.dxil /tmp/tile.metal
build/release/rumic dxbc spirv tests/scene/tile.vert.dxbc /tmp/tile.spv
```

Run a Vulkan program through Tezhip's driver on macOS (Metal is the default backend; set `TEZHIP_VULKAN_TARGET=vulkan` to target host Vulkan instead):

```sh
VK_DRIVER_FILES="$PWD/build/release/TezhipVulkan.json" ./your-vulkan-app
```

For Direct3D libraries, set `TEZHIP_D3D11_TARGET`, `TEZHIP_D3D12_TARGET`, or `TEZHIP_D3D9_TARGET` to `metal` (macOS default) or `vulkan` (Linux default).

## Documentation

Guides in [`docs_public/`](docs_public/) explain how to build, use, and understand Tezhip:

- [Building and Installing Tezhip](docs_public/building.md) — prerequisites, building Yugo, configuring live vs. snapshot mode, and installing Tezhip.
- [How Tezhip Works](docs_public/how-it-works.md) — a human-friendly tour of the frontends, shared packet stream, backends, and performance design.
- [Rumi: The Shader Compiler](docs_public/rumi.md) — how Tezhip translates shaders across APIs and how to use `rumic` and `libtezhip_shader`.
- [Running Windows Games with Wine](docs_public/wine-and-games.md) — building Tezhip's Windows DLLs (64-bit and 32-bit) and running games on macOS or Linux/Bottles.
- [Using Tezhip on Linux](docs_public/linux.md) — building native Linux libraries, running on X11/Wayland over host Vulkan, and running the Linux test suite.

## Measure recording and submission

Performance is a core design goal: steady-state frames avoid allocating native objects and keep per-draw CPU overhead low.

To benchmark CPU recording and submission times across Tezhip's routes alongside native Metal and Vulkan clients (and check every rendered pixel):

```sh
python3 tests/scene/benchmark.py --scene grid
python3 tests/scene/benchmark.py --scene tint
python3 tests/scene/benchmark.py --scene materials
```

Useful options:

- `--scene` selects the workload (`grid`, `tint`, `materials`, `discard`, `update`, `dynamic`, `push`, `mixed`, `bindless`, `threads`, plus D3D9 and OpenGL-specific scenes).
- `--steady` checks that warmed frames create no new native objects.
- `--baseline-build DIR` interleaves an earlier Release build against the current one so both run under the same machine load.
- `--cold N` measures full startup times (including Metal shader compilation) across `N` runs.
- Set `TEZHIP_GPU_TIMES=summary` (outside timed CPU runs) to print median and p95 GPU execution times on Metal.

To run the suites under the Khronos Vulkan validation layer and `spirv-val`:

```sh
python3 tests/validate.py
```

## License

Tezhip is available under either the [MIT License](LICENSE-MIT) or the [Apache License 2.0](LICENSE-APACHE), at your option. See [LICENSE](LICENSE) for contribution terms and [third-party notices](THIRD_PARTY_NOTICES.md) for bundled components.
