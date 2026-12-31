#!/usr/bin/env python3
"""Check a macOS install or unpacked package using only its own Tezhip headers and libraries."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BREW = Path("/opt/homebrew/opt")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("prefix", type=Path)
    parser.add_argument("--no-gpu", action="store_true", help="compile rendering clients without running them")
    parser.add_argument("--vulkan-include", type=Path, default=BREW / "vulkan-headers/include")
    parser.add_argument("--vulkan-library", type=Path, default=BREW / "vulkan-loader/lib/libvulkan.dylib")
    parser.add_argument("--vulkan-driver", type=Path, default=BREW / "molten-vk/etc/vulkan/icd.d/MoltenVK_icd.json")
    args = parser.parse_args()
    prefix = args.prefix.resolve()
    include, lib = prefix / "include", prefix / "lib"
    manifest = prefix / "share/vulkan/icd.d/TezhipVulkan.json"
    icd = manifest.parent / json.loads(manifest.read_text())["ICD"]["library_path"]
    env = {k: v for k, v in os.environ.items() if not k.startswith(("DYLD_", "TEZHIP_", "VK_"))}
    for key in ("CPATH", "C_INCLUDE_PATH", "LIBRARY_PATH"):
        env.pop(key, None)

    def run(*command, **settings):
        subprocess.run(command, check=True, cwd=ROOT, env={**env, **settings}, timeout=90)

    notices = prefix / "share/licenses/tezhip"
    for name in ("LICENSE", "LICENSE-MIT", "LICENSE-APACHE", "THIRD_PARTY_NOTICES.md"):
        if (notices / name).read_bytes() != (ROOT / name).read_bytes():
            sys.exit(f"Installed {name} differs from the source")
    if not (notices / "DirectX-Headers-LICENSE").stat().st_size:
        sys.exit("Empty DirectX-Headers license")

    # Check every installed binary, including the ICD's private shader library.
    libraries = ("d3d8", "d3d9", "d3d10", "d3d11", "d3d12", "dxgi", "gl", "session", "shader")
    paths = [lib / f"libtezhip_{name}.dylib" for name in libraries]
    paths.extend([lib / "libEGL.dylib", lib / "libGLESv2.dylib", icd, manifest.parent / "libtezhip_shader.dylib"])
    for path in (prefix / "bin/rumic", *paths):
        if not path.resolve(strict=True).is_relative_to(prefix):
            sys.exit(f"{path} resolves outside the install")
        run("/usr/bin/codesign", "--verify", path)
        commands = subprocess.check_output(["otool", "-l", path], text=True)
        for line in commands.splitlines():
            if line.lstrip().startswith(("path ", "name ")) and any(part in line for part in (str(ROOT), "/Users/", "/.yugo/")):
                sys.exit(f"{path} contains a build-machine path: {line.strip()}")

    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir=ROOT / "build", prefix="install-test-") as directory:
        work = Path(directory)

        def client(name, source, *flags):
            binary = work / name
            run("clang", "-O2", "-I", include, "-L", lib, f"-Wl,-rpath,{lib}", source, *flags, "-o", binary)
            return binary

        run(prefix / "bin/rumic", "dxil", "msl", "tests/scene/tile.frag.dxil", work / "tile.metal")
        if "fragment " not in (work / "tile.metal").read_text():
            sys.exit("rumic produced no fragment function")
        run(client("session", "tests/session.c", "-ltezhip_session"))
        run(client("entry", "tests/gl/entry.c"), lib / "libEGL.dylib", lib / "libGLESv2.dylib")
        vk = client("vulkan", "tests/scene/vulkan.c", "-I", args.vulkan_include, args.vulkan_library, "-ltezhip_session")
        d11 = client("d3d11", "tests/d3d11/shaders.c", "-ltezhip_d3d11")
        d12 = client("d3d12", "tests/d3d12/graphics.c", "tests/vulkan/layer.m", "-I", include / "tezhip/stubs",
                     "-fobjc-arc", "-framework", "Metal", "-framework", "QuartzCore", "-framework", "Foundation",
                     "-ltezhip_d3d12", "-ltezhip_dxgi")
        if args.no_gpu:
            print("Installed CLI, session and GL entry points passed. Rendering clients compiled only.")
            return
        grid = [sys.executable, "tests/scene/grid.py"]
        for target, adapter in (("metal", "Tezhip Metal"), ("vulkan", "Tezhip Vulkan")):
            run(*grid, "vulkan", vk, "native", "tests/scene/tile.vert.spv", "tests/scene/tile.frag.spv", "256",
                VK_DRIVER_FILES=manifest, TEZHIP_VULKAN_TARGET=target, TEZHIP_ADAPTER_CONTAINS=adapter,
                TEZHIP_HOST_VULKAN_DRIVER=args.vulkan_driver)
            run(*grid, "d3d11", d11, "tests/scene/tile.vert.dxbc", "tests/scene/tile.frag.dxbc",
                TEZHIP_D3D11_TARGET=target, VK_DRIVER_FILES=args.vulkan_driver)
            run(*grid, "d3d12", d12, "tests/scene/tile.1_1.rootsig", "tests/scene/tile.vert.dxil",
                "tests/scene/tile.frag.dxil", TEZHIP_D3D12_TARGET=target, VK_DRIVER_FILES=args.vulkan_driver)
            print(f"Installed Vulkan, D3D11 and D3D12 pixel and packet checks passed on {target}", flush=True)


if __name__ == "__main__":
    main()
