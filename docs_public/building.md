# Building and Installing Tezhip

**Human Note**: These instructions are human-followable, but it is often much faster and easier to ask an AI coding agent to build Yugo, compile Tezhip, and set up Wine or your test programs for you. If you do not have a paid AI subscription, free agents like Gemini Antigravity's free tier, OpenCode's free tier, FreeBuff, or Kilo Code should be more than capable.

Tezhip is written in [Yugo](https://serjective.org/yugo), so building it is a two-step process:

1. Build the **Yugo compiler** (`yugoc`) with CMake.
2. Use **`yugoc`** to fetch Tezhip's header dependencies, build Tezhip, and run its tests.

This guide covers building Tezhip on **macOS (Apple Silicon)**. If you want to build for Linux or run Windows games under Wine, start here and then follow [Using Tezhip on Linux](linux.md) or [Running Windows Games with Wine](wine-and-games.md).

## Requirements

- **Hardware**: An Apple Silicon Mac (the Metal backend requires a Metal 3 GPU with Tier 2 argument buffers, which every Apple Silicon Mac has).
- **macOS version**:
  - **macOS 14+** to run most of Tezhip (Direct3D 12 needs **macOS 15+** for Metal residency sets).
  - **macOS 26+ with Xcode 26+** (or matching Command Line Tools) to build the Yugo compiler itself, because Yugo uses C++20 floating-point `std::from_chars` / `std::to_chars`.
- **Homebrew packages**: CMake, Ninja, LLVM 22, LLD 22, Python 3.11+, Vulkan headers, Vulkan loader, and MoltenVK.

## 1. Get the source and install host tools

Choose where you want to keep the Yugo compiler and Tezhip checkouts (adjust the paths to match your setup):

```sh
YUGO_SOURCE="$HOME/src/yugolang"
TEZHIP_SOURCE="$HOME/src/tezhip"
```

If you need to clone Yugo from [serjective/yugo](https://github.com/serjective/yugo):

```sh
mkdir -p "$HOME/src"
git clone https://github.com/serjective/yugo.git "$YUGO_SOURCE"
git -C "$YUGO_SOURCE" checkout --detach a0f83a191a3b5482e2c77f68bcfc619dfae876b5
```

This is the public revision pinned in [CI](../.github/workflows/build.yml). Its compiler, runtime and standard library match the original `602c45d` snapshot. The hash of a local snapshot also depends on its source path, so each checkout records that hash in the ignored `yugo.local.toml`.

Install Apple's Command Line Tools if you have not already:

```sh
xcode-select --install
```

Install [Homebrew](https://brew.sh/), then install the build tools and Vulkan dependencies. Yugo requires **LLVM and Clang 22.x**, so install the versioned [LLVM 22](https://formulae.brew.sh/formula/llvm@22) and [LLD 22](https://formulae.brew.sh/formula/lld@22) packages:

```sh
brew install cmake ninja llvm@22 lld@22 python vulkan-headers vulkan-loader molten-vk
```

If you also plan to run Vulkan validation checks (`tests/validate.py`), install the optional validation layer and SPIR-V tools:

```sh
brew install vulkan-validationlayers spirv-tools
```

If you plan to build Tezhip's Windows DLLs for Wine (`tools/wine_build.py`), install Homebrew's `llvm` package as well (the Wine build script uses `/opt/homebrew/opt/llvm/bin` for `lld-link` and `llvm-dlltool`).

Set up your shell environment for the steps below (keep this terminal open, or re-run these exports if you open a new one):

```sh
YUGO_LLVM_PREFIX="$(brew --prefix llvm@22)"
YUGO_LLD_PREFIX="$(brew --prefix lld@22)"
YUGO_PYTHON="$(brew --prefix)/bin/python3"
export PATH="$YUGO_LLVM_PREFIX/bin:$YUGO_LLD_PREFIX/bin:$(brew --prefix)/bin:$PATH"
```

## 2. Build the Yugo compiler

Configure and build Yugo's Release toolchain (including `yugoc`, `yugo-bindgen`, and its runtime libraries):

```sh
cd "$YUGO_SOURCE"
cmake --preset release \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=26.0 \
  -DLLVM_DIR="$YUGO_LLVM_PREFIX/lib/cmake/llvm" \
  -DClang_DIR="$YUGO_LLVM_PREFIX/lib/cmake/clang" \
  -DYUGO_ELF_LINKER="$YUGO_LLD_PREFIX/bin/ld.lld"
cmake --build --preset release --parallel 2

YUGOC="$YUGO_SOURCE/build/release/yugoc"
export PATH="$(dirname "$YUGOC"):$PATH"
"$YUGOC" --version
```

> **Tip**: `--parallel 2` keeps memory usage modest; raise it if your Mac has plenty of RAM. The first CMake configure fetches Catch2 for Yugo's compiler tests, so it needs internet access.

If you want `yugoc` installed permanently on your `PATH`, you can also install it into a directory you own:

```sh
cmake --install "$YUGO_SOURCE/build/release" --prefix "$HOME/.local/yugo"
export PATH="$HOME/.local/yugo/bin:$PATH"
```

Keep the installed `bin/` and `lib/` directories together—`yugoc` needs its standard library, runtime archives, build API, and `yugo-bindgen` beside it.

## 3. Configure Tezhip (live mode vs. snapshot mode)

Move into your Tezhip checkout:

```sh
cd "$TEZHIP_SOURCE"
```

Tezhip supports two ways of picking a Yugo compiler:

### Option A: Live mode (simplest, default)

In live mode, Tezhip simply uses whichever `yugoc` you run—no extra setup needed. This is the easiest way to build and test Tezhip on macOS.

Just make sure your local `yugo.local.toml` (ignored by Git) does not point at an old snapshot. If Homebrew's Vulkan loader on your Mac was built for macOS 26, set the deployment target in `yugo.local.toml`:

```toml
[options]
macos-deployment-target = "26.0"
```

### Option B: Snapshot mode

To keep Tezhip on a fixed compiler while you work on Yugo, create a snapshot and select it for this checkout. If you already have a `yugo.local.toml`, omit `--configure-local` and merge the settings below by hand.

```sh
"$YUGO_PYTHON" snapshot_toolchain.py --source "$YUGO_SOURCE" --output build/toolchain --configure-local
```

The script copies `yugoc`, `yugo-bindgen`, the standard library, the build API, and the runtime archives (including Windows runtimes if built) into `build/toolchain`, and prints JSON containing a `snapshot_sha256`.

With `--configure-local`, the script writes the path, hash and mode for you. Add the last line under `[options]` if your Vulkan loader requires macOS 26. The default deployment target is 14.0.

```toml
[toolchain.tezhip]
path = "build/toolchain"
snapshot-sha256 = "<snapshot_sha256 printed by the script>"

[options]
toolchain-mode = "snapshot"
macos-deployment-target = "26.0"
```

Then invoke the snapshot's compiler directly:

```sh
YUGOC="$PWD/build/toolchain/bin/yugoc"
export PATH="$(dirname "$YUGOC"):$PATH"
```

The Python validation, Wine and Linux compilation scripts use the same local selection. In live mode they find `yugoc` on `PATH`. In snapshot mode they verify the configured manifest and files before compiling.

> **Note**: `snapshot_toolchain.py` refuses to overwrite an existing output directory. When you rebuild Yugo and want to refresh the snapshot, either remove the old `build/toolchain` first or write to a new directory and update `path` and `snapshot-sha256` in `yugo.local.toml`.

### Customizing Vulkan paths

By default, `build.yugo` expects Apple Silicon Homebrew paths:

- `vulkan-include`: `/opt/homebrew/opt/vulkan-headers/include`
- `vulkan-library`: `/opt/homebrew/opt/vulkan-loader/lib/libvulkan.dylib`
- `vulkan-driver`: `/opt/homebrew/opt/molten-vk/etc/vulkan/icd.d/MoltenVK_icd.json`

If your files live somewhere else, override them under `[options]` in `yugo.local.toml` or pass `--option name=value` on the command line.

## 4. Fetch dependencies, build, and test

First, download the pinned header dependencies declared in `yugo.toml` (Microsoft DirectX-Headers, Khronos EGL-Registry, and Khronos OpenGL-Registry):

```sh
"$YUGOC" fetch --locked
```

Build Tezhip in Release mode (recommended for normal use and benchmarks):

```sh
"$YUGOC" build --release --frozen
```

Run both test profiles on a Mac with a Metal device and MoltenVK. After the initial fetch, `--frozen` keeps the lockfile and dependencies fixed and allows offline builds.

```sh
"$YUGOC" test --frozen
"$YUGOC" test --release --frozen
```

You can also run a single test or a group by pattern, for example:

```sh
"$YUGOC" test --release 'd3d12_tile_*'
"$YUGOC" test --release 'vulkan_to_metal_*'
```

## 5. Install Tezhip

To gather the finished libraries, CLI shader compiler, Vulkan driver manifest, and public C/C++ headers into one clean folder:

```sh
"$YUGOC" install --release --frozen --prefix "$PWD/build/install"
```

That creates:

| Path under prefix | What it contains |
| --- | --- |
| `bin/rumic` | Standalone shader compiler CLI (see [Rumi](rumi.md)) |
| `lib/libtezhip_d3d12.dylib`, `d3d11`, `d3d10`, `d3d9`, `d3d8`, `dxgi` | Direct3D and DXGI shared libraries |
| `lib/libtezhip_gl.dylib`, `libEGL.dylib`, `libGLESv2.dylib` | OpenGL / OpenGL ES / EGL libraries |
| `lib/libtezhip_shader.dylib`, `libtezhip_session.dylib` | Shader compiler and guest session C ABI libraries |
| `share/vulkan/icd.d/TezhipVulkan.json` (plus `libtezhip_vulkan.dylib`) | Vulkan ICD manifest and driver library |
| `include/tezhip/` and `include/directx/`, `EGL/`, `GLES2/`, `GLES3/`, `GL/` | Public C/C++ headers |
| `share/licenses/tezhip/` | MIT and Apache 2.0 license texts and third-party notices |

If you compile your own C/C++ Direct3D 12 program against the installed prefix, pass both `-I<prefix>/include` and `-I<prefix>/include/tezhip/stubs`.

## 6. Quick smoke test

Try translating a test shader with `rumic`:

```sh
build/install/bin/rumic dxil msl tests/scene/tile.frag.dxil build/tile.metal
head -n 20 build/tile.metal
```

Or run Tezhip's Vulkan tile test directly through the Vulkan loader:

```sh
VK_DRIVER_FILES="$PWD/build/release/TezhipVulkan.json" \
  build/release/vulkan_tile native tests/scene/tile.vert.spv tests/scene/tile.frag.spv 256
```

### Selecting Metal vs. host Vulkan at runtime

On macOS, every frontend defaults to **Metal**. You can switch a frontend to **host Vulkan** (MoltenVK by default on macOS) with environment variables:

- Vulkan driver: `TEZHIP_VULKAN_TARGET=vulkan` (and optionally `TEZHIP_HOST_VULKAN_DRIVER=/path/to/icd.json`)
- Direct3D 12: `TEZHIP_D3D12_TARGET=vulkan`
- Direct3D 11 / 10: `TEZHIP_D3D11_TARGET=vulkan`
- Direct3D 9: `TEZHIP_D3D9_TARGET=vulkan`
- Direct3D 8: `TEZHIP_D3D8_TARGET=vulkan`
- OpenGL / EGL: `TEZHIP_GL_TARGET=vulkan`

## 7. Package and check a release

On Apple Silicon, create a tar archive of the install tree and test it in a fresh directory.

```sh
"$YUGOC" package --release --frozen --output build/tezhip-macos-arm64.tar
(cd build && shasum -a 256 tezhip-macos-arm64.tar > tezhip-macos-arm64.tar.sha256)
prefix="$(mktemp -d "$PWD/build/check.XXXXXX")"
tar -xf build/tezhip-macos-arm64.tar -C "$prefix"
python3 tests/install.py "$prefix"
```

The check runs the installed CLI, session and GL entry points, then builds Vulkan, D3D11 and D3D12 clients against the extracted headers and libraries. It checks pixels and command counts on Metal and host Vulkan. CI uses `--no-gpu` to compile the rendering clients without running them.

Distribute the archive with its checksum and the deployment target used to build it. Users need the Vulkan loader at its linked location and a driver such as MoltenVK for host Vulkan. The archive does not bundle Homebrew libraries.

## Troubleshooting

| Symptom | Fix |
| --- | --- |
| CMake fails to find LLVM or Clang 22 when building Yugo | Pass `-DLLVM_DIR` and `-DClang_DIR` pointing explicitly at `$(brew --prefix llvm@22)/lib/cmake/...`. |
| Linker complains about macOS deployment target mismatch with `libvulkan.dylib` | Add `macos-deployment-target = "26.0"` (matching your Homebrew Vulkan loader) under `[options]` in `yugo.local.toml`. |
| Snapshot error when switching compilers | Run the desired compiler with `build --option toolchain-mode=live` or set `toolchain-mode = "live"` under `[options]` in `yugo.local.toml`. |
| `tools/wine_build.py` cannot find DirectX headers | Run `"$YUGOC" build --release --frozen` first to publish `build/release/directx-headers`. |
| Metal device refuses to open | Tezhip's Metal backend requires a Metal 3 GPU with Tier 2 argument buffers (Apple Silicon). Intel Macs are not supported by the Metal backend. |
| `yugoc fetch` fails offline | `yugoc fetch` needs network access once to download Microsoft DirectX-Headers and the Khronos EGL/OpenGL registries pinned in `yugo.toml`. |

## Next steps

- Learn the architecture in [How Tezhip Works](how-it-works.md).
- Explore shader compilation in [Rumi: The Shader Compiler](rumi.md).
- Run Windows games in [Running Windows Games with Wine](wine-and-games.md).
- Build and run on Linux in [Using Tezhip on Linux](linux.md).
