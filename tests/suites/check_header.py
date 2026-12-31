#!/usr/bin/env python3
"""Tezhip's D3D11 and DXGI header (include/tezhip/d3d11.h, with its base types in win32.h) against Microsoft's.

The header is Tezhip-authored. This check reads it beside Microsoft's SDK headers
(microsoft/win32metadata's recompiled IDL headers, pinned by tests/suites/fetch.py as
sdk-headers; test-only, never linked, shipped or included by Tezhip's sources) and compares,
for every declaration Tezhip's header makes:
- an interface: its base, its IID, and its vtable's slots in order, each slot's name, return
  type and parameter types (parameter names and SAL annotations aside);
- a structure: its fields in order, each field's type, name and array extent, unions included;
- an enumeration: every enumerator Tezhip declares, with Microsoft's value;
- a function: its return type and parameter types.
A declaration Microsoft's headers lack fails, unless it is Tezhip's own (a `TEZHIP_`, `tezhip_`
or `Tezhip` name). --dump NAME prints Microsoft's normalized declaration of NAME.

--layout FILE writes C11 assertions of every declared structure's size and field offsets as
Windows lays it out (LLP64: LONG, INT, UINT, BOOL and enumerations 4 bytes, pointers and
SIZE_T 8), computed from Microsoft's field types; with --compile, they are checked against
Tezhip's header, showing its types keep Windows' widths on LP64 targets.

--d3d9 checks include/tezhip/d3d9.h instead, against Wine's include/d3d9types.h, d3d9caps.h
and d3d9.h (pinned by tests/suites/fetch.py as part of wine; Microsoft publishes no recompiled
D3D9 headers, since d3d9.h is not generated from IDL). Their conditional blocks are taken as a
64-bit Windows C compiler takes them, their interfaces are read from DECLARE_INTERFACE_IID_ and
STDMETHOD declarations, and, as most of Direct3D 9's constants are macros, every integer
`#define` Tezhip's header gives is compared with Wine's value as well.

--d3d8 checks include/tezhip/d3d8.h the same way, against Wine's include/d3d8types.h, d3d8caps.h
and d3d8.h.

--d3d10 checks include/tezhip/d3d10.h against Microsoft's d3d10.h, d3d10_1.h, d3d10misc.h,
d3d10shader.h, d3d10_1shader.h, d3d10effect.h and d3d10sdklayers.h (and D3DCommon.idl's blob and
include interfaces). The effect and reflection interfaces are declared there with DECLARE_INTERFACE:
their vtables are taken as C++ lays them out (the base's slots, a method declared again keeping its
base's slot, then the new ones), which is how d3d10.dll's objects are laid out. Integer macros are
compared too, as for --d3d9."""
import argparse
from pathlib import Path
import re
import sys

parser = argparse.ArgumentParser(description=__doc__)
root = Path(__file__).resolve().parents[2]
parser.add_argument("--d3d9", action="store_true", help="check include/tezhip/d3d9.h against Wine's D3D9 headers")
parser.add_argument("--d3d8", action="store_true", help="check include/tezhip/d3d8.h against Wine's D3D8 headers")
parser.add_argument("--d3d10", action="store_true", help="check include/tezhip/d3d10.h against Microsoft's D3D10 headers")
parser.add_argument("--tezhip", type=Path)
parser.add_argument("--wine", type=Path, default=root / "build/third_party/wine/include",
                    help="the pinned Wine include directory (tests/suites/fetch.py wine), for --d3d9 and --d3d8")
parser.add_argument("--sdk", type=Path, default=root / "build/third_party/sdk-headers/generation/WinSDK/RecompiledIdlHeaders",
                    help="the pinned RecompiledIdlHeaders directory (tests/suites/fetch.py sdk-headers)")
parser.add_argument("--dump", action="append", default=[])
parser.add_argument("--layout", type=Path, help="write a C file asserting each declared structure's Windows layout")
parser.add_argument("--compile", help="with --layout, a C compiler to check the assertions with against --include")
parser.add_argument("--include", type=Path, default=root / "include", help="the directory holding tezhip/d3d11.h")
args = parser.parse_args()
# --d3d8 and --d3d9 both compare with Wine's headers; WINE says which version's.
WINE = "d3d8" if args.d3d8 else "d3d9" if args.d3d9 else None
D3D10 = args.d3d10
if args.tezhip is None:
    args.tezhip = root / (f"include/tezhip/{WINE}.h" if WINE else "include/tezhip/d3d10.h" if D3D10 else "include/tezhip/d3d11.h")

SDK_FILES = ["um/Unknwnbase.h", "um/D3DCommon.idl", "shared/dxgicommon.h", "shared/dxgitype.h", "shared/dxgiformat.h", "shared/dxgi.h",
    "shared/dxgi1_2.h", "shared/dxgi1_3.h", "shared/dxgi1_4.h", "shared/dxgi1_5.h", "shared/dxgi1_6.h",
    "um/d3d11.h", "um/d3d11_1.h", "um/d3d11_4.h", "um/d3d11sdklayers.h", "um/d3d11on12.h"]
if D3D10:
    SDK_FILES = ["um/Unknwnbase.h", "um/D3DCommon.idl", "shared/dxgicommon.h", "shared/dxgitype.h", "shared/dxgiformat.h", "shared/dxgi.h",
        "um/d3d10.h", "um/d3d10_1.h", "um/d3d10misc.h", "um/d3d10shader.h", "um/d3d10_1shader.h", "um/d3d10effect.h", "um/d3d10sdklayers.h"]

def strip(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", " ", text)
    return text

def balanced(text, start):
    """The index just past the parenthesis group opening at text[start]."""
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "(":
            depth += 1
        elif text[i] == ")":
            depth -= 1
            if depth == 0:
                return i + 1
    raise ValueError("unbalanced")

SAL = re.compile(r"\b_[A-Z][A-Za-z0-9_]*_\b")
def unsal(text):
    """Removes SAL annotations, with their arguments where they take some."""
    out, i = [], 0
    while True:
        m = SAL.search(text, i)
        if not m:
            out.append(text[i:])
            return "".join(out)
        out.append(text[i:m.start()])
        j = m.end()
        k = j
        while k < len(text) and text[k].isspace():
            k += 1
        i = balanced(text, k) if k < len(text) and text[k] == "(" else j

def norm_type(text):
    text = unsal(text)
    text = re.sub(r"\bCONST\b", "const", text)
    if WINE:
        text = re.sub(r"\bFLOAT\b", "float", text)
        text = re.sub(r"\bINT\b", "int", text)
    text = re.sub(r"\b(struct|interface|enum)\s+", "", text)
    text = re.sub(r"\s*\*\s*", "*", text)
    return " ".join(text.split())

def param_types(params):
    params = params.strip()
    if params in ("", "void"):
        return []
    parts, depth, cur = [], 0, ""
    for ch in params:
        if ch == "," and depth == 0:
            parts.append(cur); cur = ""; continue
        depth += ch == "("
        depth -= ch == ")"
        cur += ch
    parts.append(cur)
    types = []
    for p in parts:
        p = norm_type(p)
        p = re.sub(r"\s*\[\s*([^\]]*?)\s*\]", r"[\1]", p)   # arrays stay with the type
        m = re.match(r"^(.*?)(\w+)((?:\[[^\]]*\])*)$", p)
        if m and m.group(1).strip() and not m.group(1).strip().endswith(("const", "unsigned")):
            p = (m.group(1) + m.group(3)).strip()
        types.append(" ".join(p.split()).replace(" *", "*"))
    return types

def interfaces(text, sdk):
    found = {}
    for m in re.finditer(r"typedef struct (\w+)Vtbl\s*\{(.*?)\}\s*\w+Vtbl\s*;", text, re.S):
        name, body = m.group(1), m.group(2)
        slots = []
        for s in re.finditer(r"([\w\s\*]+?)\(\s*(?:STDMETHODCALLTYPE\s*)?\*\s*(\w+)\s*\)\s*\(", body):
            end = balanced(body, s.end() - 1)
            ret = norm_type(s.group(1).replace("BEGIN_INTERFACE", "").replace("END_INTERFACE", ""))
            ret = re.sub(r"^.*\)\s*", "", ret).strip()
            types = param_types(body[s.end():end - 1])
            slots.append((s.group(2), ret, types))
        found[name] = {"slots": slots}
    if sdk:
        # IUnknown, the root, has no base.
        for m in re.finditer(r'MIDL_INTERFACE\("([0-9A-Fa-f-]+)"\)\s*(\w+)\s*(?::\s*public\s+(\w+))?', text):
            found.setdefault(m.group(2), {"slots": []}).update(iid=m.group(1).lower(), base=m.group(3) or "")
    else:
        # TEZHIP_D11_INTERFACE(Name, Base) and TEZHIP_D11_IID(Name, data1, data2, data3, eight bytes).
        for m in re.finditer(r"^TEZHIP_D(?:11|10|9|8)_INTERFACE\(\s*(\w+)\s*,\s*(\w*)\s*\)", text, re.M):
            found.setdefault(m.group(1), {"slots": []}).update(base=m.group(2))
        for m in re.finditer(r"^TEZHIP_D(?:11|10|9|8)_IID\(\s*(\w+)\s*,([^)]*)\)", text, re.M):
            v = [int(x, 0) for x in m.group(2).split(",")]
            iid = f"{v[0]:08x}-{v[1]:04x}-{v[2]:04x}-{v[3]:02x}{v[4]:02x}-" + "".join(f"{b:02x}" for b in v[5:11])
            found.setdefault(m.group(1), {"slots": []}).update(iid=iid)
    return found

def fields(body):
    body = " ".join(norm_type(body).split())
    body = re.sub(r"\s*\[\s*([^\]]*?)\s*\]", r"[\1]", body)
    out = []
    for f in (f.strip() for f in re.split(r"\s*;\s*", body) if f.strip()):
        m = re.match(r"^((?:union|struct) \{ )?([\w\s\*]+?)\s*(\w+(?:\[[^\]]*\])*)((?:\s*,\s*\w+(?:\[[^\]]*\])*)+)$", f)
        if m:
            names = [m.group(3)] + [n.strip() for n in m.group(4).split(",") if n.strip()]
            out.append((m.group(1) or "") + f"{m.group(2)} {names[0]}")
            out.extend(f"{m.group(2)} {n}" for n in names[1:])
        else:
            out.append(f)
    return out

def structs(text):
    found = {}
    for m in re.finditer(r"typedef\s+struct\s+(\w+)\s*\{", text):
        start = m.end() - 1
        depth = 0
        for i in range(start, len(text)):
            depth += text[i] == "{"
            depth -= text[i] == "}"
            if depth == 0:
                break
        tail = re.match(r"\s*(\w+)\s*(?:,[^;{}]*)?;", text[i + 1:])
        if not tail or m.group(1).endswith("Vtbl"):
            continue
        found[tail.group(1)] = fields(text[start + 1:i].replace("{", " { ").replace("}", " } "))
    return found

def top_level(text):
    """`text` split at the commas outside parentheses and character literals."""
    parts, depth, cur, quoted = [], 0, "", False
    for ch in text:
        if ch == "'":
            quoted = not quoted
        elif not quoted and ch == "(":
            depth += 1
        elif not quoted and ch == ")":
            depth -= 1
        elif not quoted and ch == "," and depth == 0:
            parts.append(cur); cur = ""; continue
        cur += ch
    parts.append(cur)
    return parts
def fourcc(a, b, c, d):
    return ord(a) | ord(b) << 8 | ord(c) << 16 | ord(d) << 24
# The enumerators of the header whose macros are being evaluated (macro_value).
enum_values = {}
def enums(text):
    # Plain integer macros enumerators are written with (D3DSP_TEXTURETYPE_SHIFT and the like).
    enum_constants = {}
    for k, v in re.findall(r"^\s*#\s*define\s+(\w+)(?!\()[ \t]+([^\n]+)", text, re.M):
        if m := re.match(r"^\(?\s*(0x[0-9a-fA-F]+|\d+)[uUlL]*\s*\)?$", v.strip()):  # 27u as 27
            enum_constants[k] = int(m.group(1), 16 if m.group(1).startswith("0x") else 10)
    values = {}
    for m in re.finditer(r"enum\s+(\w+)\s*\{(.*?)\}", text, re.S):
        current = -1
        for item in top_level(m.group(2)):
            item = item.strip() if "MAKEFOURCC" in item else re.sub(r"[()]", " ", item).strip()
            if not item:
                continue
            if "=" in item:
                key, value = (x.strip() for x in item.split("=", 1))
                value = re.sub(r"\b(0[xX][0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", value)   # 27u, not D3D_INCLUDE_LOCAL
                try:
                    current = int(eval(value, {"MAKEFOURCC": fourcc}, {**enum_constants, **values}))
                except Exception:
                    current = None
            else:
                key = item
                current = None if current is None else current + 1
            values[key] = current
    return values

def functions(text):
    found = {}
    for m in re.finditer(r"\b(HRESULT)\s+(?:(?:TEZHIP_)?WINAPI\s+)?(\w+)\s*\(", text):
        end = balanced(text, m.end() - 1)
        if re.match(r"\s*;", text[end:]):
            found[m.group(2)] = (m.group(1), param_types(text[m.end():end - 1]))
    return found

WINE_FILES = [f"{WINE}types.h", f"{WINE}caps.h", f"{WINE}.h"]
# How a 64-bit Windows C compiler takes Wine's conditions: not x86, not C++, 9Ex enabled; any other
# #ifndef (include guards, D3DVECTOR_DEFINED and the like) holds.
WINE_FALSE = {"0", "__i386__", "__cplusplus", "CINTERFACE", "__CRT_UUID_DECL", "D3D_DISABLE_9EX"}
def wine_condition(directive, rest):
    rest = rest.strip()
    if directive == "ifdef":
        return rest not in WINE_FALSE
    if directive == "ifndef":
        return True
    if rest == "!defined(__cplusplus) || defined(CINTERFACE)":
        return True
    if rest == "!defined(D3D_DISABLE_9EX)":
        return True
    return rest not in WINE_FALSE
def wine_preprocess(text):
    """The lines of `text` its conditional blocks keep."""
    out, stack = [], []   # stack: (taking, taken)
    for line in text.split("\n"):
        m = re.match(r"\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)", line)
        live = all(t for t, _ in stack)
        if not m:
            if live:
                out.append(line)
            continue
        directive, rest = m.group(1), m.group(2)
        if directive in ("if", "ifdef", "ifndef"):
            value = wine_condition(directive, rest)
            stack.append((value, value))
        elif directive == "elif":
            taking, taken = stack.pop()
            value = not taken and wine_condition("if", rest)
            stack.append((value, taken or value))
        elif directive == "else":
            taking, taken = stack.pop()
            stack.append((not taken, True))
        else:
            stack.pop()
    return "\n".join(out)
def wine_interfaces(text):
    """DECLARE_INTERFACE_IID_(Name, Base, "iid") { STDMETHOD_(type, Method)(THIS_ ...) PURE; ... }"""
    found = {}
    for m in re.finditer(r'DECLARE_INTERFACE_IID_\(\s*(\w+)\s*,\s*(\w+)\s*,\s*"([0-9A-Fa-f-]+)"\s*\)\s*\{(.*?)\n\};', text, re.S):
        name, base, iid, body = m.groups()
        slots = []
        for slot in re.finditer(r"STDMETHOD(_)?\(\s*(?:([^,()]+?)\s*,\s*)?(\w+)\s*\)\s*\(", body):
            end = balanced(body, slot.end() - 1)
            params = body[slot.end():end - 1].strip()
            params = re.sub(r"^THIS_\s*", "", params)
            params = "" if params == "THIS" else params
            ret = norm_type(slot.group(2)) if slot.group(1) else "HRESULT"
            slots.append((slot.group(3), ret, [name + "*"] + param_types(params)))
        found[name] = {"slots": slots, "iid": iid.lower(), "base": "" if name == "IUnknown" else base}
    return found
def declared_interfaces(text, found):
    """Microsoft's DECLARE_INTERFACE(Name) and DECLARE_INTERFACE_(Name, Base) { STDMETHOD...(THIS...) PURE; },
    with DEFINE_GUID(IID_Name, ...), laid out as C++ lays them out: the base's slots (`This` the derived
    interface), a method declared again keeping its base's slot, then the methods the base lacks."""
    guids = {}
    for m in re.finditer(r"DEFINE_GUID\(\s*IID_(\w+)\s*,([^)]*)\)", text):
        v = [int(x, 0) for x in m.group(2).split(",")]
        guids[m.group(1)] = f"{v[0]:08x}-{v[1]:04x}-{v[2]:04x}-{v[3]:02x}{v[4]:02x}-" + "".join(f"{b:02x}" for b in v[5:11])
    for m in re.finditer(r"DECLARE_INTERFACE(_)?\(\s*(\w+)\s*(?:,\s*(\w+))?\s*\)\s*\{", text):
        name, base = m.group(2), m.group(3) or ""
        body = text[m.end():balanced(text.replace("{", "(").replace("}", ")"), m.end() - 1) - 1]
        own_slots = []
        for slot in re.finditer(r"STDMETHOD(_)?\(\s*(?:([^,()]+?)\s*,\s*)?(\w+)\s*\)\s*\(", body):
            end = balanced(body, slot.end() - 1)
            params = unsal(body[slot.end():end - 1]).strip()
            params = re.sub(r"^THIS_\s*", "", params)
            params = "" if params == "THIS" else params
            ret = norm_type(slot.group(2)) if slot.group(1) else "HRESULT"
            own_slots.append((slot.group(3), ret, [name + "*"] + param_types(params)))
        inherited = [(n, r, [name + "*"] + t[1:]) for n, r, t in found.get(base, {"slots": []})["slots"]] if base else []
        names = {n for n, _, _ in inherited}
        found[name] = {"slots": inherited + [x for x in own_slots if x[0] not in names], "base": base, "iid": guids.get(name)}
    return found
def idl_interfaces(text, found):
    """D3DCommon.idl's ID3D10Blob: [uuid(...), ...] interface Name : Base { Type Method(...); }."""
    for m in re.finditer(r"\[\s*uuid\(\s*([0-9A-Fa-f-]+)\s*\)[^\]]*\]\s*interface\s+(\w+)\s*:\s*(\w+)\s*\{(.*?)\}\s*;?", text, re.S):
        iid, name, base, body = m.groups()
        slots = [(n, r, [name + "*"] + t[1:]) for n, r, t in found.get(base, {"slots": []})["slots"]]
        for method in re.finditer(r"(\w[\w\s\*]*?)\s+(\w+)\s*\(([^)]*)\)\s*;", body):
            slots.append((method.group(2), norm_type(method.group(1)), [name + "*"] + param_types(re.sub(r"\[[^\]]*\]", "", method.group(3)))))
        found[name] = {"slots": slots, "base": base, "iid": iid.lower()}
    return found
if WINE:
    sdk_text = "\n".join(strip(wine_preprocess((args.wine / f).read_text(errors="replace"))) for f in WINE_FILES)
    sdk_text = re.sub(r"\b(?:DUMMYSTRUCTNAME|DUMMYUNIONNAME)\d*\b", "", sdk_text)
    sdk_text = re.sub(r"__MSABI_LONG\(([^()]*)\)", r"(\1)", sdk_text)
else:
    sdk_text = "\n".join(strip((args.sdk / f).read_text(errors="replace")) for f in SDK_FILES)
# The header's base types and IUnknown are in tezhip/win32.h beside it.
tezhip_source = (args.tezhip.parent / "win32.h").read_text() + "\n" + args.tezhip.read_text()
# D3D11's run reads tezhip/d3d11on12.h beside it, compared with Microsoft's d3d11on12.h.
if not WINE and not D3D10:
    tezhip_source += "\n" + (args.tezhip.parent / "d3d11on12.h").read_text()
tezhip_defines_text = strip(tezhip_source)
tezhip_text = re.sub(r"^#define[^\n]*(?:\\\n[^\n]*)*", "", tezhip_defines_text, flags=re.M)
if D3D10:
    # D3DCommon.idl's C declarations are cpp_quote'd (ID3DInclude); D3D10_BYTES_FROM_BITS sizes arrays.
    sdk_text = re.sub(r'cpp_quote\("((?:[^"\\]|\\.)*)"\)', lambda q: q.group(1).replace('\\"', '"'), sdk_text)
# Microsoft's d3d11_2.h and d3d11_3.h are not among win32metadata's recompiled headers (its d3d11_4.h includes them):
# their declarations are compared with Wine's d3d11_2.idl and d3d11_3.idl, which Wine's tests compile against.
D3D11_IDL = [] if WINE or D3D10 else ["d3d11_2.idl", "d3d11_3.idl"]
idl_text = "\n".join(strip((args.wine / f).read_text(errors="replace")) for f in D3D11_IDL)
idl_text = re.sub(r'^\s*import\s+"[^"]*"\s*;', "", idl_text, flags=re.M)
sdk_text += "\n" + idl_text
sdk_interfaces = wine_interfaces(sdk_text) if WINE else interfaces(sdk_text, True)
if D3D10:
    sdk_interfaces = declared_interfaces(sdk_text, idl_interfaces(sdk_text, sdk_interfaces))
if D3D11_IDL:
    sdk_interfaces = idl_interfaces(idl_text, sdk_interfaces)
sdk = {"interfaces": sdk_interfaces, "structs": structs(sdk_text),
    "enums": enums(sdk_text), "functions": functions(sdk_text)}
tezhip = {"interfaces": interfaces(tezhip_text, False), "structs": structs(tezhip_text), "enums": enums(tezhip_defines_text), "functions": functions(tezhip_text)}

def object_macros(text):
    """name: replacement of each object-like #define, continuation lines joined."""
    text = re.sub(r"\\\n", " ", text)
    return {m.group(1): m.group(2).strip() for m in re.finditer(r"^\s*#\s*define\s+(\w+)(?!\()[ \t]*([^\n]*)", text, re.M)}
def macro_value(name, table, seen=()):
    """The integer a macro stands for, or None when it is not an integer expression."""
    text = table.get(name)
    if text is None or name in seen or not text:
        return None
    expr = re.sub(r"\b(0[xX][0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", text)
    expr = re.sub(r"\(\s*(?:HRESULT|DWORD|UINT|LONG|ULONG|int|unsigned|D3DTRANSFORMSTATETYPE)\s*\)", "", expr)
    expr = re.sub(r"\bMAKE_D3DHRESULT\(\s*(\w+)\s*\)", r"(0x88760000 | (\1))", expr)
    expr = re.sub(r"\bMAKE_D3DSTATUS\(\s*(\w+)\s*\)", r"(0x08760000 | (\1))", expr)
    expr = expr.replace("&&", " and ").replace("||", " or ")
    names = {}
    for word in set(re.findall(r"\b[A-Za-z_]\w*\b", expr)):
        if word in ("and", "or"):
            continue
        value = macro_value(word, table, seen + (name,))
        if value is None:
            value = enum_values.get(word)
        if value is None:
            return None
        names[word] = value
    try:
        value = eval(expr, {"__builtins__": {}}, names)
    except Exception:
        return None
    if isinstance(value, bool) or not isinstance(value, int):
        return None
    return value & 0xffffffff if value < 0 or value > 0xffffffff else value

for name in args.dump:
    for kind in ("interfaces", "structs", "functions"):
        if name in sdk[kind]:
            value = sdk[kind][name]
            if kind == "interfaces":
                print(name, value.get("base"), value.get("iid"))
                for i, (slot, ret, types) in enumerate(value["slots"]):
                    print(f"  {i:3} {ret} {slot}({', '.join(types)})")
            elif kind == "structs":
                print(name); [print("  " + f) for f in value]
            else:
                print(name, value)
    if name in sdk["enums"]:
        print(name, sdk["enums"][name])
if args.dump:
    sys.exit(0)

own = lambda n: n.startswith(("TEZHIP_", "tezhip_", "Tezhip"))
# --d3d9: where Wine's headers depart from Microsoft's d3d9types.h, d3d9caps.h and d3d9.h, Tezhip
# follows Microsoft's. Names Microsoft's headers have and Wine's lack:
WINE_LACKS = {"D3DSIO_RESERVED0", "D3DBASIS_CATMULL_ROM", "D3DVBF_FORCE_DWORD", "D3DSHADER_COMPARISON_SHIFT",
    "D3DSHADER_COMPARISON_MASK", "D3DSP_REPLICATERED", "D3DSP_REPLICATEGREEN", "D3DSP_REPLICATEBLUE", "D3DSP_REPLICATEALPHA",
    "D3DCOMPOSERECTS_MAXNUMRECTS", "D3DCONVOLUTIONMONO_MAXWIDTH", "D3DCONVOLUTIONMONO_MAXHEIGHT", "D3DFMT_A1_SURFACE_MAXWIDTH",
    "D3DFMT_A1_SURFACE_MAXHEIGHT", "D3D9_RESOURCE_PRIORITY_MINIMUM", "D3D9_RESOURCE_PRIORITY_LOW", "D3D9_RESOURCE_PRIORITY_NORMAL",
    "D3D9_RESOURCE_PRIORITY_HIGH", "D3D9_RESOURCE_PRIORITY_MAXIMUM", "D3DCOMPOSERECTDESC", "D3DCOMPOSERECTDESTINATION"} if args.d3d9 else set()
# --d3d8: Microsoft's d3d8 names Wine's headers lack.
if args.d3d8:
    WINE_LACKS = {"D3DSGR_NO_CALIBRATION", "D3DSGR_CALIBRATE", "D3DCURSOR_IMMEDIATE_UPDATE"}
# Enumerators Wine sets to 0xffffffff where Microsoft's are 0x7fffffff (unused by programs; the
# enumeration stays 32 bits either way).
WINE_FORCE_DWORD = {"D3DSBT_FORCE_DWORD", "D3DDEVTYPE_FORCE_DWORD", "D3DFMT_FORCE_DWORD", "D3DSWAPEFFECT_FORCE_DWORD",
    "D3DCUBEMAP_FACE_FORCE_DWORD"} if WINE else set()
if WINE:
    WINDOWS_BASE_D3D9 = {"RGNDATAHEADER", "RGNDATA", "PALETTEENTRY", "LUID"}   # wingdi.h's and winnt.h's
# Windows base types the pinned headers take from headers not pinned (guiddef.h): GUID's
# layout, four fields in 16 bytes, is asserted by --layout instead.
WINDOWS_BASE = {"GUID", "RECT", "POINT"}   # POINT (windef.h): DXGI_PRESENT_PARAMETERS' scroll offset
if WINE:
    WINDOWS_BASE |= WINDOWS_BASE_D3D9
failures, checked = [], {"interfaces": 0, "slots": 0, "structs": 0, "enumerators": 0, "functions": 0}
for name, mine in tezhip["interfaces"].items():
    if WINE and name == "IUnknown":
        continue   # win32.h's, checked against Microsoft's Unknwnbase.h without --d3d9 or --d3d8
    theirs = sdk["interfaces"].get(name)
    if theirs is None:
        failures.append(f"interface {name}: not in Microsoft's headers"); continue
    checked["interfaces"] += 1
    for key in ("base", "iid"):
        if mine.get(key) != theirs.get(key):
            failures.append(f"interface {name}: {key} {mine.get(key)} where Microsoft's is {theirs.get(key)}")
    if len(mine["slots"]) != len(theirs["slots"]):
        failures.append(f"interface {name}: {len(mine['slots'])} slots where Microsoft's has {len(theirs['slots'])}")
    for i, (a, b) in enumerate(zip(mine["slots"], theirs["slots"])):
        checked["slots"] += 1
        if a != b:
            failures.append(f"interface {name} slot {i}: {a[1]} {a[0]}({', '.join(a[2])}) where Microsoft's is {b[1]} {b[0]}({', '.join(b[2])})")
for name, mine in tezhip["structs"].items():
    if own(name) or name.endswith("Vtbl") or name in WINDOWS_BASE:
        continue
    theirs = sdk["structs"].get(name)
    checked["structs"] += 1
    if name in WINE_LACKS:
        continue
    if theirs is None:
        failures.append(f"struct {name}: not in Microsoft's headers")
    elif mine != theirs:
        failures.append(f"struct {name}: {mine} where Microsoft's is {theirs}")
for name, value in tezhip["enums"].items():
    if own(name):
        continue
    checked["enumerators"] += 1
    if name in WINE_LACKS or (name in WINE_FORCE_DWORD and value == 0x7fffffff):
        continue
    if name not in sdk["enums"]:
        failures.append(f"enumerator {name}: not in Microsoft's headers")
    elif value is None or value != sdk["enums"][name]:
        failures.append(f"enumerator {name}: {value} where Microsoft's is {sdk['enums'][name]}")
for name, mine in tezhip["functions"].items():
    if own(name):
        continue
    checked["functions"] += 1
    if mine != sdk["functions"].get(name):
        failures.append(f"function {name}: {mine} where Microsoft's is {sdk['functions'].get(name)}")
if WINE or D3D10:
    # Integer macros: every one Tezhip's header gives that evaluates to an integer, with Wine's value
    # (Microsoft's for --d3d10, where a macro may also stand for one of Microsoft's enumerators: the
    # D3D10 names of d3dcommon's enumerators that tezhip/d3d11.h declares with D3D11's names alone).
    # Header guards, Tezhip's own and the macros win32.h shares with d3d11.h are not compared.
    checked["defines"] = 0
    guard = f"TEZHIP_{WINE.upper()}_H" if WINE else "TEZHIP_D3D10_H"
    tezhip_macros = object_macros(re.sub(rf"^.*?#define {guard}", "", tezhip_defines_text, flags=re.S))
    wine_macros = object_macros(sdk_text)
    # tezhip/d3d10.h's macros may name tezhip/d3d11.h's enumerators, which it includes.
    tezhip_enum_values = dict(tezhip["enums"])
    if D3D10:
        tezhip_enum_values.update(enums(strip((args.tezhip.parent / "d3d11.h").read_text())))
    header = "Wine's" if WINE else "Microsoft's"
    for name in tezhip_macros:
        if own(name) or name.endswith(("_H", "_h__")) or name in ("D3DVECTOR_DEFINED", "D3DCOLORVALUE_DEFINED", "D3DRECT_DEFINED",
                "D3DMATRIX_DEFINED", "TRUE", "FALSE"):   # windef.h's
            continue
        enum_values = tezhip_enum_values
        mine = macro_value(name, tezhip_macros)
        if mine is None:
            continue
        checked["defines"] += 1
        enum_values = sdk["enums"]
        theirs = macro_value(name, wine_macros)
        if name in WINE_LACKS:
            continue
        if name not in wine_macros and D3D10 and name in sdk["enums"]:
            theirs = sdk["enums"][name]
        elif name not in wine_macros:
            failures.append(f"define {name}: not in {header} headers"); continue
        if theirs != mine:
            failures.append(f"define {name}: {mine:#x} where {header} is {theirs if theirs is None else hex(theirs)} ({wine_macros.get(name)})")
# Windows (LLP64) sizes of the base types Microsoft's structures use.
WINDOWS = {"UINT": 4, "INT": 4, "LONG": 4, "ULONG": 4, "BOOL": 4, "DWORD": 4, "FLOAT": 4, "HRESULT": 4, "UINT8": 1, "UINT16": 2, "BYTE": 1,
    "WORD": 2, "USHORT": 2, "UINT64": 8, "SIZE_T": 8, "LARGE_INTEGER": 8, "WCHAR": 2, "char": 1, "LPCSTR": 8,
    "HANDLE": 8, "HWND": 8, "HMODULE": 8, "DXGI_USAGE": 4, "float": 4,   # float: D3DCOLORVALUE's
    "HMONITOR": 8,   # DXGI_OUTPUT_DESC's
    "D3DCOLOR": 4, "SHORT": 2, "int": 4, "HDC": 8,   # Direct3D 9's
    "LPVOID": 8, "LPCVOID": 8, "INT8": 1}   # Direct3D 10's
# windef.h's structures Microsoft's DXGI structures hold, which the pinned DXGI and D3D11 headers do
# not declare: (size, alignment) on Windows. RECT is four LONGs (asserted below too).
WINDOWS_STRUCTS = {"RECT": (16, 4), "GUID": (16, 4)}
def member_layout(name, field, seen):
    """(size, alignment, member) of one field."""
    # Extents a macro gives (char Driver[MAX_DEVICE_IDENTIFIER_STRING]), with its value.
    field = re.sub(r"\[([A-Za-z_]\w*)\]", lambda e: f"[{macro_value(e.group(1), object_macros(sdk_text))}]", field)
    # D3D10_STATE_BLOCK_MASK's bit arrays: D3D10_BYTES_FROM_BITS(count), count's bits in bytes.
    field = re.sub(r"\[D3D10_BYTES_FROM_BITS\((\w+)\)\]", lambda e: f"[{(macro_value(e.group(1), object_macros(sdk_text)) + 7) // 8}]", field)
    m = re.match(r"^(.*?)\s*(\w+)((?:\[\d+\])*)$", field)
    if not m:
        raise ValueError(f"{name}: field {field!r} not laid out (a bit-field)")
    kind, member, extents = m.group(1).strip(), m.group(2), m.group(3)
    count = 1
    for e in re.findall(r"\[(\d+)\]", extents):
        count *= int(e)
    base = kind.replace("const", "").strip()
    if "*" in kind:
        size = align = 8
    elif base in WINDOWS:
        size = align = WINDOWS[base]
    elif base in WINDOWS_STRUCTS:
        size, align = WINDOWS_STRUCTS[base]
    elif base in sdk["structs"] and base not in seen:
        size, align, _ = layout(base, seen + (name,))
    elif base in sdk_enum_types:
        size = align = 4
    else:
        raise ValueError(f"{name}: no Windows size for {kind!r}")
    return size * count, align, member
def layout(name, seen=()):
    """(size, alignment, offsets) of a structure as Windows lays it out; an anonymous union's
    members all at the union's offset, the union as large as its largest."""
    offset, alignment, offsets = 0, 1, {}
    fields = sdk["structs"][name]
    i = 0
    while i < len(fields):
        field = fields[i]
        if field.startswith("union {"):
            members = [field[len("union {"):].strip()]
            i += 1
            while fields[i] != "}":
                members.append(fields[i]); i += 1
            laid = [member_layout(name, f, seen) for f in members]
            size = max(x[0] for x in laid); align = max(x[1] for x in laid)
            offset = (offset + align - 1) // align * align
            for _, _, member in laid:
                offsets[member] = offset
        else:
            size, align, member = member_layout(name, field, seen)
            offset = (offset + align - 1) // align * align
            offsets[member] = offset
        offset += size
        alignment = max(alignment, align)
        i += 1
    return ((offset + alignment - 1) // alignment * alignment, alignment, offsets)
sdk_enum_types = set(re.findall(r"typedef\s+enum\s+\w+\s*\{.*?\}\s*(\w+)\s*;", sdk_text, re.S))
# Enumerations named again by typedef (D3D11_SRV_DIMENSION is D3D_SRV_DIMENSION).
for alias_of, alias in re.findall(r"typedef\s+(\w+)\s+(\w+)\s*;", sdk_text):
    if alias_of in sdk_enum_types:
        sdk_enum_types.add(alias)
if args.layout:
    lines = ["/* Generated by tests/suites/check_header.py --layout: Windows layouts, from Microsoft's field types. */",
        f'#include "tezhip/{WINE}.h"' if WINE else '#include "tezhip/d3d10.h"' if D3D10 else '#include "tezhip/d3d11on12.h"', "#include <stddef.h>",
        "_Static_assert(sizeof(GUID) == 16 && offsetof(GUID, Data4) == 8, \"GUID\");",
        "_Static_assert(sizeof(RECT) == 16 && offsetof(RECT, bottom) == 12, \"RECT\");",
        "_Static_assert(sizeof(POINT) == 8 && offsetof(POINT, y) == 4, \"POINT\");",
        "_Static_assert(sizeof(HRESULT) == 4 && sizeof(LONG) == 4 && sizeof(ULONG) == 4 && sizeof(INT) == 4 && sizeof(UINT) == 4, \"32-bit integers\");",
        "_Static_assert(sizeof(BOOL) == 4 && sizeof(DWORD) == 4 && sizeof(FLOAT) == 4 && sizeof(UINT64) == 8, \"Windows widths\");",
        "_Static_assert(sizeof(SIZE_T) == 8 && sizeof(HANDLE) == 8 && sizeof(void *) == 8, \"64-bit pointers\");",
        "_Static_assert(sizeof(D3DFORMAT) == 4 && sizeof(D3DPOOL) == 4 && sizeof(D3DRENDERSTATETYPE) == 4, \"32-bit enumerations\");"
        if WINE else
        "_Static_assert(sizeof(D3D_FEATURE_LEVEL) == 4 && sizeof(DXGI_FORMAT) == 4 && sizeof(D3D11_USAGE) == 4, \"32-bit enumerations\");"]
    if WINE:
        # D3DMATRIX's union of a structure and an array, which layout() does not take: sixteen floats.
        lines.append("_Static_assert(sizeof(D3DMATRIX) == 64 && offsetof(D3DMATRIX, _44) == 60 && offsetof(D3DMATRIX, m) == 0, \"D3DMATRIX\");")
    laid = 0
    for name in sorted(tezhip["structs"]):
        if own(name) or name.endswith("Vtbl") or name in WINDOWS_BASE or name not in sdk["structs"] or name == "D3DMATRIX":
            continue
        size, _, offsets = layout(name)
        lines.append(f"_Static_assert(sizeof({name}) == {size}, \"{name}'s size\");")
        for member, at in offsets.items():
            lines.append(f"_Static_assert(offsetof({name}, {member}) == {at}, \"{name}.{member}\");")
        laid += 1
    args.layout.write_text("\n".join(lines) + "\n")
    print(f"{laid} structures' Windows layouts written to {args.layout}")
    if args.compile:
        import subprocess
        compiled = subprocess.run([args.compile, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", str(args.include), "-fsyntax-only", str(args.layout)],
            capture_output=True, text=True)
        if compiled.returncode != 0:
            failures.append("the Windows layouts do not hold:\n" + compiled.stdout + compiled.stderr)
        else:
            print("the Windows layouts hold against Tezhip's header")
for failure in failures:
    print("FAIL:", failure)
print(", ".join(f"{v} {k}" for k, v in checked.items()) + (f" checked against Wine's {WINE.upper()} headers" if WINE else
    " checked against Microsoft's D3D10 SDK headers" if D3D10 else " checked against Microsoft's SDK headers"))
sys.exit(1 if failures else 0)
