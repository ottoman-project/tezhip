#!/usr/bin/env python3
"""Builds Tezhip for x86-64 Linux, over host Vulkan.

Each library is one Yugo object with Rumi's library beside it. There is no Metal: the layer's functions
answer nothing (tools/metal_crossing.py --absent), so a frontend's Metal device does not open and
its Vulkan one does. On a Mac the script stops at the objects (--objects), which checks that Linux compiles.

  tools/linux_build.py [--debug] [--objects] [--out build/linux/release] [--vulkan-include DIR] [NAME...]
"""
import argparse
import json
import os
import platform
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import toolchain

ROOT = Path(__file__).resolve().parents[1]
TARGET = "x86_64-linux"
DIRECT = "src/conversion/vulkan/vulkan.api"
BINDINGS = {"vk": ("src/conversion/vulkan/host.h", DIRECT), "vk_icd": ("src/vulkan/icd_import.h", "src/vulkan/icd.api"),
            "d3d11_api": ("include/tezhip/d3d11on12.h", "abi/d3d11.api"), "d3d10_api": ("include/tezhip/d3d10.h", "abi/d3d10.api"),
            "d3d9_api": ("include/tezhip/d3d9.h", "abi/d3d9.api"), "d3d8_api": ("include/tezhip/d3d8.h", "abi/d3d8.api"),
            "dxgi_api": ("include/tezhip/d3d11.h", "abi/dxgi.api"), "d3d12_api": ("include/tezhip/d3d12.h", "abi/d3d12.api")}
# Each library: its file, its root, and the libraries it links, which come first.
LIBRARIES = {"shader": ("libtezhip_shader.so", "abi/shader.yugo", []),
             "session": ("libtezhip_session.so", "abi/session.yugo", []),
             "vulkan": ("libtezhip_vulkan.so", "abi/vulkan.yugo", ["shader"]),
             "dxgi": ("libtezhip_dxgi.so", "abi/dxgi.yugo", ["shader"]),
             "d3d11": ("libtezhip_d3d11.so", "abi/d3d11.yugo", ["shader", "dxgi"]),
             "d3d10": ("libtezhip_d3d10.so", "abi/d3d10.yugo", ["shader", "dxgi", "d3d11"]),
             "d3d9": ("libtezhip_d3d9.so", "abi/d3d9.yugo", ["shader", "dxgi"]),
             "d3d8": ("libtezhip_d3d8.so", "abi/d3d8.yugo", ["shader", "dxgi", "d3d9"]),
             "d3d12": ("libtezhip_d3d12.so", "abi/d3d12.yugo", ["shader", "dxgi"]),
             "gl": ("libtezhip_gl.so", "abi/gl.yugo", ["shader"])}


def run(*command):
    done = subprocess.run([str(c) for c in command], cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    return done.returncode, f"{' '.join(str(c) for c in command)}\n{done.stdout[-5000:]}"


def together(jobs, workers):
    """Runs every job, then stops with the output of those that failed."""
    with ThreadPoolExecutor(max_workers=workers) as pool:
        failed = [text for code, text in pool.map(lambda job: run(*job), jobs) if code]
    if failed:
        raise SystemExit("\n\n".join(failed))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("names", nargs="*", choices=[[], *LIBRARIES], metavar="NAME")
    parser.add_argument("--debug", action="store_true")
    parser.add_argument("--objects", action="store_true", help="stop before linking")
    parser.add_argument("--link", action="store_true", help="link the objects already in OUT/work, as a Mac made them")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--jobs", type=int, default=min(8, os.cpu_count() or 2))
    parser.add_argument("--directx-include", default=str(toolchain.directx_headers()),
                        help="Microsoft's DirectX-Headers at yugo.toml's revision, for Direct3D 12")
    parser.add_argument("--vulkan-include", default="/usr/include" if platform.system() == "Linux" else "/opt/homebrew/opt/vulkan-headers/include")
    args = parser.parse_args()
    names = args.names or list(LIBRARIES)
    out = (ROOT / (args.out or f"build/linux/{'debug' if args.debug else 'release'}")).resolve()
    work = out / "work"
    modules = work / "modules"
    modules.mkdir(parents=True, exist_ok=True)

    def bind(name):
        header, allowed = BINDINGS[name]
        return [toolchain.compiler().with_name("yugo-bindgen"), "--header", header, "--allow-file", allowed, "--out-dir", work / "bindings" / name,
                "--target", TARGET, "--c-arg", f"-I{args.vulkan_include}", "--c-arg", "-Iinclude",
                "--c-arg", f"-I{args.directx_include}", "--c-arg", "-Iinclude/tezhip/stubs"]
    profile = [] if args.debug else ["-O2"]
    if not args.link:
        together([bind(name) for name in BINDINGS], args.jobs)
        for name in BINDINGS:
            # current.json names the set just made among those kept.
            made = work / "bindings" / name / json.loads((work / "bindings" / name / "current.json").read_text())["source"]
            (modules / f"{name}.yugo").write_text(made.read_text())
        together([[toolchain.compiler(), f"--target={TARGET}", "--link-libc=on", *profile, "-c", "-I", "src", "-I", modules, LIBRARIES[name][1], "-o", work / f"{name}.o"]
                  for name in names], args.jobs)
    absent = work / "metal_absent.c"
    code, text = run(sys.executable, "tools/metal_crossing.py", "--absent", absent)
    if code:
        raise SystemExit(text)
    if args.objects:
        print(f"{len(names)} objects in {work}")
        return
    together([["clang", "-O2", "-fPIC", "-c", absent, "-o", work / "metal_absent.o"],
              ["clang", "-O2", "-fPIC", "-Wall", "-Wextra", "-Werror", "-Iinclude", "-c", "native/linux/host.c", "-o", work / "host.o"],
              ["clang", "-O2", "-fPIC", "-c", "native/d3d12/guids.c", "-Iinclude", "-Iinclude/tezhip/stubs", f"-I{args.directx_include}", "-o", work / "guids.o"]], 2)
    for name in names:
        file, _, needs = LIBRARIES[name]
        # ELF lets the first library loaded take over a later one's symbols; each keeps to its own runtime.
        link = ["clang", "-shared", "-fuse-ld=lld", "-Wl,-z,defs", "-Wl,-Bsymbolic", "-Wl,--exclude-libs,ALL", f"-Wl,-soname,{file}", "-Wl,-rpath,$ORIGIN", work / f"{name}.o"]
        link += [] if name in ("shader", "session") else [work / "metal_absent.o", work / "host.o"]
        link += [work / "guids.o"] if name == "d3d12" else []
        link += [out / LIBRARIES[need][0] for need in needs]
        # --link runs on a different host with its own position-independent runtime.
        runtime = ROOT / "build/toolchain/lib/libyugo_runtime.a" if args.link else toolchain.runtime()
        together([[*link, runtime, *([] if name in ("shader", "session", "vulkan") else ["-lvulkan"]), "-lstdc++", "-lpthread", "-ldl", "-lm", "-o", out / file]], 1)
    manifest = (ROOT / "native/vulkan/TezhipVulkan.json").read_text().replace("libtezhip_vulkan.dylib", "libtezhip_vulkan.so")
    (out / "TezhipVulkan.json").write_text(manifest)
    print(f"{len(names)} libraries in {out}")


if __name__ == "__main__":
    main()
