#!/usr/bin/env python3
"""Runs a Windows game on Tezhip under Wine on Linux, with the Ottoman Project's logo at its window's top right.

  tezhip                          asks for the game in a window
  tezhip GAME.exe [ARGUMENTS]     runs it
  tezhip --remove GAME.exe        takes Tezhip's DLLs away again and puts back what they stood in for
  tezhip --bottles GAME.exe       has Bottles run it on Tezhip, from its own window (add the game to a bottle there first,
                                  then close Bottles); --remove undoes that too. Run it again after an update of Tezhip
  tezhip --whole-bottle BOTTLE    has Bottles run every Direct3D game of that bottle on Tezhip, 32-bit ones too (close Bottles
                                  first). Run it again after an update of Tezhip. Without a name it lists the bottles
  tezhip --remove --whole-bottle BOTTLE
                                  undoes that
  tezhip --dxvk GAME.exe          puts one game of such a bottle back as it was, on DXVK (close Bottles first); --remove GAME.exe
                                  undoes that. Also for a 32-bit OpenGL game that fails in such a bottle

Options go before the game:
  --no-logo         no picture
  --logo=PICTURE    another one (PNG)
  --gl              the game draws with OpenGL, not Direct3D
  --verbose         with Wine's error messages

Tezhip's DLLs go beside the program, the newest build's at each run. A DLL the game brought under one of their names is kept as
NAME.dll.before-tezhip. Games run in a Wine prefix of their own, ~/yugo/wine/prefix-games, or the one WINEPREFIX names.
TEZHIP_WINE names another Wine.

With --bottles nothing but the game's own entry in its bottle changes: the bottle's other programs run as before, and the bottle's file
as it was is kept beside it as bottle.yml.before-tezhip.

With --whole-bottle Tezhip's DLLs take the place of DXVK's and VKD3D's in the bottle's Windows folder, which are kept there under
NAME.dll.before-tezhip. Choosing another DXVK in Bottles puts that one there instead: run it again then. OpenGL games stay on Wine's
OpenGL. All of the bottle's 32-bit programs run in 64-bit processes then, though (WINEARCH=wow64), where Wine's OpenGL cannot do all it
does otherwise: a game that maps buffers for good may crash."""
import fcntl
import hashlib
import json
import os
import shlex
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILT = ROOT / "build/wine-vulkan/release"
WINE = Path(os.environ.get("TEZHIP_WINE") or Path.home() / "yugo/wine/dist12/bin/wine")
PREFIX = Path(os.environ.get("WINEPREFIX") or Path.home() / "yugo/wine/prefix-games")
DIRECT3D = ["d3d8", "d3d9", "d3d10", "d3d10_1", "d3d10core", "d3d11", "d3d12", "dxgi"]
KEPT = ".before-tezhip"
LIST = "tezhip-dlls.txt"                 # beside the program: the DLLs put there, each with its last two versions' SHA-256
PICTURE = "tezhip-logo.png"              # and the logo, for Bottles, whose sandbox sees the game and little else
BOTTLES = "com.usebottles.bottles"
STATE = "tezhip.json"                    # in a bottle that is Tezhip's as a whole: what was there before
OVERRIDE = '"native,builtin"'            # Wine's registry, for a DLL in the Windows folder that is not Wine's own
ASKED = False                            # whether the game was asked for in a window, where errors go too


def stop(message):
    if ASKED:
        subprocess.run(["zenity", "--error", "--no-markup", "--title=Tezhip", f"--text={message}"], stderr=subprocess.DEVNULL)
    raise SystemExit(f"tezhip: {message}")


def bits(program):
    """32 or 64, as the program's header says."""
    try:
        with open(program, "rb") as file:
            start = file.read(64)
            if len(start) == 64 and start[:2] == b"MZ":
                file.seek(struct.unpack("<I", start[60:])[0])
                header = file.read(6)
                if header[:4] == b"PE\0\0":
                    return {0x8664: 64, 0x14C: 32}.get(struct.unpack("<H", header[4:])[0])
    except OSError as error:
        stop(f"{program}: {error.strerror}")
    return None


def programs(game):
    """The game, and what Unreal Engine's launchers start in its place."""
    return [game, *(p for p in sorted(game.parent.glob("*/Binaries/Win*/*.exe")) if p != game and bits(p))]


def digest(file):
    return hashlib.sha256(file.read_bytes()).hexdigest() if file.is_file() else ""


def listed(directory):
    """The DLLs put into a folder, by name, each with the versions of it that may be there. Lists from before 29 December 2026 name none."""
    names = directory / LIST
    return {name: versions for name, *versions in map(str.split, names.read_text().splitlines())} if names.exists() else {}


def stays(directory, name, versions):
    """Whether a file is still the one put there, not one that a game's update or Bottles wrote over it."""
    return not versions or digest(directory / name) in versions


def write(file, data):
    """In one step: a file cut off half-way never stands under its name."""
    spare = file.with_name(file.name + ".tezhip-new")
    try:
        spare.write_bytes(data)
        if file.exists():
            shutil.copymode(file, spare)
        os.replace(spare, file)
    except BaseException:
        if spare.is_file():
            spare.unlink()
        raise


def remove(directory):
    names = listed(directory)
    for name, versions in names.items():
        dll, kept = directory / name, directory / (name + KEPT)
        if dll.exists() and not stays(directory, name, versions):
            kept.unlink(missing_ok=True)
            continue
        dll.unlink(missing_ok=True)
        if os.path.lexists(kept):
            kept.rename(dll)
    (directory / LIST).unlink(missing_ok=True)
    return bool(names)


def put(directory, dlls):
    """Puts DLLs, files by name, into a folder. What had their names is kept."""
    names = listed(directory)
    if names.keys() - dlls.keys():                       # it ran another way (--gl, --dxvk) before
        remove(directory)
        names = {}
    for name, source in dlls.items():
        target, new = directory / name, digest(source)
        if name in names and digest(target) == new:
            continue
        foreign = os.path.lexists(target) and not (name in names and stays(directory, name, names[name]))
        # In this order: cut off anywhere, the list says of the file under each name whether it was put there, and remove() finds what was.
        names[name] = [*names.get(name, [])[-1:], new]
        write(directory / LIST, "".join(" ".join([n, *versions]) + "\n" for n, versions in names.items()).encode())
        if foreign:
            os.replace(target, directory / (name + KEPT))
        write(target, source.read_bytes())


def built(size, gl=False):
    """Tezhip's DLLs for programs of 32 or 64 bits."""
    source = BUILT if size == 64 else BUILT / "x86"
    dlls = {d.name: d for d in sorted(source.glob("*.dll")) if (d.name == "opengl32.dll") == gl or d.name.startswith("tezhip_")}
    if not dlls:
        stop(f"no Tezhip DLLs in {source}")
    return dlls


def overrides(gl):
    return ",".join(["opengl32"] if gl else DIRECT3D) + "=n"


# What reads and changes bottles' files, in Bottles' sandbox, by its own Python and YAML. Each takes a request as JSON and prints its answer;
# they begin alike.
COMMON = r"""
import json, os, re, sys, yaml
ask = json.loads(sys.argv[1])
data = os.path.join(os.environ["XDG_DATA_HOME"], "bottles")
read = lambda path: yaml.safe_load(open(path)) or {}
roots = [data + "/bottles"]
if os.path.exists(data + "/data.yml") and read(data + "/data.yml").get("custom_bottles_path"):
    roots.append(read(data + "/data.yml")["custom_bottles_path"])
real = lambda path, home: os.path.realpath(re.sub(r"^c:", lambda _: home + "/drive_c", path.replace("\\", "/"), flags=re.I) if re.match("[a-zA-Z]:", path) else path)
homes = [f"{root}/{name}" for root in roots if os.path.isdir(root) for name in sorted(os.listdir(root)) if os.path.exists(f"{root}/{name}/bottle.yml")]
def libraries(runner):
    return next((d for d in (f"{data}/runners/{runner}/lib/wine", f"{data}/runners/{runner}/files/lib/wine") if os.path.isdir(d)), None)
def write(home, whole, keep):
    file, spare = home + "/bottle.yml", home + "/bottle.yml.tezhip-new"
    if keep:
        with open(file) as a, open(file + ".before-tezhip", "w") as b:
            b.write(a.read())
    with open(spare, "w") as out:
        yaml.dump(whole, out, indent=4, allow_unicode=True)
        out.flush()
        os.fsync(out.fileno())
    os.replace(spare, file)
"""

# One game's entry.
EDIT = COMMON + r"""
KEYS = ("environment", "dxvk", "vkd3d", "arguments", "arguments_enabled")
found = []
for home in [h for h in homes if h == ask["home"]] if ask["home"] else homes:
    for key, program in (read(home + "/bottle.yml").get("External_Programs") or {}).items():
        path = real(program.get("path") or "", home)
        # The game itself, or a script above it that starts it.
        script = path.lower().endswith((".bat", ".cmd")) and ask["game"].startswith(os.path.dirname(path) + "/")
        if path == ask["game"] or script:
            found.append((script, home, key))
found.sort()
if found and not found[0][0]:
    found = [f for f in found if not f[0]]
if ask["set"] is not None and len({f[1] for f in found}) > 1:
    raise SystemExit("this game is in several bottles: " + ", ".join(sorted({os.path.basename(f[1]) for f in found})) + ". Take it out of all but one.")
done = []
for home in sorted({f[1] for f in found}):
    whole = read(home + "/bottle.yml")
    if ask["set"]:
        runner = whole.get("Runner") or ""
        if ask["arch"] and libraries(runner) and not os.path.exists(libraries(runner) + "/x86_64-windows/wow64cpu.dll"):
            raise SystemExit(f"the bottle's runner, {runner}, cannot run 32-bit games beside 64-bit code, which Tezhip needs. Choose a newer one in Bottles.")
    changed = False
    for _, where, key in found:
        if where != home:
            continue
        program = whole["External_Programs"][key]
        # What was there before is kept in the entry's environment, where Bottles leaves it alone.
        now = dict(program.get("environment") or {})
        before = now.pop("TEZHIP_BEFORE", None)
        if before is not None:
            old = json.loads(before)
            for k in KEYS:
                program.pop(k, None)
            # Before 29 December 2026 what an entry did not have was kept as None, which for this one turns the arguments off.
            program.update({k: v for k, v in old.items() if (k, v) != ("arguments_enabled", None)})
            changed = True
        if ask["set"] is not None:
            old = {k: program[k] for k in KEYS if k in program}
            mine = dict(old.get("environment") or {}, **ask["set"])
            if ask["set"] and (old.get("environment") or {}).get("WINEDLLOVERRIDES"):
                mine["WINEDLLOVERRIDES"] = old["environment"]["WINEDLLOVERRIDES"] + ";" + ask["set"]["WINEDLLOVERRIDES"]
            mine["TEZHIP_BEFORE"] = json.dumps(old)
            # Turned off for a program, these have Bottles ask for Wine's own Direct3D, after what is asked for here.
            program["environment"], program["dxvk"], program["vkd3d"] = mine, True, None
            if ask["arch"]:
                # Bottles takes this from the launch options alone. wow64: 32-bit programs with a 64-bit side, which some runners give only when
                # asked. win64: without one, where the bottle's variables ask for it.
                words = (old.get("arguments") or "").strip() if old.get("arguments_enabled", True) else ""
                program["arguments"] = f"WINEARCH={ask['arch']} " + (words if "%command%" in words else ("%command% " + words).strip())
                program["arguments_enabled"] = True
            changed = True
        done.append(f"{program.get('name')} in {whole.get('Name')}")
    if changed:
        write(home, whole, ask["set"] is not None)
print(json.dumps("; ".join(done)))
"""

# What --whole-bottle and --dxvk ask of all bottles.
LOOK = COMMON + r"""
bottles = []
for home in homes:
    whole = read(home + "/bottle.yml")
    runner, wine = whole.get("Runner") or "", libraries(whole.get("Runner") or "")
    bottles.append({
        "home": home, "name": whole.get("Name") or os.path.basename(home), "bits": 32 if whole.get("Arch") == "win32" else 64, "runner": runner,
        "proton": os.path.exists(f"{data}/runners/{runner}/toolmanifest.vdf"),
        # Whether it can run 32-bit programs in 64-bit processes, and whether it has to be asked to.
        "joined": not wine or os.path.exists(wine + "/x86_64-windows/wow64cpu.dll"), "ask": bool(wine) and os.path.isdir(wine + "/i386-unix"),
        "dxvk": bool((whole.get("Parameters") or {}).get("dxvk")), "dxvk_files": f"{data}/dxvk/{whole.get('DXVK') or 'none'}",
        "variables": whole.get("Environment_Variables") or {},
        "programs": [real(p.get("path") or "", home) for p in (whole.get("External_Programs") or {}).values()]})
print(json.dumps(bottles))
"""

# A bottle's variables, None for one to take away, and whether it has DXVK, None to leave that.
CHANGE = COMMON + r"""
whole = read(ask["home"] + "/bottle.yml")
variables = dict(whole.get("Environment_Variables") or {})
for name, value in ask["variables"].items():
    variables.pop(name, None)
    if value is not None:
        variables[name] = value
whole["Environment_Variables"] = variables
if ask["dxvk"] is not None:
    whole.setdefault("Parameters", {})["dxvk"] = ask["dxvk"]
write(ask["home"], whole, ask["keep"])
print("null")
"""


def sandboxed(code, request):
    """The answer of one of the above."""
    if not shutil.which("flatpak"):
        stop("Bottles is looked for as a Flatpak, and there is no flatpak")
    data = os.environ.get("TEZHIP_BOTTLES_DATA")          # another place for Bottles' data, for tests
    done = subprocess.run(["flatpak", "run", *([f"--filesystem={data}"] if data else []), "--command=env", BOTTLES, *([f"XDG_DATA_HOME={data}"] if data else []),
                           "python3", "-c", code, json.dumps(request)],
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if done.returncode:
        stop(done.stderr.strip().splitlines()[-1] if done.stderr.strip() else "Bottles' files could not be read or changed")
    return json.loads(done.stdout)


def closed():
    """Stops if Bottles runs, or a program it started. Flatpak goes on listing a sandbox for some seconds after it ended, those of `sandboxed`
    too, so one counts while its first process lives, which outlives Bottles' window if a program does. That is 0 as a sandbox starts."""
    for line in subprocess.run(["flatpak", "ps", "--columns=child-pid,application"], stdout=subprocess.PIPE, text=True).stdout.splitlines():
        first, _, application = line.partition("\t")
        if application.strip() != BOTTLES:
            continue
        try:
            os.kill(int(first or 0), 0)
        except ProcessLookupError:
            continue
        except PermissionError:
            pass
        stop("Bottles, or a program it started, is running. Close it first: it would write over what this changes.")


def bottles(game, wanted, arch=None, home=None):
    """Gives the game's entry in Bottles, in the bottle `home` or any, the variables `wanted` and the kind of process `arch`, and turns DXVK on
    for it, or with None puts back what was there. The entries changed, for people."""
    closed()
    return sandboxed(EDIT, {"game": str(game), "set": wanted, "arch": arch, "home": home})


def registry(home, wanted=None):
    """A bottle's DLL overrides in Wine's registry, by name. `wanted` changes some, None taking one away. Nothing may run in the bottle then:
    Wine's server keeps the registry in memory and writes this file when it ends."""
    file = home / "user.reg"
    lines = file.read_bytes().decode("latin-1").splitlines(keepends=True)
    head = r"[Software\\Wine\\DllOverrides]"
    start = next((i + 1 for i, line in enumerate(lines) if line.lower().startswith(head.lower())), None)
    if start is None:
        lines += ["\n", head + "\n"]
        start = len(lines)
    end = next((i for i in range(start, len(lines)) if lines[i].startswith("[") or not lines[i].strip()), len(lines))
    now, section, wanted = {}, [], dict(wanted or {})
    for line in lines[start:end]:
        name, equals, value = line.strip().partition("=")
        if equals and name.startswith('"'):
            name = name.strip('"').lower()
            now[name] = value
            if name in wanted:
                value = wanted.pop(name)
                line = f'"{name}"={value}\n' if value is not None else ""
        section.append(line)
    section += [f'"{name}"={value}\n' for name, value in wanted.items() if value is not None]
    if "".join(section) != "".join(lines[start:end]):
        write(file, "".join([*lines[:start], *section, *lines[end:]]).encode("latin-1"))
    return now


def idle(home):
    """Stops if Wine's server runs for a bottle outside of Bottles, where WINEPREFIX may name it."""
    place = home.stat()
    lock = Path(f"/tmp/.wine-{os.getuid()}/server-{place.st_dev:x}-{place.st_ino:x}/lock")
    if lock.exists():
        with open(lock, "r+b") as file:
            try:
                fcntl.lockf(file, fcntl.LOCK_EX | fcntl.LOCK_NB)
            except OSError:
                stop(f"a program is running in {home}. Close it first.")


def remember(home, state):
    write(home / STATE, (json.dumps(state, indent=1) + "\n").encode())


def recall(home):
    return json.loads((home / STATE).read_text()) if (home / STATE).exists() else None


def windows(home):
    """The bottle's folders of 64-bit and of 32-bit DLLs."""
    return home / "drive_c/windows/system32", home / "drive_c/windows/syswow64"


def native(file):
    """Whether a DLL is a program's own, not one of Wine's."""
    if not file.is_file():
        return False
    with open(file, "rb") as start:
        return not start.read(96)[64:].startswith((b"Wine builtin DLL", b"Wine placeholder DLL"))


def give(bottle, logo):
    """Tezhip's DLLs for all of a bottle's programs."""
    home = Path(bottle["home"])
    wide, narrow = windows(home)
    if bottle["bits"] == 32:
        stop(f"{bottle['name']} is a 32-bit bottle, which has no 64-bit side. Tezhip needs one: make a 64-bit bottle, which runs 32-bit games too.")
    if bottle["proton"]:
        stop(f"{bottle['name']} runs on {bottle['runner']}, a Proton, where Tezhip does not work yet. Choose a Soda or another Wine in Bottles.")
    if not bottle["joined"]:
        stop(f"the bottle's runner, {bottle['runner']}, cannot run 32-bit games beside 64-bit code, which Tezhip needs. Choose a newer one in Bottles.")
    if not wide.is_dir() or not narrow.is_dir() or not (home / "user.reg").exists():
        stop(f"{bottle['name']} has no Windows folder yet. Start something in it once, close Bottles and run this again.")
    dlls, small = built(64), built(32)
    variables = {"TEZHIP_LOGO": str(home / PICTURE) if logo else None}
    if bottle["ask"]:
        variables["WINEARCH"] = "wow64"
    state = recall(home)
    first = state is None
    if first:
        now = registry(home)
        state = {"registry": {name: now.get(name) for name in DIRECT3D}, "variables": {}, "dxvk": bottle["dxvk"], "games": [], "entries": []}
    for name in variables:
        state["variables"].setdefault(name, bottle["variables"].get(name))
    remember(home, state)
    try:
        if logo:
            write(home / PICTURE, logo.read_bytes())
        # The 32-bit DLLs' 64-bit half goes into both: 32-bit code calls its own folder system32.
        put(wide, dlls | {name: file for name, file in small.items() if name.startswith("tezhip_")})
        put(narrow, small)
        for directory, program in dxvk_games(state):
            put(directory, dxvk(bottle, bits(program)))
        registry(home, dict.fromkeys(DIRECT3D, OVERRIDE))
        # Without DXVK Bottles asks for Wine's own Direct3D at each start.
        sandboxed(CHANGE, {"home": str(home), "variables": variables, "dxvk": True, "keep": first})
    except (OSError, SystemExit):
        if first:
            take(bottle)
        raise


def take(bottle):
    """The bottle as it was before give(), but for what Bottles changed since."""
    home = Path(bottle["home"])
    state = recall(home)
    # This first: once the DLLs are gone, whose DXVK the bottle has cannot be told.
    ours = whole(home)
    sandboxed(CHANGE, {"home": str(home), "variables": state["variables"], "dxvk": False if ours and not state["dxvk"] else None, "keep": False})
    for game in state["entries"]:
        directory = Path(game).parent
        if on_dxvk(directory) or not listed(directory):  # and not on Tezhip by itself since, by --bottles
            bottles(game, None, home=str(home))
    for directory, _ in dxvk_games(state):
        remove(directory)
    for directory in windows(home):
        remove(directory)
    now = registry(home)
    registry(home, {name: value for name, value in state["registry"].items() if now.get(name) == OVERRIDE})
    (home / PICTURE).unlink(missing_ok=True)
    (home / STATE).unlink()


def whole(home):
    """Whether the DLLs in the bottle's Windows folders are still Tezhip's. Choosing another DXVK in Bottles writes over them."""
    return all(names and all(stays(d, name, versions) for name, versions in names.items()) for d, names in ((d, listed(d)) for d in windows(home)))


def on_dxvk(directory):
    """Whether --dxvk put DLLs into a game's folder, not --bottles or a run."""
    names = listed(directory)
    return bool(names) and not any(name.startswith("tezhip_") for name in names)


def dxvk_games(state):
    """The folders of the bottle's games that are on DXVK, each with a program of it."""
    found = {p.parent: p for game in map(Path, state["games"]) if game.is_file() for p in programs(game)}
    return [(directory, program) for directory, program in found.items() if on_dxvk(directory)]


def dxvk(bottle, size):
    """The Direct3D DLLs the bottle had before Tezhip's, for programs of 32 or 64 bits."""
    folder = windows(Path(bottle["home"]))[size == 32]
    own = Path(bottle["dxvk_files"]) / ("x64" if size == 64 else "x32")
    dlls = {}
    for name in (f"{d}.dll" for d in DIRECT3D if f"{d}.dll" in listed(folder)):
        kept = folder / (name + KEPT)
        # Where the bottle had Wine's own Direct3D, the DXVK that Bottles would use. DXVK takes Wine's d3d10.dll, whose copy stands for it.
        dlls[name] = own / name if not native(kept) and (own / name).is_file() else kept
    if not native(dlls.get("d3d11.dll", folder)):
        stop(f"{bottle['name']} had no DXVK, and Bottles has none for it")
    return {name: file for name, file in dlls.items() if file.is_file()}


def back_to_dxvk(game, found):
    """Puts a game of a bottle that is Tezhip's back on the bottle's DXVK. The bottle, and whether the game has an entry in Bottles."""
    mine = []
    for bottle in sandboxed(LOOK, {}):
        home = Path(bottle["home"])
        entry = any(Path(path) == game or path.lower().endswith((".bat", ".cmd")) and Path(path).parent in game.parents for path in bottle["programs"])
        if (home / STATE).exists() and (entry or home.resolve() in game.parents):
            mine.append((bottle, entry))
    if not mine:
        stop(f"no bottle on Tezhip has {game.name}. If the game is outside of its bottle's folder, add it in Bottles with Add Shortcuts first.")
    if len(mine) > 1:
        stop("this game is in several bottles on Tezhip: " + ", ".join(b["name"] for b, _ in mine) + ". Take it out of all but one.")
    bottle, entry = mine[0]
    home = Path(bottle["home"])
    closed()
    sizes = {bits(p) for p in found}
    dlls = {size: dxvk(bottle, size) for size in sizes}
    state = recall(home)
    for games in (state["games"], *([state["entries"]] if entry else [])):
        if str(game) not in games:
            games.append(str(game))
    remember(home, state)
    if entry:
        bottles(game, {}, "win64" if 32 in sizes and bottle["ask"] else None, str(home))
    (game.parent / PICTURE).unlink(missing_ok=True)      # --bottles set it up by itself before
    for program in found:
        if not on_dxvk(program.parent):
            remove(program.parent)
        put(program.parent, dlls[bits(program)])
    return bottle, entry


def bottle_mode(names, logo, away):
    known = sandboxed(LOOK, {})
    if not names:
        for bottle in known:
            home = Path(bottle["home"])
            state = "" if not (home / STATE).exists() else "  on Tezhip" if whole(home) and bottle["dxvk"] else \
                "  was on Tezhip, but Bottles changed its DXVK since: run --whole-bottle with its name again, or --remove"
            print(bottle["name"] + state)
        if not known:
            print("Bottles has no bottles.")
        return
    if len(names) > 1:
        stop("one bottle at a time; a name with spaces needs quotes")
    mine = [b for b in known if names[0] in (b["name"], Path(b["home"]).name)]
    if len(mine) != 1:
        stop(f"{len(mine) or 'no'} bottles are called {names[0]}. There are: " + ", ".join(b["name"] for b in known))
    bottle, home = mine[0], Path(mine[0]["home"])
    if away and not (home / STATE).exists():
        print(f"{bottle['name']} is not on Tezhip as a whole.")
        return
    closed()
    idle(home)
    if away:
        take(bottle)
        print(f"{bottle['name']} is as it was before Tezhip.")
        return
    give(bottle, logo)
    print(f"Ready: Bottles runs the Direct3D games of {bottle['name']} on Tezhip from now on.\n"
          "One of them goes back on DXVK, or a 32-bit OpenGL game that fails now back as it was, with\n"
          "  tezhip --dxvk GAME.exe\n"
          "and the whole bottle with\n"
          f"  tezhip --remove --whole-bottle {shlex.quote(names[0])}")


def main():
    global ASKED
    words = sys.argv[1:]
    logo, gl, verbose, away = ROOT / "ottoman_proj.png", False, False, False
    mode = None                                          # --bottles, --whole-bottle or --dxvk
    while words and words[0].startswith("--"):
        word = words.pop(0)
        if word == "--no-logo":
            logo = None
        elif word.startswith("--logo="):
            logo = Path(word[7:]).expanduser().resolve()
        elif word == "--gl":
            gl = True
        elif word == "--verbose":
            verbose = True
        elif word == "--remove":
            away = True
        elif word in ("--bottles", "--whole-bottle", "--dxvk") and not mode:
            mode = word
        else:
            print(__doc__)
            raise SystemExit(0 if word == "--help" else 2)
    if mode == "--whole-bottle":
        if gl:
            stop("a whole bottle takes Tezhip for Direct3D alone. An OpenGL game takes it with: tezhip --gl --bottles GAME.exe")
        try:
            bottle_mode(words, logo, away)
        except OSError as error:
            stop(f"{error.filename}: {error.strerror}")
        return
    if not words:
        ASKED = True
        if not shutil.which("zenity"):
            stop("name a game: tezhip GAME.exe")
        chosen = subprocess.run(["zenity", "--file-selection", "--title=" + ("Which game goes back on DXVK?" if mode == "--dxvk" else "Which game should Tezhip run?"), "--file-filter=Windows programs | *.exe *.EXE"],
                                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True).stdout.rstrip("\n")
        if not chosen:
            return
        words = [chosen]
    game = Path(words[0]).expanduser().resolve()
    if not game.is_file():
        stop(f"there is no {game}")
    found = programs(game)
    try:
        if away:
            if any(on_dxvk(p.parent) for p in found):
                bottles(game, None)
                for directory in {p.parent for p in found}:
                    remove(directory)
                print("The game is on its bottle's Direct3D again: Tezhip, while the bottle is.")
                return
            if (game.parent / PICTURE).exists():         # Bottles has it too
                bottles(game, None)
                (game.parent / PICTURE).unlink()
            done = [remove(d) for d in {p.parent for p in found}]
            print("Tezhip's DLLs are gone from the game." if any(done) else "Tezhip has no DLLs beside this game.")
            return
        if not bits(game):
            stop(f"{game.name} is not a Windows program for x86")
        if mode == "--dxvk":
            bottle, entry = back_to_dxvk(game, found)
            print(f"{game.name} is back on the DXVK {bottle['name']} had, as is any other game in its folder. tezhip --remove undoes it.")
            if not entry and bottle["ask"] and 32 in {bits(p) for p in found}:
                print("It is not among the programs Bottles lists, so it still runs in 64-bit processes. If it fails, add it there with Add Shortcuts\n"
                      "and run this again.")
            return
        if mode == "--bottles":
            wanted = {"WINEDLLOVERRIDES": overrides(gl), "TEZHIP_LOGO": str(game.parent / PICTURE) if logo else ""}
            if gl:
                wanted["TEZHIP_GL_UNFINISHED"] = "1"
            entry = bottles(game, wanted, "wow64" if 32 in {bits(p) for p in found} else None)
            if not entry:
                stop(f"no bottle has {game.name}. In Bottles, open the bottle, add the game with Add Shortcuts, close Bottles and run this again.")
            try:
                shutil.copyfile(logo or ROOT / "ottoman_proj.png", game.parent / PICTURE)
                for program in found:
                    put(program.parent, built(bits(program), gl))
            except OSError:
                bottles(game, None)
                raise
            print(f"Ready: Bottles runs {entry} on Tezhip from now on. tezhip --remove undoes it.")
            return
        if not WINE.exists():
            stop(f"there is no Wine at {WINE}")
        for program in found:
            put(program.parent, built(bits(program), gl))
    except OSError as error:
        stop(f"{error.filename}: {error.strerror}")

    chosen = ["mscoree,mshtml=", "winemenubuilder.exe=d", overrides(gl), os.environ.get("WINEDLLOVERRIDES", "")]
    environment = {**os.environ, "WINEPREFIX": str(PREFIX), "WINEDLLOVERRIDES": ";".join(o for o in chosen if o)}
    environment.setdefault("WINEDEBUG", "-all,err+all" if verbose else "-all")
    environment.pop("TEZHIP_LOGO", None)
    if logo:
        environment["TEZHIP_LOGO"] = str(logo)
    if gl:
        environment.setdefault("TEZHIP_GL_UNFINISHED", "1")
    if not PREFIX.exists():
        print("Setting up Wine for games, the first time only...", flush=True)
        PREFIX.parent.mkdir(parents=True, exist_ok=True)
    print(f"{game.name}: {bits(game)}-bit, {'OpenGL' if gl else 'Direct3D'} on Tezhip{', with the logo' if logo else ''}", flush=True)
    code = subprocess.run([WINE, game, *words[1:]], cwd=game.parent, env=environment).returncode
    if code and ASKED:
        stop(f"{game.name} ended with error {code}. In a terminal, tezhip --verbose \"{game}\" says more.")
    raise SystemExit(code)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        raise SystemExit(130)
