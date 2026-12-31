# Tezhip's sample gates

Third-party D3D11, D3D12 and D3D9 sample apps, written for Windows, built for macOS over a small compatibility layer and run against Tezhip's libraries on each target (docs/d3d11.md, D9; docs/d3d12.md, E13; docs/d3d9.md, F9). Beside them, OpenGL ES 2.0 apps built with GLFW and SDL over Tezhip's EGL (below, "OpenGL ES"). They are the final gate beside Tezhip's own tests and the external suites (`tests/suites`).

## D3D11

- **DirectX SDK tutorials 01 to 07** (walbourn/directx-sdk-samples, MIT), with DirectXMath (MIT): clears, a triangle, shaders compiled from files, constant buffers, depth, lighting, a texture from a DDS file.
- **DXVK's D3D11 test apps** (doitsujin/dxvk-tests, zlib), but D3D11On12, tiled resources and video:
  - d3d11-triangle: a waitable flip-model swap chain of R10G10B10A2, color spaces, dynamic constant buffers;
  - d3d11-compute: a compute shader writing the back buffer through a UAV;
  - d3d11-formats: the device's feature and format answers;
  - dxgi-adapters: adapters and outputs.

## D3D12

DirectX-Graphics-Samples (microsoft/DirectX-Graphics-Samples, MIT) at a pinned commit, their shaders compiled to DXIL by the pinned DXC as their projects do:

- **HelloWorld:** HelloWindow (a clear), HelloTriangle, HelloTexture (a generated checkerboard, point-sampled), HelloBundles, HelloConstBuffers (a moving offset) and HelloFrameBuffering (three frames in flight).
- **nBodyGravity:** particles simulated by compute shaders on threads of their own, each with a compute queue and shared fences, drawn as point sprites by a geometry shader; enhanced barriers at the frame's end.
- **ExecuteIndirect:** a compute shader appends the commands of triangles in the middle half (a UAV counter), which ExecuteIndirect draws with a root CBV a command and the counter as the count, through a scissor of that half.
- **PredicationQueries:** a binary occlusion query of the far quad's bounds, resolved into a buffer that predicates the far quad in the next frame.
- **MeshletRender:** a dragon drawn by a mesh shader, each meshlet its own color.
- **Multithreading:** a textured, normal-mapped room of 1,000 draws a frame, lit by three lights with a shadow map, its shadow and scene passes each recorded by three threads into command lists of their own. Both targets run it; `tests/perf/frame.py` measures it.
- **MiniEngine's ModelViewer:** the Sponza atrium with tiled lights and shadows, ambient occlusion, temporal and post effects, most of them compute shaders. `tests/perf/frame.py` measures it too.
- **AMD's TiledLighting11:** Direct3D 11's heavy sample, the Sponza atrium at 1920 x 1080 with 4x multisampling, its lights culled into tiles by compute shaders. It runs four ways: Forward+ and tiled deferred, each with 24 shadowed lights and with 2,048 plain ones.
  - Its window, GUI and shader cache are a stand-in (`compat/tiledlighting`); the mesh loader, camera, DDS loader and GPU timers are DXUT's and AMD's own sources, adapted by `tiledlighting.py`.
  - The shadowed frames are held against AMD's own capture, the "many" ones against each other: both methods light alike.
  - `TEZHIP_SAMPLES_TEXT=1` puts the sample's own GPU times into its log. `tests/perf/frame.py` measures it too.
  - Two of its shaders are changed for vkd3d 2.1 (see `tiledlighting.py`), and its virtual point lights are off: they need IncrementCounter, which vkd3d's HLSL lacks.

Host Vulkan runs the HelloWorld samples. The others need what it doesn't have, and the gate runs them on Metal alone: geometry shaders and mesh shaders (MoltenVK has neither), root descriptors (host Vulkan's pipelines refuse them), and predication (host Vulkan has no kernel for it).

## D3D9

- **DXVK's D3D9 test apps** (doitsujin/dxvk-tests, zlib): d3d9-triangle (a 9Ex device reset to the window's size, NULL render targets, DXT textures, StretchRect and UpdateTexture, depth and alpha tests, shaders from D3DCompile). d3d9-present (a clear a frame presented into the next 64x64 square of the window, the rest kept). d3d9-nv12 (NV12) is not taken: Tezhip offers no NV12.
- **Dear ImGui's example_win32_directx9** (ocornut/imgui, MIT) with its DX9 and Win32 backends: fixed function, a font atlas, DISCARD buffers, scissor rects, a state block each frame. Checked by properties (its windows' style colours, text, the clear color around them); on screen it takes the mouse and keys.

## D3D10

- **The June 2010 SDK's Direct3D 10 tutorials 01 to 07** (microsoft/DirectX-SDK-Samples, MIT; docs/d3d10.md, H10). They are D3D11's tutorials' scenes, written against Direct3D 10 and its effects framework, with D3DX10's math and loaders:
  - clears, a triangle, shaders from an effect file, constant buffers through effect variables, depth, lighting, a texture from a DDS file;
  - every draw goes through an effect pass's Apply.
- **Not taken:** the SDK's Tutorial13 (a geometry shader), HLSLWithoutFX10 and DDSWithoutD3DX. They are built on DXUT, the SDK's Windows framework (its GUI, cameras, settings dialogs and meshes), which the gate does not provide.

## OpenGL ES

Third-party OpenGL ES 2.0 apps built for macOS with the toolkits apps use, each opening EGL as it does on macOS (`libEGL.dylib` by path, its window's backing layer as the native window), over Tezhip's libEGL and libGLESv2 (docs/gl.md, G4). `gl.py` builds and runs them; `fetch.py` pins their sources.

- **glfw-triangle:** GLFW 3.5.1's `examples/triangle-opengles.c` (zlib), its triangle turning with GLFW's clock.
- **imgui-glfw:** Dear ImGui's `example_glfw_opengl3` with its GLFW and OpenGL 3 backends in their OpenGL ES 2.0 mode (`IMGUI_IMPL_OPENGL_ES2`, GLSL 100): the demo windows over the clear color.
- **sdl-testgles2:** SDL 3.4.20's `test/testgles2.c` (zlib), a cube turning by its frames, through SDL's EGL path on Cocoa. The test enables itself only on iOS, Android, Emscripten, Windows and Linux (`HAVE_OPENGLES2`) and is a stub elsewhere, so `gl.py` builds it with that defined.
- **learnopengl-gl4:** LearnOpenGL's five guest programs for OpenGL 4.1 to 4.5 (docs/gl.md, G11e): weighted transparency, cascaded shadows, tessellated terrain, objects by name and a compute shader. The two for 4.1 are compared with the same program over Apple's OpenGL, on Metal alone (they need geometry and tessellation stages); the others with the image they compute.
- **mesa-demos:** 266 small programs for OpenGL 1 and 2 (docs/gl.md, G12): the OpenGL Programming Guide's examples and Mesa's trivial programs and demos, built with Mesa's GLU and the harness's own GLUT over GLFW (`gl/glut.c`; `gl/glut/png.h` reads their pictures by ImageIO). Each program's fourth frame over Tezhip's compatibility profile is compared with the same over Apple's OpenGL 2.1: at most 1% of the pixels may be more than 12 apart, and what `select`, `feedback` and three others print must agree. `gl.py`'s `DEMOS_DEVIATIONS` has the programs that differ, each with its reason; three that Apple's OpenGL cannot run are compared between the targets. `--only PATTERN...` picks programs, `--jobs N` runs several at once.
- **glfw-classic:** five of GLFW's examples written for OpenGL 1 and Dear ImGui's OpenGL 2 example (docs/gl.md, G12), each captured over Tezhip's compatibility profile and over Apple's OpenGL 2.1: `gears` (lit display lists), `boing` (`glBegin`), `wave` (client arrays), `splitview` (scissored views, wireframe and solid) `particles` (textures, fog, a second thread's physics) and `imgui` (`glPushAttrib` around client arrays, scissored). At most 1% of the pixels may be more than 12 apart. On host Vulkan `splitview`'s wireframe views are a recorded deviation (smooth lines are drawn aliased there); its solid view must match. `particles` races its own physics thread, so a pair that differs is captured once more.

How they run:

- **EGL.** The samples load `gl/capture.c`'s `libEGL.dylib`, which re-exports Tezhip's and counts frames in `eglSwapBuffers`: at frame `TEZHIP_SAMPLES_FRAMES` (8) it reads the back buffer into `TEZHIP_SAMPLES_CAPTURE` before presenting, and ends the process. GLFW is built with its path (`_GLFW_EGL_LIBRARY`) and Tezhip's libGLESv2's (`_GLFW_GLESV2_LIBRARY`); SDL takes them from `SDL_EGL_LIBRARY` and `SDL_OPENGL_LIBRARY`. Headers are Khronos's, which Tezhip's build publishes as `khronos-headers`.
- **GLFW.** `gl/glfw_sample.h` is included before each GLFW sample's source: windows ask for EGL contexts (GLFW's native contexts are Apple's GL, without OpenGL ES), capture runs' windows are hidden, and `glfwGetTime` counts frames (16 ms each from 1 s), so captures do not depend on speed. `std::random_device` gives the same numbers each run, so that two runs of a randomly placed scene can be compared. SDL's window is hidden by `--hidden`.
- **Checks.** Each capture is checked against the sample's scene: the triangle's corners and centroid where its rotation at the captured frame puts them; ImGui's clear color, a window's blue title bar, light text and dark background; the cube's faces in the middle and the clear color in the corners. The two targets' captures must agree (within 2, all but 0.1% of the pixels). The captures read the back buffer: presentation is the window tests' (`tests/gl/window.c`) and `show`'s.

```sh
python3 tests/samples/fetch.py imgui glfw sdl learnopengl mesa-demos mesa-glu
build/toolchain/bin/yugoc build --release
python3 tests/samples/gl.py run [sample...] [--targets metal vulkan] [--frames N]
python3 tests/samples/gl.py show glfw-triangle [--target vulkan] [--frames N]
```

## Building and running

```sh
python3 tests/samples/fetch.py              # pinned sources, into build/third_party
python3 tests/suites/fetch.py wine          # Wine's IDL files, for the SDK data the samples name
python3 tests/suites/build_vkd3d.py         # vkd3d's libraries, for D3DCompile
python3 tests/suites/build_dxc.py           # DXC, for the D3D12 samples' shaders
build/toolchain/bin/yugoc build --release
python3 tests/samples/samples.py run [sample...] [--targets metal vulkan] [--frames N]
python3 tests/samples/samples.py show tutorial07 [--target vulkan] [--frames N]
```

`run` builds each sample (`build/samples/bin`), runs it offscreen on each target, captures a windowed one's last presented frame (`build/samples/<sample>-<target>.ppm`, with the run's log beside it) and checks it. A console sample (d3d11-formats, dxgi-adapters) is checked by its exit code and output. `show` runs one in a window on screen, until the window is closed or for `--frames` frames, for a look by eye.

## How a sample runs

- **Compatibility layer** (`compat/`). `windows.h` declares the little of Win32 the samples use, over Tezhip's header's base types; `runtime.cpp` implements it and `window.mm` makes the windows. The D3D and DXGI headers are Tezhip's header, with its C++ interfaces. `d3dcompiler.h` compiles HLSL with vkd3d-utils' `D3DCompile` (test tooling only). The SDK's other data declarations (constants, enumerators, IIDs) come from Wine's IDL files through the external suites' generator, `tests/suites/tools/idl_data.py`.
- **Windows.** A window is a Tezhip window token (`tezhip_d3d11_window_from_layer`) over a CAMetalLayer, offscreen or in an NSWindow on screen, of the size the sample asks for, with no frame.
- **Wide strings.** The tutorials build with `-fshort-wchar`, so `wchar_t` is `WCHAR` as on Windows (Tezhip's header makes `WCHAR` `wchar_t` in C++ when it is 16 bits). DXVK's apps build without it, since their `std::wstring` needs the C library's width; there `WCHAR` stays a 16-bit integer. The Win32 functions take `wchar_t` strings either way.
- **Feature level.** As in the external suites, a device request whose list holds 11_1 or 11_0 goes to Tezhip as it is on Metal, which makes the first level of it it offers (11_1 and 11_0 among them: docs/d3d11.md, S and L5). On host Vulkan, a request holding 11_0 makes a device at Tezhip's private level, reported as 11_0.
  - One exception on host Vulkan: d3d11-triangle asks for 11_1 alone, while using nothing of 11_1 beyond the D3D11.1 interfaces Tezhip has. Its run sets `TEZHIP_SAMPLES_TAKE_11_1=1`, which takes 11_1 as the private level there. On Metal it gets a real 11_1 device.
- **The display.** As an embedder does, the runtime describes one output to Tezhip (`tezhip_d3d11_set_outputs`): 1920x1080, with 1280x720 and 1920x1080 modes at 60 Hz in B8G8R8A8, R8G8B8A8 and R10G10B10A2.
- **Tezhip's handles.** `WaitForSingleObject` and `CloseHandle` on a waitable swap chain's object go to `tezhip_d3d11_wait_handle` and `tezhip_d3d11_close_handle`. Any other handle is a file.
- **DXVK's apps** build as C++20 with `compat/dxvk.h` included first; it renames their own `strlcpy`, which macOS's C library also declares.
- **Time.** Offscreen, `GetTickCount64` and `QueryPerformanceCounter` count frames, 16 ms each from 1 s at the first frame, so a capture does not depend on speed. (From 1 s, not 0: the tutorials take a start time of 0 for none yet.) On screen they are the real clock.
- **Capture.** After the last frame, the runtime waits for the device through an event query (presents included), reads the window's last presented drawable and quits through `WM_QUIT`. A run that ends before its capture fails.

### D3D9 samples

- **Headers.** The gate's `d3d9.h` includes Tezhip's and makes `Direct3DCreate9` and `Direct3DCreate9Ex` the runtime's (`compat/runtime_d3d9.cpp`): their objects' vtables are copies with `CreateDevice` and `CreateDeviceEx` noting the device made, and a capture waits for that device's work through an event query (`tezhip_samples_wait_d3d9`, an empty weak function in the other samples).
- **Checks.** Direct3D 9 puts pixel centers at whole coordinates: references draw with `pixel_offset` 0.5, and where edges cross pixel centers exactly, with vertices snapped to 1/256 of a pixel and the top-left rule's ties (`snap`, `tie`).

### D3D10 samples

- **Headers.** The gate's `d3d10.h` includes Tezhip's and makes `D3D10CreateDeviceAndSwapChain` the runtime's (`compat/runtime_d3d10.cpp`). It asks for Tezhip's private level standing for 10_0 (`TEZHIP_D3D10_CREATE_DEVICE_PRIVATE`) until Tezhip reports 10_0 (docs/d3d10.md, H9), as the external suites do. It notes the device's D3D11 face, whose work a capture waits for (`tezhip_samples_note_device`).
- **D3DX10** (`compat/d3dx10.h`), test tooling for what the tutorials take of it:
  - `D3DX10CreateEffectFromFile` compiles the file with vkd3d's compiler (fx_4_0, at d3dcompiler 39's behaviour, the version the June 2010 SDK's D3DX10 used), then hands it to Tezhip's `D3D10CreateEffectFromMemory`.
  - `D3DX10CreateShaderResourceViewFromFile` reads a DDS of 32-bit RGB(A) pixels, its first level alone, as the D3D11 gate's Tutorial07 loads it. D3DX10 would make a mip chain; one level keeps the check to level 0.
  - The math is D3DXVECTOR2 to 4 and D3DXMATRIX (row-major, row vectors) with the functions the tutorials call. `D3DXVECTOR3` takes a `D3DXVECTOR4` directly: Tutorial06's `D3DXVECTOR3 v = vector4 * 5.0f` is one user conversion to MSVC, two to C++.

### D3D12 samples

- **Headers.** `windows.h` includes Tezhip's `d3d12.h` (DirectX-Headers, published beside the libraries in `build/release/directx-headers`) first, and at its end `compat/tezhip_samples_d3d12.h`: `__uuidof` for DirectX-Headers' interfaces, d3dx12 (its state object helpers left out), Win32's process heap and GUID comparisons, the secure CRT's formatting, `GetModuleFileName`, `CommandLineToArgvW` and MSVC's library extensions the samples use (`std::exception` with a message, `std::ifstream` of a wide path). `D3D12CreateDevice` takes 11_0 as Tezhip's private level. The Agility SDK's `include/d3dx12/d3dx12.h`, `d3dx12.h`, `wrl.h` (`ComPtr`, `Wrappers::FileHandle`), `shellapi.h` and `pix3.h` (markers that mark nothing) forward to these.
- **Wide strings.** The samples keep paths and titles in `std::wstring`, which needs the C library's `wchar_t` (libc++'s compiled `std::wstring` assumes it), so they build without `-fshort-wchar`. Tezhip's and DirectX-Headers' structures keep their UTF-16 `WCHAR`; past the headers, `WCHAR` and its pointers name `wchar_t`, as the samples' own code expects.
- **MSVC's spellings.** `-fdeclspec` keeps `__declspec(align(n))` (a constant buffer's size), with `_declspec` as its alias. `L#x` (wide stringizing in `NAME_D3D12_OBJECT`) is MSVC's alone: `L` names nothing, and the narrow names it leaves go to an empty `SetName` (release builds name nothing). The address of a temporary (`CD3DX12_RESOURCE_BARRIER::Transition`'s) is allowed, as it lives to the call's end.
- **Libraries.** The samples link libtezhip_d3d12, libtezhip_dxgi and libtezhip_d3d11 (for the windows and the display). vkd3d-utils' `D3DCompile` comes from a library of the gate's exporting it alone (`build/samples/lib`): its archive member also defines `D3D12CreateDevice` and the root signature functions, which must be Tezhip's. `compat/guids_d3d12.c` defines DirectX-Headers' IIDs, as `dxguid.lib` does.
- **Windows and frames.** D3D12 samples draw in `WM_PAINT`. Their windows get one whenever no other message waits, a frame each; `WM_CREATE` carries the creation parameter (`GWLP_USERDATA` keeps it). After the last frame the sample quits, waits for its GPU work and returns; its capture is taken then.
- **Events and threads.** `CreateEvent`, `SetEvent`, `CreateThread` (suspended or not), `WaitForSingleObject(Ex)` and `WaitForMultipleObjects` are the runtime's own, and Tezhip signals fence and frame-latency events through them (`runtime_d3d12.cpp` sets D3D12's and DXGI's event signals).
- **Run directories.** A D3D12 sample runs in `build/samples/run/<sample>/<project folder>`: links to its files, beside links to its project folder's siblings (MeshletRender reads `..\Assets`), with its DXIL shaders compiled there from its project's Release build steps. Windows' path separators read as macOS's.
- **Frames.** Eight, as for D3D11, but ExecuteIndirect's 160: its triangles enter from the left and reach the culled middle half only then.

## Checks

Each capture is compared with its scene rendered by `checks.py`, a small reference rasterizer that follows D3D11's rules: pixel centers, clockwise front faces with back faces culled, LESS depth, perspective-correct attributes, round-to-nearest UNORM. Each scene is taken from the sample's own source: vertices, indices, matrices, shaders, and the time of the captured frame.

- A capture passes when every pixel is within 2 of the reference, except at most 16 (a pixel center on an edge may tip either way).
- The two targets' captures must also agree with each other.
- **DXVK's apps.**
  - d3d11-compute's capture must be its checkerboard exactly.
  - d3d11-triangle's must be its triangles: brightnesses tone-mapped as its shader does, stored in its 10-bit buffer.
  - dxgi-adapters must show the one adapter and the described display with its modes.
  - d3d11-formats must show FL 11_0's required support for a few formats.
- **Tutorial 07's texture has one level.** The tutorial loads it without a context, so DDSTextureLoader cannot generate its mips, on Windows as here.
- **The D3D10 tutorials** are checked as the D3D11 ones, with their own scene details:
  - clear color (0, 0.125, 0.3);
  - near plane 0.1;
  - Tutorial05's eye (0, 1, -10) and field of view (pi/4);
  - Tutorial07's texture coordinates ((0, 0) to (1, 1) on every face).
- **D3D12 samples.**
  - The HelloWorld samples and PredicationQueries are rendered by the reference, with their offsets moved in single precision a frame. PredicationQueries' near quad hides the far quad's bounds from the start, so the far quad is predicated away in every frame (the first by its result buffer's zeros).
  - nBodyGravity's particles move on threads of their own, so their frame is not fixed: the check asks for its clear color over most of the frame and bright particles both left and right of the center.
  - MeshletRender's dragon is checked by its extent and its many colors, and a center that isn't the clear color.
  - ExecuteIndirect's capture must have triangles inside the culling scissor and nothing outside it.
