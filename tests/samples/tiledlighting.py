"""AMD's TiledLighting11 for the sample gate (samples.py, "tiledlighting-*"): a copy of its sources in the build folder over the
gate's stand-in for DXUT and the AMD SDK (compat/tiledlighting), with the few places adapted that only MSVC, or Microsoft's
shader compiler, takes. DXUT's mesh loader, camera and DDS loader and the AMD SDK's timers and surface helpers are theirs."""
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

DXUT = ["Optional/SDKmesh.cpp", "Optional/SDKmesh.h", "Optional/DXUTcamera.cpp", "Optional/DXUTcamera.h", "Core/DDSTextureLoader.cpp",
        "Core/DDSTextureLoader.h"]
# Clang makes a loop over a string a call to wcslen, whose wchar_t is wider than these sources'.
PLAIN = ["-fno-builtin-wcslen"]
HELPERS = ["CreateSurface", "CreateDepthStencilSurface", "CreateCube", "ConvertF32ToF16"]
OFFSETS = """    [unroll] for ( int i = -kernelLevel; i <= kernelLevel; i++ )
    {
        [unroll] for ( int j = -kernelLevel; j <= kernelLevel; j++ )
        {
            shadow += atlas.SampleCmpLevelZero( g_ShadowSampler, uv.xy, uv.z, int2( i, j ) ).r;
        }
    }
"""
# vkd3d 2.1 refuses every texel offset of SampleCmpLevelZero: the same texels by their coordinates.
MOVED = """    float2 atlasSize;
    atlas.GetDimensions( atlasSize.x, atlasSize.y );
    float2 texel = 1.0 / atlasSize;
""" + OFFSETS.replace("uv.xy, uv.z, int2( i, j ) )", "uv.xy + float2( i, j ) * texel, uv.z )")
# vkd3d 2.1 loses the conversion to float of a signed integer that also indexes matrices: every cube face's shadow would be read
# from the first face's map.
FACE = ("    int face = Vector3ToFace( uv.xyz );", "    uint face = Vector3ToFace( uv.xyz );")
# C++ takes no goto past an initialization, no `typedef public` and no false for a null pointer.
ADAPTED = {
    "LightingCommonHeader.h": [(OFFSETS, MOVED), FACE],
    "SDKmesh.cpp": [("Error:\n    return hr;", "    return hr;"), ("Error:\n    CloseHandle( hFile );", "    CloseHandle( hFile );")],
    "DDSTextureLoader.cpp": [("typedef public std::", "typedef std::")],
    "TiledLighting11.cpp": [('sponza.sdkmesh", false )', 'sponza.sdkmesh", nullptr )'), ('sponza_alpha.sdkmesh", false )', 'sponza_alpha.sdkmesh", nullptr )')],
}


def adapted(path):
    text = path.read_bytes().decode("utf-8-sig", errors="replace").replace("\r\n", "\n")
    for old, new in ADAPTED.get(path.name, []):
        if text.count(old) != 1:
            raise SystemExit(f"tiledlighting: {path.name} holds {old!r} {text.count(old)} times")
        text = text.replace(old, new)
    if path.name == "SDKmesh.cpp":
        mesh, animation = text.split("HRESULT CDXUTSDKMesh::LoadAnimation(")
        text = mesh.replace("goto Error;", "return hr;") + "HRESULT CDXUTSDKMesh::LoadAnimation(" + animation.replace(
            "goto Error;", "{ CloseHandle( hFile ); return hr; }")
    if path.suffix != ".hlsl":
        # DXUT's and the AMD SDK's headers, by the stand-in's name or the copies'.
        text = re.sub(r'#include "\.\.\\\\\.\.\\\\(?:DXUT|AMD_SDK)\\\\[^"]*\\\\([^"\\]+)"',
                      lambda m: f'#include "{m[1]}"' if m[1].lower() in ("dxutcamera.h", "ddstextureloader.h") else '#include "dxut.h"', text)
        text = re.sub(r'#include (?:"(?:DXUTres|SDKmisc)\.h"|<d3d9\.h>)', '#include "dxut.h"', text, flags=re.I)
    return text


def write(target, text):
    """Only when it differs, so that unchanged objects and shaders stay."""
    if not target.exists() or target.read_text() != text:
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text)


def functions(text, names):
    """The AMD:: functions of `names`, whole."""
    out = []
    for name in names:
        found = re.search(rf"^[^\n]*AMD::{name}\(.*?^}}\n", text, re.S | re.M)
        if not found:
            raise SystemExit(f"tiledlighting: HelperFunctions.cpp has no {name}")
        out.append(found[0])
    return '#include "dxut.h"\n\n' + "\n\n".join(out)


def run_directory(source, folder):
    """Its shaders and assets, where the program looks for them."""
    folder.mkdir(parents=True, exist_ok=True)
    media = folder / "media"
    if not media.is_symlink():
        media.symlink_to((source / "tiledlighting11/media").resolve())
    for path in sorted((source / "tiledlighting11/src/Shaders").iterdir()):
        write(folder / "Shaders" / path.name, adapted(path))


def objects(source, folder, compat, command):
    """Its object files, compiled in `folder` by `command` (the compiler and the gate's flags)."""
    sources = [path for path in sorted((source / "tiledlighting11/src").iterdir()) if path.suffix in (".cpp", ".h")]
    sources += [source / "tiledlighting11/src/ResourceFiles/resource.h", *(source / "dxut" / name for name in DXUT)]
    sources += [source / "amd_sdk/src/Timer.cpp", source / "amd_sdk/src/Timer.h"]
    for path in sources:
        write(folder / path.name, adapted(path))
    write(folder / "AMDHelpers.cpp", functions(adapted(source / "amd_sdk/src/HelperFunctions.cpp"), HELPERS))
    headers = [*folder.glob("*.h"), *(path for path in compat.rglob("*") if path.is_file())]
    newest = max(path.stat().st_mtime for path in headers)
    made, jobs, failed = [], [], []
    for path in [*sorted(folder.glob("*.cpp")), compat / "tiledlighting/dxut.cpp"]:
        target = folder / "objects" / (path.name + ".o")
        target.parent.mkdir(exist_ok=True)
        made.append(target)
        if not target.exists() or target.stat().st_mtime < max(newest, path.stat().st_mtime):
            jobs.append([*command, "-c", "-O2", "-fms-extensions", "-DNDEBUG", *PLAIN, "-I", compat / "tiledlighting", "-I", folder, path, "-o", target])
    with ThreadPoolExecutor(6) as pool:
        for job, result in zip(jobs, pool.map(lambda job: subprocess.run([str(word) for word in job], capture_output=True, text=True), jobs)):
            if result.returncode:
                failed.append(f"tiledlighting: {job[-3].name}: {result.stderr}")
    if failed:
        sys.exit("\n".join(failed))
    return made
