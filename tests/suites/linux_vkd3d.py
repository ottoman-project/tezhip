#!/usr/bin/env python3
"""X4 (vkd3d's tests/d3d12.c), X5 (its .shader_test files through Direct3D 12) and X6 (their Shader Model 6 sections) on Linux over host Vulkan, run there from the
root of a Tezhip checkout. It needs what linux_wine.py does. Each test runs in a process of its own (vkd3d/run.py); results go to
build/suites/results/<suite>-linux/. X6 compiles with DXC: the Linux archive of the release build_dxc.py names, unpacked at build/deps/dxc-linux.

  python3 tests/suites/linux_vkd3d.py [--suite x4|x5|x6 ...] [--jobs N] [--validate] [--keep] [TEST...]
"""
import argparse, concurrent.futures, os, re, shutil, subprocess, sys
from pathlib import Path

here = Path(__file__).resolve().parent
root = here.parents[1]
libraries = root / "build/linux/release"
out = root / "build/suites"
vkd3d, built = root / "build/third_party/vkd3d", root / "build/third_party/vkd3d-build/build"
parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--suite", action="append", choices=["x4", "x5", "x6"], help="x4 when none is named")
parser.add_argument("--jobs", type=int, default=6)
parser.add_argument("--timeout", type=int, default=60)
parser.add_argument("--validate", action="store_true", help="Khronos's validation layer, its messages in each test's log")
parser.add_argument("--keep", action="store_true", help="run the executable already built")
parser.add_argument("tests", nargs="*")
args = parser.parse_args()
env = dict(os.environ, TEZHIP_D3D12_TARGET="vulkan")
env.setdefault("VK_DRIVER_FILES", "/usr/share/vulkan/icd.d/nvidia_icd.x86_64.json")
if args.validate: env["VK_INSTANCE_LAYERS"] = "VK_LAYER_KHRONOS_validation"


def build(suite, exe):
    headers = out / "generated/vkd3d12"
    headers.mkdir(parents=True, exist_ok=True)
    subprocess.run([sys.executable, here / "vkd3d/by_value.py", vkd3d / "include/vkd3d_d3d12.h", headers / "vkd3d_d3d12.h"],
                   check=True, stdout=subprocess.DEVNULL)
    # Tezhip's Linux ABI is the system's own calling convention; vkd3d declares its COM methods with Windows' on x86-64.
    windows = (vkd3d / "include/vkd3d_windows.h").read_text()
    (headers / "vkd3d_windows.h").write_text(windows.replace("define __stdcall __attribute__((ms_abi))", "define __stdcall"))
    includes = ["-I", headers, "-I", vkd3d / "include", "-I", vkd3d / "include/private", "-I", built / "include",
                "-I", built / "include/private", "-I", vkd3d / "tests"]
    dxc = [f'-DSONAME_LIBDXCOMPILER="{root}/build/deps/dxc-linux/lib/libdxcompiler.so"'] if suite == "x6" else []
    wide = [*dxc, "-DVKD3D_CROSSTEST", "-DVKD3D_WIN32_WCHAR", "-fshort-wchar"]
    sources = [(here / "vkd3d/d3d12_glue.c", [f'-DTEZHIP_SUITES_D3D12_LIBRARY="{libraries}/libtezhip_d3d12.so"'])]
    if suite == "x4": sources.append((here / "vkd3d/api_d3d12.c", wide))
    else: sources += [(here / "vkd3d/runner_d3d12.c", wide), (vkd3d / "tests/shader_runner.c", dxc), (here / "vkd3d/glue_d3d12.c", dxc)]
    objects = []
    for source, defines in sources:
        objects.append(out / f"objects_{suite}_{source.stem}.o")
        command = ["clang", "-c", "-g", "-w", "-D_GNU_SOURCE", "-DHAVE_CONFIG_H", *defines, *includes, source, "-o", objects[-1]]
        if subprocess.run([str(c) for c in command]).returncode: return False
    link = [built / f".libs/lib{name}.a" for name in ("vkd3d-utils", "vkd3d", "vkd3d-shader", "vkd3d-common")]
    command = ["clang", "-g", *objects, *link, "-L", libraries, "-ltezhip_d3d11", f"-Wl,-rpath,{libraries}", "-lvulkan", "-lm", "-lpthread",
               "-ldl", "-o", exe]
    return subprocess.run([str(c) for c in command]).returncode == 0


def run(suite):
    exe = out / f"vkd3d_{suite}"
    if not args.keep and not build(suite, exe): sys.exit(f"linux_vkd3d: {suite} failed to build")
    if suite == "x4":
        source = (vkd3d / "tests/d3d12.c").read_text()
        tests = re.findall(r"^\s*run_test\((\w+)\);", source[source.index("START_TEST(d3d12)"):], re.M)
        expectations, more = here / "vkd3d/expectations_d3d12.json", ["--function"]
    else:
        tests = sorted(p.stem for p in (vkd3d / "tests/hlsl").glob("*.shader_test"))
        expectations, more = here / "vkd3d/expectations_d3d12_shaders.json", []
    if suite == "x6":
        tests += sorted(p.stem for p in (here / "shader_tests").glob("*.shader_test"))
        expectations = here / "vkd3d/expectations_d3d12_dxil.json"
        more = ["--runner-arg=--sm-min", "--runner-arg=6.0", "--env=TEZHIP_D3D12_SHADER_MODEL=6.6"]
    if args.tests: tests = [t for t in tests if t in args.tests or t.removeprefix("test_") in args.tests]
    results = out / f"results/{suite}-linux"
    if not args.tests: shutil.rmtree(results, ignore_errors=True)

    def one(test):
        folder = here / "shader_tests" if test.startswith("tezhip-") else vkd3d / "tests/hlsl"
        name = test if suite == "x4" else folder / f"{test}.shader_test"
        done = subprocess.run([str(c) for c in [sys.executable, here / "vkd3d/run.py", exe, name, expectations, results, args.timeout, *more]],
                              capture_output=True, text=True, errors="replace", env=env, stdin=subprocess.DEVNULL)
        return done.returncode, done.stdout + done.stderr

    tally = {}
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for code, text in pool.map(one, tests):
            kind = {0: "passed", 77: "not compiled", 78: "skipped"}.get(code, "failed")
            tally[kind] = tally.get(kind, 0) + 1
            if kind == "failed": print("\n".join(line[:200] for line in text.splitlines()[:3 if len(tests) > 5 else 40]))
    print(suite, tally)


for suite in args.suite or ["x4"]: run(suite)
