#!/usr/bin/env python3
"""Fetch the third-party sample apps of Tezhip's sample gates.

Every source but one is a GitHub archive at a pinned commit, downloaded into
build/third_party/download (or copied from a --seed directory, searched by SHA-256), checked, and
unpacked under build/third_party/<name> with only the paths the samples need. The D3D12 samples'
repository is large, so its paths are fetched with git at the pinned commit instead (a partial,
sparse clone; git checks the content by its hashes).

  directx-sdk-samples walbourn/directx-sdk-samples (MIT): Direct3D11Tutorials 01 to 07.
  directxmath          microsoft/DirectXMath (MIT) at jun2026, the tutorials' math, header-only.
  dxvk-tests           doitsujin/dxvk-tests (zlib): its D3D11 test apps but D3D11On12, tiled
                       resources and video, and its D3D9 triangle, present and NV12 apps, with their common headers.
  imgui                ocornut/imgui (MIT) v1.93.1: Dear ImGui with its DX9 and Win32 backends and
                       its example_win32_directx9, and its GLFW and OpenGL 3
                       backends with example_glfw_opengl3, and OpenGL 2's.
  glfw                 glfw/glfw (zlib) 3.5.1: GLFW, built with EGL on Cocoa, and its
                       examples/triangle-opengles.c and five written for OpenGL 1 with
                       the glad, linmath, getopt and tinycthread they include.
  sdl                  libsdl-org/SDL (zlib) 3.4.20, the release archive: SDL and its
                       test/testgles2.c.
  dx-graphics-samples microsoft/DirectX-Graphics-Samples (MIT): the D3D12 HelloWorld samples,
                       nBodyGravity, ExecuteIndirect, PredicationQueries, MeshletRender with
                       its assets, and Multithreading with its scene.
  dx-sdk-samples       microsoft/DirectX-SDK-Samples (MIT): the June 2010 SDK's Direct3D 10
                       tutorials 01 to 07.
  llvm-mingw           mstorsjo/llvm-mingw 20261215 (Apache 2.0 with LLVM exceptions, ZPL and others): clang with
                       Windows' headers and libraries, for the samples as .exe files.
  tiledlighting11      GPUOpen-LibrariesAndSDKs/TiledLighting11 (MIT): AMD's Forward+ and tiled deferred
                       lighting of Sponza through Direct3D 11.
  mesa-demos           Mesa's demos: the OpenGL Programming Guide's examples (SGI's license, in each) and Mesa's own small programs, for
                       tests/samples/gl.py; mesa-glu, the GLU they are built with (SGI Free Software License B)
  learnopengl          JoeyDeVries/LearnOpenGL (CC BY-NC 4.0, run here as tests alone): its getting
                       started, lighting and advanced OpenGL chapters with their includes (glad, GLM,
                       stb_image) and textures, and its five guest programs for OpenGL
                       4.1 to 4.5.

Nothing here runs in `yugoc test`; tests/samples/samples.py builds and runs the apps."""
import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

root = Path(__file__).resolve().parents[2]
third_party = root / "build/third_party"
downloads = third_party / "download"
stamp_name = ".tezhip-fetch.json"

# name: (archive, address, SHA-256, the paths kept, below the archive's top directory)
SOURCES = {
    "directx-sdk-samples": ("directx-sdk-samples-1ad8f0f.tar.gz",
                            "https://codeload.github.com/walbourn/directx-sdk-samples/tar.gz/1ad8f0f6a3e4d9be7e54ca52640ac12b6565ab0c",
                            "05d2f343c4ccaf1154f217e5ebef8135f6d70a0fdf3306a1a65bcedb1cc8c5e6",
                            [r"LICENSE", r"Direct3D11Tutorials/Tutorial0[1-7]/.*"]),
    "directxmath": ("directxmath-93e6399.tar.gz",
                    "https://codeload.github.com/microsoft/DirectXMath/tar.gz/93e6399d6d15e1e57f80b5cea04d5a8eb892d693",
                    "5df86719dff4f5c10418de4ed3b2e8a77e41ccf8aeab3f74d2810a45e0935df7",
                    [r"LICENSE", r"Inc/.*"]),
    "dxvk-tests": ("dxvk-tests-257d9e4.tar.gz",
                   "https://codeload.github.com/doitsujin/dxvk-tests/tar.gz/257d9e47c1e6092df1f5da4ab36367769cb13f35",
                   "7c22812b723853d3f28bfe921ab11d3fe778d29be909555d0bbb26f2ca73b1a1",
                   [r"LICENSE", r"common/.*", r"d3d11/(d3d11_(triangle|compute|formats)|dxgi_adapters)\.cpp",
                    r"d3d9/d3d9_(triangle|present|nv12)\.cpp", r"d3d9/d3d9_nv12\.yuv\.h"]),
    "llvm-mingw": ("llvm-mingw-20261215-ucrt-macos-universal.tar.xz",
                   "https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/llvm-mingw-20261215-ucrt-macos-universal.tar.xz",
                   "b4351e7d29b9b0a706802a29e9006b0c617e06608d8d781d521d463c783bf46c",
                   [r"LICENSE.*", r"bin/.*", r"lib/.*", r"include/.*", r"x86_64-w64-mingw32/.*", r"i686-w64-mingw32/.*", r"generic-w64-mingw32/.*"]),
    "imgui": ("imgui-1ddd7ee.tar.gz",
              "https://codeload.github.com/ocornut/imgui/tar.gz/1ddd7ee13d12cf2663ca175141e38398fab39711",
              "746b8d9c2e5c636cb539b5495db4085b58bf724ec6d3f91d4a2dd2e02780196f",
              [r"LICENSE\.txt", r"imconfig\.h", r"imgui[^/]*\.(cpp|h)", r"imstb_[^/]*\.h",
               r"backends/imgui_impl_(dx9|win32|glfw|opengl2|opengl3)\.(cpp|h)", r"backends/imgui_impl_opengl3_loader\.h",
               r"examples/example_win32_directx9/main\.cpp", r"examples/example_glfw_opengl[23]/main\.cpp"]),
    "glfw": ("glfw-3.5.1.tar.gz", "https://codeload.github.com/glfw/glfw/tar.gz/refs/tags/3.5.1",
             "5234f4f29473e9a06bc7847d8371858dd135d38466eeeaa652fdc9f8f9ff0c20",
             [r"LICENSE\.md", r"CMakeLists\.txt", r"CMake/.*", r"src/.*", r"include/.*", r"deps/.*",
              r"examples/(triangle-opengles|gears|boing|wave|splitview|particles)\.c"]),
    "sdl": ("SDL3-3.4.20.tar.gz", "https://github.com/libsdl-org/SDL/releases/download/release-3.4.20/SDL3-3.4.20.tar.gz",
            "f3bb06f55bed9557227a700af2ea62e49497ebdf58037732a731a5fb3ef8581f", [r".*"]),
}

# name: (repository, commit, the paths kept), fetched with git.
GIT_SOURCES = {
    "dx-graphics-samples": ("https://github.com/microsoft/DirectX-Graphics-Samples.git", "68a2b1e97f71642924e74c7757ca21756ad221b5",
                            ["/LICENSE"] + [f"/Samples/Desktop/D3D12HelloWorld/src/Hello{name}/" for name in
                                            ("Window", "Triangle", "Texture", "Bundles", "ConstBuffers", "FrameBuffering")] +
                            ["/Samples/Desktop/D3D12nBodyGravity/src/", "/Samples/Desktop/D3D12ExecuteIndirect/src/",
                             "/Samples/Desktop/D3D12PredicationQueries/src/", "/Samples/Desktop/D3D12MeshShaders/src/MeshletRender/",
                             "/Samples/Desktop/D3D12MeshShaders/src/Assets/", "/Samples/Desktop/D3D12Multithreading/src/",
                             "/MiniEngine/Core/", "/MiniEngine/Model/", "/MiniEngine/ModelViewer/", "!/MiniEngine/ModelViewer/**/*.tga"]),
    "dx-sdk-samples": ("https://github.com/microsoft/DirectX-SDK-Samples.git", "07e3eaa10e7dd026ec9d95fe326db2d5c4227e1b",
                       ["/LICENSE"] + [f"/C++/Direct3D10/Tutorials/Tutorial{n:02}/" for n in range(1, 8)]),
    "tiledlighting11": ("https://github.com/GPUOpen-LibrariesAndSDKs/TiledLighting11.git", "8ee93c04f28bc731e823b4f47a45655664ee514f",
                        ["/LICENSE.txt", "/amd_sdk/inc/", "/amd_sdk/src/", "/dxut/Core/", "/dxut/Optional/", "/tiledlighting11/src/",
                         "/tiledlighting11/media/"]),
    "learnopengl": ("https://github.com/JoeyDeVries/LearnOpenGL.git", "a545a703f95893258d16dbe32f5ccbb6400fd213",
                    ["/LICENSE.md", "/includes/", "/src/glad.c", "/src/stb_image.cpp", "/src/1.getting_started/", "/src/2.lighting/",
                     "/src/4.advanced_opengl/", "/src/8.guest/2020/oit/", "/src/8.guest/2021/2.csm/",
                     "/src/8.guest/2021/3.tessellation/terrain_gpu_dist/", "/src/8.guest/2021/4.dsa/", "/src/8.guest/2022/5.computeshader_helloworld/",
                     "/resources/textures/", "/configuration/"]),
    "mesa-demos": ("https://gitlab.freedesktop.org/mesa/demos.git", "944dc93e84ce7218913dda14381e461cace0a8a4",
                   ["/src/redbook/", "/src/trivial/", "/src/demos/", "/src/util/", "/src/glad/", "/src/data/"]),
    "mesa-glu": ("https://gitlab.freedesktop.org/mesa/glu.git", "5e1394efd81c73060a32216739585f44b78b2b61", ["/include/", "/src/"]),
}

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("names", nargs="*", metavar="name", help=f"sources to fetch: {', '.join([*SOURCES, *GIT_SOURCES])} (default: all)")
parser.add_argument("--seed", type=Path, action="append", default=[],
                    help="a directory searched (recursively, by SHA-256) for a pinned archive before downloading it")
args = parser.parse_args()
if unknown := [name for name in args.names if name not in SOURCES and name not in GIT_SOURCES]:
    parser.error(f"unknown source {', '.join(unknown)}; choose from {', '.join([*SOURCES, *GIT_SOURCES])}")


def digest(path):
    hash = hashlib.sha256()
    with open(path, "rb") as file:
        while block := file.read(1 << 20):
            hash.update(block)
    return hash.hexdigest()


def download(path, address, expected):
    if path.is_file() and digest(path) == expected:
        return path
    path.parent.mkdir(parents=True, exist_ok=True)
    partial = path.with_name(path.name + ".partial")
    seed = next((p for d in args.seed for p in d.rglob("*") if p.is_file() and digest(p) == expected), None)
    if seed:
        print(f"  copying {seed}")
        shutil.copyfile(seed, partial)
    else:
        print(f"  downloading {address}")
        with urllib.request.urlopen(address, timeout=120) as response, open(partial, "wb") as file:
            shutil.copyfileobj(response, file, 1 << 20)
    actual = digest(partial)
    if actual != expected:
        partial.unlink()
        sys.exit(f"fetch: {address} has SHA-256 {actual}, expected {expected}")
    partial.replace(path)
    return path


def fetch(name):
    tree = third_party / name
    source = SOURCES[name]
    stamp = tree / stamp_name
    if stamp.is_file() and json.loads(stamp.read_text()) == list(source):
        print(f"{name}: up to date in {tree.relative_to(root)}")
        return
    print(f"{name}:")
    archive, address, sha256, kept = source
    patterns = [re.compile(p) for p in kept]

    def keep(member, path):
        """Drops the top directory, keeps only the listed paths, then applies the data filter."""
        _, _, rest = member.name.partition("/")
        if not rest or not any(p.fullmatch(rest) for p in patterns):
            return None
        changes = {"name": rest}
        if member.islnk():
            changes["linkname"] = member.linkname.partition("/")[2]
        return tarfile.data_filter(member.replace(**changes, deep=False), path)

    staging = tree.with_name(name + ".partial")
    shutil.rmtree(staging, ignore_errors=True)
    staging.mkdir(parents=True)
    with tarfile.open(download(downloads / archive, address, sha256)) as unpacked:
        unpacked.extractall(staging, filter=keep)
    (staging / stamp_name).write_text(json.dumps(list(source), indent=1) + "\n")
    shutil.rmtree(tree, ignore_errors=True)
    staging.rename(tree)
    print(f"  unpacked into {tree.relative_to(root)}")


def git(tree, *arguments):
    result = subprocess.run(["git", "-C", str(tree), *arguments], capture_output=True, text=True)
    if result.returncode:
        sys.exit(f"fetch: git {' '.join(arguments[:2])} failed: {result.stderr.strip()}")
    return result.stdout.strip()


def fetch_git(name):
    """A partial clone of the pinned commit with only the listed paths checked out."""
    tree = third_party / name
    repository, commit, paths = GIT_SOURCES[name]
    if (tree / ".git").is_dir() and git(tree, "rev-parse", "HEAD") == commit and sorted(git(tree, "sparse-checkout", "list").split()) == sorted(paths):
        print(f"{name}: up to date in {tree.relative_to(root)}")
        return
    print(f"{name}:\n  fetching {repository} at {commit[:12]}")
    staging = tree.with_name(name + ".partial")
    shutil.rmtree(staging, ignore_errors=True)
    staging.mkdir(parents=True)
    git(staging, "init", "--quiet")
    git(staging, "remote", "add", "origin", repository)
    git(staging, "fetch", "--quiet", "--depth", "1", "--filter=blob:none", "origin", commit)
    git(staging, "sparse-checkout", "set", "--no-cone", *paths)
    git(staging, "checkout", "--quiet", commit)
    shutil.rmtree(tree, ignore_errors=True)
    staging.rename(tree)
    print(f"  checked out into {tree.relative_to(root)}")


for name in args.names or [*SOURCES, *GIT_SOURCES]:
    fetch_git(name) if name in GIT_SOURCES else fetch(name)
