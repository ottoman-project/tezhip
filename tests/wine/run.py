#!/usr/bin/env python3
"""Runs Tezhip's Direct3D tests, and OpenGL's own (wgl.c), as Windows programs under Wine on a Mac.

The tests are build.yugo's own: their C sources, arguments and environments come from its plan, are
compiled for x86-64 Windows against tests/wine/include, and run against the DLLs tools/wine_build.py
made. Left out and listed: tests that are not C programs alone (scripts, C++, Objective-C windows),
and those that read Tezhip's trace by redirecting descriptor 2, which the macOS half and the Windows
program do not share.

Those of Direct3D 11, 10, 9 and 8 also run as 32-bit programs, when tests/samples/fetch.py has llvm-mingw: x86_d3d11_*, x86_d3d10_*, x86_d3d9_*, x86_d3d8_*.

  TEZHIP_WINE=/path/to/bin/wine tests/wine/run.py ['d3d11_*_metal' ...] [--jobs 4]

Wine on Linux, over Vulkan: a Mac makes the programs beside the DLLs of tools/wine_build.py --vulkan, and Linux, with this tree and
build/wine-vulkan copied over, runs those that match:

  tests/wine/run.py --vulkan ['d3d11_*_vulkan' ...]
  TEZHIP_WINE=... tests/wine/run.py --made ['d3d11_*_vulkan' ...] [--jobs 6]
"""
import argparse
import fnmatch
import json
import os
import re
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import toolchain

CLANG = "/opt/homebrew/opt/llvm/bin/clang"
# What a test that cannot be a Windows program calls: POSIX, and what embedders give Tezhip in place of Windows' monitors and handles
# (wine_window checks those).
MACOS_ONLY = ("dup2(", "tezhip_d3d11_set_outputs(", "tezhip_d3d11_wait_handle(")
LAYER = "tests/vulkan/layer.m"
LIBRARIES32 = ("d3d8", "d3d9", "d3d10", "d3d11", "dxgi")
LIBRARIES = (*LIBRARIES32, "d3d12")
MINGW = ROOT / "build/third_party/llvm-mingw/bin/x86_64-w64-mingw32-clang"
# Tests that also run as 32-bit programs, called x86_NAME: those of the APIs tools/wine_build.py makes 32-bit DLLs of.
SMALL = ("d3d11_", "d3d10_", "d3d9_", "d3d8_")


def headers12(out):
    """DirectX-Headers with the macros of C's callers (ID3D12Resource_GetDesc(resource)) as they are off Windows, where a method that returns
    a structure does so by value: the tests are written for those. Windows' own take the structure's address besides."""
    folder = out / "include12/directx"
    folder.mkdir(parents=True, exist_ok=True)
    macro = re.compile(r"#if !defined\(_WIN32\)\s*\n\s*#define (\w+?_(\w+))\(This(,[^)]*)?\)[^\n]*\n[^\n]*\n#else\n.*?#endif", re.S)

    def by_value(match):
        name, method, rest = match[1], match[2], match[3] or ""
        call = f"(*(This)->lpVtbl->{method})(This,"
        return f"#define {name}(This{rest}) (*{call}&(__typeof__(*{call}(void *)0{rest}))){{0}}{rest}))"
    # Calls written out (heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap)) likewise.
    direct = "".join(f"\n#undef {method}\n#define {method}(o) {method}(o, &({kind}){{0}})[0]\n" for method, kind in
        (("GetCPUDescriptorHandleForHeapStart", "D3D12_CPU_DESCRIPTOR_HANDLE"), ("GetGPUDescriptorHandleForHeapStart", "D3D12_GPU_DESCRIPTOR_HANDLE")))
    for header in (toolchain.directx_headers() / "directx").glob("*.h"):
        (folder / header.name).write_text(macro.sub(by_value, header.read_text()) + direct)


def build(action, out, libraries=LIBRARIES):
    program = action["name"]
    if "mingw" in action:
        done = subprocess.run([MINGW.with_name(f"{action['machine']}-w64-mingw32-clang"), "-O2", "-Wall", "-Wextra", "-Werror", "-static", *action.get("options", []), *action["sources"], *(f.replace("{out}", str(out)) for f in action["mingw"]), "-o", out / action["beside"] / f"{program}.exe"], cwd=ROOT,
            capture_output=True, text=True)
        return done.stderr if done.returncode else ""
    objects = []
    for source in action["sources"]:
        target = out / "work" / f"{program}.{Path(source).stem}.obj"
        flags = [f for f in action.get("flags", []) if f.startswith("-D")] + [f"-I{i}" for i in action.get("includes", [])]
        done = subprocess.run([CLANG, "--no-default-config", "--target=x86_64-pc-windows-msvc", "-O2", "-std=gnu11", "-ffreestanding", "-fno-builtin",
            "-fno-stack-protector", "-D_MT", "-D_DLL", "-Dtezhip_dxgi_wait_handle=WaitForSingleObject", "-Dtezhip_dxgi_close_handle=CloseHandle", "-isystem", "tests/wine/include", f"-I{out / 'include12'}", *flags, "-c", source, "-o", target],
            cwd=ROOT, capture_output=True, text=True)
        if done.returncode:
            return done.stderr
        objects.append(target)
    done = subprocess.run(["lld-link", "/nologo", "/machine:x64", "/entry:_yugo_windows_start", "/subsystem:console", "/nodefaultlib",
        f"/out:{out / program}.exe", *objects, *([out / "d3d12_guids.lib"] if any("d3d12" in link for link in action.get("links", [])) else []), toolchain.runtime(windows=True), *(out / f"{name}.lib" for name in libraries)], cwd=ROOT, capture_output=True, text=True)
    return done.stderr + done.stdout if done.returncode else ""


# Tests of the bridge itself, which build.yugo's plan does not have: a C program here, given a macOS
# library of the same name (_host.m) it looks at its windows with.
CASES = ("shown", "front", "both", "threads", "fonts", "text", "core", "covered", "memory")
OWN = ["d3d10_1", "d3d10_1x86", "window", "window_modes", "windowx86", "windowx86_modes", "window12", "window8", "window9", "window8_modes", "window9_modes", "window8x86", "window8x86_modes", "window9x86", "window9x86_modes", *(f"wgl_{case}" for case in CASES), *(f"wgl32_{case}" for case in CASES)]


def own_test(name, out):
    # OpenGL's: one program of Windows' real headers (tests/samples/fetch.py llvm-mingw), a process a case, with the window test's library.
    # wgl32's is the same one in 32 bits, beside the 32-bit DLLs.
    program, _, case = name.partition("_")
    host = out / "window_host.dylib"
    subprocess.run(["xcrun", "clang", "-arch", "x86_64", "-mmacosx-version-min=14.0", "-O2", "-fobjc-arc", "-Wall", "-dynamiclib", "-framework", "AppKit",
        "tests/wine/window_host.m", "-o", host], cwd=ROOT, check=True)
    if name.startswith("d3d10_1"):
        small = name.endswith("x86")
        action = {"name": f"wine_{name}", "machine": "i686" if small else "x86_64", "beside": "x86" if small else "", "mingw": ["-ldxguid"], "sources": ["tests/wine/d3d10_1.c"]}
        return {"name": f"wine_{name}", "arguments": [""], "environment": {"TEZHIP_TARGET": "metal"}, "timeout-ms": 60000, "expected-exit": 0}, action
    if not program.startswith("window"):
        small = program == "wgl32"
        action = {"name": program, "machine": "i686" if small else "x86_64", "beside": "x86" if small else "", "mingw": ["-lopengl32", "-lgdi32", "-luser32"], "sources": ["tests/wine/wgl.c"]}
        return {"name": f"wine_{name}", "arguments": ["", str(host), case], "environment": {}, "timeout-ms": 60000, "expected-exit": 0}, action
    return window_test(name, str(host), "metal")


def window_test(name, eyes, target):
    program, _, case = name.partition("_")
    # window9.c is Direct3D 9's, and Direct3D 8's with D3D8. Its modes are ones Wine emulates (emulate_modes): the display keeps its own.
    source, flags = ("window9", ["-DD3D8"]) if program.startswith("window8") else (program.removesuffix("x86"), [])
    action = {"name": f"wine_{name}", "sources": [f"tests/wine/{source}.c"], "flags": flags, "includes": ["include"]}
    if program == "window12":
        action.update(flags=["-DCOBJMACROS"], includes=["include", "include/tezhip/stubs"], links=["{artifact:d3d12}"])
    action = in_32_bits(action["name"], action) if program.endswith("x86") else action
    return {"name": f"wine_{name}", "arguments": ["", eyes, *([case, "emulated"] if case else [])], "environment": {"TEZHIP_TARGET": target}, "timeout-ms": 60000, "expected-exit": 0}, action


def emulate_modes(program, wine, env, on=True):
    """For one program, or (None) for all of the prefix's: the desktop's process, which starts first, lists the modes there are."""
    key = rf"HKCU\Software\Wine\AppDefaults\{program}.exe\X11 Driver" if program else r"HKCU\Software\Wine\X11 Driver"
    subprocess.run([wine, "reg", *(["add", key, "/v", "EmulateModeset", "/d", "Y"] if on else ["delete", key, "/v", "EmulateModeset"]), "/f"], env=env, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def whole(action, actions):
    """The action with the sources of the objects its plan compiles one by one, and layer.c for the Mac's layer.m."""
    parts = [actions[link[len("{artifact:"):-1]] for link in action.get("links", []) if link.startswith(f"{{artifact:{action['name']}/")]
    if not parts:
        return action
    sources = ["tests/wine/layer.c" if s == LAYER else s for part in parts for s in part["sources"]]
    links = [link for link in action["links"] if f":{action['name']}/" not in link]
    return {**action, "sources": sources, "links": links, "flags": parts[0].get("flags", []), "includes": parts[0].get("includes", [])}


def in_32_bits(name, action):
    """The same program in 32 bits, with llvm-mingw's C library."""
    flags = [f for f in action.get("flags", []) if f.startswith("-D")]
    return {"name": f"{name}32", "machine": "i686", "beside": "x86", "sources": action["sources"],
            "options": ["-std=gnu11", "-include", "tests/wine/include32/posix.h", "-Itests/wine/include32", *flags, *(f"-I{i}" for i in action.get("includes", []))],
            "mingw": [*(f"-l{name}" for name in LIBRARIES32), *(f"{{out}}/x86/{name}.lib" for name in LIBRARIES32), "-lgdi32", "-luser32", "-lwinpthread"], "links": action.get("links", [])}


def runs(action, libraries=LIBRARIES):
    ours = {f"{{artifact:{name}}}" for name in libraries}
    return (all(s.endswith(".c") for s in action["sources"]) and set(action.get("links", [])) <= ours
            and not any(call in (ROOT / s).read_text() for s in action["sources"] for call in MACOS_ONLY))


def check(item, out, wine, env):
    """Runs one test: its name, what came of it, what it said and how long it took."""
    test, program = item
    begin = time.monotonic()
    # Output goes to a file: the first program starts Wine's desktop process, which would keep a pipe open after the program ends.
    with tempfile.TemporaryFile() as output:
        late = False
        try:
            done = subprocess.run([wine, str(out / program), *test["arguments"][1:]], cwd=ROOT, env={**env, **test["environment"]},
                timeout=test["timeout-ms"] / 1000 + 30, stdout=output, stderr=output)
        except subprocess.TimeoutExpired:
            late = True
        output.seek(0)
        text = output.read().decode(errors="replace")
    if late:
        return test["name"], "timed out", text, time.monotonic() - begin
    return test["name"], "passed" if done.returncode == test["expected-exit"] else f"exit {done.returncode}", text, time.monotonic() - begin


def report(results, left):
    count, failed = 0, 0
    for name, verdict, text, seconds in results:
        print(f"{name}: {verdict} ({seconds:.1f} s)", flush=True)
        count += 1
        if verdict != "passed":
            failed += 1
            print("\n".join("    " + line for line in text.strip().splitlines() if "mvk" not in line and "\tVK_" not in line)[-1500:])
    print(f"{count - failed} passed, {failed} failed; left out: {' '.join(left) or 'none'}")
    return bool(failed)


def wine_environment():
    env = dict(os.environ, WINEDEBUG="-all", WINEDLLOVERRIDES="mscoree,mshtml=;winedbg.exe=d;d3d8,d3d9,d3d10,d3d10_1,d3d10core,d3d11,d3d12,dxgi,opengl32=n")
    env.setdefault("WINEPREFIX", str(ROOT / "build/wine/prefix"))
    return env


def make_for_linux(args):
    """The programs of the tests over host Vulkan, and OUT/tests.json, which names what Linux runs."""
    out = args.out.resolve()
    libraries = [name for name in LIBRARIES if (out / f"{name}.dll").exists()]
    plan = json.loads(subprocess.run([toolchain.compiler(), "test", *dict.fromkeys(p.removeprefix("x86_") for p in args.patterns), "--release", "--plan"], cwd=ROOT, check=True, capture_output=True, text=True).stdout)
    actions = {action["name"]: action for action in plan["actions"]}
    headers12(out)
    chosen, left = [], []
    for test in plan["tests"]:
        as_is, as_small = (any(fnmatch.fnmatch(name, p) for p in args.patterns) for name in (test["name"], f"x86_{test['name']}"))
        as_small = as_small and test["name"].startswith(SMALL) and MINGW.exists()
        if not as_is and not as_small:
            continue
        program = test["arguments"][0]
        action = actions.get(program[len("{artifact:"):-1]) if program.startswith("{artifact:") else None
        action = action and whole(action, actions)
        if action and "tests/wine/layer.c" in action["sources"]:
            sources = ["tests/wine/layer_windows.c" if s == "tests/wine/layer.c" else s for s in action["sources"]]
            action = {**action, "sources": sources, "includes": [*action.get("includes", []), "include"]}
        # Frames a window's swap chain handed out are counted outside Tezhip on a Mac and natively on Linux, not here.
        if action and runs(action, libraries) and not any("layer_vended" in (ROOT / s).read_text() for s in action["sources"]) and not any("{artifact:" in a for a in test["arguments"][1:]):
            # The plan names MoltenVK as the host; here it is what Wine's loader finds.
            environment = {k: v for k, v in test["environment"].items() if "MoltenVK" not in v and not k.startswith("MTL_")}
            # What the driver under Wine does is Linux's, not MoltenVK's.
            action = {**action, "flags": [*action.get("flags", []), "-DHOST_LINUX"]}
            chosen += [({**test, "environment": environment}, action)] if as_is else []
            if as_small and set(action.get("links", [])) <= {f"{{artifact:{name}}}" for name in LIBRARIES32}:
                chosen.append(({**test, "name": f"x86_{test['name']}", "environment": environment}, in_32_bits(action["name"], action)))
        else:
            left.append(test["name"])
    # The bridge's own window tests, whose eyes Linux compiles (run_made).
    for name in ("window", "window_modes", "window12", "window8", "window8_modes", "window9", "window9_modes", *(("windowx86", "windowx86_modes", "window8x86", "window9x86") if MINGW.exists() else ())):
        if any(fnmatch.fnmatch(f"wine_{name}", p) for p in args.patterns):
            test, action = window_test(name, "{eyes}", "vulkan")
            chosen.append((test, {**action, "options": [*action["options"], "-DHOST_LINUX"]} if "mingw" in action else {**action, "flags": [*action["flags"], "-DHOST_LINUX"]}))
    with ThreadPoolExecutor(args.jobs) as pool:
        made = {a["name"]: a for _, a in chosen}.values()
        broken = {a["name"]: why for a, why in zip(made, pool.map(lambda a: build(a, out, libraries), made)) if why}
    for name, why in broken.items():
        print(f"{name} does not build:\n{why[-1500:]}")
    (out / "tests.json").write_text(json.dumps({"left": left, "tests": [(test, str(Path(action.get("beside", "")) / f"{action['name']}.exe")) for test, action in chosen if action["name"] not in broken]}, indent=1))
    print(f"{len(chosen)} tests in {out / 'tests.json'}, {len(broken)} programs unbuilt; left out: {' '.join(left) or 'none'}")
    return bool(broken)


def run_made(args):
    out = args.out.resolve()
    made = json.loads((out / "tests.json").read_text())
    wine, env = os.environ.get("TEZHIP_WINE", "wine"), wine_environment()
    # Not the user's own screen unless DISPLAY is given on purpose.
    server = None
    if "DISPLAY" not in env:
        ready, tell = os.pipe()
        server = subprocess.Popen(["Xvfb", "-displayfd", str(tell), "-screen", "0", "1280x1024x24"], pass_fds=[tell], stderr=subprocess.DEVNULL)
        os.close(tell)
        env["DISPLAY"] = f":{os.read(ready, 16).decode().strip()}"
    try:
        chosen = [item for item in made["tests"] if any(fnmatch.fnmatch(item[0]["name"], p) for p in args.patterns)]
        emulated = any(test["name"].endswith("_modes") for test, _ in chosen)
        if emulated:
            emulate_modes(None, wine, env)
        subprocess.run([wine, "wineboot", "-u"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        eyes = out / "window_x11.so"
        subprocess.run(["clang", "-shared", "-fPIC", "-O2", "-Wall", "tests/wine/window_x11.c", "-lxcb", "-lxcb-composite", "-o", eyes], cwd=ROOT, check=True)
        env["TEZHIP_EYES"] = str(eyes)
        for test, program in chosen:
            test["arguments"] = [str(eyes) if a == "{eyes}" else a for a in test["arguments"]]
        # Those that look at the screen run one at a time, beside the others, which show nothing.
        with ThreadPoolExecutor(args.jobs) as pool, ThreadPoolExecutor(1) as lane:
            waiting = [(lane if item[0]["name"].startswith("wine_") else pool).submit(check, item, out, wine, env) for item in chosen]
            failed = report((one.result() for one in as_completed(waiting)), [])
        if emulated:
            emulate_modes(None, wine, env, on=False)
        return failed
    finally:
        subprocess.run([Path(wine).with_name("wineserver"), "-k"], env=env)          # this prefix's alone
        if server:
            server.terminate()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--vulkan", action="store_true", help="make the programs for Wine on Linux")
    parser.add_argument("--made", action="store_true", help="on Linux: run what --vulkan made")
    parser.add_argument("patterns", nargs="*", default=["d3d8_*_metal", "d3d9_*_metal", "x86_d3d9_*_metal", "x86_d3d8_*_metal", "d3d10_*_metal", "x86_d3d10_*_metal", "d3d11_*_metal", "x86_d3d11_*_metal", "wine_*"])
    parser.add_argument("--out", type=Path)
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    args.out = args.out or ROOT / ("build/wine-vulkan/release" if args.vulkan or args.made else "build/wine/release")
    if args.vulkan or args.made:
        if args.patterns == parser.get_default("patterns"):
            args.patterns = ["d3d*_vulkan", "x86_d3d*_vulkan", "wine_*"]
        return make_for_linux(args) if args.vulkan else run_made(args)
    out, wine = args.out.resolve(), os.environ.get("TEZHIP_WINE", "wine")
    plan = json.loads(subprocess.run([toolchain.compiler(), "test", *dict.fromkeys(p.removeprefix("x86_") for p in args.patterns), "--release", "--plan"], cwd=ROOT, check=True, capture_output=True, text=True).stdout)
    actions = {action["name"]: action for action in plan["actions"]}
    chosen, both, left = [], [], []
    for test in plan["tests"]:
        as_is, as_small = (any(fnmatch.fnmatch(name, p) for p in args.patterns) for name in (test["name"], f"x86_{test['name']}"))
        if not as_is and not (as_small and test["name"].startswith(SMALL)):
            continue
        program = test["arguments"][0]
        action = actions.get(program[len("{artifact:"):-1]) if program.startswith("{artifact:") else None
        action = action and whole(action, actions)
        if action and runs(action) and not any("{artifact:" in a for a in test["arguments"][1:]):
            chosen += [(test, action)] if as_is else []
            if as_small and test["name"].startswith(SMALL):
                if set(action.get("links", [])) <= {f"{{artifact:{name}}}" for name in LIBRARIES32}:
                    both.append((test, action))
                else:
                    left.append(f"x86_{test['name']}")
        else:
            left.append(test["name"])
    if MINGW.exists():
        chosen += [({**test, "name": f"x86_{test['name']}"}, in_32_bits(action["name"], action)) for test, action in both]
    wanted = [name for name in OWN if name.startswith("window") or MINGW.exists()]
    left += [f"wine_{name} (needs tests/samples/fetch.py llvm-mingw)" for name in OWN if name not in wanted]
    chosen += [own_test(name, out) for name in wanted if any(fnmatch.fnmatch(f"wine_{name}", p) for p in args.patterns)]
    env = wine_environment()
    if any("tests/wine/layer.c" in action["sources"] for _, action in chosen):
        env["TEZHIP_LAYER_HOST"] = str(out / "layer_host.dylib")
        subprocess.run(["xcrun", "clang", "-arch", "x86_64", "-mmacosx-version-min=14.0", "-O2", "-fobjc-arc", "-Wall", "-dynamiclib", "-framework", "Metal",
            "-framework", "QuartzCore", "-framework", "Foundation", "tests/wine/layer_host.m", "-o", env["TEZHIP_LAYER_HOST"]], cwd=ROOT, check=True)

    for _, action in chosen:
        if action["name"].removesuffix("32").endswith("_modes"):
            emulate_modes(action["name"], wine, env)

    headers12(out)

    def make(action):
        return action["name"], build(action, out)

    def look(item):
        test, action = item
        if broken.get(action["name"]):
            return test["name"], "does not build", broken[action["name"]], 0
        return check((test, Path(action.get("beside", "")) / f"{action['name']}.exe"), out, wine, env)

    with ThreadPoolExecutor(args.jobs) as pool:
        broken = dict(pool.map(make, {a["name"]: a for _, a in chosen}.values()))
        subprocess.run([wine, "wineboot", "-u"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)  # the prefix, once
        # Those that look at their windows on the screen run one at a time, beside the others: they would cover each other's.
        lane = ThreadPoolExecutor(1)
        waiting = [(lane if test["name"].startswith("wine_") else pool).submit(look, (test, action)) for test, action in chosen]
        return report((one.result() for one in as_completed(waiting)), left)


if __name__ == "__main__":
    sys.exit(main())
