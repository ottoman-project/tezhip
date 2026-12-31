# Using Tezhip on Linux

On x86-64 Linux, Tezhip runs entirely over **host Vulkan**—talking directly to your NVIDIA, AMD, or Intel Vulkan driver. Because there is no Metal on Linux, the Metal layer is replaced with empty stubs (`tools/metal_crossing.py --absent`), so every frontend automatically opens its Vulkan backend.

You can use Tezhip on Linux in two ways:

1. **Native Linux libraries (`.so`)** for Vulkan, Direct3D 8–12, DXGI, and OpenGL/EGL programs on X11, Wayland, or headless setups.
2. **Windows DLLs under Wine / Bottles**, covered in [Running Windows Games with Wine](wine-and-games.md).

## What Linux supports beyond macOS MoltenVK

On a desktop Linux GPU driver (tested primarily on NVIDIA and Intel drivers), Tezhip's host Vulkan backend unlocks native hardware features that MoltenVK on macOS lacks:

- **Native geometry and tessellation shaders** for Direct3D 11 and Direct3D 12.
- **Stream output / transform feedback** via `VK_EXT_transform_feedback` (enabling real Direct3D 10.0, 10.1, 11.0, and 11.1 feature levels on capable GPUs).
- **Bindless descriptor heaps** via `VK_EXT_descriptor_heap` where offered by the driver.
- **8x MSAA**, logic operations, conservative rasterization, and rasterizer-ordered views where the driver exposes the matching Vulkan extensions.
- **ETC2 / EAC and ASTC texture decoding** via built-in compute shaders (`etc2.comp` / `astc.comp`) on desktop GPUs that do not decode mobile block formats in hardware.
- **Cross-device resource sharing** (`D3D9Ex` / `D3D10` / `D3D11` / `D3D12` and `D3D11On12`) using Vulkan external memory and timeline semaphore file descriptors (`VK_KHR_external_memory_fd`, `VK_KHR_external_semaphore_fd`).

## Building native Linux libraries

The cross-build compiles Yugo objects on a Mac and links the `.so` shared libraries on Linux.

### Step 1: Compile objects on macOS

Follow the [build guide](building.md) through the Release build. The Python compiler driver uses the snapshot in `yugo.local.toml` or finds `yugoc` on `PATH` in live mode. From the Tezhip root, compile the objects and save the test plan and published headers. Use `tar -h` to follow the header directory symlinks into the build cache.

```sh
python3 tools/linux_build.py --objects
"$YUGOC" test --plan --release --frozen '*_vulkan' > build/linux/plan.json
tar -chf build/linux/headers.tar build/release/directx-headers build/release/khronos-headers
```

Copy the Tezhip source and `build/linux/` to Linux. For the link step, supply the matching **x86-64 Linux** Yugo runtime built with `-fPIC` at `build/toolchain/lib/libyugo_runtime.a`. Keep the Mac toolchain and its local settings on the Mac.

### Step 2: Link on Linux

On your x86-64 Linux machine (with `clang`, `lld`, Vulkan headers/loader, and X11/Wayland dev packages installed):

```sh
tar -xf build/linux/headers.tar
python3 tools/linux_build.py --link
```

This links the shared libraries into `build/linux/release/`:

- `libtezhip_vulkan.so` + `TezhipVulkan.json` (Vulkan ICD)
- `libtezhip_d3d12.so`, `libtezhip_d3d11.so`, `libtezhip_d3d10.so`, `libtezhip_d3d9.so`, `libtezhip_d3d8.so`, `libtezhip_dxgi.so`
- `libtezhip_gl.so`
- `libtezhip_shader.so`, `libtezhip_session.so`

With those headers and a native Linux Yugo toolchain on `PATH` or selected in `yugo.local.toml`, run `python3 tools/linux_build.py` directly on Linux to compile and link in one step.

## Presenting to X11, Wayland, or headless windows

On macOS, native programs pass a `CAMetalLayer` to Tezhip. On Linux, [`include/tezhip/linux.h`](../include/tezhip/linux.h) provides a tiny wrapper type called `TezhipWindow` that stands in for it:

- `tezhip_window_xcb(connection, x11_window_id)` — wraps an X11 window (loads `libxcb` dynamically only when used).
- `tezhip_window_wayland(wl_display, wl_surface, width, height)` — wraps a Wayland surface.
- `tezhip_window_headless(width, height)` — presents without a visible window (useful for tests or servers).
- `tezhip_window_resize(window, width, height)` — updates a Wayland or headless window's size.
- `tezhip_window_release(window)` — drops your reference when done.

Pass that `TezhipWindow *` to `tezhip_dxgi_window_from_layer`, its Direct3D 9 / 8 equivalents, or `eglCreateWindowSurface` (which also accepts an X11 window ID directly).

Tezhip's Linux Vulkan driver (`TezhipVulkan.json`) natively exposes `VK_KHR_xcb_surface`, `VK_KHR_xlib_surface`, and `VK_KHR_wayland_surface`, so normal Linux Vulkan apps like `vkcube` work out of the box:

```sh
VK_DRIVER_FILES="$PWD/build/linux/release/TezhipVulkan.json" vkcube
```

### Selecting a GPU

By default on Linux, Tezhip prefers a **discrete GPU** over an integrated GPU when both are present. You can still restrict the visible driver with standard `VK_DRIVER_FILES`.

### Showing the Tezhip overlay logo

Set `TEZHIP_LOGO=/path/to/logo.png` (for example `ottoman_proj.png`) to blend a small PNG badge onto the top right of every presented frame—working across native Linux Vulkan/Direct3D/OpenGL apps and Wine games alike. The badge is blended onto the swapchain image after the app finishes rendering, so the app's own back buffers stay untouched.

## Running the Linux test suite

`tests/linux.py` compiles and runs all of `build.yugo`'s host Vulkan tests on Linux using the `build/linux/plan.json` generated in Step 1:

```sh
python3 tests/linux.py --icd /usr/share/vulkan/icd.d/nvidia_icd.x86_64.json
```

Useful options:

- `--icd FILE` — select your host Vulkan driver manifest (defaults to NVIDIA's standard path; point to Mesa/AMD/Intel ICD JSON on other GPUs).
- `--validate` — inserts the Khronos Vulkan validation layer (with synchronization validation enabled) between Tezhip and your GPU driver.
- `--headless` — run without creating X11 windows. (Without `--headless` or an active `$DISPLAY`, the runner starts a private `Xvfb` automatically.)
- `PATTERN...` — filter which tests to run, e.g. `python3 tests/linux.py 'd3d12_*'`.

## Next steps

- Want to run Windows games on Linux with Wine or Bottles? Read [Running Windows Games with Wine](wine-and-games.md).
- Want to understand how Tezhip's shared command stream and Vulkan backend work? Read [How Tezhip Works](how-it-works.md).
