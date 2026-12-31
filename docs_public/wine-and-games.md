# Running Windows Games with Wine

Tezhip can build standard Windows DLLs (`d3d12.dll`, `d3d11.dll`, `d3d10.dll`, `d3d9.dll`, `d3d8.dll`, `dxgi.dll`, and `opengl32.dll`) so unmodified **64-bit and 32-bit Windows games** run under **unmodified Wine**:

- **On macOS (Apple Silicon)**: Windows Direct3D 8–12 and OpenGL games run directly on **Apple Metal** (under Rosetta 2 + Wine).
- **On Linux (x86-64)**: Windows Direct3D 8–12 and OpenGL games run on **host Vulkan** through Wine's `vulkan-1.dll`—either standalone or plugged straight into **[Bottles](https://usebottles.com)**.

> **Note**: Direct3D 12 is 64-bit only. Direct3D 8, 9, 10, 11, and OpenGL work for both 64-bit and 32-bit Windows programs.

## How it works under the hood

### On macOS (Wine → Metal)

Tezhip compiles the exact same Yugo frontend and command-recording code twice:

1. The **Windows DLLs** (`d3d11.dll`, `d3d12.dll`, `d3d9.dll`, `opengl32.dll`, etc.) are compiled for `x86_64-windows`, so the game calls them directly just like Microsoft's DLLs.
2. The **Metal layer** (`tezhip_metal.dylib`) is compiled for `x86_64-macos` and loaded by Wine into the *same process*.

Because both sides share one address space, `Map()` / `Lock()` hands the game Metal's own memory directly—no extra copies. Even better, draw-call recording happens completely on the Windows side; only finished command batches cross Wine's Unix-call boundary into macOS Metal.

### On Linux (Wine → Vulkan)

On Linux, the setup is even simpler: Tezhip compiles the Vulkan backend right inside the Windows DLLs, which call Wine's own `vulkan-1.dll` (the same approach DXVK and vkd3d-proton use). Nothing needs to live outside the DLLs.

### How 32-bit games work

Modern Wine runs 32-bit Windows programs inside a 64-bit host process (`wow64`). Instead of maintaining a separate 32-bit graphics engine, Tezhip puts a thin 32-bit stub DLL in front of its 64-bit engine (`tezhip_d3d64.dll` / `tezhip_gl64.dll`):

- Mapped GPU buffers and COM objects are placed **below 4 GB** so 32-bit pointers can access them directly.
- Cheap state-setting calls (`SetRenderState`, shader binds, constant updates, etc.) are queued into a shared buffer on the 32-bit side and replayed together in one batch on the next call that needs a real answer—cutting out thousands of 32-to-64-bit mode switches per frame.

---

## Building the Wine DLLs

Before running `tools/wine_build.py`, make sure you have:

1. Built Tezhip once on macOS (`"$YUGOC" build --release --frozen`), which prepares `build/release/directx-headers`.
2. Selected a Yugo toolchain with Windows runtimes. Put its `yugoc` on `PATH` or select a snapshot in `yugo.local.toml` as described in [Building and Installing Tezhip](building.md).
3. Installed Homebrew's `llvm` package (`brew install llvm`) for `lld-link` and `llvm-dlltool`.

Then build the DLLs:

```sh
# For Wine on macOS (Metal backend) -> build/wine/release/ (and x86/ for 32-bit games)
python3 tools/wine_build.py

# For Wine on Linux (Vulkan backend) -> build/wine-vulkan/release/ (and x86/ for 32-bit games)
python3 tools/wine_build.py --vulkan
```

The build runs independent targets in parallel and typically finishes in under a minute.

---

## Running a game on macOS (Metal)

### Option 1: Using `tools/wine_play.py` (Direct3D 11, 64-bit)

Make an APFS clone of your game folder so you never modify the original install (takes zero extra disk space on macOS):

```sh
cp -Rc /path/to/MyGame build/wine/games/MyGame
```

Run it with `tools/wine_play.py`:

```sh
TEZHIP_WINE=/path/to/wine/bin/wine \
  python3 tools/wine_play.py --logo build/wine/games/MyGame/Game.exe
```

`--logo` overlays a small badge (`ottoman_proj.png`, or pass `--logo=/path/to/your.png`) in the top-right corner of the game window so you can tell at a glance that Tezhip is rendering it. The badge sits in a separate Core Animation layer, so the game's own screenshots are unaffected.

### Option 2: Manual drop-in (any API, 64-bit or 32-bit)

Copy the matching DLLs beside the game's `.exe`, and tell Wine to load them instead of its built-in versions via `WINEDLLOVERRIDES`.

**For 64-bit games** (files from `build/wine/release/`):

- **Direct3D 12**: copy `d3d12.dll`, `d3d11.dll`, `dxgi.dll`, `tezhip_shader.dll`, `tezhip_metal.dylib`
  - `WINEDLLOVERRIDES="d3d12,d3d11,dxgi=n"`
- **Direct3D 11**: copy `d3d11.dll`, `dxgi.dll`, `tezhip_shader.dll`, `tezhip_metal.dylib`
  - `WINEDLLOVERRIDES="d3d11,dxgi=n"`
- **Direct3D 10**: copy `d3d10.dll`, `d3d10_1.dll`, `d3d10core.dll`, `d3d11.dll`, `dxgi.dll`, `tezhip_shader.dll`, `tezhip_metal.dylib`
  - `WINEDLLOVERRIDES="d3d10,d3d10_1,d3d10core,d3d11,dxgi=n"`
- **Direct3D 9 or 8**: copy `d3d9.dll` (or `d3d8.dll`), `dxgi.dll`, `tezhip_shader.dll`, `tezhip_metal.dylib`
  - `WINEDLLOVERRIDES="d3d9,dxgi=n"` (or `d3d8,dxgi=n`)
- **OpenGL**: copy `opengl32.dll`, `tezhip_shader.dll`, `tezhip_metal.dylib`
  - `WINEDLLOVERRIDES="opengl32=n"`

**For 32-bit games** (files from `build/wine/release/x86/`):

- **Direct3D 8–11**: copy the API's DLL(s) (`d3d8.dll`, `d3d9.dll`, `d3d10*.dll`, `d3d11.dll`, `dxgi.dll`) plus `tezhip_d3d64.dll`, `tezhip_shader64.dll`, and `tezhip_metal.dylib`.
- **OpenGL**: copy `opengl32.dll`, `tezhip_gl64.dll`, `tezhip_shader64.dll`, and `tezhip_metal.dylib`.

### Handy environment variables

| Variable | What it does |
| --- | --- |
| `TEZHIP_LOGO=/path/to/logo.png` | Draws a small PNG overlay at the top right of every Tezhip window (macOS and Linux). |
| `TEZHIP_D3D11_DEFER_SHADERS=1` | Delays Metal compilation of D3D11 pixel and compute shaders until first draw—very helpful for games like *Final Fantasy XIV* that create thousands of shaders at startup. |
| `TEZHIP_DXGI_TRACE=1` | Logs swap chain creation, resizes, and dimensions to help debug window-sizing issues. |
| `TEZHIP_D3D9_SYNC=1` | Logs D3D9 submit/present/wait timings (can be paired with `tools/d3d9_watch.py` to sample stalls). |
| `TEZHIP_GL_UNFINISHED=1` | Enables OpenGL 3.x/4.x features on the host Vulkan target (not needed on Metal). |

---

## Running games on Linux (Wine and Bottles)

After building `build/wine-vulkan/release` (on a Mac) and copying the tree to Linux, `tools/linux_play.py` automates everything—detecting whether a game is 32-bit or 64-bit, backing up any existing DLLs as `NAME.dll.before-tezhip`, and cleanly undoing changes on request.

You can symlink it to `~/.local/bin/tezhip` for convenience:

```sh
ln -s "$PWD/tools/linux_play.py" ~/.local/bin/tezhip
```

### Run a game directly

```sh
tezhip /path/to/Game.exe               # Direct3D game (32-bit or 64-bit)
tezhip --gl /path/to/OpenGLGame.exe    # OpenGL game
tezhip --no-logo /path/to/Game.exe     # Hide the top-right logo overlay
tezhip --remove /path/to/Game.exe      # Remove Tezhip DLLs and restore originals
```

Running `tezhip` with no arguments opens a file picker window (`zenity`) to choose the `.exe`.

### Integrate with Bottles (Flatpak)

Close Bottles first (Bottles rewrites its config files from memory while open), then choose either per-game or whole-bottle mode:

**Single game in a bottle:**

```sh
tezhip --bottles /path/to/Game.exe
# Undo later:
tezhip --remove /path/to/Game.exe
```

**Every Direct3D game in a bottle:**

```sh
tezhip --whole-bottle                   # List your bottles
tezhip --whole-bottle MyBottle          # Replace DXVK/VKD3D in MyBottle with Tezhip
tezhip --dxvk /path/to/OneGame.exe      # Put one specific game back on DXVK
tezhip --remove --whole-bottle MyBottle # Restore the bottle completely
```

> **Re-run after updating Tezhip**: Whenever you rebuild `build/wine-vulkan/release`, re-run `tezhip --bottles` or `tezhip --whole-bottle` to refresh the installed DLLs.
>
> **Bottle runner note**: Bottles' `--whole-bottle` mode requires a 64-bit bottle using a non-Proton Wine runner that supports `WINEARCH=wow64` (such as `soda-11.0-10` or Wine 10.2+).
