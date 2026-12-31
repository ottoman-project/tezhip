"""MiniEngine for the sample gate (samples.py, "miniengine-modelviewer"): a copy of its sources in the build folder, with its
shaders compiled beside them as its projects do, and the few places adapted that only MSVC takes. Each adaptation names
the text it replaces, and fails when the text is not there."""
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

PROJECTS = ["Core", "Model", "ModelViewer"]
# Converters of source assets into the engine's files, which the repository ships converted; they need DirectXTex and DirectXMesh.
# Their names are in compat/miniengine/converters.cpp. Cube.cpp and GameInput.cpp are not in its projects.
LEFT_OUT = ["TextureConvert.cpp", "MeshConvert.cpp", "Cube.cpp", "GameInput.cpp"]
ADAPTED = {
    # A reference to a temporary.
    "Model/SponzaRenderer.cpp": [("auto& pfnSetupGraphicsState", "auto pfnSetupGraphicsState")],
    "Core/Math/BoundingBox.h": [("return (OrientedBox&)(xform * obb.m_repr);",
                                 "AffineTransform moved = xform * obb.m_repr; return (OrientedBox&)moved;")],
    "Core/TextureManager.h": [("void operator= (TextureRef& rhs);", "void operator= (const TextureRef& rhs);")],
    "Core/TextureManager.cpp": [("operator= (TextureRef& rhs)", "operator= (const TextureRef& rhs)")],
    "Core/GameCore.h": [("return GameCore::RunApplication( app_class(), ", "static app_class app; return GameCore::RunApplication( app, ")],
    "Core/DDSTextureLoader.cpp": [("typedef public std::", "typedef std::")],
    "Core/EngineTuning.cpp": [("#if _MSC_VER < 1800", "#if 0")],
    # Methods named as the gate's <pix3.h> macros.
    "Core/CommandContext.cpp": [("#include <pix3.h>", "")],
    # The adapter's name is 16-bit characters, which the C library's wide printing does not take.
    "Core/GraphicsCore.cpp": [("%s (%u MB)", "%u MB"), ("desc.Description, desc.DedicatedVideoMemory", "desc.DedicatedVideoMemory")],
}


def fresh(target, *sources):
    return target.exists() and all(source.stat().st_mtime <= target.stat().st_mtime for source in sources)


def adapt(source, folder):
    """The sources and assets of `source` (MiniEngine) in `folder`: C++ copied and adapted, the rest linked."""
    for project in PROJECTS:
        for path in sorted((source / project).rglob("*")):
            name = path.relative_to(source)
            target = folder / name
            if path.is_dir() or path.suffix not in (".cpp", ".h", ".inl", ".hpp") or fresh(target, path, Path(__file__)):
                continue
            text = path.read_bytes().decode("utf-8-sig", errors="replace")
            for old, new in ADAPTED.get(str(name), []):
                if text.count(old) != 1:
                    raise SystemExit(f"miniengine: {name} holds {old!r} {text.count(old)} times")
                text = text.replace(old, new)
            if path.suffix != ".hpp":
                text = re.sub(r"\bunsigned long\b(?! long)", "uint32_t", text)  # Windows' 32 bits
                text = re.sub(r"\bbyte\b", "uint8_t", text)  # Windows' byte, not std::byte
                text = re.sub(r"(?<![<\w])(?:std::)?([io]fstream)\b", r"tezhip_samples_wide_\1", text)  # of wide paths
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(text)


def shaders(source, folder, dxc):
    """Each project's shaders as the C++ includes them: CompiledShaders/<name>.h, by Build.props' settings."""
    stages = {"Compute": "cs", "Pixel": "ps", "Vertex": "vs"}
    jobs = []
    for project in ("Core", "Model"):
        out = folder / project / "CompiledShaders"
        out.mkdir(parents=True, exist_ok=True)
        includes = list((source / project / "Shaders").glob("*.hlsli"))
        for item in re.finditer(r'<FxCompile Include="([^"]+)"\s*(?:/>|>(.*?)</FxCompile>)', (source / project / f"{project}.vcxproj").read_text(), re.S):
            shader = source / project / item[1].replace("\\", "/")
            kind = re.search(r"<ShaderType>(\w+)", item[2] or "")
            target = out / f"{shader.stem}.h"
            if not fresh(target, shader, *includes, dxc):
                jobs.append([dxc, "-nologo", "-T", stages[kind[1] if kind else "Compute"] + "_6_0", "-E", "main", "-HV", "2021",
                             "-Vn", f"g_p{shader.stem}", "-Fh", target, shader])
    with ThreadPoolExecutor(6) as pool:
        for job, result in zip(jobs, pool.map(lambda job: subprocess.run([str(word) for word in job], capture_output=True, text=True), jobs)):
            if result.returncode:
                raise SystemExit(f"miniengine: {job[-1].name}: {result.stderr}")


def objects(source, folder, dxc, compat, command):
    """MiniEngine's object files, compiled in `folder` by `command` (the compiler and the gate's flags)."""
    adapt(source, folder)
    shaders(source, folder, dxc)
    headers = [path for path in folder.rglob("*") if path.suffix in (".h", ".inl", ".hpp")] + [path for path in compat.rglob("*") if path.is_file()]
    newest = max(headers, key=lambda path: path.stat().st_mtime)
    made, jobs = [], []
    sources = sorted(path for project in PROJECTS for path in (folder / project).rglob("*.cpp") if path.name not in LEFT_OUT)
    for path in [*sources, compat / "miniengine/converters.cpp"]:
        target = folder / "objects" / (path.name + ".o")
        target.parent.mkdir(parents=True, exist_ok=True)
        made.append(target)
        if not fresh(target, path, newest):
            includes = [folder / path.relative_to(folder).parts[0]] if path.is_relative_to(folder) else []
            jobs.append([*command, "-c", "-O2", "-fms-extensions", "-DNDEBUG", "-DRELEASE", "-D_GAMING_DESKTOP", "-DTEZHIP_SAMPLES_PAINTS=2",
                         "-include", compat / "miniengine/miniengine.h",
                         *[word for include in (*includes, *(folder / project for project in PROJECTS)) for word in ("-I", include)], path, "-o", target])
    with ThreadPoolExecutor(6) as pool:
        for job, result in zip(jobs, pool.map(lambda job: subprocess.run([str(word) for word in job], capture_output=True, text=True), jobs)):
            if result.returncode:
                sys.exit(f"miniengine: {job[-3].name}: {result.stderr}")
    return made
