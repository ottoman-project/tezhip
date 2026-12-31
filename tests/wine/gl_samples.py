#!/usr/bin/env python3
"""The GL sample gate's desktop programs (tests/samples/gl.py) as Windows programs under Wine: their own sources and GLFW, built by llvm-mingw, on the opengl32.dll
tools/wine_build.py made. Each one's frame is held against the same program's over Apple's OpenGL,
built here a pixel a point as Windows' windows are.

  python3 tests/samples/fetch.py                          # once: the sources and llvm-mingw
  TEZHIP_WINE=/path/to/bin/wine tests/wine/gl_samples.py run [classic] [learnopengl] [mesa-demos]
  tests/wine/gl_samples.py run mesa-demos --only 'tri*'
  tests/wine/gl_samples.py show classic --only gears      # until its window is closed
  tests/wine/gl_samples.py run --wine                     # over Wine's own opengl32.dll
  tests/wine/gl_samples.py run --x86                      # as 32-bit programs, on the 32-bit opengl32.dll
"""
import argparse
import fnmatch
import os
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests/samples"))
import checks  # noqa: E402
import gl  # noqa: E402

THIRD = ROOT / "build/third_party"
BIN = THIRD / "llvm-mingw/bin"
OUT = ROOT / "build/wine/gl-samples"
HERE = ROOT / "tests/samples/gl"
WINDOWS = ["-static", "-lopengl32", "-lglu32", "-lgdi32", "-luser32", "-lshell32", "-ldwmapi", "-limm32", "-lwinmm"]
# Wine's glu32.dll has no NURBS (gluNurbs... asserts), whose surfaces these are.
WITHOUT_NURBS = {"nurbs", "surface", "surfpoints", "trim"}
# Compared to nothing: over Apple's OpenGL they fail (gl.py), so it is enough that they draw.
ALONE = gl.DEMOS_ALONE


def compiler(side, source):
    plus = Path(source).suffix in (".cpp", ".cc")
    if side != "apple":
        return [BIN / f"{'i686' if side == 'windows32' else 'x86_64'}-w64-mingw32-clang{'++' if plus else ''}", *(["-std=c++17"] if plus else []), "-D_USE_MATH_DEFINES"]
    return ["xcrun", "clang++" if plus else "clang", *(["-std=c++17"] if plus else [])]


def compile_one(job):
    """(side, source, object, flags) -> its problem, or none. An object newer than its source and this harness is kept."""
    side, source, target, flags = job
    newest = max(Path(p).stat().st_mtime for p in (source, __file__, HERE / "glfw_sample.h", HERE / "glut.c", HERE / "glut/GLUT/glut.h", HERE / "glut/png.h"))
    if target.is_file() and target.stat().st_mtime > newest:
        return None
    target.parent.mkdir(parents=True, exist_ok=True)
    done = subprocess.run([str(c) for c in (*compiler(side, source), "-O1", "-w", *flags, "-c", source, "-o", target)], capture_output=True, text=True)
    return done.stderr[-1500:] if done.returncode else None


SAMPLE = ["-DTEZHIP_SAMPLES_APPLE_GL", "-DGLFW_INCLUDE_NONE", "-include", HERE / "glfw_sample.h", "-I", gl.glfw / "include"]


def programs(groups, only):
    """{(group, name): {sources, flags, directory, frame, environment}}"""
    found = {}
    if "classic" in groups:
        deps = [gl.glfw / "deps/getopt.c", gl.glfw / "deps/tinycthread.c"]
        for name, frame in gl.CLASSIC.items():
            if name == "imgui":
                sources = [gl.imgui / f for f in ("imgui.cpp", "imgui_draw.cpp", "imgui_tables.cpp", "imgui_widgets.cpp", "imgui_demo.cpp", "backends/imgui_impl_glfw.cpp",
                    "backends/imgui_impl_opengl2.cpp", "examples/example_glfw_opengl2/main.cpp")]
                flags = ["-UGLFW_INCLUDE_NONE", "-DTEZHIP_SAMPLES_UNSCALED=1", "-I", gl.imgui, "-I", gl.imgui / "backends"]
            else:
                sources, flags = [gl.glfw / f"examples/{name}.c", *(deps if name == "particles" else [])], ["-DTEZHIP_SAMPLES_UNSCALED=2", "-I", gl.glfw / "deps"]
            found["classic", name] = {"sources": sources, "flags": flags, "directory": OUT, "frame": frame}
    if "learnopengl" in groups:
        config = OUT / "config"
        config.mkdir(parents=True, exist_ok=True)
        text = f'const char * logl_root = "{gl.learnopengl.resolve()}";\n'
        if not (config / "root_directory.h").is_file() or (config / "root_directory.h").read_text() != text:
            (config / "root_directory.h").write_text(text)
        flags = ["-DTEZHIP_SAMPLES_UNSCALED=2", "-I", gl.learnopengl / "includes", "-I", config]
        gl4 = [(c, n) for c, n in gl.LEARNOPENGL_GL4 if n not in gl.LEARNOPENGL_CHECKS]     # those Apple's OpenGL 4.1 runs
        for chapter, name in [*gl.learnopengl_samples(), *gl4]:
            directory = gl.learnopengl / "src" / chapter / name
            sources = sorted(directory.glob("*.cpp"))
            own = any("STB_IMAGE_IMPLEMENTATION" in s.read_text(errors="replace") for s in sources)
            found["learnopengl", name] = {"sources": [*sources, gl.learnopengl / "src/glad.c", *([] if own else [gl.learnopengl / "src/stb_image.cpp"])],
                "flags": flags, "directory": directory, "frame": 8}
    if "mesa-demos" in groups:
        for directory, name in gl.demo_programs():
            if name in WITHOUT_NURBS:
                continue
            source = gl.demos / directory / f"{name}.c"
            text = source.read_text(errors="replace")
            beside = [gl.demos / f"util/{u}.c" for u in ("matrix", "readtex", "trackball", "showbuffer", "shaderutil") if f'"{u}.h"' in text]
            glad = "glad/gl.h" in text or any("glad/gl.h" in b.read_text() for b in beside)
            # (glut.c takes the display's scale out itself.)
            flags = ["-DTEZHIP_SAMPLES_UNSCALED=0", "-I", HERE / "glut", "-I", gl.demos / "glad/include", "-I", gl.demos / "util", "-I", gl.learnopengl / "includes", f'-DDEMOS_DEFAULT_DATA_DIR="{gl.demos / "data"}"']
            if glad:
                flags += ["-DgladLoaderLoadGL=tezhip_samples_load_gl", "-DgladLoaderUnloadGL=tezhip_samples_unload_gl", "-DTEZHIP_SAMPLES_GLAD"]
            found["mesa-demos", name] = {"sources": [source, *beside, HERE / "glut.c", *([gl.demos / "glad/src/gl.c"] if glad else [])], "flags": flags,
                "directory": gl.demos / directory, "frame": 4, "environment": {"TEZHIP_SAMPLES_INPUT": gl.DEMOS_INPUT.get(name, "")}}
    return {key: p for key, p in found.items() if not only or any(fnmatch.fnmatchcase(key[1], o) for o in only)}


def glfw_jobs(side):
    source = gl.glfw / "src"
    common = "context init input monitor platform vulkan window egl_context osmesa_context null_init null_monitor null_window null_joystick".split()
    kind = "apple" if side == "apple" else "windows"
    own = {"windows": "win32_module win32_time win32_thread win32_init win32_joystick win32_monitor win32_window wgl_context".split(),
        "apple": "macos_time.c posix_module posix_thread cocoa_init.m cocoa_joystick.m cocoa_monitor.m cocoa_window.m nsgl_context.m".split()}[kind]
    define = {"windows": ["-D_GLFW_WIN32", "-DUNICODE", "-D_UNICODE"], "apple": ["-D_GLFW_COCOA"]}[kind]
    # Mesa's quadrics for macOS's programs, as gl.py's: flat shading takes the color of a corner that Apple's GLU gives another place than
    # Mesa's and Wine's.
    glu = [(side, gl.glu / "src/libutil/quad.c", OUT / side / "glfw/quad.o", ["-DGLU_USE_APPLEGL", "-DLIBRARYBUILD", "-I", gl.glu / "include", "-I", gl.glu / "src/include"])]
    return [(side, source / (f if "." in f else f"{f}.c"), OUT / side / "glfw" / f"{Path(f).stem}.o", define) for f in (*common, *own)] + [
        (side, HERE / "glfw_frames.c", OUT / side / "glfw/frames.o", [])] + (glu if side == "apple" else [])


def objects_of(side, key, program):
    return [OUT / side / key[0] / key[1] / f"{s.stem}.o" for s in program["sources"]]


def build(chosen, pool, sides):
    """The programs that do not build: {(side, key): why}."""
    shared = {side: glfw_jobs(side) for side in sides}
    for why in pool.map(compile_one, [job for jobs in shared.values() for job in jobs]):
        if why:
            sys.exit(f"gl samples: GLFW does not build\n{why}")

    def one(item):
        side, key, program = item
        objects = objects_of(side, key, program)
        for source, target in zip(program["sources"], objects):
            # (glad's loader is the one glut.c stands in for: under its own name there.)
            loader = ["-UgladLoaderLoadGL", "-UgladLoaderUnloadGL"] if source.name == "gl.c" else []
            why = compile_one((side, source, target, [*SAMPLE, *program["flags"], *loader]))
            if why:
                return why
        target = OUT / side / key[0] / (key[1] + (".out" if side == "apple" else ".exe"))
        objects += [job[2] for job in shared[side]]
        if target.is_file() and all(o.stat().st_mtime <= target.stat().st_mtime for o in objects):
            return None
        links = WINDOWS if side != "apple" else [*gl.FRAMEWORKS, "-framework", "OpenGL", "-framework", "ImageIO", "-framework", "CoreGraphics"]
        done = subprocess.run([str(c) for c in (*compiler(side, "x.cpp"), *objects, *links, "-o", target)], capture_output=True, text=True)
        return done.stderr[-1500:] if done.returncode else None

    for key in chosen:
        for side in sides:
            (OUT / side / key[0]).mkdir(parents=True, exist_ok=True)
    items = [(side, key, program) for side in sides for key, program in chosen.items()]
    return {(side, key): why for (side, key, _), why in zip(items, pool.map(one, items)) if why}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=["build", "run", "show"])
    parser.add_argument("groups", nargs="*", metavar="group", help="classic, learnopengl, mesa-demos (default: all)")
    parser.add_argument("--only", nargs="+", default=[], help="the programs' names (fnmatch patterns)")
    parser.add_argument("--dlls", type=Path, help="tools/wine_build.py's output (default: build/wine/release)")
    parser.add_argument("--x86", action="store_true", help="as 32-bit programs")
    parser.add_argument("--wine", action="store_true", help="over Wine's own opengl32.dll")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    windows = "windows32" if args.x86 else "windows"
    sides = (windows, "apple")
    dlls = (args.dlls or ROOT / "build/wine/release").resolve() / ("x86" if args.x86 else "")
    groups = args.groups or ["classic", "learnopengl", "mesa-demos"]
    if unknown := set(groups) - {"classic", "learnopengl", "mesa-demos"}:
        parser.error(f"unknown group {', '.join(unknown)}")
    if not BIN.exists():
        sys.exit("gl samples: run tests/samples/fetch.py llvm-mingw glfw imgui learnopengl mesa-demos mesa-glu")
    chosen, wine = programs(groups, args.only), os.environ.get("TEZHIP_WINE", "wine")
    env = dict(os.environ, WINEDLLOVERRIDES="mscoree,mshtml=" + (";opengl32=b" if args.wine else ";opengl32=n"))
    env.setdefault("WINEDEBUG", "-all")
    env.setdefault("WINEPREFIX", str(ROOT / "build/wine/prefix"))
    failed = 0
    with ThreadPoolExecutor(args.jobs) as pool:
        problems = build(chosen, pool, sides if args.command != "show" else sides[:1])
        for (side, key), why in problems.items():
            failed += 1
            print(f"{key[1]} ({side}) does not build\n    " + "\n    ".join(why.strip().splitlines()[:6]))
        chosen = {key: p for key, p in chosen.items() if not any((side, key) in problems for side in sides)}
        if args.command == "build":
            return bool(failed)

        def start(side, key, program, **extra):
            command = [] if side == "apple" else [wine]
            target = OUT / side / key[0] / (key[1] + (".out" if side == "apple" else ".exe"))
            # Output goes to files: the first program starts Wine's desktop process, which would keep a pipe open after the program ends.
            with tempfile.TemporaryFile("w+", errors="replace") as out, tempfile.TemporaryFile("w+", errors="replace") as err:
                done = subprocess.run([*command, str(target)], cwd=program["directory"], env={**env, **program.get("environment", {}), **extra}, stdout=out, stderr=err,
                    timeout=None if args.command == "show" else 60)
                out.seek(0)
                err.seek(0)
                return subprocess.CompletedProcess(command, done.returncode, out.read(), err.read())

        def picture(side, key, program):
            capture = OUT / side / key[0] / f"{key[1]}.ppm"
            capture.unlink(missing_ok=True)
            try:
                done = start(side, key, program, TEZHIP_SAMPLES_FRAMES=str(program["frame"]), TEZHIP_SAMPLES_CAPTURE=str(capture))
            except subprocess.TimeoutExpired:
                return None, "timed out"
            if done.returncode or not capture.is_file():
                return None, f"exit {done.returncode}: " + " | ".join((done.stdout + done.stderr).strip().splitlines()[-3:])[-400:]
            return checks.read_ppm(capture), None

        def check(item):
            key, program = item
            name = key[1]
            image, error = picture(windows, key, program)
            if error or name in ALONE:
                return name, error, "drawn"
            for attempt in range(2 if name in gl.CLASSIC_RACES else 1):
                reference, error = picture("apple", key, program)
                if attempt:
                    image, error = picture(windows, key, program)
                if error:
                    return name, f"over Apple's OpenGL: {error}", ""
                difference = checks.compare(image, reference, tolerance=12, allowed=0.02 if key[0] == "classic" else 0.01)     # (edges and lines are more of small windows)
                if not difference:
                    break
            reason = gl.DEMOS_DEVIATIONS.get(name) if key[0] == "mesa-demos" else None
            return name, None if reason else difference, f"recorded deviation: {reason}" if difference else "matches Apple's OpenGL"

        if args.command == "show":
            for key, program in chosen.items():
                print(key[1], start(windows, key, program).stderr[-300:])
            return False
        # The DLLs beside the programs, where Windows looks first.
        for group in {key[0] for key in chosen}:
            for file in (f for pattern in ("*.dll", "*.dylib") for f in dlls.glob(pattern)):
                link = OUT / windows / group / file.name
                link.unlink(missing_ok=True)
                link.symlink_to(file)
        subprocess.run([wine, "wineboot", "-u"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for name, error, verdict in pool.map(check, chosen.items()):
            failed += bool(error)
            print(f"{name}: " + (f"FAILED: {error}" if error else verdict), flush=True)
    print(f"{len(chosen)} run, {failed} failed")
    return bool(failed)


if __name__ == "__main__":
    sys.exit(main())
