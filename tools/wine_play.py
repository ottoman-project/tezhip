#!/usr/bin/env python3
"""Runs a 64-bit Windows Direct3D 11 program under Wine on Tezhip.

Tezhip's DLLs go beside the program, so give it a copy (`cp -Rc GAME build/wine/games/NAME` costs no
space on APFS). A d3d11.dll or dxgi.dll there that is not Tezhip's stops it.

  TEZHIP_WINE=/path/to/bin/wine tools/wine_play.py [--logo[=PICTURE]] build/wine/games/NAME/Game.exe [arguments]

--logo shows the Ottoman Project's logo (ottoman_proj.png), or PICTURE, at the top right of the game's
window, to tell at a glance that Tezhip draws it.
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FILES = ["d3d11.dll", "dxgi.dll", "tezhip_shader.dll", "tezhip_metal.dylib"]


def main():
    arguments, logo = sys.argv[1:], None
    if arguments and (arguments[0] == "--logo" or arguments[0].startswith("--logo=")):
        logo = Path(arguments.pop(0).partition("=")[2] or ROOT / "ottoman_proj.png").expanduser().resolve()
        if not logo.is_file():
            sys.exit(f"wine_play: {logo} is missing")
    if not arguments or arguments[0].startswith("-"):
        sys.exit(__doc__)
    program = Path(arguments[0]).resolve()
    if not program.is_file():
        sys.exit(f"wine_play: {program} is missing")
    built = ROOT / "build/wine/release"
    if not all((built / name).exists() for name in FILES):
        sys.exit("wine_play: run tools/wine_build.py first")
    mark = program.parent / "tezhip_metal.dylib"  # ours are there already
    for name in FILES:
        if (program.parent / name).exists() and not mark.exists():
            sys.exit(f"wine_play: {program.parent / name} is not Tezhip's; use a copy without it")
    for name in reversed(FILES):
        shutil.copy2(built / name, program.parent / name)
    env = dict(os.environ, WINEDLLOVERRIDES="mscoree,mshtml=;d3d11,dxgi=n")
    env.setdefault("WINEDEBUG", "-all")
    if logo:
        env["TEZHIP_LOGO"] = str(logo)
    env.setdefault("WINEPREFIX", str(ROOT / "build/wine/prefix"))
    return subprocess.run([os.environ.get("TEZHIP_WINE", "wine"), str(program), *arguments[1:]], cwd=program.parent, env=env).returncode


if __name__ == "__main__":
    sys.exit(main())
