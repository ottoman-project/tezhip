#!/usr/bin/env python3
"""tools/linux_play.py on bottles made up for it, without Wine, Bottles or a GPU.

  python3 tests/wine/play.py [ROUNDS] [SEED]

Random orders of what people do (a bottle on Tezhip, an update of Tezhip, a game back on DXVK, a game by itself, another DXVK chosen in
Bottles), and after each what every game would load, looked up as Wine does: beside the program, then in the Windows folder. A bottle taken
off Tezhip has to be what it was, to the byte, also after a change that was cut off anywhere. Needs PyYAML."""
import fcntl
import json
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
D3D = ["d3d8", "d3d9", "d3d10", "d3d10_1", "d3d10core", "d3d11", "d3d12", "dxgi"]
OF_DXVK = {"d3d8", "d3d9", "d3d10core", "d3d11", "dxgi"}
# Bottles' sandbox, without one.
# Lists a sandbox that ended, as Flatpak does for some seconds.
FLATPAK = """#!/bin/sh
here=$(dirname "$0")
if [ "$1" = ps ]; then [ "$2" = --columns=child-pid,application ] && cat "$here/running" "$here/ended"; exit; fi
while [ "$1" != com.usebottles.bottles ]; do shift; done
shift; env "$@"; status=$?
true & wait
printf '%s\\tcom.usebottles.bottles\\n' $! > "$here/ended"
exit $status
"""
# The launcher, stopped at the n-th file it moves or deletes.
CUT = """
import os, runpy, sys
from pathlib import Path
left = int(sys.argv.pop(1))
def cut(call):
    def counted(*a, **k):
        global left
        left -= 1
        if not left: raise KeyboardInterrupt
        return call(*a, **k)
    return counted
os.replace, Path.rename, Path.unlink = cut(os.replace), cut(Path.rename), cut(Path.unlink)
sys.argv.pop(0)
runpy.run_path(sys.argv[0], run_name="__main__")
"""


def library(text, wine=False):
    return b"MZ" + bytes(62) + (b"Wine builtin DLL\0" if wine else bytes(17)) + text.encode()


def program(bits):
    return b"MZ" + bytes(58) + struct.pack("<I", 64) + b"PE\0\0" + struct.pack("<H", 0x8664 if bits == 64 else 0x14C) + bytes(64)


def folder(windows, bits):
    return windows / ("system32" if bits == 64 else "syswow64")


class World:
    def __init__(self, top, chance, had_dxvk):
        self.top, self.chance = top, chance
        self.version = self.dxvk = 1
        self.had_dxvk = had_dxvk                         # or Wine's own Direct3D
        self.data = top / "data/bottles"
        self.home = self.data / "bottles/Try it"
        self.windows = self.home / "drive_c/windows"
        for path in ("bin", "tools", "build/wine-vulkan/release/x86", "outside/one", "outside/two"):
            (top / path).mkdir(parents=True)
        (top / "bin/flatpak").write_text(FLATPAK)
        (top / "bin/flatpak").chmod(0o755)
        for name in ("running", "ended"):
            (top / "bin" / name).write_text("")
        shutil.copy(ROOT / "tools/linux_play.py", top / "tools")
        (top / "ottoman_proj.png").write_bytes(b"picture")
        self.build()
        runner = self.data / "runners/soda/lib/wine"
        (runner / "i386-unix").mkdir(parents=True)
        (runner / "x86_64-windows").mkdir()
        (runner / "x86_64-windows/wow64cpu.dll").write_bytes(b"")
        self.component()
        for bits in (32, 64):
            folder(self.windows, bits).mkdir(parents=True)
            for name in D3D:
                self.system(name, bits, "vkd3d" if name == "d3d12" else "dxvk 1" if name in OF_DXVK and self.had_dxvk else "wine")
        lines = ["WINE REGISTRY Version 2\n", "\n", r"[Software\\Wine\\DllOverrides] 1767", "\n", "#time=1dc\n", '"*msvcp140"="native,builtin"\n']
        lines += [f'"{name}"="native,builtin"\n' for name in ("d3d11", "d3d10core", "dxgi", "d3d12", "d3d9", "d3d8")] if self.had_dxvk else []
        (self.home / "user.reg").write_text("".join([*lines, '"winemenubuilder"=""\n', "\n", r"[Software\\Wine\\Fonts] 1", "\n", '"Caf\\xe9"="x"\n']))
        # Games in the bottle and outside of it: what is named to the launcher, and its bits. One starts another program, as Unreal Engine's do.
        self.games = {"in32": (self.home / "drive_c/Games/old/game.exe", 32), "in64": (self.home / "drive_c/Games/new game/game.exe", 64),
                      "out32": (top / "outside/one/game.exe", 32), "out64": (top / "outside/two/game.exe", 64),
                      "starter": (self.home / "drive_c/Games/big/big.exe", 64)}
        self.started = self.home / "drive_c/Games/big/big/Binaries/Win64/big-Win64-Shipping.exe"
        self.started.parent.mkdir(parents=True)
        self.started.write_bytes(program(64))
        for path, bits in self.games.values():
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(program(bits))
        (self.games["in32"][0].parent / "d3d9.dll").write_bytes(library("a mod"))
        entry = lambda path: {"name": "Game", "path": str(path), "arguments": "-x", "environment": {"A": "b"}, "dxvk": False}
        import yaml
        (self.home / "bottle.yml").write_text(yaml.dump({
            "Name": "Try it", "Arch": "win64", "Runner": "soda", "DXVK": "dxvk", "Environment_Variables": {"MINE": "1"},
            "Parameters": {"dxvk": self.had_dxvk, "vkd3d": True},
            "External_Programs": {k: entry(self.games[k][0]) for k in ("out32", "out64")}}, indent=4, allow_unicode=True))
        self.whole, self.on_dxvk, self.alone, self.touched = False, set(), {}, False
        self.fresh = self.tree()

    def build(self):
        out = self.top / "build/wine-vulkan/release"
        for name in [*D3D, "tezhip_shader", "opengl32"]:
            (out / f"{name}.dll").write_bytes(library(f"tezhip {self.version} 64 {name}"))
        for name in [*(d for d in D3D if d != "d3d12"), "tezhip_d3d64", "opengl32"]:
            (out / f"x86/{name}.dll").write_bytes(library(f"tezhip {self.version} 32 {name}"))

    def component(self):
        for bits in (32, 64):
            (self.data / f"dxvk/dxvk/x{bits}").mkdir(parents=True, exist_ok=True)
            for name in OF_DXVK:
                (self.data / f"dxvk/dxvk/x{bits}/{name}.dll").write_bytes(library(f"dxvk {self.dxvk} {bits} {name}"))

    def system(self, name, bits, whose):
        (folder(self.windows, bits) / f"{name}.dll").write_bytes(library(f"{whose} {bits} {name}", whose == "wine"))

    def tree(self):
        return {str(p.relative_to(self.top)): p.read_bytes() for base in (self.home, self.top / "outside") for p in sorted(base.rglob("*"))
                if p.is_file() and not p.name.endswith("bottle.yml.before-tezhip")}

    def run(self, *words, fails=None, cut=0):
        start = ["-c", CUT, str(cut)] if cut else []
        done = subprocess.run([sys.executable, *start, self.top / "tools/linux_play.py", *map(str, words)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                              env={**os.environ, "PATH": f"{self.top}/bin:{os.environ['PATH']}", "XDG_DATA_HOME": str(self.top / "data")})
        if cut:
            return done.returncode
        assert (done.returncode != 0) == bool(fails) and (not fails or fails in done.stdout), (words, done.returncode, done.stdout)
        return done.stdout

    def config(self):
        import yaml
        return yaml.safe_load((self.home / "bottle.yml").read_text())

    def loads(self, game, name):
        path, bits = self.games[game]
        for place in (self.started.parent if game == "starter" else path.parent, folder(self.windows, bits)):
            if (place / f"{name}.dll").exists():
                return (place / f"{name}.dll").read_bytes()[81:].decode()

    def expected(self, game, name):
        bits = self.games[game][1]
        after = f" {bits} {name}"
        had = "vkd3d" if name == "d3d12" else "dxvk 1" if name in OF_DXVK and self.had_dxvk else "wine"
        if game in self.alone and (bits, name) != (32, "d3d12"):
            return f"tezhip {self.alone[game]}" + after
        if game in self.on_dxvk:
            return ("dxvk 1" if name in OF_DXVK else had) + after
        if (game, name) == ("in32", "d3d9"):
            return "a mod"
        return (f"tezhip {self.whole}" if self.whole and (bits, name) != (32, "d3d12") else had) + after

    def check(self, did):
        for game in self.games:
            for name in D3D:
                got, want = self.loads(game, name), self.expected(game, name)
                assert got == want, (did, game, name, got, want)
        config = self.config()
        variables = {"MINE": "1", **({"WINEARCH": "wow64", "TEZHIP_LOGO": str(self.home / "tezhip-logo.png")} if self.whole else {})}
        assert config["Environment_Variables"] == variables, (did, config["Environment_Variables"])
        for game in ("out32", "out64"):
            arch = "wow64" if game in self.alone else "win64" if game in self.on_dxvk else None
            wide = game == "out64" or not arch
            entry = config["External_Programs"][game]
            assert entry["arguments"] == ("-x" if wide else f"WINEARCH={arch} %command% -x"), (did, entry)
            assert entry["environment"]["A"] == "b" and ("WINEDLLOVERRIDES" in entry["environment"]) == (game in self.alone), (did, entry)
        assert config["Parameters"]["dxvk"] == bool(self.whole or self.had_dxvk), did
        listed = self.run("--whole-bottle")
        assert listed == "Try it" + ("  on Tezhip" if self.whole else "") + "\n", (did, listed)
        if not self.whole and not self.alone:
            now = self.tree()
            assert now == self.fresh, (did, [k for k in now.keys() | self.fresh.keys() if now.get(k) != self.fresh.get(k)])

    def step(self):
        game = self.chance.choice(list(self.games))
        path = self.games[game][0]
        did = self.chance.choice(["whole", "whole", "update", "dxvk", "dxvk", "remove", "alone", "undo"])
        if did == "whole":
            self.run("--whole-bottle", "Try it")
            self.whole = self.version
        elif did == "update":
            self.version += 1
            self.build()
        elif did == "dxvk":
            self.run("--dxvk", path, fails=None if self.whole else "no bottle on Tezhip has")
            if self.whole:
                self.alone.pop(game, None)
                self.on_dxvk.add(game)
        elif did == "remove":
            self.run("--remove", path)
            self.alone.pop(game, None)
            self.on_dxvk.discard(game)
        elif did == "alone" and game.startswith("out"):
            self.run("--bottles", path)
            self.on_dxvk.discard(game)
            self.alone[game] = self.version
        elif did == "undo":
            self.run("--remove", "--whole-bottle", "Try it")
            self.whole = False
            self.on_dxvk.clear()
        self.check((did, game))


def changed_in_bottles(world):
    """Another DXVK, chosen in Bottles while the bottle is on Tezhip: it has the Windows folder until --whole-bottle runs again, and stays
    after --remove."""
    for again in (False, True):
        world.run("--whole-bottle", "Try it")
        for bits in (32, 64):
            for name in OF_DXVK:
                world.system(name, bits, "dxvk 2")
        assert "Bottles changed its DXVK since" in world.run("--whole-bottle")
        if again:
            world.run("--whole-bottle", "Try it")
            assert world.loads("out64", "d3d11") == "tezhip 1 64 d3d11"
            world.run("--dxvk", world.games["out64"][0])
            assert world.loads("out64", "d3d11") == "dxvk 2 64 d3d11"
        world.run("--remove", "--whole-bottle", "Try it")
        for bits, game in ((32, "out32"), (64, "out64")):
            for name in D3D:
                want = "dxvk 2" if name in OF_DXVK else "vkd3d" if name == "d3d12" else "wine"
                assert world.loads(game, name) == f"{want} {bits} {name}", (again, world.loads(game, name))
        assert not list(world.home.rglob("*tezhip*.dll")) and not list(world.home.rglob("*.dll.before-tezhip")) and not (world.home / "tezhip.json").exists()


def cut_off(world):
    """--whole-bottle and --remove, each stopped somewhere, then --remove."""
    game = world.chance.choice(list(world.games.values()))[0]
    for words in ([], ["--remove"]) * 2:
        if words:
            world.run("--whole-bottle", "Try it")
            world.run("--dxvk", game)
        code = world.run(*words, "--whole-bottle", "Try it", cut=world.chance.randint(1, 75 if not words else 60))
        assert code in (0, 130), code
        world.run("--remove", "--whole-bottle", "Try it")
        world.check(("cut off", words))


def refusals(world):
    world.run("--whole-bottle", "Another", fails="no bottles are called Another")
    world.run("--gl", "--whole-bottle", "Try it", fails="Direct3D alone")
    for first in (os.getpid(), 0):                       # Bottles, running and starting
        (world.top / "bin/running").write_text(f"1\torg.other\n{first}\tcom.usebottles.bottles\n")
        world.run("--whole-bottle", "Try it", fails="Close it first")
    (world.top / "bin/running").write_text("")
    # Wine's server for the bottle, started outside of Bottles.
    place = world.home.stat()
    server = Path(f"/tmp/.wine-{os.getuid()}/server-{place.st_dev:x}-{place.st_ino:x}")
    server.mkdir(parents=True, mode=0o700)
    with open(server / "lock", "wb") as lock:
        fcntl.lockf(lock, fcntl.LOCK_EX)
        world.run("--whole-bottle", "Try it", fails="a program is running")
    (server / "lock").unlink()
    server.rmdir()
    text = (world.home / "bottle.yml").read_text()
    for change, message in (("Arch: win32", "32-bit bottle"), ("Runner: proton", "a Proton"), ("Runner: old", "cannot run 32-bit games")):
        key = change.split(":")[0]
        (world.data / "runners/proton/files/lib/wine").mkdir(parents=True, exist_ok=True)
        (world.data / "runners/proton/toolmanifest.vdf").write_text("")
        (world.data / "runners/old/lib/wine").mkdir(parents=True, exist_ok=True)
        (world.home / "bottle.yml").write_text("".join(change + "\n" if line.startswith(key + ":") else line for line in text.splitlines(keepends=True)))
        world.run("--whole-bottle", "Try it", fails=message)
    (world.home / "bottle.yml").write_text(text)
    # A DLL that cannot be put there: all of it is taken back.
    blocked = world.windows / "syswow64/d3d9.dll.tezhip-new"
    blocked.mkdir()
    world.run("--whole-bottle", "Try it", fails="d3d9.dll")
    blocked.rmdir()
    world.check("refused")


def main():
    rounds, seed = (int(sys.argv[i]) if len(sys.argv) > i else d for i, d in ((1, 12), (2, 1)))
    for k in range(rounds):
        for part in (*([refusals] if k == 0 else []), changed_in_bottles, cut_off, lambda world: [world.step() for _ in range(25)]):
            with tempfile.TemporaryDirectory() as top:
                world = World(Path(top).resolve(), random.Random(seed + k), k % 2 == 0)
                try:
                    world.check("start")
                    part(world)
                except AssertionError:
                    print(f"round {k}, seed {seed + k}", file=sys.stderr)
                    raise
    print(f"{rounds} rounds passed")


if __name__ == "__main__":
    main()
