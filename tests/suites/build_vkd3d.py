#!/usr/bin/env python3
"""Build the pinned vkd3d 2.1 that the Direct3D 11 suites and HLSL fixtures use.

Test tooling only, never linked into Tezhip. Run tests/suites/fetch.py first. The source
is copied into build/third_party/vkd3d-build/src (autotools writes into its tree), built
against the pinned SPIR-V headers and Homebrew's Vulkan headers and loader, and installed
into build/third_party/vkd3d-install:

  bin/vkd3d-compiler         HLSL to DXBC for fixtures (vkd3d-compiler -x hlsl -p vs_5_0 ...)
  lib/libvkd3d-shader.a      for suite X1's shader_runner
  lib/libvkd3d-utils.a       D3DCompile and D3DReflect for the sample apps
  build/include/config.h     the configuration shader_runner compiles against

Static libraries; no tests, demos or optional libraries. vkd3d's HLSL grammar needs
Bison 3; macOS ships 2.3, so --bison names a newer one (default: Homebrew's).
Metal is left to configure's own test: with --without-metal, vkd3d 2.1's configure never
defines the Objective-C conditional its makefiles name (am__fastdepOBJC) and fails.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[2]
third_party = root / "build/third_party"
parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--bison", default="/opt/homebrew/opt/bison/bin/bison")
parser.add_argument("--flex", default="/usr/bin/flex")
parser.add_argument("--vulkan", type=Path, default=Path("/opt/homebrew"),
                    help="prefix holding include/vulkan and lib/libvulkan (vkd3d's configure links a loader)")
parser.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
args = parser.parse_args()

source = third_party / "vkd3d"
headers = third_party / "spirv-headers/include"
for required in (source / "configure", headers / "spirv/unified1/spirv.h"):
    if not required.exists():
        sys.exit(f"build_vkd3d: {required.relative_to(root)} is missing; run tests/suites/fetch.py vkd3d spirv-headers")
work = third_party / "vkd3d-build"
prefix = third_party / "vkd3d-install"
stamp = prefix / ".tezhip-build.json"
pins = {"source": json.loads((source / ".tezhip-fetch.json").read_text()),
        "spirv-headers": json.loads((third_party / "spirv-headers/.tezhip-fetch.json").read_text()),
        "bison": args.bison, "vulkan": str(args.vulkan)}
if stamp.is_file() and json.loads(stamp.read_text()) == pins and (prefix / "bin/vkd3d-compiler").is_file():
    print(f"vkd3d: up to date in {prefix.relative_to(root)}")
    sys.exit(0)

shutil.rmtree(work, ignore_errors=True)
shutil.rmtree(prefix, ignore_errors=True)
shutil.copytree(source, work / "src", symlinks=True)
(work / "build").mkdir(parents=True)
env = dict(os.environ, BISON=args.bison, FLEX=args.flex,
           CPPFLAGS=f"-I{args.vulkan / 'include'} -I{headers}", LDFLAGS=f"-L{args.vulkan / 'lib'}")
configure = [str(work / "src/configure"), f"--prefix={prefix}", "--disable-shared", "--enable-static",
             "--disable-tests", "--disable-demos", "--disable-doxygen-doc", "--without-ncurses",
             "--without-opengl", "--without-xcb", "--without-spirv-tools"]
log = work / "build.log"
with open(log, "w") as output:
    for command in (configure, ["make", f"-j{args.jobs}"], ["make", "install"]):
        print("  " + " ".join(Path(command[0]).name if i == 0 else part for i, part in enumerate(command)))
        if subprocess.run(command, cwd=work / "build", env=env, stdout=output, stderr=subprocess.STDOUT).returncode:
            sys.exit(f"build_vkd3d: {Path(command[0]).name} failed; see {log.relative_to(root)}")
(prefix / "build/include").mkdir(parents=True)
shutil.copyfile(work / "build/include/config.h", prefix / "build/include/config.h")
stamp.write_text(json.dumps(pins, indent=1) + "\n")
print(f"vkd3d: installed into {prefix.relative_to(root)}")
