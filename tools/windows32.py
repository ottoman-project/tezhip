#!/usr/bin/env python3
"""Writes both halves of OpenGL's functions for 32-bit Windows programs under Wine.

A 32-bit program's opengl32.dll holds, for each command, a few instructions that pass its number and
its arguments' address to the 64-bit half (abi/windows32/entry.windows.yugo). That half has a table
of functions, one a command, that read the arguments as 32-bit code lays them out and call the
64-bit command. The declarations of those commands (abi/gl.yugo, abi/wgl.windows.yugo and
abi/wgl_fonts.windows.yugo) are the only source, so the halves cannot disagree. A parameter whose
memory has another shape in 32 bits stops the build unless something here says what to do with it.

  tools/windows32.py OUT      writes OUT/commands32.windows.yugo and OUT/commands64.windows.yugo
"""
import re
import sys
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from gl_entries import SCALARS  # noqa: E402

SOURCES = ("abi/gl.yugo", "abi/wgl.windows.yugo", "abi/wgl_fonts.windows.yugo")
DECLARATION = re.compile(r'(@export\("C", name: "\w+"\)\n)?(?:public )?unsafe func ((?:gl|wgl)[A-Z]\w*)\(([^)]*)\)(?: -> ([^{\n]+?))? \{')

# Written by hand in abi/windows32/bridge.windows.yugo as wide_NAME, and the extensions' names of the same commands.
BY_HAND = {"glDeleteSync", "glGetPointerv", "glDebugMessageCallback", "glObjectPtrLabel", "glGetObjectPtrLabel", "wglGetProcAddress"}
SUFFIX = re.compile(r"(KHR|ARB|EXT)$")
# How many elements the arrays of pointers, sizes and offsets have: the parameter that says so.
COUNTS = ("drawcount", "uniformCount", "count")
HANDLES = {"win32.HDC", "HGLRC", "HPBUFFER"}


def commands():
    found = []
    for source in SOURCES:
        for exported, name, parameters, result in DECLARATION.findall((ROOT / source).read_text()):
            split = [p.strip().removeprefix("_ ").split(": ", 1) for p in re.split(r",\s+", parameters) if p.strip()]
            found.append((name, bool(exported), [(n, k) for n, k in split], result.strip() or None))
    if len(found) < 1000 or len({c[0] for c in found}) != len(found):
        sys.exit("windows32: the commands' declarations do not read as they did")
    return found


def scalar(kind):
    """A Yugo type's own spelling: gl.GLint is i32."""
    return SCALARS.get(kind.removeprefix("gl."), kind)


def words(kind):
    # GLintptr and GLsizeiptr (Int) are 32 bits wide there.
    return 2 if scalar(kind) in ("f64", "u64", "i64") else 1


def argument(name, kind, at, places, where):
    """(statements before the call, the argument, statements after it)"""
    a, plain = f"a[{at}]", scalar(kind)
    if kind == "gl.GLsync":
        return [], f"sync_of({a})", []
    if kind in HANDLES:
        return [], f"raw.erase(pointer<u8>({a}))", []
    if plain in ("u8", "i8", "u16", "i16", "i32"):
        return [], f"{plain}(truncating: {a})", []
    if plain == "u32":
        return [], a, []
    if plain == "f32":
        return [], f"core.f32_from_bits({a})", []
    if plain == "f64":
        return [], f"core.f64_from_bits(long(a, {at}))", []
    if plain == "u64":
        return [], f"long(a, {at})", []
    if plain == "i64":
        return [], f"i64(truncating: long(a, {at}))", []
    if plain == "Int":
        return [], f"Int(i32(truncating: {a}))", []
    if not kind.startswith("*"):
        sys.exit(f"windows32: {where}: {kind} has no 32-bit form")
    constant = not kind.startswith("*mut ")
    to = kind[1:] if constant else kind[5:]
    if to.startswith("*") or scalar(to) == "Int":
        if not constant:                          # the pointer the command answers with
            return [f"    var v{at}: UInt = unanswered"], f"raw.cast<UInt, {to}>(&v{at})", [f"    answer_pointer({a}, v{at})"]
        count = next((places[c] for c in COUNTS if c in places), None)
        if count is None:
            sys.exit(f"windows32: {where}: how many {name} there are is not known")
        signed = "false" if to.startswith("*") else "true"
        return ([f"    var r{at} = [UInt(0); 64]", f"    let v{at} = widen({a}, a[{count}], &r{at}[0], {signed})"],
                f"raw.as_const(raw.cast<UInt, {to}>(v{at}))", [f"    narrow_free(v{at}, &r{at}[0], a[{count}])"])
    given = f"raw.erase(pointer<u8>({a}))" if to == "Void" else f"pointer<{to}>({a})"
    return [], f"raw.as_const({given})" if constant else given, []


def result_of(kind, where):
    plain = scalar(kind)
    if kind == "gl.GLsync":
        return "given_sync(r)"
    if kind in ("*gl.GLubyte", "*i8"):
        return "given_text(r)" if kind == "*gl.GLubyte" else "given_text(raw.cast_const<i8, u8>(r))"
    if kind == "*mut Void" or kind in HANDLES:
        return "given(r)"
    if plain in ("u8", "u16", "u32"):
        return "u64(r)"
    if plain == "i32":
        return "u64(u32(truncating: r))"
    if kind == "gl.Proc":                         # nil from both that give one
        return "0"
    sys.exit(f"windows32: {where}: a result {kind} has no 32-bit form")


def half64(found):
    out = ["// Generated by tools/windows32.py from the commands' declarations; do not edit.", "import core", "import gl", "import raw", "import win32", ""]
    table = []
    for name, _, parameters, result in found:
        own = name if name in BY_HAND else SUFFIX.sub("", name)
        if own in BY_HAND:
            table.append(f"wide_{own}")
            continue
        places, at = {}, 0
        for p, kind in parameters:
            places[p] = at
            at += words(kind)
        before, given, after = [], [], []
        for p, kind in parameters:
            b, g, f = argument(p, kind, places[p], places, name)
            before += b
            given.append(g)
            after += f
        call = f"{name}({', '.join(given)})"
        out.append(f"unsafe func wide_{name}(_ a: *u32) -> u64 {{")
        out += before + [f"    {'' if not result else '_ = ' if result == 'gl.Proc' else 'let r = '}{call}"] + after
        out += [f"    return {result_of(result, name) if result else '0'}", "}"]
        table.append(f"wide_{name}")
    out += ["", f"public const command_count: u32 = {len(found)}", f"static let commands32: [Command32; {len(found) + 1}] = ["]
    out += [f"    {entry}," for entry in table]
    out += ["    tezhip_run_thread,", "]"]
    return "\n".join(out) + "\n"


def half32(found):
    out = ["// Generated by tools/windows32.py from the commands' declarations; do not edit.", "", f"public const command_count: u32 = {len(found)}", ""]
    for number, (name, exported, parameters, _) in enumerate(found):
        size = 4 * sum(words(kind) for _, kind in parameters)
        # As Windows has it (stdcall), the function takes its arguments off the stack; its name is plain.
        leave = f"ret {size}" if size else "ret"
        enter = f"mov eax, {number}\\nlea ecx, [esp + 4]\\ncall [_tezhip_enter]"
        if name == "wglGetProcAddress":
            enter += "\\npush eax\\npush dword ptr [esp + 8]\\ncall _tezhip_find\\nadd esp, 8"
        out.append(f'@export("C", name: "{name if exported else "tezhip_" + name}") @naked public unsafe func {name}() {{ asm("{enter}\\n{leave}") }}')
    return "\n".join(out) + "\n"


def main():
    out, found = Path(sys.argv[1]), commands()
    (out / "commands64.windows.yugo").write_text(half64(found))
    (out / "commands32.windows.yugo").write_text(half32(found))


if __name__ == "__main__":
    main()
