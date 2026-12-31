#!/usr/bin/env python3
"""Builds Tezhip's D3D8 to D3D12 and OpenGL for Windows programs under Wine on a Mac.

d3d8.dll, d3d9.dll, d3d10.dll, d3d11.dll, d3d12.dll (64-bit alone), dxgi.dll, opengl32.dll and tezhip_shader.dll are Yugo, compiled for x86-64 Windows; tezhip_metal.dylib is
the Metal layer and its replay for x86-64 macOS, which Wine loads into the same process. The two meet
at the calls tools/metal_crossing.py writes. Independent parts build at once (about 25 seconds).

OUT/x86 is OpenGL and Direct3D 11, 9 and 8 for 32-bit programs: their opengl32.dll, d3d11.dll, dxgi.dll, d3d9.dll and d3d8.dll, and tezhip_gl64.dll,
tezhip_d3d64.dll and tezhip_shader64.dll, the same 64-bit code with Windows' functions over ntdll alone (abi/windows32).

  tools/wine_build.py [--debug] [--out build/wine/release]
  tools/wine_build.py --vulkan [--out build/wine-vulkan/release]    for Wine on Linux: over Wine's own Vulkan
                                                                 (abi/windows_vulkan, windows32_vulkan), the DLLs alone

Needs Homebrew's LLVM (lld-link) and Vulkan headers, as the Mac build does.
"""
import argparse
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import toolchain

ROOT = Path(__file__).resolve().parents[1]
LLVM = Path("/opt/homebrew/opt/llvm/bin")
VULKAN = "/opt/homebrew/opt/vulkan-headers/include"
MACOS = ["-arch", "x86_64", "-mmacosx-version-min=14.0", "-O2"]
NATIVE = ["host", "renderer", "shader", "acceleration", "heaps", "landing", "sparse"]
BINDINGS = {"vk": ("host.h", "src/conversion/vulkan/vulkan.api"), "d3d11_api": ("tezhip/d3d11on12.h", "abi/d3d11.api"),
            "d3d10_api": ("tezhip/d3d10.h", "abi/d3d10.api"), "d3d9_api": ("tezhip/d3d9.h", "abi/d3d9.api"),
            "d3d8_api": ("tezhip/d3d8.h", "abi/d3d8.api"), "dxgi_api": ("tezhip/d3d11.h", "abi/dxgi.api"),
            "d3d12_api": ("tezhip/d3d12.h", "abi/d3d12.api")}
# Microsoft's DirectX-Headers, which <tezhip/d3d12.h> needs, as `yugoc build` publishes them.
DIRECTX = toolchain.directx_headers()
# The numbers d3d12.dll's functions have in Windows' own: import libraries name D3D12CreateDevice and D3D12GetDebugInterface by them alone.
ORDINALS = {"D3D12CreateDevice": 101, "D3D12GetDebugInterface": 102, "D3D12CreateRootSignatureDeserializer": 106,
            "D3D12CreateVersionedRootSignatureDeserializer": 107, "D3D12EnableExperimentalFeatures": 108, "D3D12GetInterface": 109,
            "D3D12SerializeRootSignature": 110, "D3D12SerializeVersionedRootSignature": 111}

# What Tezhip calls of Windows' DLLs beyond what Yugo's Windows runtime has imports for.
IMPORTS = {"kernel32": ["TlsAlloc", "TlsGetValue", "TlsSetValue", "OpenThread"],
           "user32": ["ChangeDisplaySettingsExW", "CreateIconIndirect", "DestroyCursor", "EnumDisplayMonitors", "EnumDisplaySettingsW",
                      "GetAncestor", "GetDesktopWindow", "GetPropW", "SetCursor", "SetCursorPos", "SetPropW",
                      "WindowFromDC"],
           "gdi32": ["CreateBitmap", "D3DKMTEscape", "GetCharWidth32A", "GetCharWidth32W", "GetGlyphOutlineA", "GetGlyphOutlineW", "GetObjectType", "GetOutlineTextMetricsW",
                     "GetTextMetricsW", "GetCurrentObject", "GetObjectW", "CreateFontIndirectW", "TextOutA"]}


# What abi/windows32/system.windows.yugo is made of: the one 64-bit DLL of Windows' in a 32-bit program's process.
NTDLL = """NtAllocateVirtualMemory NtFreeVirtualMemory NtQueryPerformanceCounter NtDelayExecution NtYieldExecution NtClose NtDuplicateObject
    NtCreateSemaphore NtReleaseSemaphore     NtOpenThread NtWaitForSingleObject NtWriteFile NtTerminateProcess NtQuerySystemInformation RtlWaitOnAddress RtlWakeAddressAll
    RtlWakeAddressSingle RtlAcquireSRWLockExclusive RtlReleaseSRWLockExclusive RtlTryAcquireSRWLockExclusive RtlAllocateHeap RtlFreeHeap
    RtlUnicodeToUTF8N RtlUTF8ToUnicodeN LdrGetDllHandle LdrGetProcedureAddress LdrLoadDll LdrGetDllFullName RtlQueryEnvironmentVariable_U
    NtSetEvent RtlNtStatusToDosError RtlPcToFileHeader RtlAcquirePebLock RtlReleasePebLock RtlFindClearBitsAndSet""".split()
# And what abi/windows32_vulkan takes from it besides.
NTDLL_VULKAN = ["NtCreateFile", "NtReadFile", "NtProtectVirtualMemory", "RtlReAllocateHeap", "RtlRunOnceExecuteOnce", "_vsnprintf"]
# What abi/windows_vulkan/host.windows.yugo takes from it in 64-bit programs.
NTDLL_FILES = ["NtCreateFile", "NtReadFile", "NtClose", "RtlUTF8ToUnicodeN"]
SYSTEM32 = ["abi/windows32/system.windows.yugo", "abi/windows32/start.windows.yugo"]


def run(*command):
    done = subprocess.run([str(c) for c in command], cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if done.returncode:
        raise SystemExit(f"{' '.join(str(c) for c in command)}\n{done.stdout[-6000:]}")
    return done.stdout


def together(jobs):
    with ThreadPoolExecutor(max_workers=min(6, os.cpu_count() or 2)) as pool:
        for future in [pool.submit(*job) for job in jobs]:
            future.result()


def forwarders(out, machine):
    """d3d10_1.dll and d3d10core.dll, which hold no code: their functions are d3d10.dll's, as most are in Windows' own."""
    exported = re.findall(r'@export\("C", name: "(D3D10\w+)"\)', (ROOT / "abi/d3d10.yugo").read_text())
    empty = out / "forwarders.obj"                   # lld-link makes an import library alone of a .def file alone
    run(LLVM / "clang", "--no-default-config", f"--target={'i686' if machine == 'x86' else 'x86_64'}-pc-windows-msvc", "-c", "-x", "c", "/dev/null", "-o", empty)
    for name, functions in {"d3d10_1": [f for f in exported if f not in ("D3D10CreateDevice", "D3D10CreateDeviceAndSwapChain", "D3D10CoreCreateDevice")],
                            "d3d10core": ["D3D10CoreCreateDevice"]}.items():
        definition = out / f"{name}.def"
        definition.write_text(f"LIBRARY {name}.dll\nEXPORTS\n" + "".join(f"  {f}=d3d10.{f}\n" for f in functions))
        run("lld-link", "/dll", "/noentry", f"/machine:{machine}", empty, f"/def:{definition}", f"/out:{out / name}.dll")
        definition.unlink()
    empty.unlink()


def bind(work, name):
    header, allowed = BINDINGS[name]
    bundle = work / "bindings" / name
    run(toolchain.compiler().with_name("yugo-bindgen"), "--header", work / "include" / header, "--allow-file", allowed, "--out-dir", bundle,
        "--target", "x86_64-windows", "--c-arg", f"-I{work / 'include'}", "--c-arg", f"-I{work / 'include/tezhip/stubs'}")
    shutil.copy(next(bundle.rglob("bindings.yugo")), work / "modules" / f"{name}.yugo")


def direct3d12_parts(out):
    """The interface identities <tezhip/d3d12.h> declares, which programs link too, and d3d12.dll's ordinals."""
    clang = [LLVM / "clang", "--no-default-config", "--target=x86_64-pc-windows-msvc", "-ffreestanding", "-O2", "-c"]
    run(*clang, "-Iinclude", "-Iinclude/tezhip/stubs", f"-I{DIRECTX}", "native/d3d12/guids.c", "-o", out / "work/d3d12_guids.obj")
    run(LLVM / "llvm-lib", out / "work/d3d12_guids.obj", f"/out:{out / 'd3d12_guids.lib'}")
    source = out / "work/ordinals.c"
    source.write_text('__attribute__((section(".drectve"), used)) static const char numbers[] = "'
        + "".join(f" /EXPORT:{name},@{number}" for name, number in ORDINALS.items()) + ' ";\n')
    run(*clang, source, "-o", out / "work/ordinals.obj")
    return ["--link-object", out / "d3d12_guids.lib", "--link-object", out / "work/ordinals.obj"]


def imports(work, dlls=IMPORTS):
    """An import library of each DLL in `dlls`."""
    made = []
    for dll, names in dlls.items():
        definition = work / f"{dll}.def"
        definition.write_text(f"LIBRARY {dll}.dll\nEXPORTS\n" + "".join(f"  {name}\n" for name in names))
        made += ["--link-object", work / f"{dll}.lib"]
        run(LLVM / "llvm-dlltool", "-m", "i386:x86-64", "-d", definition, "-l", work / f"{dll}.lib")
    return made


def replaced(work):
    """The pointers code calls Windows' DLLs through (__imp_NAME), for each function system.windows.yugo has in their place."""
    names = re.findall(r'^@export\("C", name: "([A-Z]\w+)"\)', (ROOT / SYSTEM32[0]).read_text(), re.M)
    source = work / "system_pointers.c"
    source.write_text("".join(f"extern void {n}(void); void (*const __imp_{n})(void) = {n};\n" for n in names))
    run(LLVM / "clang", "--no-default-config", "--target=x86_64-pc-windows-msvc", "-w", "-O1", "-ffreestanding", "-c", source, "-o", work / "system_pointers.obj")
    return names


def alone(dll):
    """Fails unless `dll` takes ntdll.dll's functions, and Tezhip's own, alone."""
    found = {line.split()[-1].lower() for line in run(LLVM / "llvm-readobj", "--coff-imports", dll).splitlines() if line.strip().startswith("Name: ")}
    if others := found - {"ntdll.dll", "tezhip_shader64.dll"}:
        raise SystemExit(f"{dll.name} needs {', '.join(sorted(others))}, which a 32-bit program's process does not have in 64 bits (abi/windows32/system.windows.yugo)")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--debug", action="store_true")
    parser.add_argument("--vulkan", action="store_true", help="for Wine on Linux")
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    yugoc = toolchain.compiler()
    out = (args.out or ROOT / ("build/wine-vulkan" if args.vulkan else "build/wine") / ("debug" if args.debug else "release")).resolve()
    work = out / "work"
    if work.exists():
        shutil.rmtree(work)
    for name in ("include", "modules", "crossing", "macos"):
        (work / name).mkdir(parents=True)
    profile = ["--profile=debug", "-O0"] if args.debug else ["--profile=release", "-O2"]
    if not (DIRECTX / "directx/d3d12.h").exists():
        raise SystemExit(f"{DIRECTX} is missing: run yugoc build --release first")
    windows = [yugoc, "--target=x86_64-windows", *profile]
    run(sys.executable, "tools/unsigned_enums.py", work / "include", VULKAN, "include", "src/conversion/vulkan", DIRECTX)
    if args.vulkan:
        run(sys.executable, "tools/metal_crossing.py", "--absent-windows", work / "crossing/absent.windows.yugo")
    else:
        run(sys.executable, "tools/metal_crossing.py", work / "crossing")
    together([(bind, work, name) for name in BINDINGS])
    linked = imports(work, IMPORTS | ({"ntdll": NTDLL_FILES} if args.vulkan else {}))

    local = work / "crossing"
    for source in [ROOT / "abi/windows/posix.windows.yugo", ROOT / "abi/windows_vulkan/host.windows.yugo"] if args.vulkan else (ROOT / "abi/windows").glob("*.yugo"):
        shutil.copy(source, local)
    modules = ["-I", "src", "-I", work / "modules"]
    shim, shader = work / "crossing.obj", out / "tezhip_shader.lib"
    # What links the shim, and in 32-bit programs' processes: on Linux with where each finds Wine's Vulkan.
    bridge, bridge32 = (["--link-object", shim, *(["--link-object", work / f"{name}.obj"] if args.vulkan else [])] for name in ("loader", "loader32"))
    together([
        (run, *windows, "-c", *sorted(local.glob("*.yugo")), "-o", shim),
        (run, *windows, "--emit-dll", "-I", "src", "abi/shader.yugo", "-o", out / "tezhip_shader.dll"),
    ] + ([(run, *windows, "-c", source, "-o", work / f"{name}.obj") for name, source in
          (("loader", "abi/windows_vulkan/loader.windows.yugo"), ("loader32", "abi/windows32_vulkan/loader.windows.yugo"))] if args.vulkan else [
        (run, yugoc, "--target=x86_64-macos", *profile, "-c", "-I", "src", "abi/metal_replay.yugo", "-o", work / "macos/replay.o"),
        (run, "xcrun", "clang", *MACOS, "-Wall", "-Werror", "-c", local / "crossing_table.c", "-o", work / "macos/table.o"),
        *[(run, "xcrun", "clang++", *MACOS, "-std=c++17", "-fobjc-arc", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
           f"-I{VULKAN}", "-Iinclude", "-c", source, "-o", work / f"macos/{source.stem}.o") for source in [*(ROOT / f"native/metal/{name}.mm" for name in NATIVE), ROOT / "native/wine/window.mm"]]]))

    def direct3d():
        dxgi = [*bridge, "--link-object", shader, *linked]
        run(*windows, "--emit-dll", *modules, "abi/dxgi.yugo", *dxgi, "-o", out / "dxgi.dll")
        parts = {"d3d12": direct3d12_parts(out)}
        together([(run, *windows, "--emit-dll", *modules, f"abi/{name}.yugo", *dxgi, "--link-object", out / "dxgi.lib", *parts.get(name, []), "-o", out / f"{name}.dll")
            for name in ("d3d8", "d3d9", "d3d11", "d3d12")])
        run(*windows, "--emit-dll", *modules, "abi/d3d10.yugo", *dxgi, "--link-object", out / "d3d11.lib", "-o", out / "d3d10.dll")
        forwarders(out, "x64")

    def opengl():
        run(*windows, "--emit-dll", *modules, "abi/gl.yugo", "abi/wgl.windows.yugo", "abi/wgl_fonts.windows.yugo", "abi/wgl_glu.windows.yugo", *bridge, "--link-object", shader, *linked,
            "-o", out / "opengl32.dll")

    def programs32():
        """The DLLs of 32-bit programs, and the 64-bit ones behind them."""
        x86 = out / "x86"
        shutil.rmtree(x86, ignore_errors=True)
        x86.mkdir()
        run(sys.executable, "tools/windows32.py", work)
        run(sys.executable, "tools/direct3d32.py", work / "modules", work)
        nt = imports(work, {"ntdll": NTDLL + (NTDLL_VULKAN if args.vulkan else [])})
        system = [word for name in ("system.obj", "system_pointers.obj") for word in ("--link-object", work / name)] + nt
        replaced(work)
        run(*windows, "-c", *SYSTEM32, "-o", work / "system.obj")
        shaders = imports(work, {"tezhip_shader64": re.findall(r'@export\("C", name: "(\w+)"\)', (ROOT / "abi/shader.yugo").read_text())})

        def emit(name, *parts):
            run(*windows, "--emit-dll", *parts, *system, "-o", x86 / f"{name}.dll")
            alone(x86 / f"{name}.dll")

        def direct3d64():
            # DXGI and Direct3D 10's own functions apart: Direct3D declares as imports what they export, or they what it does, which one
            # compilation does not take.
            together([(run, *windows, "-c", *modules, f"abi/{name}.yugo", "-o", work / f"{name}.obj") for name in ("dxgi", "d3d10")])
            emit("tezhip_d3d64", *modules, "abi/windows32/direct3d.windows.yugo", SYSTEM32[1], work / "methods64.windows.yugo",
                "--link-object", work / "dxgi.obj", "--link-object", work / "d3d10.obj", *bridge32, *shaders)

        def near(name, *parts):
            run(yugoc, "--target=x86-windows", *profile, "--emit-dll", "abi/windows32/entry.windows.yugo", SYSTEM32[1], *parts, "-o", x86 / f"{name}.dll")

        together([(emit, "tezhip_shader64", "-I", "src", "abi/shader.yugo"),
            (emit, "tezhip_gl64", *modules, "abi/gl.yugo", "abi/wgl.windows.yugo", "abi/wgl_fonts.windows.yugo", "abi/windows32/glu.windows.yugo", "abi/windows32/bridge.windows.yugo", SYSTEM32[1],
                work / "commands64.windows.yugo", *bridge32, *shaders),
            (direct3d64,),
            (near, "opengl32", "abi/windows32/entry_gl.windows.yugo", work / "commands32.windows.yugo"),
            *((near, name, f"abi/windows32/entry_{name}.windows.yugo", "abi/windows32/batch.windows.yugo", work / f"methods32_{name}.windows.yugo") for name in ("d3d9", "d3d8", "d3d10", "d3d11", "dxgi"))])
        forwarders(x86, "x86")
        if not args.vulkan:
            (x86 / "tezhip_metal.dylib").symlink_to("../tezhip_metal.dylib")
    if args.vulkan:
        together([(direct3d,), (opengl,), (programs32,)])
        print(out)
        return
    frameworks = [word for name in ("AppKit", "Metal", "Foundation", "QuartzCore", "CoreGraphics", "IOSurface") for word in ("-framework", name)]
    together([(direct3d,), (opengl,), (programs32,), (run, "xcrun", "clang++", *MACOS, "-dynamiclib", *sorted((work / "macos").glob("*.o")),
        toolchain.runtime(), *frameworks, "-Wl,-exported_symbol,___wine_unix_call_funcs", "-o", out / "tezhip_metal.dylib")])
    print(out)


if __name__ == "__main__":
    main()
