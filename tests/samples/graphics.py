"""DirectX-Graphics-Samples' Direct3D 12 programs, for the gates on macOS (samples.py) and under Wine (tests/wine/samples.py): the folder
each runs in, with its assets and its compiled shaders."""
import re
import shlex
import subprocess
from pathlib import Path


def project_shaders(directory, folder, dxc):
    """A D3D12 sample project's DXC build steps (its Release|x64 CustomBuild commands, a line each),
    as commands writing into `folder`."""
    release = "<Command Condition=\"'$(Configuration)|$(Platform)'=='Release|x64'\">"
    commands = []
    for project in directory.glob("*.vcxproj"):
        for block in re.finditer(r'<CustomBuild Include="([^"]+)">(.*?)</CustomBuild>', project.read_text(), re.S):
            source = directory / block.group(1)
            body = block.group(2)
            if release not in body:
                continue
            text = body[body.index(release) + len(release):].split("</Command>")[0]
            for line in text.splitlines():
                line = line.replace("$(OutDir)", f"{folder}/").replace("%(Filename)", source.stem).replace("%(FullPath)", str(source))
                words = shlex.split(line)
                if words and words[0] == "dxc.exe":
                    commands.append([dxc, *words[1:]])
    return commands


def fresh(target, *inputs):
    return target.exists() and all(target.stat().st_mtime >= i.stat().st_mtime for i in inputs)


def prepare(directory, folder, dxc, links=()):
    """`folder`, where the sample of `directory` runs: links to its directory's files (and its folders `links`) beside its project
    folder's siblings (assets the sample reads by relative paths), and its DXIL shaders."""
    folder.mkdir(parents=True, exist_ok=True)
    for sibling in directory.parent.iterdir():
        link = folder.parent / sibling.name
        if sibling != directory and not link.is_symlink() and not link.exists():
            link.symlink_to(sibling.resolve())
    for source in directory.iterdir():
        link = folder / source.name
        if (source.is_file() or source.name in links) and not link.is_symlink():
            link.symlink_to(source.resolve())
    for command in project_shaders(directory, folder, dxc):
        target = Path(next(word[3:] for word in command[1:] if word.startswith("-Fo")))
        if fresh(target, Path(command[-1])):
            continue
        if not Path(dxc).exists():
            raise SystemExit(f"{dxc} is missing: run tests/suites/build_dxc.py")
        subprocess.run([str(word) for word in command], check=True, stdout=subprocess.DEVNULL)
