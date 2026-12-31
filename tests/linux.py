#!/usr/bin/env python3
"""Runs build.yugo's host Vulkan tests on Linux.

The tests, their programs and their environments come from the build's own plan, which a Mac writes:

  yugoc test --plan --release '*_vulkan' > build/linux/plan.json

On Linux this compiles the C clients against tools/linux_build.py's libraries and runs each test on
the driver --icd names. A client with an Objective-C source gets tests/linux_layer.c in its place: X11 windows on
$DISPLAY, or without one on an Xvfb started for the run, or headless ones with --headless.

  tests/linux.py [--icd FILE] [--jobs 4] [--validate] [--json FILE] [PATTERN...]
"""
import argparse
import atexit
import collections
import fnmatch
import json
import os
import re
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ARTIFACT = re.compile(r"\{artifact:(\w+)(:dir)?\}")
LIBRARIES = {"d3d11": "d3d11", "d3d10": "d3d10", "d3d9": "d3d9", "d3d8": "d3d8", "d3d12": "d3d12", "dxgi": "dxgi",
             "tezhip_gl": "gl", "gl": "gl", "gl_EGL": "gl", "gl_GLESv2": "gl", "tezhip_shader": "shader", "tezhip_vulkan": "vulkan", "tezhip_session": "session"}
OBJECT = re.compile(r"\{artifact:(\w+/\d+)\}")        # one source of a client with several

SOURCE = re.compile(r"\{source:(\w+)\}")
# What a test expects of MoltenVK: its own bugs, and what it does not offer.
MOLTENVK = {"TEZHIP_TESSELLATION_COUNTED_INSTANCES", "TEZHIP_TESSELLATION_COUNTED_FRAGMENTS", "TEZHIP_EXPECT_ABSENT",
            "TEZHIP_RAYS_OPTIONAL"}

# Opens two instances at once, which validated_host.c does not: run without the layer.
UNVALIDATED = {"vulkan_core11_vulkan"}

# The layer counts words of a push block that a shader declares and never reads as missing push data, and says so itself: Tezhip's Direct3D 12
# stages declare the whole root block.
DECLARED = re.compile(r"Validation Error: \[ VUID-\w+-None-11376 \][^\n]*\n(?:\(Warning - This VUID[^\n]*\n)?[^\n]*never called for range \[(?!0,)[^\n]*\n"
                      r"If the variables are not used in shader, and just declared, this is a known limitation of VVL(?:[^\n]+\n)*")


class Missing(Exception):
    pass


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("patterns", nargs="*", default=["*_vulkan"])
    parser.add_argument("--icd", default="/usr/share/vulkan/icd.d/nvidia_icd.x86_64.json")
    parser.add_argument("--plan", type=Path, default=ROOT / "build/linux/plan.json")
    parser.add_argument("--libraries", type=Path, default=ROOT / "build/linux/release")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--timeout", type=float, default=30)
    parser.add_argument("--validate", action="store_true", help="put the Khronos validation layer between Tezhip and the driver, synchronization validation on")
    parser.add_argument("--json", type=Path)
    parser.add_argument("--headless", action="store_true", help="give tests windows that show nothing")
    parser.add_argument("--build", action="store_true", help="only build the clients, as before several runs at once")
    args = parser.parse_args()
    plan = json.loads(args.plan.read_text())
    actions = {action["name"]: action for action in plan["actions"]}
    out = args.libraries / "tests"
    out.mkdir(parents=True, exist_ok=True)
    tests = [t for t in plan["tests"] if any(fnmatch.fnmatch(t["name"], p) for p in args.patterns)]

    def resolve(text):
        def one(match):
            name, folder = match.groups()
            if name == "vulkan_driver":
                return str(args.libraries / "TezhipVulkan.json")
            if name in LIBRARIES:
                return str(args.libraries if folder else args.libraries / f"libtezhip_{LIBRARIES[name]}.so")
            if actions.get(name, {}).get("kind") not in ("native-executable", "yugo-executable"):
                raise Missing(f"needs {name}")
            return str(out if folder else out / name)
        return ARTIFACT.sub(one, text)

    def compile_client(name):
        """None, or why the program could not be made."""
        action = actions[name]
        made = out / name
        if action["kind"] != "native-executable":
            return None if made.exists() else f"{name} is a Yugo program, not built here"
        extra = []
        try:
            parts = [action] + [actions[m.group(1)] for link in action.get("links", []) for m in OBJECT.finditer(link)]
            every = [s for part in parts for s in part.get("sources", [])]
            sources = [s for s in dict.fromkeys(every) if not s.endswith((".m", ".mm"))]
            if len(sources) != len(set(every)):
                sources.append("tests/linux_layer.c")
                extra += ["-rdynamic", "-Iinclude", "-lxcb", "-lxcb-composite", "-lvulkan", str(args.libraries / "libtezhip_dxgi.so")]
            links = [resolve(link) for link in action.get("links", []) if not OBJECT.search(link)]
            links = ["-lvulkan" if link.endswith("libvulkan.dylib") else link for link in links]
        except Missing as reason:
            return str(reason)
        # The Mac publishes a portable subset of each SDK. Older test trees
        # carry the unpacked registries and a separate DirectX header directory.
        includes = [f"-I{ROOT / 'build/release' / sdk}" for sdk in ("directx-headers", "khronos-headers")]
        includes += [f"-I{SOURCE.sub(lambda m: str(ROOT / 'build/sources' / m.group(1)), i)}"
                     for part in parts for i in part.get("includes", []) if "homebrew" not in i and "source:directx" not in i]
        includes.append(f"-I{ROOT / 'build/directx-headers'}")
        newest = max((ROOT / s).stat().st_mtime for s in sources)
        if made.exists() and made.stat().st_mtime > newest:
            return None
        flags = [f for part in parts for f in part.get("flags", []) if f not in ("-Werror", "-fobjc-arc")]
        done = subprocess.run(["clang", "-O2", "-D_GNU_SOURCE", *flags, *includes, *sources, *dict.fromkeys(links + extra), f"-Wl,-rpath,{args.libraries}",
                               "-lm", "-lpthread", "-ldl", "-o", made], cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        errors = [line for line in done.stdout.splitlines() if "error" in line or "undefined" in line]
        return "does not compile: " + "; ".join(errors[:2]) if done.returncode else None

    if args.validate:
        # The Vulkan driver opens its host without the loader, so the layer reaches it through validated_host.c.
        shim = out / "libvalidated_host.so"
        subprocess.run(["clang", "-shared", "-fPIC", "-O1", "tests/vulkan/validated_host.c", "-lpthread", "-ldl", "-o", shim], cwd=ROOT, check=True)
        manifest = json.loads((ROOT / "tests/vulkan/ValidatedHost.json").read_text())
        manifest["ICD"]["library_path"] = "./libvalidated_host.so"
        (out / "ValidatedHost.json").write_text(json.dumps(manifest))
        driver = json.loads(Path(args.icd).read_text())["ICD"]["library_path"]

    needed = sorted({m.group(1) for t in tests for a in t["arguments"] for m in ARTIFACT.finditer(a) if m.group(1) in actions and m.group(1) not in LIBRARIES})
    with ThreadPoolExecutor(max_workers=os.cpu_count()) as pool:
        unmade = {name: why for name, why in zip(needed, pool.map(compile_client, needed)) if why}

    if args.build:
        print("\n".join(f"{name}: {why}" for name, why in unmade.items()), f"{len(needed) - len(unmade)} clients built")
        return
    server = None
    if args.headless:
        os.environ.pop("DISPLAY", None)
    elif "DISPLAY" not in os.environ and shutil.which("Xvfb"):
        ready, tell = os.pipe()
        server = subprocess.Popen(["Xvfb", "-displayfd", str(tell), "-screen", "0", "1280x800x24"], pass_fds=[tell], stderr=subprocess.DEVNULL)
        os.close(tell)
        number = os.read(ready, 16).decode().strip()
        if number:
            os.environ["DISPLAY"] = f":{number}"
        atexit.register(server.terminate)
    broken = {}                                          # each rule the layer reports: its tests and its first words

    def execute(test):
        for argument in test["arguments"]:
            for match in ARTIFACT.finditer(argument):
                if match.group(1) in unmade:
                    return test["name"], "unbuilt", 0, unmade[match.group(1)]
        try:
            command = [resolve(a) for a in test["arguments"]]
        except Missing as reason:
            return test["name"], "unbuilt", 0, str(reason)
        environment = {**os.environ, **{k: args.icd if "MoltenVK" in v else resolve(v) for k, v in test["environment"].items() if not k.startswith("MTL_") and k not in MOLTENVK and (k, v) != ("TEZHIP_EXPECT_VULKAN", "1.0")}}
        environment.setdefault("TEZHIP_HOST_VULKAN_DRIVER", args.icd)
        if args.validate:
            environment.setdefault("VK_LAYER_VALIDATE_SYNC", "1")
        if test["name"] in UNVALIDATED:
            pass
        elif args.validate and "vulkan_driver" in test["environment"].get("VK_DRIVER_FILES", ""):
            environment.update(TEZHIP_HOST_VULKAN_DRIVER=str(out / "ValidatedHost.json"), TEZHIP_VALIDATED_DRIVER=driver,
                               TEZHIP_VALIDATION_LAYER="/usr/lib64/libVkLayer_khronos_validation.so")
        elif args.validate:
            environment["VK_INSTANCE_LAYERS"] = "VK_LAYER_KHRONOS_validation"
        begun = time.monotonic()
        try:
            done = subprocess.run(command, cwd=ROOT, env=environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=args.timeout)
        except subprocess.TimeoutExpired as late:
            return test["name"], "timeout", args.timeout, (late.stdout or b"").decode(errors="replace")[-600:]
        text = DECLARED.sub("", done.stdout.decode(errors="replace"))
        passed = done.returncode == test.get("expected-exit", 0) and "Validation Error" not in text
        state = "passed" if passed else f"crashed ({-done.returncode})" if done.returncode < 0 else "failed"
        for rule, said in re.findall(r"Validation Error: \[ ([\w-]+) \](.*)", text):
            broken.setdefault(rule, {}).setdefault(test["name"], said[:500])
        return test["name"], state, time.monotonic() - begun, text[-1500:]

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        results = list(pool.map(execute, tests))
    if args.json:
        args.json.write_text(json.dumps(results, indent=1))
    for name, state, seconds, text in results:
        if state != "passed":
            last = [line for line in text.strip().splitlines() if line.strip()]
            print(f"{name}: {state} ({seconds:.1f} s) {' | '.join(last[-2:])[:300]}")
    for rule, found in sorted(broken.items(), key=lambda item: -len(item[1])):
        print(f"{rule}: {len(found)} tests, {', '.join(list(found)[:4])}\n    {next(iter(found.values()))}")
    print(dict(collections.Counter(state for _, state, _, _ in results)))
    sys.exit(any(state != "passed" for _, state, _, _ in results))


if __name__ == "__main__":
    main()
