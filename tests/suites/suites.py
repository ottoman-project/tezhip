#!/usr/bin/env python3
"""Build and run the third-party Direct3D 11 suites against Tezhip's D3D11 library.

  X1  vkd3d 2.1's shader_runner with its unmodified D3D11 backend, over tests/hlsl/*.shader_test
      (HLSL compiled by vkd3d-shader). Needs tests/suites/build_vkd3d.py.
  X2  Wine 11.22's dlls/d3d11/tests/d3d11.c, adapted at build time (tests/suites/wine/adapt.py),
      each test function in a process of its own. Needs vkd3d-utils (D3DCompile).
  X3  Wine 11.22's dlls/dxgi/tests/dxgi.c, adapted as X2 is.
  X4  vkd3d 2.1's tests/d3d12.c, its D3D12 API tests, over Tezhip's D3D12 library (libtezhip_d3d12; DXGI
      from libtezhip_d3d11), each test function in a process of its own (tests/suites/vkd3d/api_d3d12.c).
  X5  X1's shader tests through vkd3d's D3D12 shader runner backend over Tezhip's D3D12 library
      (tests/suites/vkd3d/runner_d3d12.c).
  X7  X1's shader tests and vkd3d's tests/d3dbc ones through vkd3d's Direct3D 9 shader runner backend
      over Tezhip's D3D9 library (libtezhip_d3d9, opened as d3d9.dll; tests/suites/vkd3d/runner_d3d9.c).
  X8  Wine 11.22's dlls/d3d9/tests (device.c, visual.c, stateblock.c, d3d9ex.c) over Tezhip's D3D9 library,
      each file adapted as X2's is and built into an executable of its own, each test function in a
      process of its own.
  X12 Wine 11.22's dlls/d3d10core/tests/d3d10core.c over Tezhip's D3D10 library (libtezhip_d3d10), adapted as
      X8's files are (TEZHIP_SUITES_D3D10: Tezhip's <tezhip/d3d10.h>; devices at Tezhip's private level for 10_0
      and 10_1 and effects compiled by vkd3d, tests/suites/wine/d3d10_device.c).
  X13 Wine's dlls/d3d10_1/tests/d3d10_1.c and dlls/d3d10/tests/device.c, the same way.
  X14 Wine's dlls/d3d10/tests/effect.c, the same way.
  X10 VK-GL-CTS opengl-es-cts-3.2.14.1's dEQP-EGL and dEQP-GLES2 (tests/suites/build_deqp.py) over the build's
      libEGL.dylib, with Khronos's AOSP mustpass lists and their command line (an RGBA8 D24S8 config, 256 by 256
      window surfaces on CALayers no screen shows); dEQP-GLES3 likewise, and KHR-GLES3 and KHR-GL33 (glcts)
      with Khronos's mustpass lists and their first configuration's command line; each batch of cases in a process of its own
      (tests/suites/deqp/run.py); dEQP-GLES31 and KHR-GLES31 the same ways. Deviations: tests/suites/deqp/expectations.json. Results per module, under
      results/x10/<module>/: results.json, failures.txt and summary.md.
  X11 Rumi's GLSL front end (the build's `rumic glsl-check`) against glslang 16.6.0's glslangValidator over the
      GLSL ES 1.00 vertex and fragment shaders of glslang's Test directory (tests/suites/glsl_corpus.py; needs
      tests/suites/build_glslang.py). Results: oracle.json (glslang's verdicts), results.json and summary.md.
  header  include/tezhip/d3d11.h and d3d10.h against Microsoft's SDK headers, include/tezhip/d3d9.h and d3d8.h
          against Wine's D3D9 and D3D8 headers (tests/suites/check_header.py [--d3d10|--d3d9|--d3d8]), and their
          generated C++ interfaces current (tools/com_cxx.py --check).

The suites are separable: they depend on Tezhip only through its header and a build's
libtezhip_d3d11.dylib (default build/release), and on the sources tests/suites/fetch.py pins.
Nothing here runs in `yugoc test`. Each run writes a log and a JSON result per test under
build/suites/results/<suite>/, and a Markdown summary (tests/suites/tools/summary.py) beside them.

  python3 tests/suites/fetch.py && python3 tests/suites/build_vkd3d.py
  python3 tests/suites/suites.py run x3 [x2 x1 header] [--jobs N] [--only NAME...] [--build DIR]
  python3 tests/suites/fetch.py glslang && python3 tests/suites/build_glslang.py && python3 tests/suites/suites.py run x11
  python3 tests/suites/fetch.py vk-gl-cts cts-spirv-tools cts-glslang cts-spirv-headers cts-libpng cts-amber cts-jsoncpp
  python3 tests/suites/build_deqp.py && python3 tests/suites/suites.py run x10 [--modules egl gles2] [--gl-target vulkan]

A run's library is the one in --build: rebuild it (yugoc build --release) first.
"""
import argparse
import concurrent.futures
import glob
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
root = here.parents[1]
third_party = root / "build/third_party"
out = root / "build/suites"
generated = out / "generated"
wine = third_party / "wine"
vkd3d = third_party / "vkd3d"
vkd3d_build = third_party / "vkd3d-build/build"
compat = here / "compat"
header = root / "include/tezhip/d3d11.h"
cc = os.environ.get("CC", "cc")
FRAMEWORKS = ["-framework", "Metal", "-framework", "QuartzCore", "-framework", "Foundation", "-lm"]
SDK_IDL = ["dxgiformat", "dxgicommon", "dxgitype", "d3dcommon", "dxgi", "dxgi1_2", "dxgi1_3", "dxgi1_4", "dxgi1_5", "dxgi1_6",
           "d3d10", "d3d10_1", "d3d11", "d3d11_1", "d3d11_2", "d3d11_3", "d3d11_4", "d3d11sdklayers"]

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("command", choices=["build", "run"])
parser.add_argument("suites", nargs="*", choices=["x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "header", []], default=[])
parser.add_argument("--build", type=Path, default=root / "build/release", help="the directory holding libtezhip_d3d11.dylib (and rumic, for X11)")
parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 8) // 2))
parser.add_argument("--only", nargs="+", default=[],
                    help="run only these tests (X2/X3 functions, X1 file names, X10 case patterns, X11 corpus files)")
parser.add_argument("--modules", nargs="+", choices=["egl", "gles2", "gles3", "khr-gles3", "khr-gl33", "khr-gl40", "khr-gl41", "khr-gl42", "khr-gl42-compat", "khr-gl43", "khr-gl44", "khr-gl44-single", "khr-gl45", "khr-gl45-single", "khr-gl46", "khr-gl46-single", "gles31", "khr-gles31", "khr-gles32"], default=["egl", "gles2"],
                    help="X10's dEQP modules (gles3, khr-gles3 and khr-gl33: G9's; gles31, khr-gles31, khr-gles32, khr-gl40 to khr-gl46-single: G11's)")
parser.add_argument("--gl-target", choices=["metal", "vulkan"], default="metal",
                    help="X10's target (TEZHIP_GL_TARGET): Metal, or host Vulkan; results of vulkan under <module>-vulkan")
parser.add_argument("--timeout", type=int, default=600)
args = parser.parse_args()
suites = args.suites or ["x3", "x2", "x1", "header"]


def need(path, hint):
    if not Path(path).exists():
        sys.exit(f"suites: {path} is missing; {hint}")


def run(command, **kwargs):
    result = subprocess.run([str(c) for c in command], **kwargs)
    if result.returncode:
        sys.exit(f"suites: failed: {' '.join(str(c) for c in command)}")
    return result


def fresh(target, *sources):
    """Whether `target` is newer than every source (files or directories' files)."""
    if not target.exists():
        return False
    newest = 0.0
    for s in sources:
        s = Path(s)
        paths = [p for p in s.rglob("*") if p.is_file()] if s.is_dir() else [s]
        newest = max([newest] + [p.stat().st_mtime for p in paths])
    return target.stat().st_mtime >= newest


def generate():
    """The COBJMACROS header and the SDK data declarations Tezhip's header leaves out."""
    need(wine / "include/d3d11.idl", "run tests/suites/fetch.py wine")
    generated.mkdir(parents=True, exist_ok=True)
    macros = generated / "tezhip_suites_cobjmacros.h"
    if not fresh(macros, header, here / "tools/cobjmacros.py"):
        run([sys.executable, here / "tools/cobjmacros.py", header, macros], stdout=subprocess.DEVNULL)
    for version in ("d3d9", "d3d8", "d3d10"):
        macros9, header9 = generated / f"tezhip_suites_cobjmacros_{version}.h", root / f"include/tezhip/{version}.h"
        if not fresh(macros9, header9, here / "tools/cobjmacros.py"):
            run([sys.executable, here / "tools/cobjmacros.py", header9, macros9], stdout=subprocess.DEVNULL)
    sdk = generated / "tezhip_suites_sdk.h"
    known = [header, root / "include/tezhip/win32.h", compat / "windows.h", compat / "tezhip_suites_d3d.h"]
    idl = [wine / f"include/{name}.idl" for name in SDK_IDL]
    if not fresh(sdk, *known, *idl, here / "tools/idl_data.py"):
        run([sys.executable, here / "tools/idl_data.py", "--known", *known, "--idl", *idl, "--codes", wine / "include/winerror.h",
             "--output", sdk], stdout=subprocess.DEVNULL)
    # X12 to X14: the same, less what Tezhip's <tezhip/d3d10.h> declares.
    sdk10 = generated / "tezhip_suites_sdk10.h"
    known10 = known + [root / "include/tezhip/d3d10.h"]
    if not fresh(sdk10, *known10, *idl, here / "tools/idl_data.py"):
        run([sys.executable, here / "tools/idl_data.py", "--known", *known10, "--idl", *idl, "--codes", wine / "include/winerror.h",
             "--output", sdk10], stdout=subprocess.DEVNULL)
    # X3's D3D12 cases: the same, less what Microsoft's DirectX-Headers declare (<tezhip/d3d12.h>).
    if directx_headers().exists():
        sdk12 = generated / "tezhip_suites_sdk12.h"
        known12 = known + [directx_headers() / f"directx/{name}.h" for name in DIRECTX_HEADERS] + \
            [root / "include/tezhip/stubs/rpcndr.h"]
        if not fresh(sdk12, *known12, *idl, here / "tools/idl_data.py"):
            run([sys.executable, here / "tools/idl_data.py", "--known", *known12, "--idl", *idl, "--codes",
                 wine / "include/winerror.h", "--output", sdk12], stdout=subprocess.DEVNULL)


# Microsoft's DirectX-Headers, which the build publishes beside the libraries (build.yugo), and the
# headers of theirs <tezhip/d3d12.h> includes.
DIRECTX_HEADERS = ["d3d12", "d3d12sdklayers", "d3dcommon", "dxgicommon", "dxgiformat"]


def directx_headers():
    return args.build / "directx-headers"


def compat_objects():
    objects = []
    for source, flags in ((compat / "win32.c", ["-Wall", "-Wextra"]), (compat / "window.m", ["-fobjc-arc"])):
        obj = out / "objects" / (source.name + ".o")
        obj.parent.mkdir(parents=True, exist_ok=True)
        if not fresh(obj, source, compat, generated, header):
            run([cc, "-c", "-g", *flags, "-I", compat, "-I", generated, "-I", root / "include", source, "-o", obj])
        objects.append(obj)
    return objects


def tezhip_link():
    need(args.build / "libtezhip_d3d11.dylib", "build Tezhip first (yugoc build --release)")
    return ["-L", args.build, "-ltezhip_d3d11", f"-Wl,-rpath,{args.build.resolve()}"]


def vkd3d_flags():
    return ["-I", vkd3d / "include", "-I", vkd3d / "include/private", "-I", vkd3d_build / "include",
            "-I", vkd3d_build / "include/private"]


def vkd3d_link():
    need(vkd3d_build / ".libs/libvkd3d-shader.a", "run tests/suites/build_vkd3d.py")
    return ["-L", vkd3d_build / ".libs", "-lvkd3d-utils", "-lvkd3d-shader", "-lvkd3d-common"]


def wine_flags():
    return ["-fshort-wchar", "-I", here / "wine", "-I", compat, "-I", generated, "-I", root / "include", "-I", wine / "include",
            *vkd3d_flags()]


def d3d12_wine_flags():
    """X3's D3D12 cases: Tezhip's <tezhip/d3d12.h> over Microsoft's DirectX-Headers, Tezhip's stand-ins
    for the SDK headers they include first on the path (the compat layer's rpc.h is empty)."""
    need(directx_headers() / "directx/d3d12.h", "build Tezhip first (yugoc build --release)")
    return ["-DTEZHIP_SUITES_D3D12", "-I", root / "include/tezhip/stubs", "-I", directx_headers()]


def build_wine(module):
    """X2 (d3d11) or X3 (dxgi, with its D3D12 cases): the adapted source, then the executable."""
    generate()
    source = wine / f"dlls/{module}/tests/{module}.c"
    adapted, record = generated / f"wine/{module}.c", generated / f"wine/{module}_adaptation.json"
    adapted.parent.mkdir(parents=True, exist_ok=True)
    # X2 sees Tezhip's <tezhip/d3d10.h> (the D3D10 faces of D3D11's objects); X3 cannot yet, as its
    # D3D12 cases include DirectX-Headers' d3dcommon.h, which declares the same types.
    flags = ["-DTEZHIP_SUITES_D3D10"] + wine_flags() if module == "d3d11" else d3d12_wine_flags() + wine_flags()
    if not fresh(adapted, source, here / "wine", compat, generated / "tezhip_suites_cobjmacros.h", generated / "tezhip_suites_sdk.h", header,
                 generated / "tezhip_suites_cobjmacros_d3d10.h", generated / "tezhip_suites_sdk10.h", root / "include/tezhip"):
        run([sys.executable, here / "wine/adapt.py", source, adapted, record, cc, *flags])
    exe = out / f"wine_{module}"
    extra = [here / "wine/testlist.c", here / "wine/d3d10_device.c"] if module == "d3d11" else \
        [here / "wine/testlist_dxgi.c", here / "wine/dxgi_device.c"]
    libraries = vkd3d_link() + ["-ltezhip_d3d10"] if module == "d3d11" else []
    run([cc, "-g", "-w", *flags, adapted, *extra, *compat_objects(), *libraries, *tezhip_link(), *FRAMEWORKS, "-o", exe])
    if module == "d3d11":
        tezhip_d3d10_only(exe)
    return exe, source, record


# X8's sources: Wine's dlls/d3d9/tests, each its own test module; X9's, dlls/d3d8/tests.
D3D9_TESTS = ["device", "visual", "stateblock", "d3d9ex"]
D3D8_TESTS = ["device", "visual", "stateblock"]


def build_wine_d3d9(name, version="d3d9"):
    """X8 (X9 with version d3d8): one of Wine's D3D9 (D3D8) test files, adapted, then its executable (its module
    `name`), linked with libtezhip_d3d9 (libtezhip_d3d8) as Wine's tests import d3d9.dll (d3d8.dll)."""
    generate()
    need(args.build / f"libtezhip_{version}.dylib", "build Tezhip first (yugoc build --release)")
    source = wine / f"dlls/{version}/tests/{name}.c"
    adapted, record = generated / f"wine/{version}_{name}.c", generated / f"wine/{version}_{name}_adaptation.json"
    adapted.parent.mkdir(parents=True, exist_ok=True)
    flags = wine_flags() + ["-I", wine / f"dlls/{version}/tests"]
    if not fresh(adapted, source, here / "wine", compat, generated / f"tezhip_suites_cobjmacros_{version}.h", generated / "tezhip_suites_sdk.h",
                 root / "include/tezhip"):
        run([sys.executable, here / "wine/adapt.py", source, adapted, record, cc, *flags])
    exe = out / f"wine_{version}_{name}"
    module = [f'-DTEZHIP_WINE_MODULE="{name}"', f"-DTEZHIP_WINE_FUNC=func_{name}"]
    run([cc, "-g", "-w", *flags, *module, adapted, here / "wine/testlist.c", *compat_objects(), *tezhip_link(),
         f"-ltezhip_{version}", *FRAMEWORKS, "-o", exe])
    return exe, source, record


# X12's, X13's and X14's sources: (Wine's dll, test file).
# Wine builds d3dcompiler_43's reflection.c into d3d10's tests too, with D3D_COMPILER_VERSION 0: D3D10ReflectShader's.
D3D10_TESTS = {"x12": [("d3d10core", "d3d10core")], "x13": [("d3d10_1", "d3d10_1"), ("d3d10", "device"), ("d3dcompiler_43", "reflection")],
               "x14": [("d3d10", "effect")]}


def build_wine_d3d10(dll, name):
    """X12 to X14: one of Wine's Direct3D 10 test files, adapted with Tezhip's <tezhip/d3d10.h> (TEZHIP_SUITES_D3D10), then
    its executable (its module `name`), linked with libtezhip_d3d10, libtezhip_d3d11 and vkd3d-utils (D3DCompile, for the
    effects the tests compile: wine/d3d10_device.c)."""
    generate()
    need(args.build / "libtezhip_d3d10.dylib", "build Tezhip first (yugoc build --release)")
    source = wine / f"dlls/{dll}/tests/{name}.c"
    adapted, record = generated / f"wine/{dll}_{name}.c", generated / f"wine/{dll}_{name}_adaptation.json"
    adapted.parent.mkdir(parents=True, exist_ok=True)
    if dll == "d3dcompiler_43":
        # Its functions branch on D3D_COMPILER_VERSION with braces in each branch, which adapt.py's items cannot
        # straddle: resolved for 0 first (unifdef -l blanks the lines it removes, so line numbers stay Wine's).
        resolved = generated / f"wine/resolved/{name}.c"
        resolved.parent.mkdir(parents=True, exist_ok=True)
        if not fresh(resolved, source):
            code = subprocess.run(["unifdef", "-l", "-DD3D_COMPILER_VERSION=0", "-o", resolved, source]).returncode
            if code not in (0, 1):
                sys.exit(f"unifdef failed on {source}")
        source = resolved
    flags = ["-DTEZHIP_SUITES_D3D10"] + wine_flags() + (["-DD3D_COMPILER_VERSION=0", "-DTEZHIP_SUITES_REFLECTION"] if dll == "d3dcompiler_43" else [])
    if not fresh(adapted, source, here / "wine", compat, generated / "tezhip_suites_cobjmacros_d3d10.h", generated / "tezhip_suites_sdk10.h",
                 root / "include/tezhip"):
        run([sys.executable, here / "wine/adapt.py", source, adapted, record, cc, *flags])
    exe = out / f"wine_{dll}_{name}"
    module = [f'-DTEZHIP_WINE_MODULE="{name}"', f"-DTEZHIP_WINE_FUNC=func_{name}"]
    # Tezhip's libraries ahead of vkd3d-utils, whose archive defines D3D10ReflectShader too.
    run([cc, "-g", "-w", *flags, *module, adapted, here / "wine/testlist.c", here / "wine/d3d10_device.c", *compat_objects(),
         *tezhip_link(), "-ltezhip_d3d10", *vkd3d_link(), *FRAMEWORKS, "-o", exe])
    tezhip_d3d10_only(exe)
    return exe, source, record


def tezhip_d3d10_only(exe):
    """Direct3D 10's functions must be Tezhip's: no static library (vkd3d-utils defines D3D10ReflectShader) may give the
    executable one of its own."""
    defined = subprocess.run(["nm", "-gU", exe], capture_output=True, text=True, check=True).stdout
    own = [line.split()[-1] for line in defined.splitlines() if re.search(r"\s_D3D10\w*$", line)]
    if own:
        sys.exit(f"{exe.name} defines Direct3D 10 functions of its own: {', '.join(own)}")


def build_x1():
    generate()
    need(vkd3d_build / "include/config.h", "run tests/suites/build_vkd3d.py")
    includes = vkd3d_flags() + ["-I", vkd3d / "tests"]
    backend = out / "objects/runner_d3d11.o"
    backend.parent.mkdir(parents=True, exist_ok=True)
    run([cc, "-c", "-g", "-w", "-DHAVE_CONFIG_H", "-I", compat, "-I", generated, "-I", root / "include", *includes,
         here / "vkd3d/runner_d3d11.c", "-o", backend])
    exe = out / "vkd3d_shader_runner"
    run([cc, "-g", "-w", "-DHAVE_CONFIG_H", *includes, vkd3d / "tests/shader_runner.c", here / "vkd3d/glue.c", backend,
         *compat_objects(), *vkd3d_link(), *tezhip_link(), *FRAMEWORKS, "-o", exe])
    return exe


def build_x7():
    """X7: the shader runner with vkd3d's Direct3D 9 backend, which reaches libtezhip_d3d9 through the compat
    layer's LoadLibraryA("d3d9.dll") (TEZHIP_SUITES_D3D9), so the executable links no Direct3D 9 library."""
    generate()
    need(vkd3d_build / "include/config.h", "run tests/suites/build_vkd3d.py")
    includes = vkd3d_flags() + ["-I", vkd3d / "tests"]
    backend = out / "objects/runner_d3d9.o"
    backend.parent.mkdir(parents=True, exist_ok=True)
    run([cc, "-c", "-g", "-w", "-DHAVE_CONFIG_H", "-I", compat, "-I", generated, "-I", root / "include", *includes,
         here / "vkd3d/runner_d3d9.c", "-o", backend])
    exe = out / "vkd3d_shader_runner_d3d9"
    run([cc, "-g", "-w", "-DHAVE_CONFIG_H", *includes, vkd3d / "tests/shader_runner.c", here / "vkd3d/glue_d3d9.c", backend,
         *compat_objects(), *vkd3d_link(), *tezhip_link(), *FRAMEWORKS, "-o", exe])
    return exe


def d3d12_headers():
    """vkd3d's vkd3d_d3d12.h with struct-returning methods by value, as Tezhip implements them."""
    directory = generated / "vkd3d12"
    directory.mkdir(parents=True, exist_ok=True)
    header = directory / "vkd3d_d3d12.h"
    source = vkd3d / "include/vkd3d_d3d12.h"
    if not fresh(header, source, here / "vkd3d/by_value.py"):
        run([sys.executable, here / "vkd3d/by_value.py", source, header], stdout=subprocess.DEVNULL)
    return ["-I", directory]


def d3d12_link():
    need(args.build / "libtezhip_d3d12.dylib", "build Tezhip first (yugoc build --release)")
    return ["-L", args.build, "-ltezhip_d3d11", f"-Wl,-rpath,{args.build.resolve()}"]


def d3d12_objects(sources, defines, directory="objects"):
    """Objects of vkd3d's D3D12 tests over Tezhip: vkd3d's headers, struct returns by value. `defines`
    give the tests' sources (not d3d12_glue.c) 16-bit WCHAR (-DVKD3D_WIN32_WCHAR) where they read
    Tezhip's DXGI strings (DXGI_ADAPTER_DESC); shader_runner.c keeps wchar_t, which DXC's API takes."""
    need(vkd3d_build / "include/config.h", "run tests/suites/build_vkd3d.py")
    includes = d3d12_headers() + vkd3d_flags() + ["-I", vkd3d / "tests", "-I", "/opt/homebrew/include"]
    library = (args.build / "libtezhip_d3d12.dylib").resolve()
    objects = []
    for source in sources + [here / "vkd3d/d3d12_glue.c"]:
        obj = out / directory / (source.stem + ".o")
        obj.parent.mkdir(parents=True, exist_ok=True)
        extra = [f'-DTEZHIP_SUITES_D3D12_LIBRARY="{library}"'] if source.stem == "d3d12_glue" else defines
        run([cc, "-c", "-g", "-w", "-DHAVE_CONFIG_H", *extra, *includes, source, "-o", obj])
        objects.append(obj)
    return objects


def d3d12_executable(objects, name):
    exe = out / name
    run([cc, "-g", *objects, "-L", vkd3d_build / ".libs", "-lvkd3d-utils", "-lvkd3d", "-lvkd3d-shader", "-lvkd3d-common",
         "-L", "/opt/homebrew/lib", "-lvulkan", *d3d12_link(), *FRAMEWORKS, "-o", exe])
    return exe


def build_x4():
    return d3d12_executable(d3d12_objects([here / "vkd3d/api_d3d12.c"], ["-DVKD3D_CROSSTEST", "-DVKD3D_WIN32_WCHAR"]), "vkd3d_d3d12")


def build_x5():
    objects = d3d12_objects([here / "vkd3d/runner_d3d12.c"], ["-DVKD3D_CROSSTEST", "-DVKD3D_WIN32_WCHAR"])
    objects += d3d12_objects([vkd3d / "tests/shader_runner.c", here / "vkd3d/glue_d3d12.c"], [])[:-1]
    return d3d12_executable(objects, "vkd3d_shader_runner_d3d12")


def build_x6():
    """X5's runner with DXC (tests/suites/build_dxc.py) loaded, for the SM 6 sections."""
    library = root / "build/deps/dxc/lib/libdxcompiler.dylib"
    need(library, "run tests/suites/build_dxc.py")
    dxc = [f'-DSONAME_LIBDXCOMPILER="{library}"']
    objects = d3d12_objects([here / "vkd3d/runner_d3d12.c"], ["-DVKD3D_CROSSTEST", "-DVKD3D_WIN32_WCHAR", *dxc], "objects_x6")
    objects += d3d12_objects([vkd3d / "tests/shader_runner.c", here / "vkd3d/glue_d3d12.c"], dxc, "objects_x6")[:-1]
    return d3d12_executable(objects, "vkd3d_shader_runner_d3d12_dxil")


def run_all(name, jobs):
    """Runs (test, command) pairs in parallel; prints each result line and the tally."""
    passed = skipped = unrun = 0
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        futures = {pool.submit(subprocess.run, [str(c) for c in command], capture_output=True, text=True, errors="replace"): test
                   for test, command in jobs}
        for future in concurrent.futures.as_completed(futures):
            result = future.result()
            first = (result.stdout.strip().splitlines() or ["(no output)"])[0]
            if result.returncode == 0:
                passed += 1
            elif result.returncode == 77:
                skipped += 1
            elif result.returncode == 78:   # wine/run.py: the test checked nothing, it skipped all it would test
                unrun += 1
            print(f"  {name} {first}")
    print(f"{name}: {passed} passed, {skipped} not compiled, " + (f"{unrun} skipped everything, " if unrun else "") +
          f"{len(jobs) - passed - skipped - unrun} failed of {len(jobs)}")


def summarize(name, results, title, library="libtezhip_d3d11.dylib"):
    report = results / "summary.md"
    with open(report, "w") as f:
        subprocess.run([sys.executable, here / "tools/summary.py", results, title, "--library", args.build / library],
                       stdout=f, check=False)
    print(f"{name}: summary in {report.relative_to(root)}")


def run_x11():
    """X11: Rumi's GLSL front end against glslang (tests/suites/glsl_corpus.py), which writes oracle.json,
    results.json and summary.md itself. A difference fails the suite, not the run of the others."""
    results = fresh_results("x11")
    command = [sys.executable, here / "glsl_corpus.py", "--build", args.build, "--results", results, "--jobs", args.jobs,
               "--timeout", min(args.timeout, 60), *(["--only", *args.only] if args.only else [])]
    code = subprocess.run([str(c) for c in command]).returncode
    if code not in (0, 1):
        print(f"x11: glsl_corpus.py failed (exit {code})")
        return
    print(f"x11: summary in {(results / 'summary.md').relative_to(root)}" + (" (cases failed)" if code else ""))


# X10's modules: executable, Khronos's case list, its mustpass command line (its first configuration), and the target
# ("" neither, "vulkan", or "both") that offers its contexts with TEZHIP_GL_UNFINISHED=1 alone: host Vulkan ES 3.0, ES 3.1
# and GL 3.3 and 4.x. A GL 4.x list runs in the 4.6 contexts its version's requests get. (Set to 2 around this script, it offers ES 3.2's there too, which dEQP-GLES31 then takes, as it does
# Metal's.)
CTS_MUSTPASS = third_party / "vk-gl-cts/external/openglcts/data/gl_cts/data/mustpass"
DEQP_ARGUMENTS = ["--deqp-gl-config-name=rgba8888d24s8ms0", "--deqp-screen-rotation=unspecified",
                  "--deqp-surface-width=256", "--deqp-surface-height=256", "--deqp-watchdog=disable"]
KHR_ARGUMENTS = ["--deqp-screen-rotation=unspecified", "--deqp-surface-width=64", "--deqp-surface-height=64", "--deqp-base-seed=1",
                 "--deqp-watchdog=disable"]
GLCTS = "external/openglcts/modules/glcts"
DEQP_MODULES = {
    "egl": ("modules/egl/deqp-egl", CTS_MUSTPASS / "egl/aosp_mustpass/main/egl-main.txt", DEQP_ARGUMENTS, ""),
    "gles2": ("modules/gles2/deqp-gles2", CTS_MUSTPASS / "gles/aosp_mustpass/main/gles2-main.txt", DEQP_ARGUMENTS, ""),
    "gles3": ("modules/gles3/deqp-gles3", CTS_MUSTPASS / "gles/aosp_mustpass/main/gles3-main.txt", DEQP_ARGUMENTS, "vulkan"),
    "khr-gles3": (GLCTS, CTS_MUSTPASS / "gles/khronos_mustpass/main/gles3-khr-main.txt", KHR_ARGUMENTS, "vulkan"),
    "khr-gl33": (GLCTS, CTS_MUSTPASS / "gl/khronos_mustpass/main/gl33-main.txt", KHR_ARGUMENTS, "vulkan"),
    "khr-gl40": (GLCTS, CTS_MUSTPASS / "gl/khronos_mustpass/main/gl40-main.txt", KHR_ARGUMENTS, "vulkan"),
    "khr-gl41": (GLCTS, CTS_MUSTPASS / "gl/khronos_mustpass/main/gl41-main.txt", KHR_ARGUMENTS, "vulkan"),
    "khr-gl42": (GLCTS, CTS_MUSTPASS / "gl/khronos_mustpass/main/gl42-main.txt", KHR_ARGUMENTS, "vulkan"),
    # (The compatibility profile's, the only list Khronos has of it.)
    "khr-gl42-compat": (GLCTS, CTS_MUSTPASS / "gl/khronos_mustpass/main/gl42-compat-main.txt", KHR_ARGUMENTS, "vulkan"),
    "khr-gl43": (GLCTS, CTS_MUSTPASS / "gl/khronos_mustpass/main/gl43-main.txt", KHR_ARGUMENTS, "vulkan"),
    "khr-gl44": (GLCTS, CTS_MUSTPASS / "gl/khronos_mustpass/main/gl44-main.txt", KHR_ARGUMENTS, "vulkan"),
    # (Khronos's second list for GL 4.4, whose cases run in one configuration: the enhanced layouts and arrays of arrays.)
    "khr-gl44-single": (GLCTS, CTS_MUSTPASS / "gl/khronos_mustpass_single/main/gl44-khr-single.txt", KHR_ARGUMENTS, "vulkan"),
    "khr-gl45": (GLCTS, CTS_MUSTPASS / "gl/khronos_mustpass/main/gl45-main.txt", KHR_ARGUMENTS, "vulkan"),
    "khr-gl45-single": (GLCTS, CTS_MUSTPASS / "gl/khronos_mustpass_single/main/gl45-khr-single.txt", KHR_ARGUMENTS, "vulkan"),
    "khr-gl46": (GLCTS, CTS_MUSTPASS / "gl/khronos_mustpass/main/gl46-main.txt", KHR_ARGUMENTS, "vulkan"),
    "khr-gl46-single": (GLCTS, CTS_MUSTPASS / "gl/khronos_mustpass_single/main/gl46-khr-single.txt", KHR_ARGUMENTS, "vulkan"),
    "gles31": ("modules/gles31/deqp-gles31", CTS_MUSTPASS / "gles/aosp_mustpass/main/gles31-main.txt", DEQP_ARGUMENTS, "vulkan"),
    "khr-gles31": (GLCTS, CTS_MUSTPASS / "gles/khronos_mustpass/main/gles31-khr-main.txt", KHR_ARGUMENTS, "vulkan"),
    "khr-gles32": (GLCTS, CTS_MUSTPASS / "gles/khronos_mustpass/main/gles32-khr-main.txt", KHR_ARGUMENTS, "vulkan"),
}


def run_x10():
    """X10: each module's mustpass list through tests/suites/deqp/run.py, over the build's libEGL, which offers
    ES 2.0, and on Metal ES 3.0 to ES 3.2 and GL 3.3 to 4.6 core, without a flag."""
    egl = args.build / "libEGL.dylib"
    need(egl, "build Tezhip (yugoc build --release)")
    environment = dict(os.environ, TEZHIP_SUITES_EGL=str(egl.resolve()), TEZHIP_GL_TARGET=args.gl_target)
    for module in args.modules:
        executable, cases, arguments, unfinished = DEQP_MODULES[module]
        executable = third_party / "deqp-build" / executable
        need(executable, f"run tests/suites/build_deqp.py {'glcts' if module.startswith('khr') else module}")
        results = out / "results/x10" / (module if args.gl_target == "metal" else f"{module}-{args.gl_target}")
        command = [sys.executable, here / "deqp/run.py", executable, cases, here / "deqp/expectations.json", results,
                   "--jobs", args.jobs, *(["--only", *args.only] if args.only else []), "--", *arguments]
        module_environment = dict({"TEZHIP_GL_UNFINISHED": "1"} if unfinished in (args.gl_target, "both") else {}, **environment)
        code = subprocess.run([str(c) for c in command], env=module_environment).returncode
        print(f"x10 {module}: summary in {(results / 'summary.md').relative_to(root)}" + (" (cases failed)" if code else ""))


def selected(tests):
    return [t for t in tests if not args.only or t in args.only]


def fresh_results(name):
    results = out / "results" / name
    if not args.only:
        shutil.rmtree(results, ignore_errors=True)
    results.mkdir(parents=True, exist_ok=True)
    return results


for suite in suites:
    if suite == "x10":
        if args.command == "run":
            run_x10()
        continue
    if suite == "x11":
        if args.command == "run":
            run_x11()
        continue
    if suite == "x4":
        exe = build_x4()
        if args.command == "build":
            continue
        source = (vkd3d / "tests/d3d12.c").read_text()
        start = source.index("START_TEST(d3d12)")
        tests = selected(re.findall(r"^\s*run_test\((\w+)\);", source[start:], re.M))
        results = fresh_results(suite)
        run_all(suite, [(t, [sys.executable, here / "vkd3d/run.py", exe, t, here / "vkd3d/expectations_d3d12.json", results,
                             min(args.timeout, 240), "--function"]) for t in tests])
        summarize(suite, results, "X4 run", "libtezhip_d3d12.dylib")
        continue
    if suite == "x5":
        exe = build_x5()
        if args.command == "build":
            continue
        files = sorted(glob.glob(str(vkd3d / "tests/hlsl/*.shader_test")))
        files = [f for f in files if not args.only or Path(f).stem in args.only]
        results = fresh_results(suite)
        run_all(suite, [(Path(f).stem, [sys.executable, here / "vkd3d/run.py", exe, f, here / "vkd3d/expectations_d3d12_shaders.json",
                                         results, min(args.timeout, 240)]) for f in files])
        summarize(suite, results, "X5 run", "libtezhip_d3d12.dylib")
        continue
    if suite == "x6":
        exe = build_x6()
        if args.command == "build":
            continue
        # vkd3d's tests, then Tezhip's own SM 6 tests (shader_tests/, named tezhip-*).
        files = sorted(glob.glob(str(vkd3d / "tests/hlsl/*.shader_test"))) + sorted(glob.glob(str(here / "shader_tests/*.shader_test")))
        # Host Vulkan's alone (linux_vkd3d.py runs it): Metal has no 64-bit atomics but unsigned min and max, and refuses the rest.
        files = [f for f in files if Path(f).stem != "tezhip-sm66-atomic64-all"]
        files = [f for f in files if not args.only or Path(f).stem in args.only]
        results = fresh_results(suite)
        sm6 = ["--runner-arg=--sm-min", "--runner-arg=6.0", "--env=TEZHIP_D3D12_SHADER_MODEL=6.6"]
        run_all(suite, [(Path(f).stem, [sys.executable, here / "vkd3d/run.py", exe, f, here / "vkd3d/expectations_d3d12_dxil.json",
                                         results, min(args.timeout, 240), *sm6]) for f in files])
        summarize(suite, results, "X6 run", "libtezhip_d3d12.dylib")
        continue
    if suite == "header":
        if args.command == "run":
            layout = out / "generated/layout.c"
            layout.parent.mkdir(parents=True, exist_ok=True)
            run([sys.executable, here / "check_header.py", "--layout", layout, "--compile", cc])
            # include/tezhip/d3d9.h against Wine's D3D9 headers, with its Windows layouts.
            layout9 = out / "generated/layout_d3d9.c"
            run([sys.executable, here / "check_header.py", "--d3d9", "--layout", layout9, "--compile", cc])
            # include/tezhip/d3d8.h against Wine's D3D8 headers, the same way.
            layout8 = out / "generated/layout_d3d8.c"
            run([sys.executable, here / "check_header.py", "--d3d8", "--layout", layout8, "--compile", cc])
            # include/tezhip/d3d10.h against Microsoft's D3D10 headers, with its Windows layouts.
            layout10 = out / "generated/layout_d3d10.c"
            run([sys.executable, here / "check_header.py", "--d3d10", "--layout", layout10, "--compile", cc])
            # Their C++ interfaces are generated from their vtables (tools/com_cxx.py).
            run([sys.executable, root / "tools/com_cxx.py", "--check"])
            # libtezhip_d3d9's device vtables are generated from its bindings (tools/d3d9_vtables.py), and Direct3D 8's
            # vtables from both headers' bindings and the Direct3D 9 vtables (tools/d3d8_vtables.py).
            run([sys.executable, root / "tools/d3d9_vtables.py", "--check"])
            run([sys.executable, root / "tools/d3d8_vtables.py", "--check"])
            # Direct3D 10's effect interfaces' vtables, from <tezhip/d3d10.h> (tools/d3d10_effect_vtables.py).
            run([sys.executable, root / "tools/d3d10_effect_vtables.py", "--check"])
            # The immediate context's vtable while Direct3D 10's emulation drops its calls (tools/d3d11_blocked_context.py).
            run([sys.executable, root / "tools/d3d11_blocked_context.py", "--check"])
        continue
    if suite in ("x12", "x13", "x14"):
        built = [(name, *build_wine_d3d10(dll, name)) for dll, name in D3D10_TESTS[suite]]
        if args.command == "build":
            continue
        expectations = here / "wine/expectations_d3d10.json"
        for name, exe, source, record in built:
            listed = subprocess.run([sys.executable, here / "wine/adapt.py", "--list", source], capture_output=True, text=True, check=True)
            tests = selected([t for t in listed.stdout.strip().split(";") if t])
            results = fresh_results(f"{suite}/{name}")
            run_all(f"{suite} {name}", [(t, [sys.executable, here / "wine/run.py", "--module", name, exe, t, record, expectations, results,
                                         args.timeout]) for t in tests])
            summarize(f"{suite} {name}", results, f"{suite.upper()} run ({name}.c)", "libtezhip_d3d10.dylib")
        continue
    if suite in ("x8", "x9"):
        version = "d3d9" if suite == "x8" else "d3d8"
        built = [(name, *build_wine_d3d9(name, version)) for name in (D3D9_TESTS if suite == "x8" else D3D8_TESTS)]
        if args.command == "build":
            continue
        os.environ[f"TEZHIP_SUITES_{version.upper()}"] = str((args.build / f"libtezhip_{version}.dylib").resolve())
        expectations = here / f"wine/expectations_{version}.json"
        for name, exe, source, record in built:
            listed = subprocess.run([sys.executable, here / "wine/adapt.py", "--list", source], capture_output=True, text=True, check=True)
            tests = selected([t for t in listed.stdout.strip().split(";") if t])
            results = fresh_results(f"{suite}/{name}")
            run_all(f"{suite} {name}", [(t, [sys.executable, here / "wine/run.py", "--module", name, exe, t, record, expectations, results,
                                         args.timeout]) for t in tests])
            summarize(f"{suite} {name}", results, f"{suite.upper()} run ({name}.c)", f"libtezhip_{version}.dylib")
        continue
    if suite in ("x2", "x3"):
        module = "d3d11" if suite == "x2" else "dxgi"
        exe, source, record = build_wine(module)
        if args.command == "build":
            continue
        listed = subprocess.run([sys.executable, here / "wine/adapt.py", "--list", source], capture_output=True, text=True, check=True)
        tests = selected(listed.stdout.strip().split(";"))
        results = fresh_results(suite)
        expectations = here / ("wine/expectations.json" if module == "d3d11" else "wine/expectations_dxgi.json")
        prefix = [] if module == "d3d11" else ["--module", "dxgi"]
        # X3's D3D12 cases open Tezhip's D3D12 library by path (compat/win32.c, LoadLibraryA).
        if module == "dxgi":
            os.environ["TEZHIP_SUITES_D3D12"] = str((args.build / "libtezhip_d3d12.dylib").resolve())
        run_all(suite, [(t, [sys.executable, here / "wine/run.py", *prefix, exe, t, record, expectations, results, args.timeout])
                        for t in tests])
        summarize(suite, results, f"{suite.upper()} run")
    if suite == "x1":
        exe = build_x1()
        if args.command == "build":
            continue
        files = sorted(glob.glob(str(vkd3d / "tests/hlsl/*.shader_test")))
        files = [f for f in files if not args.only or Path(f).stem in args.only]
        results = fresh_results(suite)
        run_all(suite, [(Path(f).stem, [sys.executable, here / "vkd3d/run.py", exe, f, here / "vkd3d/expectations.json", results,
                                         min(args.timeout, 240)]) for f in files])
        summarize(suite, results, "X1 run")
        continue
    if suite == "x7":
        exe = build_x7()
        if args.command == "build":
            continue
        need(args.build / "libtezhip_d3d9.dylib", "build Tezhip first (yugoc build --release)")
        os.environ["TEZHIP_SUITES_D3D9"] = str((args.build / "libtezhip_d3d9.dylib").resolve())
        files = sorted(glob.glob(str(vkd3d / "tests/hlsl/*.shader_test"))) + sorted(glob.glob(str(vkd3d / "tests/d3dbc/*.shader_test")))
        files = [f for f in files if not args.only or Path(f).stem in args.only]
        results = fresh_results(suite)
        run_all(suite, [(Path(f).stem, [sys.executable, here / "vkd3d/run.py", exe, f, here / "vkd3d/expectations_d3d9.json", results,
                                         min(args.timeout, 240)]) for f in files])
        summarize(suite, results, "X7 run", "libtezhip_d3d9.dylib")
