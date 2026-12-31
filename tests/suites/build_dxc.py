#!/usr/bin/env python3
"""Build the pinned DirectX Shader Compiler (DXC) that the D3D12 suites compile SM 6 HLSL with.

Test tooling only, never linked into Tezhip. DXC v1.9.2609 (NCSA/MIT-style LLVM licence) has
no macOS release binaries, so it is built here from source:

  - GitHub archives of the release commit and of the submodules a build without tests
    needs (DirectX-Headers, SPIRV-Headers, SPIRV-Tools: DXC's CMakeLists forces SPIR-V
    code generation on outside Windows), checked against their SHA-256. Archives hold no
    history, so they are smaller than even a shallow clone.
  - CMake with DXC's cmake/caches/PredefinedParams.cmake, Release, tests and assertions off;
    only the dxc and dxcompiler targets are built.
  - dxc and libdxcompiler.dylib are installed into build/deps/dxc/{bin,lib}, a small
    compile checks them, and the source and build trees are deleted. The archives stay in
    build/deps/dxc-work/download for a rebuild.

The build needs a few GB while it runs. It refuses to start with less than --need free,
and a watcher stops it (and deletes its trees) if free space falls below --min-free.
"""
import argparse
import hashlib
import json
import os
import shutil
import signal
import subprocess
import sys
import tarfile
import threading
import time
import urllib.request
from pathlib import Path

root = Path(__file__).resolve().parents[2]
deps = root / "build/deps"
work = deps / "dxc-work"
downloads = work / "download"
prefix = deps / "dxc"
stamp = prefix / ".tezhip-build.json"

RELEASE = "v1.9.2609"
# name: (GitHub repository, commit, archive SHA-256, path in DXC's tree)
SOURCES = {
    "dxc": ("microsoft/DirectXShaderCompiler", "01b62ad47db7dee3dd33f90e7339cf9e860b3f93",
            "c48c223df13ba425fd9beda9843754defbcd379a3811a6a0e590110be57168c7", ""),
    "directx-headers": ("microsoft/DirectX-Headers", "980971e835876dc0cde415e8f9bc646e64667bf7",
                        "b5a4b6d8806ff7f29f19879f83d015dbe8740676d4ca0b48647a789cc7773c4e", "external/DirectX-Headers"),
    "spirv-headers": ("KhronosGroup/SPIRV-Headers", "496543121ce6419f23d6fa5d7194ba66c36212d2",
                      "a9bb9c48713245eacf97cc539b6f1d45405a92d8813f8b82e635f0a085ee9898", "external/SPIRV-Headers"),
    "spirv-tools": ("KhronosGroup/SPIRV-Tools", "ef96ed763b43b59b33b31b362f09a02b729fa1c9",
                    "82c62146083fd558735a3171cf97cfc47903ca7d368482e87f94bd44883c0f00", "external/SPIRV-Tools"),
}
GB = 1 << 30

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
parser.add_argument("--need", type=float, default=3.0, help="GB free required to start (default 3)")
parser.add_argument("--min-free", type=float, default=1.5, help="GB free below which the build is stopped (default 1.5)")
parser.add_argument("--ninja", default=shutil.which("ninja") or "ninja")
parser.add_argument("--cmake", default=shutil.which("cmake") or "cmake")
args = parser.parse_args()


def free_bytes():
    return shutil.disk_usage(deps).free


def digest(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def archive(name):
    repository, commit, expected, _ = SOURCES[name]
    path = downloads / f"{name}-{commit[:7]}.tar.gz"
    if not path.is_file() or digest(path) != expected:
        print(f"  download {name} {commit[:12]}")
        partial = path.with_suffix(".part")
        with urllib.request.urlopen(f"https://codeload.github.com/{repository}/tar.gz/{commit}") as response, open(partial, "wb") as out:
            shutil.copyfileobj(response, out)
        actual = digest(partial)
        if actual != expected:
            partial.unlink()
            sys.exit(f"build_dxc: {name}'s archive has SHA-256 {actual}, not the pinned {expected}")
        partial.replace(path)
    return path


def unpack(path, into):
    # The archive's one top directory dropped; members are refused outside `into`.
    with tarfile.open(path) as tar:
        members = []
        for member in tar.getmembers():
            parts = Path(member.name).parts
            if len(parts) < 2:
                continue
            member.name = str(Path(*parts[1:]))
            members.append(member)
        tar.extractall(into, members=members, filter="data")


pins = {"release": RELEASE, "sources": {name: source[1] for name, source in SOURCES.items()}}
if stamp.is_file() and json.loads(stamp.read_text()) == pins and (prefix / "bin/dxc").is_file():
    print(f"dxc: up to date in {prefix.relative_to(root)}")
    sys.exit(0)

deps.mkdir(parents=True, exist_ok=True)
downloads.mkdir(parents=True, exist_ok=True)
if free_bytes() < args.need * GB:
    sys.exit(f"build_dxc: {free_bytes() / GB:.1f} GB free, under the {args.need} GB needed to start")
source = work / "src"
tree = work / "build"
shutil.rmtree(source, ignore_errors=True)
shutil.rmtree(tree, ignore_errors=True)
shutil.rmtree(prefix, ignore_errors=True)
for name in SOURCES:
    unpack(archive(name), source / SOURCES[name][3])
tree.mkdir(parents=True)

# Git above the tree must not be taken for DXC's (its version script asks git, and build/
# sits inside Tezhip's repository): the version then reads as a private build.
env = dict(os.environ, GIT_CEILING_DIRECTORIES=str(work))
configure = [args.cmake, "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={args.ninja}",
             "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_OSX_ARCHITECTURES=arm64", "-DLLVM_ENABLE_ASSERTIONS=OFF",
             "-DHLSL_INCLUDE_TESTS=OFF", "-DSPIRV_BUILD_TESTS=OFF", "-DLLVM_INCLUDE_TESTS=OFF", "-DLLVM_BUILD_TESTS=OFF",
             "-DCLANG_INCLUDE_TESTS=OFF", "-DLLVM_APPEND_VC_REV=OFF",
             "-C", str(source / "cmake/caches/PredefinedParams.cmake"), "-S", str(source), "-B", str(tree)]
build = [args.ninja, "-C", str(tree), f"-j{args.jobs}", "dxc", "dxcompiler"]
log = work / "build.log"
stopped = threading.Event()
low = [float("inf")]


def build_step(command, output):
    process = subprocess.Popen(command, cwd=tree, env=env, stdout=output, stderr=subprocess.STDOUT, start_new_session=True)

    def watch():
        while process.poll() is None:
            free = free_bytes()
            low[0] = min(low[0], free)
            if free < args.min_free * GB:
                stopped.set()
                os.killpg(process.pid, signal.SIGTERM)
                return
            time.sleep(5)

    watcher = threading.Thread(target=watch, daemon=True)
    watcher.start()
    code = process.wait()
    watcher.join()
    return code


started = time.time()
with open(log, "w") as output:
    for command in (configure, build):
        print("  " + " ".join(Path(part).name if i == 0 else part for i, part in enumerate(command[:4])) + " ...")
        code = build_step(command, output)
        if stopped.is_set():
            shutil.rmtree(tree, ignore_errors=True)
            shutil.rmtree(source, ignore_errors=True)
            sys.exit(f"build_dxc: stopped with {free_bytes() / GB:.1f} GB free (under {args.min_free} GB); trees deleted")
        if code:
            sys.exit(f"build_dxc: {Path(command[0]).name} failed; see {log.relative_to(root)}")

# dxc finds libdxcompiler through @rpath: the install keeps bin/ and lib/ side by side.
(prefix / "bin").mkdir(parents=True)
(prefix / "lib").mkdir(parents=True)
shutil.copy2(tree / "bin/dxc", prefix / "bin/dxc")
shutil.copy2(tree / "lib/libdxcompiler.dylib", prefix / "lib/libdxcompiler.dylib")
rpaths = subprocess.run(["otool", "-l", str(prefix / "bin/dxc")], capture_output=True, text=True).stdout
if "@executable_path/../lib" not in rpaths:
    subprocess.run(["install_name_tool", "-add_rpath", "@executable_path/../lib", str(prefix / "bin/dxc")], check=True)
    subprocess.run(["codesign", "-f", "-s", "-", str(prefix / "bin/dxc")], check=True, capture_output=True)
build_bytes = sum(f.stat().st_size for f in tree.rglob("*") if f.is_file())
shutil.rmtree(tree, ignore_errors=True)
shutil.rmtree(source, ignore_errors=True)

# A small compile: a pixel shader to DXIL.
check = work / "check"
check.mkdir(exist_ok=True)
(check / "check.hlsl").write_text("float4 main(float4 p : SV_Position) : SV_Target { return p * 0.5; }\n")
result = subprocess.run([str(prefix / "bin/dxc"), "-T", "ps_6_0", "-E", "main", "-Fo", str(check / "check.dxil"), str(check / "check.hlsl")],
                        capture_output=True, text=True)
if result.returncode or not (check / "check.dxil").is_file() or (check / "check.dxil").read_bytes()[:4] != b"DXBC":
    sys.exit(f"build_dxc: the installed dxc failed a compile: {result.stderr.strip()}")
shutil.rmtree(check)
stamp.write_text(json.dumps(pins, indent=1) + "\n")
print(f"dxc: {RELEASE} installed into {prefix.relative_to(root)} in {(time.time() - started) / 60:.0f} min; "
      f"build tree {build_bytes / GB:.1f} GB at the end, lowest free {low[0] / GB:.1f} GB")
