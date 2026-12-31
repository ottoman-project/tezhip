#!/usr/bin/env python3
"""Tezhip's OpenGL ES sample gate (tests/samples/README.md, "OpenGL ES"): third-party OpenGL ES 2.0 apps built for
macOS with the toolkits apps use, GLFW 3.5.1 and SDL 3.4.20, each opening EGL as it does on macOS (libEGL by its
path, its window's backing layer as the native window), over Tezhip's libraries on each target.

  glfw-triangle   GLFW's examples/triangle-opengles.c: a rotating triangle of three colors (glad, linmath).
  imgui-glfw      Dear ImGui's example_glfw_opengl3 with its OpenGL 3 backend in its OpenGL ES 2.0 mode
                  (IMGUI_IMPL_OPENGL_ES2: GLSL 100): its demo windows over the clear color.
  imgui-glfw-gl3 The same example in its OpenGL 3 mode: a GL 3.2 core forward-compatible context, which
                  Tezhip makes 3.3 core, GLSL 150, ImGui's GL 3.2+ paths (vertex offsets, samplers, polygon
                  mode), its GL declared by gl/gl3_loader.h.
  sdl-testgles2   SDL's test/testgles2.c: a cube turning by its frames, with SDL's EGL on Cocoa.
  learnopengl     LearnOpenGL's getting started, lighting and advanced OpenGL chapters: each in a GL 3.3
                  core context, captured at its frame and compared with the same program over Apple's OpenGL
                  (GLFW's native context, gl/glfw_sample.h's TEZHIP_SAMPLES_APPLE_GL) as its reference; the
                  model-loading ones (assimp) are left out, and host Vulkan runs no geometry shader.

  glfw-classic    GLFW's examples written for OpenGL 1, each in a compatibility context and compared with the same
                  program over Apple's OpenGL 2.1: gears (glxgears's, in display lists), boing, wave, splitview and
                  particles; and Dear ImGui's example_glfw_opengl2 with its OpenGL 2 backend.

  mesa-demos      The OpenGL Programming Guide's examples and Mesa's small programs for OpenGL 1 and 2, over Mesa's GLU and
                  a GLUT of our own on GLFW (gl/glut.c), each compared with the same program over Apple's OpenGL 2.1: its
                  picture, and what the ones that print values (selection, feedback, unprojection) print.
                  --only names some of them.

The samples load tests/samples/gl/capture.c's libEGL.dylib, which re-exports Tezhip's and captures the Nth frame's
back buffer before presenting it (TEZHIP_SAMPLES_FRAMES, default 8; TEZHIP_SAMPLES_CAPTURE). GLFW is built with
that library's path (_GLFW_EGL_LIBRARY) and the samples' clock counts frames (gl/glfw_sample.h); SDL takes it from
SDL_EGL_LIBRARY. Each capture is checked against the sample's own scene and the two targets' captures must agree.

  learnopengl-gl4 Its five guest programs for OpenGL 4.1 to 4.5, the two 4.1 ones against Apple's OpenGL and
                  the others against the image they compute.

  python3 tests/samples/fetch.py imgui glfw sdl learnopengl mesa-demos mesa-glu
  build/toolchain/bin/yugoc build --release
  python3 tests/samples/gl.py run [sample...] [--targets metal vulkan] [--frames N]
  python3 tests/samples/gl.py show glfw-triangle [--target vulkan]
"""
import argparse
import concurrent.futures
import fnmatch
import math
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
root = here.parents[1]
third_party = root / "build/third_party"
out = root / "build/samples/gl"
sys.dont_write_bytecode = True  # no __pycache__ beside the sources
sys.path.insert(0, str(here))
import checks  # noqa: E402  (read_ppm, compare)

SAMPLES = ["glfw-triangle", "imgui-glfw", "imgui-glfw-gl3", "sdl-testgles2", "learnopengl", "learnopengl-gl4", "glfw-classic", "mesa-demos"]
parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("command", choices=["build", "run", "show"])
parser.add_argument("samples", nargs="*", choices=[*SAMPLES, []], default=[])
parser.add_argument("--targets", nargs="+", choices=["metal", "vulkan"], default=["metal", "vulkan"])
parser.add_argument("--target", choices=["metal", "vulkan"], default="metal", help="show's target")
parser.add_argument("--frames", type=int, default=8, help="the frame captured (run) or the frames shown (show; 0 until closed)")
parser.add_argument("--build", type=Path, default=root / "build/release", help="the directory holding Tezhip's libEGL")
parser.add_argument("--only", nargs="+", default=[], help="the mesa-demos programs run (fnmatch patterns)")
parser.add_argument("--jobs", type=int, default=4, help="mesa-demos programs built and run at once")
parser.add_argument("--cmake", default=shutil.which("cmake") or str(Path.home() / ".homebrew/bin/cmake"))
parser.add_argument("--ninja", default=shutil.which("ninja") or str(Path.home() / ".homebrew/bin/ninja"))
args = parser.parse_args(None if __name__ == "__main__" else ["run"])  # tests/wine/gl_samples.py takes the lists below
samples = args.samples or SAMPLES
cc = os.environ.get("CC", "cc")
cxx = os.environ.get("CXX", "c++")
FRAMEWORKS = ["-framework", "Cocoa", "-framework", "IOKit", "-framework", "QuartzCore", "-framework", "CoreVideo"]


def need(path, hint):
    if not Path(path).exists():
        sys.exit(f"gl samples: {path} is missing; {hint}")


def run(command, **kwargs):
    result = subprocess.run([str(c) for c in command], **kwargs)
    if result.returncode:
        sys.exit(f"gl samples: failed: {' '.join(str(c) for c in command)}")


headers = args.build / "khronos-headers"
glfw = third_party / "glfw"
learnopengl = third_party / "learnopengl"
# LearnOpenGL's samples run (chapter, directory): all of the three chapters but 1.1 (it never clears: its frame is
# undefined) and the four that load models (assimp).
LEARNOPENGL_SKIPPED = {"1.1.hello_window", "9.2.geometry_shader_exploding", "9.3.geometry_shader_normals", "10.2.asteroids",
                       "10.3.asteroids_instanced"}


# Its guest programs for OpenGL 4: 4.2's image and blend state, 4.1's cascaded shadows and tessellated terrain, 4.5's objects by
# name and 4.3's compute.
LEARNOPENGL_GL4 = [("8.guest/2020", "oit"), ("8.guest/2021", "2.csm"), ("8.guest/2021/3.tessellation", "terrain_gpu_dist"),
                   ("8.guest/2021", "4.dsa"), ("8.guest/2022", "5.computeshader_helloworld")]


def learnopengl_samples(gl4=False):
    if gl4:
        return LEARNOPENGL_GL4
    found = []
    for chapter in ("1.getting_started", "2.lighting", "4.advanced_opengl"):
        directory = learnopengl / "src" / chapter
        if directory.is_dir():
            # Whole programs alone: some exercises' .cpp files hold only shader code or elided snippets.
            found += [(chapter, d.name) for d in sorted(directory.iterdir()) if d.is_dir() and d.name not in LEARNOPENGL_SKIPPED and
                      any("int main(" in t and "glfwInit(" in t for t in (f.read_text(errors="replace") for f in d.glob("*.cpp")))]
    return found
imgui = third_party / "imgui"
sdl = third_party / "sdl"
capture_library = out / "egl/libEGL.dylib"


def build_capture():
    need(args.build / "libEGL.dylib", "build Tezhip (yugoc build --release)")
    need(headers / "EGL/egl.h", "build Tezhip (yugoc build --release), which publishes khronos-headers")
    capture_library.parent.mkdir(parents=True, exist_ok=True)
    # Its own install name, so the libEGL it re-exports (Tezhip's, @rpath/libEGL.dylib) is another image.
    run([cc, "-dynamiclib", "-O2", "-Wall", "-Werror", here / "gl/capture.c", "-I", headers, "-o", capture_library,
         "-install_name", "@rpath/libtezhip_samples_capture.dylib", f"-Wl,-reexport_library,{args.build.resolve() / 'libEGL.dylib'}",
         "-Wl,-rpath," + str(args.build.resolve())])


def build_glfw():
    need(glfw / "CMakeLists.txt", "run tests/samples/fetch.py glfw")
    work = out / "glfw-build"
    # Desktop GL contexts load Tezhip's libGLESv2 too, whose library carries the core profile's entry points (GLFW names
    # no desktop GL library for EGL on macOS).
    gles = args.build.resolve() / "libGLESv2.dylib"
    egl = f'-D_GLFW_EGL_LIBRARY=\\"{capture_library}\\" -D_GLFW_GLESV2_LIBRARY=\\"{gles}\\" -D_GLFW_OPENGL_LIBRARY=\\"{gles}\\"'
    run([args.cmake, "-S", glfw, "-B", work, "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={args.ninja}", "-DCMAKE_BUILD_TYPE=Release",
         "-DGLFW_BUILD_EXAMPLES=OFF", "-DGLFW_BUILD_TESTS=OFF", "-DGLFW_BUILD_DOCS=OFF", f"-DCMAKE_C_FLAGS={egl}"],
        stdout=subprocess.DEVNULL)
    run([args.cmake, "--build", work, "--target", "glfw"], stdout=subprocess.DEVNULL)
    return work / "src/libglfw3.a"


def build_glfw_sample(name, library):
    bin_dir = out / "bin"
    bin_dir.mkdir(parents=True, exist_ok=True)
    common = ["-O2", "-include", here / "gl/glfw_sample.h", "-I", glfw / "include", "-I", headers]
    frames = here / "gl/glfw_frames.c"
    if name == "glfw-triangle":
        run([cc, *common, "-I", glfw / "deps", glfw / "examples/triangle-opengles.c", frames, library, *FRAMEWORKS,
             "-o", bin_dir / name])
    else:
        sources = [imgui / f for f in ("imgui.cpp", "imgui_draw.cpp", "imgui_tables.cpp", "imgui_widgets.cpp", "imgui_demo.cpp",
                                       "backends/imgui_impl_glfw.cpp", "backends/imgui_impl_opengl3.cpp",
                                       "examples/example_glfw_opengl3/main.cpp")]
        objects = []
        for source in [*sources, frames]:
            obj = out / "obj" / name / (source.stem + ".o")
            obj.parent.mkdir(parents=True, exist_ok=True)
            compiler = [cxx, "-std=c++17"] if source.suffix == ".cpp" else [cc]
            # ES 2.0 mode: GLFW_INCLUDE_ES2, GLFW's header includes Khronos's GLES2/gl2.h, not Apple's desktop gl.h. GL 3
            # mode: Khronos's glcorearb.h (gl/gl3_loader.h) in place of ImGui's loader, GLFW including no GL header.
            mode = (["-include", here / "gl/gl3_loader.h", "-DIMGUI_IMPL_OPENGL_LOADER_CUSTOM", "-DGLFW_INCLUDE_NONE"] if name == "imgui-glfw-gl3"
                    else ["-DIMGUI_IMPL_OPENGL_ES2", "-DGLFW_INCLUDE_ES2"])
            run([*compiler, *common, *mode, "-I", imgui, "-I", imgui / "backends", "-c", source, "-o", obj])
            objects.append(obj)
        run([cxx, *objects, library, *FRAMEWORKS, args.build.resolve() / "libGLESv2.dylib", "-Wl,-rpath," + str(args.build.resolve()),
             "-o", bin_dir / name])


# GLFW's OpenGL 1 examples and the frame each is captured at: waves and a fountain want time to spread, and splitview
# draws once, then waits for events (GLFW's own swap as it makes a context is frame 1).
CLASSIC = {"gears": 8, "boing": 8, "wave": 60, "splitview": 2, "particles": 150, "imgui": 8}
# What a frame does not match Apple's in yet, on which target, and the part (left, top, right, bottom, of the whole) that must match all the same.
CLASSIC_DEVIATIONS = {("splitview", "vulkan"): ("its wireframe views' smooth lines are drawn aliased (docs/gl.md, G12)", (0.5, 0, 1, 0.5))}
# Those whose picture depends on when a thread of theirs starts, over any GL: a pair that differs is captured once more.
CLASSIC_RACES = {"particles"}


def build_classic(library):
    """Each example twice, as LearnOpenGL's: over Tezhip (EGL contexts) and over Apple's OpenGL (its reference)."""
    need(glfw / "examples/gears.c", "run tests/samples/fetch.py glfw")
    deps = [glfw / "deps/getopt.c", glfw / "deps/tinycthread.c"]
    for variant in ("tezhip", "apple"):
        (out / "classic" / variant).mkdir(parents=True, exist_ok=True)
        apple = ["-DTEZHIP_SAMPLES_APPLE_GL"] if variant == "apple" else []
        # ImGui's backend calls GL by its symbols, Apple's header's: Apple's library's in one, Tezhip's libGLESv2's in the other.
        need(imgui / "backends/imgui_impl_opengl2.cpp", "run tests/samples/fetch.py imgui")
        gl = ["-framework", "OpenGL"] if apple else [args.build.resolve() / "libGLESv2.dylib", "-Wl,-rpath," + str(args.build.resolve())]
        run([cc, "-O2", "-c", here / "gl/glfw_frames.c", "-o", out / "classic" / variant / "frames.o"])
        run([cxx, "-std=c++17", "-O1", "-w", *apple, "-include", here / "gl/glfw_sample.h", "-I", glfw / "include", "-I", imgui, "-I", imgui / "backends",
             *(imgui / f for f in ("imgui.cpp", "imgui_draw.cpp", "imgui_tables.cpp", "imgui_widgets.cpp", "imgui_demo.cpp", "backends/imgui_impl_glfw.cpp",
                                   "backends/imgui_impl_opengl2.cpp", "examples/example_glfw_opengl2/main.cpp")),
             out / "classic" / variant / "frames.o", library, *FRAMEWORKS, *gl, "-o", out / "classic" / variant / "imgui"])
        for name in CLASSIC:
            if name == "imgui":
                continue
            run([cc, "-O2", "-w", "-DGLFW_INCLUDE_NONE", *apple,
                 "-include", here / "gl/glfw_sample.h", "-I", glfw / "include", "-I", glfw / "deps", glfw / f"examples/{name}.c",
                 here / "gl/glfw_frames.c", *(deps if name == "particles" else []), library, *FRAMEWORKS, "-o", out / "classic" / variant / name])


demos = third_party / "mesa-demos/src"
glu = third_party / "mesa-glu"
# Mesa's programs that are not run: they draw nothing, what they draw is undefined or random, or they need what Apple's OpenGL 2.1 has not.
# (createwin shows no frame of its own, texprox ends before one, and trispd measures for minutes.)
DEMOS_SKIPPED = {"glinfo", "gltestperf", "createwin", "texprox", "trispd"}
# Those Apple's OpenGL fails (it has no GL_ARB_vertex_type_2_10_10_10_rev, and crashes in pointp): the targets are compared with each other.
DEMOS_ALONE = {"pointp", "tri-2101010", "tri-2101010-dlist"}
# Input given after the first frame (gl/glut.c).
DEMOS_INPUT = {"picksquare": "m0,40,40", "pickdepth": "m0,50,50"}
# Those whose output is compared as well, number by number.
DEMOS_PRINT = {"select", "feedback", "picksquare", "pickdepth", "unproject"}
# What differs from Apple's: {name or (name, target): why}.
BETWEEN = "its lines lie exactly between two rows of pixels, and Apple's windows, drawn upside down, take the other row (in framebuffer objects both take the same: gl_compat's ties)"
ROUNDED = "Apple's bitmaps at whole coordinates land a pixel low where its matrices give a little less (39.99999 for 40), and are placed exactly here"
THIN = "wide and smooth lines need a geometry stage, which MoltenVK has not: they are a pixel wide there"
LOGIC = "MoltenVK has no logic operations: the source is written there"
DEMOS_DEVIATIONS = {
    **{name: BETWEEN for name in ("lines", "line-xor", "stroke", "tri-viewport", "tri-logicop-none", "bounce", "tessdemo")},
    **{name: ROUNDED for name in ("font", "drawf")},
    **{(name, "vulkan"): THIN for name in ("anti", "line-smooth", "line-stipple-wide", "line-wide", "linestrip-stipple-wide", "poly-flat-unfilled-clip", "tri-point-line-clipped",
                                           "tri-unfilled-smooth", "tri-unfilled-userclip-stip", "trifan-flat-unfilled-clip")},
    ("tri-logicop-xor", "vulkan"): LOGIC,
    "multisamp": "its samples are drawn with here and not by Apple's",
    "arbocclude2": "it draws more with GL_ARB_occlusion_query2, which Apple's has not",
    "shadowtex": "it lightens its shadows with GL_ARB_shadow_ambient, which is not offered here",
    "nurbs": "Apple's normals of a rational surface leave the weights' slopes out",
    "plane": "Apple's second square is black, its light in front of it",
    "pgon-mode": "Apple's fills the front triangle twice, and it is translucent",
    "texenv": "GL_DECAL with textures without colors, which GL leaves undefined",
}


def demo_programs():
    found = [("redbook", p.stem) for p in sorted((demos / "redbook").glob("*.c"))] + [("trivial", p.stem) for p in sorted((demos / "trivial").glob("*.c"))]
    found += [("demos", p.stem) for p in sorted((demos / "demos").glob("*.c"))]
    return [(d, n) for d, n in found if n not in DEMOS_SKIPPED and (not args.only or any(fnmatch.fnmatchcase(n, o) for o in args.only))]


def at_once(work, items):
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        return list(pool.map(work, items))


def build_demos(library):
    """Each program twice, over Tezhip and over Apple's OpenGL, with Mesa's GLU and gl/glut.c calling the same library's GL."""
    need(demos / "redbook/hello.c", "run tests/samples/fetch.py mesa-demos")
    need(glu / "include/GL/glu.h", "run tests/samples/fetch.py mesa-glu")
    work = out / "mesa-demos"
    (work / "glu").mkdir(parents=True, exist_ok=True)
    # (GLU calls GL by its symbols, which the program's link gives it.)
    includes = [x for i in ("include", "src/include", "src/libnurbs/internals", "src/libnurbs/interface", "src/libnurbs/nurbtess") for x in ("-I", glu / i)]
    sources = sorted([*glu.glob("src/libtess/*.c"), *glu.glob("src/libutil/*.c"), *glu.glob("src/libnurbs/*/*.cc")])
    sources = [s for s in sources if s.name not in ("priorityq-heap.c",)]

    def compile_glu(source):
        obj = work / "glu" / (source.stem + ".o")
        if not obj.is_file():
            run([*([cc] if source.suffix == ".c" else [cxx, "-std=c++11"]), "-O2", "-w", "-DGLU_USE_APPLEGL", "-DLIBRARYBUILD", *includes, "-c", source, "-o", obj])
        return obj

    glu_objects = at_once(compile_glu, sources)
    glu_library = work / "libGLU.a"
    if not glu_library.is_file():
        run(["ar", "rcs", glu_library, *glu_objects])
    gl_of = {"apple": ["-framework", "OpenGL"], "tezhip": [args.build.resolve() / "libGLESv2.dylib", "-Wl,-rpath," + str(args.build.resolve())]}
    shared = {}
    for variant in gl_of:
        (work / variant).mkdir(parents=True, exist_ok=True)
        apple = ["-DTEZHIP_SAMPLES_APPLE_GL"] if variant == "apple" else []
        flags = ["-O2", "-w", "-DGLFW_INCLUDE_NONE", *apple, "-include", here / "gl/glfw_sample.h", "-I", glfw / "include", "-I", here / "gl/glut", "-I", demos / "glad/include"]
        for name, more in (("glut", []), ("glut_glad", ["-DTEZHIP_SAMPLES_GLAD"])):
            run([cc, *flags, *more, "-c", here / "gl/glut.c", "-o", work / variant / f"{name}.o"])
        run([cc, "-O2", "-c", here / "gl/glfw_frames.c", "-o", work / variant / "frames.o"])
        run([cc, "-O2", "-w", "-I", demos / "glad/include", "-c", demos / "glad/src/gl.c", "-o", work / variant / "glad.o"])

    def compile_demo(item):
        directory, name = item
        source = demos / directory / f"{name}.c"
        text = source.read_text(errors="replace")
        beside = [demos / f"util/{u}.c" for u in ("matrix", "readtex", "trackball", "showbuffer", "shaderutil") if f'"{u}.h"' in text]
        glad = "glad/gl.h" in text or any("glad/gl.h" in b.read_text() for b in beside)
        for variant, gl in gl_of.items():
            loaded = ["-DgladLoaderLoadGL=tezhip_samples_load_gl", "-DgladLoaderUnloadGL=tezhip_samples_unload_gl"] if glad else []
            run([cc, "-O1", "-w", *loaded, f'-DDEMOS_DEFAULT_DATA_DIR="{demos / "data"}"', "-I", here / "gl/glut", "-I", demos / "glad/include", "-I", demos / "util", source, *beside, work / variant / ("glut_glad.o" if glad else "glut.o"),
                 work / variant / "frames.o", *([work / variant / "glad.o"] if glad else []), glu_library, library, *FRAMEWORKS, "-framework", "ImageIO", "-framework", "CoreGraphics", "-lc++", *gl, "-o", work / variant / f"{directory}-{name}"])

    at_once(compile_demo, demo_programs())


def run_demo(directory, name, variant, target):
    """A program's third frame and output, or (None, the error, its output)."""
    where = "apple" if variant == "apple" else target
    capture = out / "mesa-demos" / f"{directory}-{name}-{where}.ppm"
    capture.unlink(missing_ok=True)
    env = environment(target, TEZHIP_SAMPLES_FRAMES=4, TEZHIP_SAMPLES_CAPTURE=capture, TEZHIP_SAMPLES_INPUT=DEMOS_INPUT.get(name, ""))
    try:
        result = subprocess.run([str(out / "mesa-demos" / variant / f"{directory}-{name}")], cwd=demos / directory, env=env, capture_output=True, text=True, errors="replace", timeout=60)
    except subprocess.TimeoutExpired:
        return None, "timed out", ""
    if result.returncode != 0 or not capture.is_file():
        return None, f"exit {result.returncode}: " + " | ".join((result.stdout + result.stderr).strip().splitlines()[-3:]), result.stdout
    return checks.read_ppm(capture), None, result.stdout


def prints_differ(a, b):
    """Whether two outputs differ in a word, or in a number by more than 0.01 and a hundred-thousandth of it."""
    a, b = a.split(), b.split()
    if len(a) != len(b):
        return f"{len(a)} words printed, not {len(b)}"
    for x, y in zip(a, b):
        try:
            if abs(float(x) - float(y)) > 0.01 + 1e-5 * abs(float(y)):
                return f"printed {x}, not {y}"
        except ValueError:
            if x != y:
                return f"printed {x}, not {y}"
    return None


def run_demos():
    def one(item):
        directory, name = item
        lines, failed = [], 0
        if name in DEMOS_ALONE:
            runs = [(target, *run_demo(directory, name, "tezhip", target)) for target in args.targets]
            for target, image, error, _ in runs:
                difference = error or checks.compare(image, runs[0][1], tolerance=12, allowed=0.01)
                lines.append(f"  {name} {target}: " + (f"FAILED ({difference})" if difference else "drawn" if image is runs[0][1] else f"matches {runs[0][0]}"))
                failed += bool(difference)
            return lines, failed
        reference, error, printed = run_demo(directory, name, "apple", "metal")
        if error:
            return [f"  {name} apple: FAILED ({error})"], 1
        for target in args.targets:
            image, error, output = run_demo(directory, name, "tezhip", target)
            difference = error or checks.compare(image, reference, tolerance=12, allowed=0.01) or (name in DEMOS_PRINT and prints_differ(output, printed))
            reason = DEMOS_DEVIATIONS.get(name) or DEMOS_DEVIATIONS.get((name, target))
            if reason and not error:
                lines.append(f"  {name} {target}: " + (f"recorded deviation: {reason}" if difference else "it matches: its recorded deviation is stale"))
                failed += not difference
                continue
            lines.append(f"  {name} {target}: " + (f"FAILED ({error})" if error else "matches Apple's GL" if not difference else f"DIFFERS from Apple's GL: {difference}"))
            failed += bool(difference)
        return lines, failed

    failed = 0
    for lines, count in at_once(one, demo_programs()):
        print("\n".join(lines))
        failed += count
    return failed


def build_sdl():
    need(sdl / "CMakeLists.txt", "run tests/samples/fetch.py sdl")
    work = out / "sdl-build"
    run([args.cmake, "-S", sdl, "-B", work, "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={args.ninja}", "-DCMAKE_BUILD_TYPE=Release",
         "-DSDL_TESTS=ON", "-DSDL_INSTALL_TESTS=OFF", "-DSDL_SHARED=ON", "-DSDL_STATIC=OFF"], stdout=subprocess.DEVNULL)
    run([args.cmake, "--build", work, "--target", "SDL3-shared", "SDL3_test"], stdout=subprocess.DEVNULL)
    (out / "bin").mkdir(parents=True, exist_ok=True)
    # testgles2 enables itself only on iOS, Android, Emscripten, Windows and Linux (HAVE_OPENGLES2); elsewhere it
    # is a stub. Built here with it on, as macOS has OpenGL ES through EGL (SDL's Cocoa EGL path).
    run([cc, "-O2", "-DHAVE_OPENGLES2", "-I", sdl / "include", "-I", work / "include-revision", "-I", headers, sdl / "test/testgles2.c",
         work / "libSDL3_test.a", work / "libSDL3.dylib", "-Wl,-rpath," + str(work.resolve()), "-o", out / "bin/sdl-testgles2"])


def build_learnopengl(library, gl4=False):
    """Each LearnOpenGL sample twice: over Tezhip (EGL contexts) and over Apple's OpenGL (its reference)."""
    need(learnopengl / "src/glad.c", "run tests/samples/fetch.py learnopengl")
    work = out / "learnopengl"
    (work / "config").mkdir(parents=True, exist_ok=True)
    (work / "config/root_directory.h").write_text(f'const char * logl_root = "{learnopengl.resolve()}";\n')
    # GLFW 3.5.1's header before the older one LearnOpenGL keeps among its includes.
    includes = ["-I", glfw / "include", "-I", learnopengl / "includes", "-I", work / "config"]
    shared = []
    for source in (learnopengl / "src/glad.c", learnopengl / "src/stb_image.cpp", here / "gl/glfw_frames.c"):
        obj = work / "obj" / (source.stem + ".o")
        obj.parent.mkdir(parents=True, exist_ok=True)
        compiler = [cxx, "-std=c++17"] if source.suffix == ".cpp" else [cc]
        run([*compiler, "-O2", *includes, "-c", source, "-o", obj])
        shared.append(obj)
    for chapter, name in learnopengl_samples(gl4):
        sources = sorted((learnopengl / "src" / chapter / name).glob("*.cpp"))
        for variant in ("tezhip", "apple"):
            objects = []
            for source in sources:
                obj = work / "obj" / variant / name / (source.stem + ".o")
                obj.parent.mkdir(parents=True, exist_ok=True)
                # GLFW_INCLUDE_NONE: glad declares GL (gl/glfw_sample.h includes GLFW's header before the sample's glad.h).
                flags = ["-DGLFW_INCLUDE_NONE"] + (["-DTEZHIP_SAMPLES_APPLE_GL"] if variant == "apple" else [])
                run([cxx, "-std=c++17", "-O2", "-w", *flags, "-include", here / "gl/glfw_sample.h", *includes, "-c", source, "-o", obj])
                objects.append(obj)
            (work / "bin" / variant).mkdir(parents=True, exist_ok=True)
            # (terrain_gpu_dist holds its own stb_image.)
            own = any("STB_IMAGE_IMPLEMENTATION" in source.read_text(errors="replace") for source in sources)
            run([cxx, *objects, *(o for o in shared if not (own and o.stem == "stb_image")), library, *FRAMEWORKS, "-framework", "OpenGL", "-o", work / "bin" / variant / name])


def build():
    build_capture()
    if any(s.startswith("glfw") or s.startswith("imgui") or s.startswith("learnopengl") or s == "mesa-demos" for s in samples):
        library = build_glfw()
        for name in samples:
            if name in ("glfw-triangle", "imgui-glfw", "imgui-glfw-gl3"):
                build_glfw_sample(name, library)
        if "learnopengl" in samples:
            build_learnopengl(library)
        if "learnopengl-gl4" in samples:
            build_learnopengl(library, gl4=True)
        if "glfw-classic" in samples:
            build_classic(library)
        if "mesa-demos" in samples:
            build_demos(library)
    if "sdl-testgles2" in samples:
        build_sdl()


def environment(target, **extra):
    env = dict(os.environ, TEZHIP_GL_TARGET=target, SDL_EGL_LIBRARY=str(capture_library),
               SDL_OPENGL_ES_DRIVER="1", SDL_OPENGL_LIBRARY=str(args.build.resolve() / "libGLESv2.dylib"))
    # Host Vulkan offers the GL 3 samples' contexts with the flag alone.
    if target != "metal":
        env["TEZHIP_GL_UNFINISHED"] = "1"
    env.update({k: str(v) for k, v in extra.items()})
    return env


def command_of(name, capturing):
    if name == "sdl-testgles2":
        # A capture run's window hidden, as the GLFW samples' are (gl/glfw_sample.h).
        return [out / "bin/sdl-testgles2", "--geometry", "640x480", *(["--hidden"] if capturing else [])]
    return [out / "bin" / name]


def run_sample(name, target):
    capture = out / f"{name}-{target}.ppm"
    capture.unlink(missing_ok=True)
    run_dir = out / "run" / name
    run_dir.mkdir(parents=True, exist_ok=True)
    (run_dir / "imgui.ini").unlink(missing_ok=True)
    env = environment(target, TEZHIP_SAMPLES_FRAMES=args.frames, TEZHIP_SAMPLES_CAPTURE=capture)
    try:
        result = subprocess.run([str(c) for c in command_of(name, True)], cwd=run_dir, env=env, capture_output=True, text=True,
                                errors="replace", timeout=120)
    except subprocess.TimeoutExpired:
        return None, "timed out"
    (out / f"{name}-{target}.log").write_text(result.stdout + result.stderr)
    if result.returncode != 0 or not capture.is_file():
        return None, f"exit {result.returncode}: " + " | ".join((result.stdout + result.stderr).strip().splitlines()[-3:])
    return checks.read_ppm(capture), None


# Checks: each sample's scene, computed from its source.

def color_at(image, x, y):
    return image.at(x, y)


def near(a, b, tolerance):
    return all(abs(x - y) <= tolerance for x, y in zip(a, b))


def check_triangle(image):
    """GLFW's triangle at the captured frame: rotated by its time (1 s + 16 ms a frame before it) about z, in an
    orthographic projection of the frame's aspect. Near each corner (a fifth of the way to the centroid) the corner's
    color dominates; at the centroid the three are equal; outside the triangle the clear color (black)."""
    width, height = image.width, image.height
    t = 1.0 + 0.016 * (args.frames - 1)
    ratio = width / height
    corners = [((-0.6, -0.4), (255, 0, 0)), ((0.6, -0.4), (0, 255, 0)), ((0.0, 0.6), (0, 0, 255))]
    def to_pixel(p):
        x = p[0] * math.cos(t) - p[1] * math.sin(t)
        y = p[0] * math.sin(t) + p[1] * math.cos(t)
        return ((x / ratio + 1) * 0.5 * width, (1 - (y + 1) * 0.5) * height)   # top row first
    placed = [to_pixel(p) for p, _ in corners]
    cx = sum(p[0] for p in placed) / 3
    cy = sum(p[1] for p in placed) / 3
    problems = []
    for (px, py), (_, color) in zip(placed, corners):
        x, y = int(px + (cx - px) * 0.2), int(py + (cy - py) * 0.2)
        got = color_at(image, x, y)
        if max(range(3), key=lambda k: got[k]) != max(range(3), key=lambda k: color[k]) or max(got) < 150:
            problems.append(f"near the corner of {color}: {got} at ({x}, {y})")
    got = color_at(image, int(cx), int(cy))
    if not near(got, (85, 85, 85), 6):
        problems.append(f"the centroid is {got}, not about (85, 85, 85)")
    for x, y in [(2, 2), (width - 3, 2), (2, height - 3), (width - 3, height - 3)]:
        if color_at(image, x, y) != (0, 0, 0):
            problems.append(f"corner ({x}, {y}) is {color_at(image, x, y)}, not the clear color")
    return problems


def check_imgui(image):
    """ImGui's example over its clear color (0.45, 0.55, 0.60): the clear color at the bottom right, away from its
    windows; the demo window's dark background and its title bar's blue at the top left; light text on it."""
    width, height = image.width, image.height
    clear = (round(0.45 * 255), round(0.55 * 255), round(0.60 * 255))
    problems = []
    if not near(color_at(image, width - 3, height - 3), clear, 2):
        problems.append(f"the clear color is {color_at(image, width - 3, height - 3)}, not {clear}")
    scale = width / 1280
    region = [color_at(image, x, y) for y in range(int(60 * scale), int(200 * scale), 2) for x in range(int(60 * scale), int(400 * scale), 2)]
    if not any(c[2] > c[0] + 40 for c in region):
        problems.append("no blue title bar or frame where the demo window opens")
    if not any(min(c) > 200 for c in region):
        problems.append("no light text in the demo window")
    if not any(max(c) < 60 for c in region):
        problems.append("no dark window background")
    return problems


def check_cube(image):
    """testgles2's cube: its faces' colors in the middle, the clear color (black) in the corners."""
    width, height = image.width, image.height
    problems = []
    middle = [color_at(image, x, y) for y in range(height // 3, 2 * height // 3, 4) for x in range(width // 3, 2 * width // 3, 4)]
    if sum(1 for c in middle if max(c) > 40) < len(middle) // 2:
        problems.append("the middle third is mostly the clear color")
    if len({(c[0] // 32, c[1] // 32, c[2] // 32) for c in middle}) < 2:
        problems.append("fewer than two face colors in the middle")
    for x, y in [(2, 2), (width - 3, height - 3)]:
        if max(color_at(image, x, y)) > 8:
            problems.append(f"corner ({x}, {y}) is {color_at(image, x, y)}, not the clear color")
    return problems


CHECKS = {"glfw-triangle": check_triangle, "imgui-glfw": check_imgui, "imgui-glfw-gl3": check_imgui, "sdl-testgles2": check_cube}


def run_learnopengl_one(chapter, name, variant, target):
    """A LearnOpenGL sample's capture (in its directory: its shaders load by relative paths), or (None, the error)."""
    work = out / "learnopengl"
    capture = work / f"{name}-{variant if variant == 'apple' else target}.ppm"
    capture.unlink(missing_ok=True)
    env = environment(target, TEZHIP_SAMPLES_FRAMES=args.frames, TEZHIP_SAMPLES_CAPTURE=capture)
    try:
        result = subprocess.run([str(work / "bin" / variant / name)], cwd=learnopengl / "src" / chapter / name, env=env, capture_output=True,
                                text=True, errors="replace", timeout=120)
    except subprocess.TimeoutExpired:
        return None, "timed out"
    (work / f"{name}-{variant if variant == 'apple' else target}.log").write_text(result.stdout + result.stderr)
    if result.returncode != 0 or not capture.is_file():
        return None, f"exit {result.returncode}: " + " | ".join((result.stdout + result.stderr).strip().splitlines()[-3:])
    return checks.read_ppm(capture), None


def expect_colors(image, expected, tolerance=2):
    """The pixels a hundredth of the image apart against `expected(x, y)` (y up, as GL's; None where an edge passes)."""
    wrong = []
    for row in range(0, image.height, max(image.height // 100, 1)):
        for x in range(0, image.width, max(image.width // 100, 1)):
            wanted = expected(x, image.height - 1 - row)
            if wanted and any(abs(a - b) > tolerance for a, b in zip(color_at(image, x, row), wanted)):
                wrong.append(f"({x}, {row}) is {color_at(image, x, row)}, expected {tuple(round(c) for c in wanted)}")
    return [f"{len(wrong)} pixels wrong, first {wrong[0]}"] if wrong else []


def check_dsa(image):
    """An orange square over half the window's sides, on the clear color."""
    def expected(x, y):
        a, b = abs(2 * (x + 0.5) / image.width - 1), abs(2 * (y + 0.5) / image.height - 1)
        if abs(a - 0.5) < 0.01 or abs(b - 0.5) < 0.01:
            return None
        return (255, 128, 51) if max(a, b) < 0.5 else (51, 77, 77)
    return expect_colors(image, expected)


def check_oit(image):
    """A red square 4 units off behind a blue one of alpha 0.5, 3 off; a green one is behind the red."""
    # The program's textures are 800 by 600 whatever the window's pixels, drawn to with the window's viewport.
    scale = image.width / 800
    half = [1 / (math.tan(math.radians(22.5)) * distance) for distance in (4, 3)]

    def expected(x, y):
        # (Its last pass repeats the texture it filters: the outermost pixels mix in the other side's.)
        if x < 2 or y < 2 or x > image.width - 3 or y > image.height - 3:
            return None
        a, b = abs(2 * (x + 0.5) / image.width / scale - 1), abs(2 * (y + 0.5) / image.height / scale - 1)
        inside = []
        for h in half:
            if abs(a - h * 0.75) < 0.01 or abs(b - h) < 0.01:
                return None
            inside.append(a < h * 0.75 and b < h)
        return (127.5, 0, 127.5) if inside[0] else (0, 0, 127.5) if inside[1] else (0, 0, 0)
    return expect_colors(image, expected)


def check_compute(image):
    """The compute shader's gradient: red across, moved a tenth of the time, and green up."""
    def at(swaps):
        moved = (1.0 + 0.016 * swaps) / 10

        def expected(x, y):
            red = ((x + 0.5) / image.width + moved) % 1
            return None if red < 0.01 or red > 0.99 else (255 * red, 255 * (y + 0.5) / image.height, 0)
        return expected
    # (The clock counts the program's own swaps, of which GLFW's first at the window's creation is none.)
    tries = [expect_colors(image, at(args.frames - back)) for back in (1, 2)]
    return min(tries, key=len)


# The OpenGL 4 programs past Apple's OpenGL (4.1), checked against what they compute.
LEARNOPENGL_CHECKS = {"4.dsa": check_dsa, "oit": check_oit, "5.computeshader_helloworld": check_compute}


def run_learnopengl_gl4():
    failed = 0
    for chapter, name in LEARNOPENGL_GL4:
        reference = None
        if name not in LEARNOPENGL_CHECKS:
            reference, error = run_learnopengl_one(chapter, name, "apple", "metal")
            if error:
                print(f"  {name} apple: FAILED ({error})")
                failed += 1
                continue
        for target in args.targets:
            if target == "vulkan" and reference:
                continue   # host Vulkan runs no geometry or tessellation stage
            image, error = run_learnopengl_one(chapter, name, "tezhip", target)
            if error:
                print(f"  {name} {target}: FAILED ({error})")
                failed += 1
                continue
            if reference:
                difference = checks.compare(image, reference, tolerance=12, allowed=0.01)
                result = "matches Apple's GL" if not difference else f"DIFFERS from Apple's GL: {difference}"
            else:
                difference = LEARNOPENGL_CHECKS[name](image)
                result = "passed" if not difference else "FAILED: " + "; ".join(difference)
            print(f"  {name} {target}: {result} ({image.width}x{image.height})")
            failed += bool(difference)
    return failed


def run_classic_one(name, variant, target):
    """An OpenGL 1 example's capture, or (None, the error)."""
    where = "apple" if variant == "apple" else target
    capture = out / "classic" / f"{name}-{where}.ppm"
    capture.unlink(missing_ok=True)
    env = environment(target, TEZHIP_SAMPLES_FRAMES=CLASSIC[name], TEZHIP_SAMPLES_CAPTURE=capture)
    try:
        result = subprocess.run([str(out / "classic" / variant / name)], env=env, capture_output=True, text=True, errors="replace", timeout=60)
    except subprocess.TimeoutExpired:
        return None, "timed out"
    (out / "classic" / f"{name}-{where}.log").write_text(result.stdout + result.stderr)
    if result.returncode != 0 or not capture.is_file():
        return None, f"exit {result.returncode}: " + " | ".join((result.stdout + result.stderr).strip().splitlines()[-3:])
    return checks.read_ppm(capture), None


def part_of(image, part):
    left, right = int(part[0] * image.width), int(part[2] * image.width)
    top, bottom = int(part[1] * image.height), int(part[3] * image.height)
    rows = [image.rgb[(y * image.width + left) * 3:(y * image.width + right) * 3] for y in range(top, bottom)]
    return checks.Image(right - left, bottom - top, b"".join(rows))


def run_classic():
    failed = 0
    for name in CLASSIC:
        reference, error = run_classic_one(name, "apple", "metal")
        if error:
            print(f"  {name} apple: FAILED ({error})")
            failed += 1
            continue
        for target in args.targets:
            image, error = run_classic_one(name, "tezhip", target)
            difference = error or checks.compare(image, reference, tolerance=12, allowed=0.01)
            if name in CLASSIC_RACES and difference and not error:
                print(f"  {name} {target}: differs ({difference}); both captured again, as its threads race")
                reference, error = run_classic_one(name, "apple", "metal")
                if not error:
                    image, error = run_classic_one(name, "tezhip", target)
                difference = error or checks.compare(image, reference, tolerance=12, allowed=0.01)
            if (name, target) in CLASSIC_DEVIATIONS and not error:
                reason, part = CLASSIC_DEVIATIONS[name, target]
                elsewhere = checks.compare(part_of(image, part), part_of(reference, part), tolerance=12, allowed=0.01)
                if difference and not elsewhere:
                    print(f"  {name} {target}: recorded deviation: {reason}; the rest matches Apple's GL")
                    continue
                difference = elsewhere or "it matches: its recorded deviation is stale"
            print(f"  {name} {target}: " + (f"FAILED ({error})" if error else "matches Apple's GL" if not difference else f"DIFFERS from Apple's GL: {difference}"))
            failed += bool(difference)
    return failed


def run_learnopengl():
    """Each sample over Tezhip on each target against its capture over Apple's OpenGL: at most 1% of the pixels more than
    12 apart (rasterization and filtering differ a little between implementations), the targets agreeing as closely."""
    failed = 0
    for chapter, name in learnopengl_samples():
        reference, error = run_learnopengl_one(chapter, name, "apple", "metal")
        if error:
            print(f"  {name} apple: FAILED ({error})")
            failed += 1
            continue
        captures = {}
        for target in args.targets:
            if target == "vulkan" and name.startswith("9."):
                continue   # host Vulkan runs no geometry shader
            image, error = run_learnopengl_one(chapter, name, "tezhip", target)
            if error:
                print(f"  {name} {target}: FAILED ({error})")
                failed += 1
                continue
            difference = checks.compare(image, reference, tolerance=12, allowed=0.01)
            print(f"  {name} {target}: " + ("matches Apple's GL" if not difference else f"DIFFERS from Apple's GL: {difference}"))
            failed += bool(difference)
            captures[target] = image
        if len(captures) == 2:
            difference = checks.compare(captures["metal"], captures["vulkan"], tolerance=12, allowed=0.01)
            if difference:
                print(f"  {name}: targets DIFFER: {difference}")
                failed += 1
    return failed


def run_all():
    failed = 0
    if "learnopengl" in samples:
        failed += run_learnopengl()
    if "learnopengl-gl4" in samples:
        failed += run_learnopengl_gl4()
    if "glfw-classic" in samples:
        failed += run_classic()
    if "mesa-demos" in samples:
        failed += run_demos()
    for name in samples:
        if name.startswith("learnopengl") or name in ("glfw-classic", "mesa-demos"):
            continue
        captures = {}
        for target in args.targets:
            image, error = run_sample(name, target)
            if error:
                print(f"  {name} {target}: FAILED ({error})")
                failed += 1
                continue
            problems = CHECKS[name](image)
            print(f"  {name} {target}: " + ("passed" if not problems else "FAILED: " + "; ".join(problems)) + f" ({image.width}x{image.height})")
            failed += bool(problems)
            captures[target] = image
        if len(captures) == 2:
            difference = checks.compare(captures["metal"], captures["vulkan"])
            print(f"  {name}: targets " + ("agree" if not difference else f"DIFFER: {difference}"))
            failed += bool(difference)
    print(f"gl samples: {'all passed' if not failed else f'{failed} failed'}")
    return 1 if failed else 0


def show():
    name = samples[0]
    env = environment(args.target, **({"TEZHIP_SAMPLES_FRAMES": args.frames} if args.frames else {}))
    env.pop("TEZHIP_SAMPLES_CAPTURE", None)
    run_dir = out / "run" / name
    run_dir.mkdir(parents=True, exist_ok=True)
    return subprocess.run([str(c) for c in command_of(name, False)], cwd=run_dir, env=env).returncode


if __name__ == "__main__":
    build()
    if args.command == "run":
        sys.exit(run_all())
    if args.command == "show":
        sys.exit(show())
