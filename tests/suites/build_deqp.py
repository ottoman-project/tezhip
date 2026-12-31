#!/usr/bin/env python3
"""Build VK-GL-CTS's dEQP-EGL, dEQP-GLES2, dEQP-GLES3 and the KHR tests (glcts) for macOS over Tezhip's EGL, suite X10.

Test tooling only, never linked into Tezhip. Run tests/suites/fetch.py with vk-gl-cts, cts-spirv-tools,
cts-glslang, cts-spirv-headers, cts-libpng, cts-amber and cts-jsoncpp first. This script then prepares the
fetched VK-GL-CTS tree as its own external/fetch_sources.py would, and adds Tezhip's target:

  external/<name>/src       links to build/third_party/cts-<name> (spirv-tools, glslang, spirv-headers,
                            libpng, amber, jsoncpp), where fetch_sources.py would clone them
  cts-libpng/pnglibconf.h   libpng's scripts/pnglibconf.h.prebuilt, as fetch_sources.py copies it
  targets/tezhip            tests/suites/deqp/tezhip.cmake: dEQP's framework with Tezhip's platform
                            (tests/suites/deqp/tcuTezhipPlatform.cpp; VK-GL-CTS has no EGL platform for
                            macOS), loading EGL at run time and GL ES through eglGetProcAddress

CMake configures it out of source in build/third_party/deqp-build (Ninja, Release; libpng the pinned one,
zlib the SDK's), and builds the module executables named (default: all):

  deqp-build/modules/egl/deqp-egl
  deqp-build/modules/gles2/deqp-gles2     with its data (shaders, images) beside it, in gles2/
  deqp-build/modules/gles3/deqp-gles3     likewise, in gles3/
  deqp-build/modules/gles31/deqp-gles31   likewise, in gles31/
  deqp-build/external/openglcts/modules/glcts
                                          Khronos's KHR-GLES3 and KHR-GL33 (and the rest of the KHR tests),
                                          its data in gl_cts/ beside it

The build writes nothing outside build/third_party (jsoncpp's configuration writes its config.h into its
own fetched tree, as it does in a VK-GL-CTS checkout). CMake and Ninja are taken from PATH, else from
Homebrew (/opt/homebrew/bin or ~/.homebrew/bin); --cmake and --ninja name others.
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
HOMEBREW = [Path("/opt/homebrew/bin"), Path.home() / ".homebrew/bin"]
DEPENDENCIES = ["spirv-tools", "glslang", "spirv-headers", "libpng", "amber", "jsoncpp"]
MODULES = {"egl": "modules/egl/deqp-egl", "gles2": "modules/gles2/deqp-gles2", "gles3": "modules/gles3/deqp-gles3",
           "gles31": "modules/gles31/deqp-gles31",
           "glcts": "external/openglcts/modules/glcts"}


def tool(name):
    """`name` on PATH, else in a Homebrew prefix, else the bare name (which fails visibly)."""
    found = shutil.which(name)
    if found:
        return found
    for prefix in HOMEBREW:
        if (prefix / name).is_file():
            return str(prefix / name)
    return name


parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("modules", nargs="*", choices=[*MODULES, []], metavar="module",
                    help=f"modules to build: {', '.join(MODULES)} (default: all)")
parser.add_argument("--cmake", default=tool("cmake"))
parser.add_argument("--ninja", default=tool("ninja"))
parser.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
args = parser.parse_args()
modules = args.modules or list(MODULES)

source = third_party / "vk-gl-cts"
for name in ["vk-gl-cts", *(f"cts-{dependency}" for dependency in DEPENDENCIES)]:
    if not (third_party / name / ".tezhip-fetch.json").is_file():
        sys.exit(f"build_deqp: build/third_party/{name} is missing; run tests/suites/fetch.py {name}")

# The tree as fetch_sources.py leaves it, plus Tezhip's target.
for dependency in DEPENDENCIES:
    link = source / "external" / dependency / "src"
    link.parent.mkdir(parents=True, exist_ok=True)
    if link.is_symlink() or link.exists():
        if not link.is_symlink():
            sys.exit(f"build_deqp: {link.relative_to(root)} exists and is not a link")
        link.unlink()
    link.symlink_to(Path("../../..") / f"cts-{dependency}")
libpng = third_party / "cts-libpng"
shutil.copyfile(libpng / "scripts/pnglibconf.h.prebuilt", libpng / "pnglibconf.h")
target = source / "targets/tezhip"
target.mkdir(exist_ok=True)
shutil.copyfile(root / "tests/suites/deqp/tezhip.cmake", target / "tezhip.cmake")

work = third_party / "deqp-build"
OPTIONS = ["-DCMAKE_BUILD_TYPE=Release", "-DDEQP_TARGET=tezhip", f"-DTEZHIP_DEQP_DIR={root / 'tests/suites/deqp'}",
           "-DCMAKE_DISABLE_FIND_PACKAGE_PNG=ON"]
pins = {"sources": {name: json.loads((third_party / name / ".tezhip-fetch.json").read_text())
                    for name in ["vk-gl-cts", *(f"cts-{dependency}" for dependency in DEPENDENCIES)]},
        "options": OPTIONS}
stamp = work / ".tezhip-build.json"
if not (stamp.is_file() and json.loads(stamp.read_text()) == pins):
    shutil.rmtree(work, ignore_errors=True)
work.mkdir(parents=True, exist_ok=True)

log = work / "build.log"
configure = [args.cmake, "-S", str(source), "-B", str(work), "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={args.ninja}", *OPTIONS]
build = [args.cmake, "--build", str(work), "--parallel", str(args.jobs), "--target",
         *(Path(MODULES[module]).name for module in modules)]
with open(log, "w") as output:
    steps = [("build " + ", ".join(modules), build)]
    if not (work / "build.ninja").is_file():
        steps.insert(0, ("configure", configure))
    for step, command in steps:
        print(f"  {step}")
        if subprocess.run(command, stdout=output, stderr=subprocess.STDOUT).returncode:
            sys.exit(f"build_deqp: {step} failed; see {log.relative_to(root)}")
stamp.write_text(json.dumps(pins, indent=1) + "\n")
for module in modules:
    print(f"deqp: {(work / MODULES[module]).relative_to(root)}")
