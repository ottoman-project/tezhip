#!/usr/bin/env python3
"""The sample gate's Direct3D 11 and 10 programs as Windows programs under Wine: their own
sources against real Windows headers (llvm-mingw's), on the DLLs tools/wine_build.py made, their last
frame held against the same expectations as on macOS (tests/samples/checks.py).

  python3 tests/samples/fetch.py                       # once: the sources and llvm-mingw
  TEZHIP_WINE=/path/to/bin/wine tests/wine/samples.py run [tutorial05 ...]
  tests/wine/samples.py run --x86                      # as 32-bit programs, on the 32-bit DLLs
  tests/wine/samples.py show tutorial07                # until its window is closed
  tests/wine/samples.py time tutorial07 --frames 600   # unpaced, ms a frame
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import toolchain  # noqa: E402

sys.path.insert(0, str(ROOT / "tests/samples"))
import checks  # noqa: E402
import graphics  # noqa: E402
import tiledlighting  # noqa: E402

THIRD = ROOT / "build/third_party"
MINGW, MINGW32 = (THIRD / f"llvm-mingw/bin/{kind}-w64-mingw32-clang++" for kind in ("x86_64", "i686"))
TUTORIALS = THIRD / "directx-sdk-samples/Direct3D11Tutorials"


def tutorial(number, *extra):
    folder = TUTORIALS / f"Tutorial{number:02}"
    return {"sources": [folder / f"Tutorial{number:02}.cpp", *(folder / name for name in extra)], "directory": folder}


TUTORIALS10 = THIRD / "dx-sdk-samples/C++/Direct3D10/Tutorials"


def tutorial10(number):
    folder = TUTORIALS10 / f"Tutorial{number:02}"
    return {"sources": [folder / f"Tutorial{number:02}.cpp", ROOT / "tests/samples/compat/d3dx10.cpp"], "directory": folder}


SAMPLES = {**{f"tutorial{n:02}": tutorial(n) for n in range(1, 7)}, "tutorial07": tutorial(7, "DDSTextureLoader.cpp"), **{f"d3d10-tutorial{n:02}": tutorial10(n) for n in range(1, 8)}}


def tiled_lighting(settings, alike=None):
    """AMD's TiledLighting11, as tests/samples/samples.py has it: one program, run in the folder it shares with the macOS
    build, whose compiled shaders it takes."""
    return {"tiledlighting": True, "program": "tiledlighting", "directory": THIRD / "tiledlighting11/tiledlighting11/src",
            "run_in": ROOT / "build/samples/run/tiledlighting", "environment": {"TEZHIP_SAMPLES_SET": settings}, "alike": alike}


SAMPLES["tiledlighting-forward"] = tiled_lighting("4=1,8=12")
SAMPLES["tiledlighting-deferred"] = tiled_lighting("5=1,8=12", "tiledlighting-forward")
SAMPLES["tiledlighting-forward-many"] = tiled_lighting("4=1,3=1,7=1024,8=1024")
SAMPLES["tiledlighting-deferred-many"] = tiled_lighting("5=1,3=1,7=1024,8=1024", "tiledlighting-forward-many")


def graphics_sample(folder, frames=8):
    """One of DirectX-Graphics-Samples' Direct3D 12 programs, whose .exe lies among its assets and compiled shaders. 64-bit alone."""
    return {"d3d12": True, "directory": THIRD / "dx-graphics-samples/Samples/Desktop" / folder, "frames": frames}


for name, *sample in (("hello-window", "D3D12HelloWorld/src/HelloWindow"), ("hello-triangle", "D3D12HelloWorld/src/HelloTriangle"),
        ("hello-texture", "D3D12HelloWorld/src/HelloTexture"), ("hello-bundles", "D3D12HelloWorld/src/HelloBundles"),
        ("hello-constbuffers", "D3D12HelloWorld/src/HelloConstBuffers"), ("hello-framebuffering", "D3D12HelloWorld/src/HelloFrameBuffering"),
        ("nbody-gravity", "D3D12nBodyGravity/src"), ("execute-indirect", "D3D12ExecuteIndirect/src", 160),
        ("predication-queries", "D3D12PredicationQueries/src"), ("multithreading", "D3D12Multithreading/src"),
        ("meshlet-render", "D3D12MeshShaders/src/MeshletRender")):
    SAMPLES[name] = graphics_sample(*sample)
FLAGS = ["-std=c++17", "-O2", "-w", "-municode", "-DUNICODE", "-D_UNICODE", "-I", THIRD / "directxmath/Inc"]


def program(name):
    return SAMPLES[name].get("program", name)


def executable(name, out):
    folder = ROOT / "build/wine/samples12" / name / SAMPLES[name]["directory"].name if SAMPLES[name].get("d3d12") else out
    return folder / f"sample-{program(name)}.exe"


def headers12():
    """DirectX-Headers' d3d12.h and d3dx12 for llvm-mingw, whose own are older. Their C++ methods that return a structure take its address, as
    Windows' do in truth; each gets a form without one beside it, as Visual C++ has it. And __uuidof finds every interface."""
    returning = re.compile(r"#if defined\(_MSC_VER\) \|\| !defined\(_WIN32\)\n\s*virtual (\w+) STDMETHODCALLTYPE (\w+)\(([^;]*?)\) = 0;\n#else\n(.*?)#endif", re.S)

    def both(match):
        kind, method, parameters, by_address = match.groups()
        parameters = "" if parameters.strip() == "void" else parameters
        names = "".join(f", {part.split()[-1].lstrip('*')}" for part in re.sub(r"\([^()]*\)", "", parameters).split(",") if part.strip())
        return f"{by_address}        {kind} {method}({parameters}) {{ {kind} value; return *{method}(&value{names}); }}\n"

    def identified(text):
        found = dict((name, guid) for guid, name in re.findall(r'MIDL_INTERFACE\("([-0-9a-fA-F]+)"\)\s+(ID3D12\w+)', text))
        lines = []
        for name, guid in found.items():
            a, b, c, d, e = guid.split("-")
            rest = ", ".join(f"0x{(d + e)[i:i + 2]}" for i in range(0, 16, 2))
            lines.append(f"__CRT_UUID_DECL({name}, 0x{a}, 0x{b}, 0x{c}, {rest})\n")
        return returning.sub(both, text) + "\n#ifndef IDENTIFIED\n#define IDENTIFIED\n".replace("IDENTIFIED", f"TEZHIP_IDENTIFIED_{len(lines)}") + "".join(lines) + "#endif\n"
    for folder in (ROOT / "build/wine/d3dx12", ROOT / "build/wine/d3dx12/include/d3dx12"):
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir(parents=True)
        for header in (toolchain.directx_headers() / "directx").glob("d3d*.h"):
            (folder / header.name).write_text(identified(header.read_text()))


def build12(name, out):
    directory, exe = SAMPLES[name]["directory"], executable(name, out)
    graphics.prepare(directory, exe.parent, ROOT / "build/deps/dxc/bin/dxc")
    for library in ("d3d10.dll", "d3d11.dll", "d3d12.dll", "dxgi.dll", "tezhip_shader.dll", "tezhip_metal.dylib"):
        (exe.parent / library).unlink(missing_ok=True)
        (exe.parent / library).symlink_to(out / library)
    d3dx = ROOT / "build/wine/d3dx12"
    sources = sorted(path for path in directory.glob("*.cpp") if path.name != "stdafx.cpp")
    done = subprocess.run([MINGW, *(flag for flag in FLAGS if flag != "-municode"), "-static", "-Wno-address-of-temporary", "-include", ROOT / "tests/wine/samples12.h", "-I", d3dx, "-I", ROOT / "tests/wine",
        "-I", directory, *sources, ROOT / "tests/wine/harness.cpp", "-ld3d12", "-ld3d11", "-ld3d10", out / "dxgi.lib", "-ldxgi", "-ld3dcompiler_47", "-ldxguid", "-luuid", "-lole32", "-luser32", "-lgdi32",
        "-lshell32", "-o", exe], capture_output=True, text=True)
    return done.stderr if done.returncode else ""


def build(name, out, x86=False):
    compiler = MINGW32 if x86 else MINGW
    sample = SAMPLES[name]
    if sample.get("d3d12"):
        return build12(name, out)
    if sample.get("tiledlighting"):
        tiledlighting.run_directory(THIRD / "tiledlighting11", sample["run_in"])
        sources = tiledlighting.objects(THIRD / "tiledlighting11", ROOT / f"build/wine/tiledlighting{'32' if x86 else ''}", ROOT / "tests/samples/compat", [compiler, *FLAGS])
    else:
        sources = sample["sources"]
    # The gate's D3DX10 (compat/d3dx10.h) without the rest of its folder, whose <windows.h> stands for these headers on macOS.
    d3dx = ROOT / "build/wine/d3dx10"
    d3dx.mkdir(parents=True, exist_ok=True)
    text = (ROOT / "tests/samples/compat/d3dx10.h").read_text()
    if not (d3dx / "d3dx10.h").exists() or (d3dx / "d3dx10.h").read_text() != text:
        (d3dx / "d3dx10.h").write_text(text)
    done = subprocess.run([compiler, *FLAGS, "-static", "-I", d3dx, "-I", sample["directory"], *sources, ROOT / "tests/wine/harness.cpp", "-ld3d11", "-ld3d10", "-ldxgi", "-ld3dcompiler_47", "-ldxguid", "-luuid",
        "-o", out / f"sample-{program(name)}.exe"], capture_output=True, text=True)
    return done.stderr if done.returncode else ""


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=["build", "run", "show", "time"])
    parser.add_argument("samples", nargs="*", metavar="sample", help=f"default: all ({', '.join(SAMPLES)})")
    parser.add_argument("--out", type=Path, default=ROOT / "build/wine/release")
    parser.add_argument("--frames", type=int)
    parser.add_argument("--x86", action="store_true", help="32-bit programs")
    parser.add_argument("--jobs", type=int, default=3)
    args = parser.parse_args()
    if unknown := [name for name in args.samples if name not in SAMPLES]:
        parser.error(f"unknown sample {', '.join(unknown)}; choose from {', '.join(SAMPLES)}")
    if not MINGW.exists():
        sys.exit("samples: run tests/samples/fetch.py llvm-mingw directx-sdk-samples directxmath dx-sdk-samples")
    names, out, wine = args.samples or [name for name in SAMPLES if not (args.x86 and SAMPLES[name].get("d3d12"))], args.out.resolve() / ("x86" if args.x86 else ""), os.environ.get("TEZHIP_WINE", "wine")
    env = dict(os.environ, WINEDLLOVERRIDES="mscoree,mshtml=;d3d10,d3d10_1,d3d10core,d3d11,d3d12,dxgi=n")
    env.setdefault("WINEDEBUG", "-all")
    env.setdefault("WINEPREFIX", str(ROOT / "build/wine/prefix"))
    failed = 0
    if any(SAMPLES[name].get("d3d12") for name in names):
        headers12()
    with ThreadPoolExecutor(args.jobs) as pool:
        built = list({program(name): name for name in names}.values())  # one sample for each program
        for name, problem in zip(built, pool.map(lambda name: build(name, out, args.x86), built)):
            if problem:
                failed += 1
                print(f"{name}: does not build\n{problem[-3000:]}")
        if failed or args.command == "build":
            return bool(failed)

        def start(name, **extra):
            # Files, not pipes: Wine's own programs, started by the first one, would hold a pipe open after it.
            with tempfile.TemporaryFile("w+", errors="replace") as said:
                done = subprocess.run([wine, str(executable(name, out))], cwd=SAMPLES[name].get("run_in", executable(name, out).parent if SAMPLES[name].get("d3d12") else SAMPLES[name]["directory"]),
                    env={**env, **SAMPLES[name].get("environment", {}), **extra}, stdout=said, stderr=said, timeout=None if args.command == "show" else 90)
                said.seek(0)
                return done.returncode, said.read()

        def check(name):
            capture = out / f"sample-{name}.ppm"
            capture.unlink(missing_ok=True)
            status, said = start(name, TEZHIP_SAMPLES_FRAMES=str(args.frames or SAMPLES[name].get("frames", 8)), TEZHIP_SAMPLES_CAPTURE=str(capture))
            if status or not capture.exists():
                return [f"exit {status}", *said.strip().splitlines()[-5:]]
            return checks.check(name, checks.read_ppm(capture), args.frames or SAMPLES[name].get("frames", 8), SAMPLES[name]["directory"])

        if args.command == "run":
            subprocess.run([wine, "wineboot", "-u"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            for name, problems in zip(names, pool.map(check, names)):
                failed += bool(problems)
                print(f"{name}: " + ("FAIL" if problems else "ok"), *problems, sep="\n  " if problems else "", flush=True)
            for name in names:
                other = SAMPLES[name].get("alike")
                if other in names and not failed:
                    difference = checks.compare(*(checks.read_ppm(out / f"sample-{one}.ppm") for one in (name, other)), 8)
                    if difference:
                        failed += 1
                        print(f"{name}: unlike {other}: {difference}")
            print(f"{len(names) - failed} ok, {failed} failed")
    for name in names if args.command in ("show", "time") else []:
        extra = {"TEZHIP_SAMPLES_UNPACED": "1", "TEZHIP_SAMPLES_FRAMES": str(args.frames or 600)} if args.command == "time" else {}
        status, said = start(name, **extra)
        times = re.findall(r"([\d.]+) ms a frame", said)
        print(f"{name}: " + (f"{times[0]} ms a frame" if times else f"exit {status} {said[-500:]}"))
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
