#!/usr/bin/env python3
"""Tezhip's sample gates: third-party D3D11 and D3D12 sample
apps, built for macOS over tests/samples/compat and run on each target.

  python3 tests/samples/fetch.py                  # once: the pinned sources
  python3 tests/samples/samples.py run            # build, run offscreen on both targets, check
  python3 tests/samples/samples.py run tutorial05 --targets metal
  python3 tests/samples/samples.py show tutorial07 --target vulkan   # on screen, until closed

Each windowed sample renders a fixed number of frames offscreen, with time counting frames, and
its last presented frame is captured (build/samples/<sample>-<target>.ppm). Each capture is
checked against expectations derived by hand from the sample's own scene (checks.py), and the
targets' captures must agree. Console samples are checked by their exit code and output
(build/samples/<sample>-<target>.log).

D3D12 samples (DirectX-Graphics-Samples) run in build/samples/run/<sample>, which links their
assets, with shaders Visual Studio would compile to DXIL compiled there by the pinned DXC
(tests/suites/build_dxc.py).

Needs Tezhip's release build (yugoc build --release) and vkd3d's (tests/suites/build_vkd3d.py), for
D3DCompile."""
import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True  # no __pycache__ beside the sources
import checks  # noqa: E402
import graphics  # noqa: E402
import miniengine  # noqa: E402
import tiledlighting  # noqa: E402

here = Path(__file__).resolve().parent
root = here.parents[1]
third_party = root / "build/third_party"
out = root / "build/samples"
compat = here / "compat"
vkd3d_build = third_party / "vkd3d-build/build"
tutorials = third_party / "directx-sdk-samples/Direct3D11Tutorials"
tutorials10 = third_party / "dx-sdk-samples/C++/Direct3D10/Tutorials"
dxvk_tests = third_party / "dxvk-tests/d3d11"
dxvk9_tests = third_party / "dxvk-tests/d3d9"
imgui = third_party / "imgui"
dx_samples = third_party / "dx-graphics-samples/Samples/Desktop"
dxc = root / "build/deps/dxc/bin/dxc"
tiled = third_party / "tiledlighting11"
wine = third_party / "wine"
generated = out / "generated"
header = root / "include/tezhip/d3d11.h"
suites_tools = root / "tests/suites/tools"
# The SDK's IDL files whose data declarations (constants, enumerators, IIDs) the samples may name
# beyond Tezhip's header, as the external suites take them (tests/suites/suites.py).
SDK_IDL = ["dxgiformat", "dxgicommon", "dxgitype", "d3dcommon", "dxgi", "dxgi1_2", "dxgi1_3", "dxgi1_4", "dxgi1_5", "dxgi1_6",
           "d3d10", "d3d10_1", "d3d11", "d3d11_1", "d3d11_2", "d3d11_3", "d3d11_4", "d3d11sdklayers"]
cxx = os.environ.get("CXX", "c++")
FRAMEWORKS = ["-framework", "Metal", "-framework", "QuartzCore", "-framework", "AppKit", "-framework", "Foundation"]
TARGETS = ["metal", "vulkan"]


def tutorial(number, extra=()):
    """A DirectX SDK tutorial: wWinMain, Windows' 16-bit wchar_t, C++17."""
    folder = tutorials / f"Tutorial{number:02}"
    return {"sources": [folder / f"Tutorial{number:02}.cpp", *[folder / name for name in extra]], "directory": folder,
            "wide": True, "windowed": True, "entry": "wWinMain", "std": "c++17"}


def tutorial10(number):
    """A June 2010 SDK Direct3D 10 tutorial: wWinMain, Windows' 16-bit wchar_t, C++17, over the
    gate's <d3d10.h> and <d3dx10.h> (compat/d3d10.h, compat/d3dx10.h, runtime_d3d10.cpp); its effect compiled by
    vkd3d, then read by Tezhip's effects framework."""
    folder = tutorials10 / f"Tutorial{number:02}"
    return {"sources": [folder / f"Tutorial{number:02}.cpp"], "directory": folder, "wide": True, "windowed": True, "entry": "wWinMain",
            "std": "c++17", "d3d10": True}


def dxvk(name, windowed, entry="WinMain", environment=None):
    """A DXVK test app: WinMain or main, the C library's wchar_t, C++20."""
    return {"sources": [dxvk_tests / f"{name}.cpp"], "directory": dxvk_tests, "wide": False, "windowed": windowed, "entry": entry,
            "std": "c++20", "environment": environment or {}}


def dxvk9(name, environment=None):
    """A DXVK D3D9 test app: WinMain, the C library's wchar_t, C++20; over the gate's <d3d9.h>
    (compat/d3d9.h, runtime_d3d9.cpp), its shaders compiled by vkd3d's D3DCompile."""
    return {"sources": [dxvk9_tests / f"{name}.cpp"], "directory": dxvk9_tests, "wide": False, "windowed": True, "entry": "WinMain",
            "std": "c++20", "environment": environment or {}, "d3d9": True}


def imgui_dx9():
    """Dear ImGui's example_win32_directx9: main, with ImGui and its DX9 and Win32 backends, C++17,
    the C library's wchar_t."""
    sources = [imgui / name for name in ("imgui.cpp", "imgui_draw.cpp", "imgui_tables.cpp", "imgui_widgets.cpp", "imgui_demo.cpp")]
    sources += [imgui / "backends/imgui_impl_dx9.cpp", imgui / "backends/imgui_impl_win32.cpp", imgui / "examples/example_win32_directx9/main.cpp"]
    return {"sources": sources, "directory": imgui / "examples/example_win32_directx9", "wide": False, "windowed": True, "entry": "main",
            "std": "c++17", "environment": {}, "d3d9": True, "includes": [imgui, imgui / "backends"],
            "defines": ["IMGUI_IMPL_WIN32_DISABLE_GAMEPAD"], "run_in": "imgui-dx9", "forget": ["imgui.ini"]}


def d3d12(folder, metal_only=None, frames=None):
    """A DirectX-Graphics-Samples D3D12 app: WinMain, the C library's wchar_t, C++17; its shaders
    compiled by DXC into its run directory, as its project's build steps do (graphics.py).
    `metal_only`: why host Vulkan does not run it; `frames`: its own frame count."""
    directory = dx_samples / folder
    sample = {"sources": sorted(path for path in directory.glob("*.cpp") if path.name != "stdafx.cpp"), "directory": directory,
              "wide": False, "windowed": True, "entry": "WinMain", "std": "c++17", "d3d12": True}
    if metal_only:
        sample["targets"] = ["metal"]
        sample["why"] = metal_only
    if frames:
        sample["frames"] = frames
    return sample


def model_viewer():
    """MiniEngine's ModelViewer (miniengine.py): Microsoft's small game engine drawing the Sponza atrium, its lights
    culled into tiles, ambient occlusion, motion blur, bloom and tone mapping by compute shaders."""
    directory = dx_samples.parents[1] / "MiniEngine/ModelViewer"
    return {"sources": [], "miniengine": True, "directory": directory, "links": ["Sponza", "Textures"], "wide": False, "windowed": True,
            "entry": "wWinMain", "std": "c++17", "d3d12": True, "frames": 30, "targets": ["metal"],
            "why": "root descriptors, which host Vulkan's pipelines refuse"}


def tiled_lighting(settings, alike=None):
    """AMD's TiledLighting11 (tiledlighting.py): the Sponza atrium at 1920 x 1080 with 4x multisampling, its lights culled into
    tiles by compute shaders, by the method and lights that `settings` sets in its GUI (compat/tiledlighting/dxut.h). `alike`: the sample whose frame its own
    must match, but for the deferred method's G-buffer rounding."""
    return {"alike": alike, "sources": [], "tiledlighting": True, "directory": tiled / "tiledlighting11/src", "wide": True, "windowed": True, "entry": "wWinMain",
            "std": "c++17", "run_in": "tiledlighting", "program": "tiledlighting", "environment": {"TEZHIP_SAMPLES_SET": settings}}


SAMPLES = {
    "tutorial01": tutorial(1),
    "tutorial02": tutorial(2),
    "tutorial03": tutorial(3),
    "tutorial04": tutorial(4),
    "tutorial05": tutorial(5),
    "tutorial06": tutorial(6),
    "tutorial07": tutorial(7, ["DDSTextureLoader.cpp"]),
    **{f"d3d10-tutorial{n:02}": tutorial10(n) for n in range(1, 8)},
    # It asks for feature level 11_1 alone: Metal makes it; host Vulkan takes that request as
    # the private level's, as the sample uses nothing of 11_1 beyond the D3D11.1 interfaces (README, "Feature level").
    "dxvk-triangle": dxvk("d3d11_triangle", True, environment={"TEZHIP_SAMPLES_TAKE_11_1": "1"}),
    "dxvk-compute": dxvk("d3d11_compute", True),
    "dxvk-formats": dxvk("d3d11_formats", False),
    "dxgi-adapters": dxvk("dxgi_adapters", False, entry="main"),
    "dxvk-d3d9-triangle": dxvk9("d3d9_triangle"),
    "dxvk-d3d9-present": dxvk9("d3d9_present"),
    "imgui-dx9": imgui_dx9(),
    "hello-window": d3d12("D3D12HelloWorld/src/HelloWindow"),
    "hello-triangle": d3d12("D3D12HelloWorld/src/HelloTriangle"),
    "hello-texture": d3d12("D3D12HelloWorld/src/HelloTexture"),
    "hello-bundles": d3d12("D3D12HelloWorld/src/HelloBundles"),
    "hello-constbuffers": d3d12("D3D12HelloWorld/src/HelloConstBuffers"),
    "hello-framebuffering": d3d12("D3D12HelloWorld/src/HelloFrameBuffering"),
    # Host Vulkan (MoltenVK) has no geometry shaders, which nBodyGravity draws its particles with.
    "nbody-gravity": d3d12("D3D12nBodyGravity/src", metal_only="geometry shaders (MoltenVK has none)"),
    # Its triangles enter from the left: after 160 frames they reach the culled middle half.
    "execute-indirect": d3d12("D3D12ExecuteIndirect/src", frames=160,
                              metal_only="root descriptors, which host Vulkan's pipelines refuse"),
    "predication-queries": d3d12("D3D12PredicationQueries/src", metal_only="predication, which host Vulkan has no kernel for"),
    "multithreading": d3d12("D3D12Multithreading/src"),
    "meshlet-render": d3d12("D3D12MeshShaders/src/MeshletRender", metal_only="mesh shaders (MoltenVK has none)"),
    "miniengine-modelviewer": model_viewer(),
    # Controls: 3 the lights (0 a few with shadows, 1 2,048 without), 4 and 5 Forward+ and tiled deferred, 7 and 8 how many point and spot lights.
    "tiledlighting-forward": tiled_lighting("4=1,8=12"),
    "tiledlighting-deferred": tiled_lighting("5=1,8=12", "tiledlighting-forward"),
    "tiledlighting-forward-many": tiled_lighting("4=1,3=1,7=1024,8=1024"),
    "tiledlighting-deferred-many": tiled_lighting("5=1,3=1,7=1024,8=1024", "tiledlighting-forward-many"),
}

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("command", choices=["build", "run", "show", "how"])
parser.add_argument("samples", nargs="*", metavar="sample", help=f"default: all ({', '.join(SAMPLES)})")
parser.add_argument("--targets", nargs="+", choices=TARGETS, default=TARGETS)
parser.add_argument("--target", choices=TARGETS, default="metal", help="show: the target")
parser.add_argument("--frames", type=int, help="frames rendered: run, before the capture (default 8); show, before quitting "
                    "(default: until the window is closed)")
parser.add_argument("--build", type=Path, default=root / "build/release", help="the directory holding libtezhip_d3d11.dylib")
parser.add_argument("--vulkan-driver", default="/opt/homebrew/opt/molten-vk/etc/vulkan/icd.d/MoltenVK_icd.json")
parser.add_argument("--timeout", type=int, default=120)
args = parser.parse_args()
if unknown := [name for name in args.samples if name not in SAMPLES]:
    parser.error(f"unknown sample {', '.join(unknown)}; choose from {', '.join(SAMPLES)}")
names = args.samples or list(SAMPLES)


def need(path, hint):
    if not path.exists():
        sys.exit(f"samples: {path} is missing: {hint}")


def run(command, **options):
    result = subprocess.run([str(part) for part in command], **options)
    if result.returncode:
        sys.exit(f"samples: {' '.join(str(part) for part in command[:3])} ... failed ({result.returncode})")
    return result


def fresh(target, *sources):
    if not target.exists():
        return False
    built = target.stat().st_mtime
    for source in sources:
        paths = source.rglob("*") if source.is_dir() else [source]
        if any(path.is_file() and path.stat().st_mtime > built for path in paths):
            return False
    return True


def directx_headers():
    """Microsoft's DirectX-Headers, as the build publishes them beside the libraries."""
    return args.build / "directx-headers"


def generated_for(sample):
    return generated / "d3d12" if sample.get("d3d12") else generated


def generate(d3d12=False):
    """The SDK data declarations Tezhip's header and the compat headers leave out, from Wine's IDL
    files (fetched for the external suites) by the suites' generator. D3D12 samples have
    DirectX-Headers' declarations too, which theirs leave out."""
    need(wine / "include/d3d11.idl", "run tests/suites/fetch.py wine")
    folder = generated / "d3d12" if d3d12 else generated
    folder.mkdir(parents=True, exist_ok=True)
    sdk = folder / "tezhip_samples_sdk.h"
    known = [header, compat / "windows.h", compat / "d3dcompiler.h"]
    if d3d12:
        need(directx_headers() / "directx/d3dx12.h", "build Tezhip first (yugoc build --release)")
        known += [root / "include/tezhip/d3d12.h", compat / "tezhip_samples_d3d12.h"]
        known += [directx_headers() / f"directx/{name}.h" for name in ("d3d12", "d3d12sdklayers", "d3dcommon", "dxgicommon", "dxgiformat")]
    idl = [wine / f"include/{name}.idl" for name in SDK_IDL]
    if not fresh(sdk, *known, *idl, suites_tools / "idl_data.py"):
        run([sys.executable, suites_tools / "idl_data.py", "--known", *known, "--idl", *idl, "--codes", wine / "include/winerror.h",
             "--output", sdk], stdout=subprocess.DEVNULL)
        # The generator names its IID macro for the suites; the samples' d3d11.h defines it.
        sdk.write_text(sdk.read_text().replace("TEZHIP_SUITES_SDK_H", "TEZHIP_SAMPLES_SDK_H"))


def d3d12_flags():
    """D3D12 samples: Tezhip's D3D12 header over DirectX-Headers, MSVC's __declspec, and the address
    of a temporary (CD3DX12_RESOURCE_BARRIER::Transition's), which lives to the call's end."""
    return ["-DTEZHIP_SAMPLES_D3D12", "-fdeclspec", "-Wno-address-of-temporary", "-I", root / "include/tezhip/stubs", "-I", directx_headers()]


def common_objects(d3d12=False, d3d9=False, d3d10=False):
    """The runtime and window objects, built once for every sample; for D3D12 samples, the
    runtime's D3D12 part; for D3D9 samples, its D3D9 part; for D3D10 samples, its D3D10 part."""
    objects = []
    sources = [(compat / "runtime.cpp", ["-std=c++17", "-Wall", "-Wextra"], generated), (compat / "window.mm", ["-fobjc-arc", "-Wall"], generated)]
    if d3d9:
        sources.append((compat / "runtime_d3d9.cpp", ["-std=c++17", "-Wall", "-Wextra"], generated))
    if d3d10:
        sources += [(compat / name, ["-std=c++17", "-Wall", "-Wextra", "-fshort-wchar"], generated) for name in ("runtime_d3d10.cpp", "d3dx10.cpp")]
    if d3d12:
        tezhip12 = ["-I", root / "include/tezhip/stubs", "-I", directx_headers()]
        sources.append((compat / "runtime_d3d12.cpp", ["-std=c++17", "-Wall", "-Wextra", *tezhip12], generated / "d3d12"))
        sources.append((compat / "guids_d3d12.c", ["-x", "c", "-std=c17", "-Wall", *tezhip12], generated / "d3d12"))
    for source, flags, headers in sources:
        obj = out / "objects" / (source.name + ".o")
        obj.parent.mkdir(parents=True, exist_ok=True)
        if not fresh(obj, source, compat, generated, header):
            run([cxx, "-c", "-g", *flags, "-I", compat, "-I", headers, "-I", root / "include", source, "-o", obj])
        objects.append(obj)
    return objects


def program(name):
    """A sample's program: its own, or one it shares with others that run it differently."""
    return out / "bin" / SAMPLES[name].get("program", name)


def build(name):
    sample = SAMPLES[name]
    exe = program(name)
    exe.parent.mkdir(parents=True, exist_ok=True)
    library = args.build / "libtezhip_d3d11.dylib"
    need(library, "build Tezhip first (yugoc build --release)")
    need(vkd3d_build / ".libs/libvkd3d-shader.a", "run tests/suites/build_vkd3d.py")
    d3d12 = sample.get("d3d12", False)
    generate()
    if d3d12:
        generate(d3d12=True)
        prepare_run_directory(name)
    d3d9 = sample.get("d3d9", False)
    d3d10 = sample.get("d3d10", False)
    objects = common_objects(d3d12, d3d9, d3d10)
    sources = [*sample["sources"], *([compat / "entry.cpp"] if sample["entry"] != "main" else [])]
    libraries = [library, *([args.build / "libtezhip_d3d12.dylib", args.build / "libtezhip_dxgi.dylib"] if d3d12 else []),
                 *([args.build / "libtezhip_d3d9.dylib", args.build / "libtezhip_dxgi.dylib"] if d3d9 else []),
                 *([args.build / "libtezhip_d3d10.dylib", args.build / "libtezhip_dxgi.dylib"] if d3d10 else [])]
    flags = [f"-std={sample['std']}", "-g", "-w", "-I", compat, "-I", generated_for(sample), "-I", root / "include",
             *(d3d12_flags() if d3d12 else []), "-I", third_party / "directxmath/Inc", "-I", sample["directory"],
             *[part for folder in sample.get("includes", []) for part in ("-I", folder)], *[f"-D{name}" for name in sample.get("defines", [])]]
    if sample["entry"] == "wWinMain":
        flags += ["-DTEZHIP_SAMPLES_WWINMAIN"]
    if sample["wide"]:
        flags += ["-fshort-wchar"]
    else:
        flags += ["-include", compat / "dxvk.h"]
    if sample.get("miniengine"):
        need(dxc, "run tests/suites/build_dxc.py")
        objects = objects + miniengine.objects(sample["directory"].parent, out / "miniengine", dxc, compat, [cxx, "-I", compat / "miniengine", *flags])
    if sample.get("tiledlighting"):
        need(tiled, "run tests/samples/fetch.py tiledlighting11")
        tiledlighting.run_directory(tiled, run_directory(name))
        objects = objects + tiledlighting.objects(tiled, out / "tiledlighting", compat, [cxx, *flags])
    if fresh(exe, *sources, compat, generated, header, *libraries, *objects):
        return exe
    print(f"{name}: building")
    if d3d12:
        compiler = compiler_library()
        shader = ["-L", compiler.parent, "-ltezhip_samples_d3dcompiler", f"-Wl,-rpath,{compiler.parent.resolve()}"]
        tezhip = ["-ltezhip_d3d12", "-ltezhip_dxgi", "-ltezhip_d3d11"]
    else:
        shader = ["-L", vkd3d_build / ".libs", "-lvkd3d-utils", "-lvkd3d-shader", "-lvkd3d-common"]
        tezhip = ["-ltezhip_d3d11", *(["-ltezhip_d3d9", "-ltezhip_dxgi"] if d3d9 else []),
                  *(["-ltezhip_d3d10", "-ltezhip_dxgi"] if d3d10 else [])]
    run([cxx, *flags, *sources, *objects, *shader, "-L", args.build, *tezhip, f"-Wl,-rpath,{args.build.resolve()}", *FRAMEWORKS, "-o", exe])
    return exe


def compiler_library():
    """vkd3d-utils' D3DCompile for D3D12 samples, in a library of the gate's exporting it alone:
    the archive member that holds it defines D3D12CreateDevice and the root signature functions
    too, which must be Tezhip's."""
    library = out / "lib/libtezhip_samples_d3dcompiler.dylib"
    archives = [vkd3d_build / f".libs/lib{name}.a" for name in ("vkd3d-utils", "vkd3d", "vkd3d-shader", "vkd3d-common")]
    if fresh(library, *archives):
        return library
    library.parent.mkdir(parents=True, exist_ok=True)
    exports = ["D3DCompile", "D3DCompile2", "D3DCreateBlob"]
    run([cxx, "-dynamiclib", *[f"-Wl,-u,_{name}" for name in exports], *[f"-Wl,-exported_symbol,_{name}" for name in exports], *archives,
         "-L", "/opt/homebrew/lib", "-lvulkan", "-install_name", "@rpath/libtezhip_samples_d3dcompiler.dylib", "-o", library])
    return library


def run_directory(name):
    """Where a sample runs: a D3D12 sample's run directory (its project folder's place, as Visual
    Studio runs it there: MeshletRender reads ..\\Assets); a folder of its own for one that writes
    files (`run_in`: ImGui's imgui.ini); otherwise its directory."""
    sample = SAMPLES[name]
    if sample.get("run_in"):
        folder = out / "run" / sample["run_in"]
        folder.mkdir(parents=True, exist_ok=True)
        return folder
    return out / "run" / name / sample["directory"].name if sample.get("d3d12") else sample["directory"]


def prepare_run_directory(name):
    """A D3D12 sample's run directory: its directory's files, its assets and its DXIL shaders."""
    sample = SAMPLES[name]
    graphics.prepare(sample["directory"], run_directory(name), dxc, sample.get("links", []))


def environment(target, **extra):
    env = dict(os.environ, TEZHIP_D3D11_TARGET=target, TEZHIP_D3D12_TARGET=target, TEZHIP_D3D9_TARGET=target, **extra)
    if target == "vulkan":
        env["VK_DRIVER_FILES"] = args.vulkan_driver
    return env


def frames_of(name):
    """The frames a run renders: --frames, else the sample's own count, else 8."""
    return args.frames or SAMPLES[name].get("frames", 8)


def run_sample(name, target):
    """Runs the sample offscreen on `target`: a windowed one's capture path, a console one's output;
    or an error."""
    capture = out / f"{name}-{target}.ppm"
    capture.unlink(missing_ok=True)
    for written in SAMPLES[name].get("forget", []):
        (run_directory(name) / written).unlink(missing_ok=True)  # state a run saves, which would steer the next capture
    windowed = SAMPLES[name]["windowed"]
    env = environment(target, TEZHIP_SAMPLES_FRAMES=str(frames_of(name)), **({"TEZHIP_SAMPLES_CAPTURE": str(capture)} if windowed else {}),
                      **SAMPLES[name].get("environment", {}))
    try:
        result = subprocess.run([str(program(name))], cwd=run_directory(name), env=env, capture_output=True, text=True,
                                timeout=args.timeout)
    except subprocess.TimeoutExpired:
        return None, f"timed out after {args.timeout} s"
    log = out / f"{name}-{target}.log"
    log.write_text(result.stdout + result.stderr)
    if result.returncode:
        tail = (result.stdout + result.stderr).strip().splitlines()[-3:]
        return None, f"exit code {result.returncode}: " + " | ".join(tail)
    return (capture if windowed else result.stdout), None


if args.command == "show":
    for name in names:
        exe = build(name)
        extra = {"TEZHIP_SAMPLES_FRAMES": str(args.frames)} if args.frames else {}
        subprocess.run([str(exe)], cwd=run_directory(name),
                       env=environment(args.target, TEZHIP_SAMPLES_WINDOW="1", **extra, **SAMPLES[name].get("environment", {})))
    sys.exit(0)

if args.command == "how":  # how a built sample is run, for tests/perf/frame.py
    print(json.dumps({name: [str(program(name)), str(run_directory(name)), SAMPLES[name].get("environment", {})] for name in names}))
    sys.exit(0)

for name in names:
    build(name)
if args.command == "build":
    sys.exit(0)

failures = 0
kept = {}  # the captures of samples others are compared to
for name in names:
    captures = {}
    for target in args.targets:
        if target not in SAMPLES[name].get("targets", TARGETS):
            print(f"{name} {target}: not run ({SAMPLES[name]['why']})")
            continue
        capture, error = run_sample(name, target)
        if error:
            print(f"{name} {target}: FAIL: {error}")
            failures += 1
            continue
        if not SAMPLES[name]["windowed"]:
            problems = checks.check_output(name, capture, target)
            print(f"{name} {target}: " + ("FAIL" if problems else "ok"))
            for problem in problems:
                print(f"  {problem}")
            failures += 1 if problems else 0
            continue
        image = checks.read_ppm(capture)
        problems = checks.check(name, image, frames_of(name), SAMPLES[name]["directory"])
        if problems:
            failures += 1
            print(f"{name} {target}: FAIL")
            for problem in problems:
                print(f"  {problem}")
        else:
            print(f"{name} {target}: ok")
        captures[target] = image
        if any(sample.get("alike") == name for sample in SAMPLES.values()):
            kept[name, target] = image
        other = kept.get((SAMPLES[name].get("alike"), target))
        difference = other and checks.compare(image, other, 8)
        if difference:
            failures += 1
            print(f"{name} {target}: unlike {SAMPLES[name]['alike']}: {difference}")
    if len(captures) == 2:
        difference = checks.compare(captures["metal"], captures["vulkan"])
        if difference:
            failures += 1
            print(f"{name}: targets disagree: {difference}")
print(f"samples: {failures} failure(s)")
sys.exit(1 if failures else 0)
