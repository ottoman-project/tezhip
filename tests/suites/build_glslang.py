#!/usr/bin/env python3
"""Build the pinned glslang 16.6.0's glslangValidator, suite X11's oracle (tests/suites/glsl_corpus.py).

Test tooling only, never linked into Tezhip. Run tests/suites/fetch.py glslang first. CMake
configures the fetched tree out of source in build/third_party/glslang-build (Ninja, Release),
builds the one target glslang-standalone (the glslang executable and its glslangValidator
link), and copies both into build/third_party/glslang-install/bin:

  bin/glslang            the reference GLSL compiler's command-line tool
  bin/glslangValidator   the same tool by its traditional name (a symbolic link)

No SPIRV-Tools (ENABLE_OPT=OFF: X11 validates GLSL, it needs no SPIR-V optimizer), no HLSL
front end, no tests and no external dependencies; nothing is downloaded. glslang's build runs
one script of its tree, gen_extension_headers.py (through CMake's Python 3), which writes a
header into the build directory. CMake and Ninja are taken from PATH, else from Homebrew
(/opt/homebrew/bin or ~/.homebrew/bin); --cmake and --ninja name others.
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
parser.add_argument("--cmake", default=tool("cmake"))
parser.add_argument("--ninja", default=tool("ninja"))
parser.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
args = parser.parse_args()

source = third_party / "glslang"
if not (source / "CMakeLists.txt").is_file() or not (source / ".tezhip-fetch.json").is_file():
    sys.exit(f"build_glslang: {source.relative_to(root)} is missing; run tests/suites/fetch.py glslang")
work = third_party / "glslang-build"
prefix = third_party / "glslang-install"
stamp = prefix / ".tezhip-build.json"
OPTIONS = ["-DCMAKE_BUILD_TYPE=Release", "-DENABLE_OPT=OFF", "-DENABLE_HLSL=OFF", "-DGLSLANG_TESTS=OFF",
           "-DBUILD_EXTERNAL=OFF", "-DENABLE_GLSLANG_BINARIES=ON", "-DGLSLANG_ENABLE_INSTALL=OFF",
           "-DBUILD_SHARED_LIBS=OFF", "-DENABLE_PCH=OFF"]
pins = {"source": json.loads((source / ".tezhip-fetch.json").read_text()), "options": OPTIONS}
validator = prefix / "bin/glslangValidator"
if stamp.is_file() and json.loads(stamp.read_text()) == pins and validator.is_file():
    print(f"glslang: up to date in {prefix.relative_to(root)}")
    sys.exit(0)

shutil.rmtree(work, ignore_errors=True)
shutil.rmtree(prefix, ignore_errors=True)
work.mkdir(parents=True)
configure = [args.cmake, "-S", str(source), "-B", str(work), "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={args.ninja}", *OPTIONS]
build = [args.cmake, "--build", str(work), "--target", "glslang-standalone", "--parallel", str(args.jobs)]
log = work / "build.log"
with open(log, "w") as output:
    for step, command in (("configure", configure), ("build glslang-standalone", build)):
        print(f"  {step}")
        if subprocess.run(command, stdout=output, stderr=subprocess.STDOUT).returncode:
            sys.exit(f"build_glslang: {step} failed; see {log.relative_to(root)}")
(prefix / "bin").mkdir(parents=True)
shutil.copy2(work / "StandAlone/glslang", prefix / "bin/glslang")
validator.symlink_to("glslang")
version = subprocess.run([str(validator), "--version"], capture_output=True, text=True)
if version.returncode:
    sys.exit(f"build_glslang: {validator.relative_to(root)} --version failed")
stamp.write_text(json.dumps(pins, indent=1) + "\n")
print(f"glslang: installed into {prefix.relative_to(root)} ({version.stdout.splitlines()[0]})")
