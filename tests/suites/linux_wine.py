#!/usr/bin/env python3
"""X2 (Wine's dlls/d3d11/tests/d3d11.c) and X12 to X14 (its Direct3D 10 tests) on Linux over host Vulkan, run there from
the root of a Tezhip checkout.

It takes the adapted source and the generated headers from a macOS build of the suites (tests/suites/suites.py build x2:
build/suites/generated), the sources tests/suites/fetch.py pins (build/third_party/wine), and vkd3d's static libraries
configured and built in build/third_party/vkd3d-build/build. Each test function runs in a process of its own
(wine/run.py), with a headless window (compat/window_linux.c); results go to build/suites/results/<suite>-linux/.

  python3 tests/suites/linux_wine.py [--suite x2|x12|x13|x14 ...] [--jobs N] [--validate] [TEST...]
"""
import argparse, concurrent.futures, json, os, shutil, subprocess, sys
from pathlib import Path

here = Path(__file__).resolve().parent
root = here.parents[1]
libraries = root / "build/linux/release"
out = root / "build/suites"
generated = out / "generated"
third_party = root / "build/third_party"
vkd3d, built = third_party / "vkd3d", third_party / "vkd3d-build/build"
parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--suite", action="append", choices=["x2", "x12", "x13", "x14"], help="x2 when none is named")
parser.add_argument("--jobs", type=int, default=6)
parser.add_argument("--timeout", type=int, default=60)
parser.add_argument("--validate", action="store_true", help="Khronos's validation layer, its messages in each test's log")
parser.add_argument("--keep", action="store_true", help="run the executable already built")
parser.add_argument("tests", nargs="*")
args = parser.parse_args()

# Each suite's files: Wine's DLL and test. X13's third, d3dcompiler_43's reflection.c, uses no GPU and runs on macOS alone.
SUITES = {"x2": [("d3d11", "d3d11")], "x12": [("d3d10core", "d3d10core")],
          "x13": [("d3d10_1", "d3d10_1"), ("d3d10", "device")], "x14": [("d3d10", "effect")]}
env = dict(os.environ, TEZHIP_D3D11_TARGET="vulkan", TEZHIP_SUITES_VKD3D="1")
env.setdefault("VK_DRIVER_FILES", "/usr/share/vulkan/icd.d/nvidia_icd.x86_64.json")
if args.validate: env["VK_INSTANCE_LAYERS"] = "VK_LAYER_KHRONOS_validation"


def build(source, file, exe):
    flags = [f'-DTEZHIP_WINE_MODULE="{file}"', f"-DTEZHIP_WINE_FUNC=func_{file}", "-DTEZHIP_SUITES_D3D10", "-fshort-wchar", "-D_GNU_SOURCE", "-I", here / "wine", "-I", here / "compat", "-I", generated,
             "-I", root / "include", "-I", third_party / "wine/include", "-I", vkd3d / "include", "-I", vkd3d / "include/private",
             "-I", built / "include", "-I", built / "include/private"]
    sources = [source, here / "wine/testlist.c", here / "wine/d3d10_device.c", here / "compat/win32.c", here / "compat/window_linux.c"]
    link = [built / f".libs/lib{name}.a" for name in ("vkd3d-utils", "vkd3d", "vkd3d-shader", "vkd3d-common")]
    # Tezhip's libraries first: vkd3d-utils defines D3D10ReflectShader too.
    command = ["clang", "-g", "-w", *flags, *sources, "-L", libraries, *(f"-ltezhip_{n}" for n in ("d3d10", "d3d11", "dxgi")), *link,
               f"-Wl,-rpath,{libraries}", "-lvulkan", "-lm", "-lpthread", "-ldl", "-o", exe]
    return subprocess.run([str(c) for c in command]).returncode == 0


def run(suite, dll, file):
    name = "d3d11" if suite == "x2" else f"{dll}_{file}"
    exe = out / f"wine_{name}"
    if not args.keep and not build(generated / f"wine/{name}.c", file, exe): sys.exit(f"linux_wine: {name} failed to build")
    listed = subprocess.run([sys.executable, here / "wine/adapt.py", "--list", third_party / f"wine/dlls/{dll}/tests/{file}.c"],
                            capture_output=True, text=True, check=True)
    tests = [t for t in listed.stdout.strip().split(";") if t]
    if args.tests: tests = [t for t in tests if t in args.tests or t.removeprefix("test_") in args.tests]
    if not tests: return
    results = out / f"results/{suite}-linux" / ("" if suite == "x2" else file)
    if not args.tests: shutil.rmtree(results, ignore_errors=True)
    expectations = here / "wine" / ("expectations.json" if suite == "x2" else "expectations_d3d10.json")

    def one(test):
        done = subprocess.run([sys.executable, here / "wine/run.py", "--module", file, exe, test, generated / f"wine/{name}_adaptation.json", expectations,
                               results, str(args.timeout)], capture_output=True, text=True, errors="replace", env=env, stdin=subprocess.DEVNULL)
        return done.returncode, done.stdout

    tally = {}
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for code, text in pool.map(one, tests):
            kind = {0: "passed", 77: "not compiled", 78: "skipped"}.get(code, "failed")
            tally[kind] = tally.get(kind, 0) + 1
            if kind == "failed": print("\n".join(line[:220] for line in text.splitlines()[:4 if len(tests) > 5 else 40]))
    print(suite, file, tally)


for suite in args.suite or ["x2"]:
    for dll, file in SUITES[suite]: run(suite, dll, file)
