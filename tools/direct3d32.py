#!/usr/bin/env python3
"""Writes both halves of Direct3D's methods for 32-bit Windows programs under Wine.

As tools/windows32.py does for OpenGL: a 32-bit d3d9.dll, d3d8.dll, d3d11.dll, d3d10.dll or dxgi.dll holds, for each method, a few instructions
that pass its number and its arguments' address to the 64-bit half (abi/windows32/entry.windows.yugo).
That half has a function for each that reads the arguments as 32-bit code lays them out and calls
Tezhip's own method. The methods and their types come from the bindings the build makes of
include/tezhip's headers. A parameter of a kind not known here stops the build.

  tools/direct3d32.py MODULES OUT      reads MODULES/d3d*_api.yugo and dxgi_api.yugo; writes, for each DLL,
                                       OUT/methods32_NAME.windows.yugo and, for the one DLL behind them all,
                                       OUT/methods64.windows.yugo
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class Api:
    """interfaces: the newest version of each object's, whose first methods are the older ones'; and the function in src/d3d9/
    method_tables.yugo that gives its method table. tables: the order of that file's method_table, over all APIs.
    exports: the functions the DLL exports: words of arguments, then the hand-written 64-bit half's name or, for those that need none,
    what they answer. raw: objects no header has: their methods, in words of arguments."""
    def __init__(self, module, prefix, interfaces, tables, exports, raw={}, by_hand=()):
        self.module, self.prefix, self.interfaces, self.tables, self.exports, self.raw, self.by_hand = module, prefix, interfaces, tables, exports, raw, by_hand


VALIDATOR = {"validator_query": 3, "validator_add_ref": 1, "validator_release": 1, "validator_begin": 4, "validator_instruction": 5, "validator_end": 1}
NINE = {"IDirect3D9Ex": "direct3d", "IDirect3DDevice9Ex": "device", "IDirect3DSwapChain9Ex": "swapchain", "IDirect3DTexture9": "texture",
        "IDirect3DCubeTexture9": "cube_texture", "IDirect3DVolumeTexture9": "volume_texture", "IDirect3DSurface9": "surface",
        "IDirect3DVolume9": "volume", "IDirect3DVertexBuffer9": "vertex_buffer", "IDirect3DIndexBuffer9": "index_buffer",
        "IDirect3DVertexDeclaration9": "declaration", "IDirect3DVertexShader9": "vertex_shader", "IDirect3DPixelShader9": "pixel_shader",
        "IDirect3DStateBlock9": "state_block", "IDirect3DQuery9": "query"}
EIGHT = {"IDirect3D8": "direct3d8", "IDirect3DDevice8": "device8", "IDirect3DSwapChain8": "swapchain8", "IDirect3DTexture8": "texture8",
         "IDirect3DCubeTexture8": "cube_texture8", "IDirect3DVolumeTexture8": "volume_texture8", "IDirect3DSurface8": "surface8",
         "IDirect3DVolume8": "volume8", "IDirect3DVertexBuffer8": "vertex_buffer8", "IDirect3DIndexBuffer8": "index_buffer8"}
# (A device has a second table, for D3DCREATE_MULTITHREADED. The functions of windows made of layers are C's: their callers take the
# arguments back.)
APIS = {
    "d3d9": Api("d3d9_api", "dx", NINE, [*NINE, "validator", "IDirect3DDevice9Ex"], {
        "Direct3DCreate9": (1, "wide_create"), "Direct3DCreate9Ex": (2, "wide_create_ex"), "Direct3DShaderValidatorCreate9": (0, "wide_create_validator"),
        "tezhip_d3d9_window_from_layer": (0, "wide_window_from_layer"), "tezhip_d3d9_window_release": (0, "wide_window_release"),
        "D3DPERF_BeginEvent": (2, -1), "D3DPERF_EndEvent": (0, -1), "D3DPERF_SetMarker": (2, 0), "D3DPERF_SetRegion": (2, 0),
        "D3DPERF_QueryRepeatFrame": (0, 0), "D3DPERF_SetOptions": (1, 0), "D3DPERF_GetStatus": (0, 0)},
        {"validator": VALIDATOR}, {"IDirect3DDevice9Ex_CheckResourceResidency"}),
    # tezhip_validate_*: entry_d3d8.windows.yugo's.
    "d3d8": Api("d3d8_api", "d8", EIGHT, [*EIGHT, "IDirect3DDevice8"], {
        "Direct3DCreate8": (1, "wide_create8"), "tezhip_validate_vertex": (0, "wide_validate_vertex8"), "tezhip_validate_pixel": (0, "wide_validate_pixel8"),
        "tezhip_d3d8_window_from_layer": (0, "wide_window_from_layer"), "tezhip_d3d8_window_release": (0, "wide_window_release")}),
}
# Calls that wait in 32-bit code for the next that crosses (abi/windows32/batch.windows.yugo): when each may, of its arguments `a`, and which
# of them point at how many bytes to copy. When it may not, or 64-bit code could refuse it, it crosses.
CONSTANTS = {f"Set{stage}ShaderConstant{kind}": (f"a[2] != 0 && in_rows(a[1], a[3], {rows})", {2: f"a[3] * {bytes}"})
             for stage, floats in (("Vertex", 256), ("Pixel", 224)) for kind, rows, bytes in (("F", floats, 16), ("I", 16, 16), ("B", 16, 4), ("", floats, 16))}
BATCHED9 = {**CONSTANTS, "SetRenderState": ("a[1] < 256", {}), "SetTransform": ("a[2] != 0", {2: "64"}), "MultiplyTransform": ("a[2] != 0", {2: "64"}),
            "SetViewport": ("a[1] != 0 && words_at(a[1])[2] != 0 && words_at(a[1])[3] != 0", {1: "24"}), "SetMaterial": ("a[1] != 0", {1: "68"}),
            "SetClipPlane": ("a[2] != 0", {2: "16"}), "SetTexture": ("is_sampler(a[1]) && is_own(a[0], a[2], texture_kind)", {})}
BATCHED = {
    "IDirect3DDevice9Ex": {**BATCHED9, "SetTextureStageState": ("true", {}), "SetSamplerState": ("is_sampler(a[1]) && a[2] >= 1 && a[2] <= 13", {}),
        "SetScissorRect": ("a[1] != 0", {1: "16"}), "SetFVF": None, "SetVertexDeclaration": ("is_own(a[0], a[1], declaration_kind)", {}),
        "SetStreamSource": ("a[1] < 16 && a[3] % 4 == 0 && is_own_with(a[0], a[2], buffer_kind, 0)", {}), "SetStreamSourceFreq": ("is_frequency(a[1], a[2])", {}),
        "SetIndices": ("is_own_with(a[0], a[1], buffer_kind, 1)", {}), "SetVertexShader": ("is_own_with(a[0], a[1], shader_kind, vertex_stage)", {}),
        "SetPixelShader": ("is_own_with(a[0], a[1], shader_kind, pixel_stage)", {})},
    # (A vertex shader's handle is a vertex format when it is even.)
    "IDirect3DDevice8": {**BATCHED9, "SetTextureStageState": ("a[1] < 8 && a[2] >= 1 && a[2] <= 28", {}), "SetVertexShader": None, "SetPixelShader": ("a[1] == 0", {}),
        "SetStreamSource": ("a[1] < 16 && is_own_with(a[0], a[2], buffer_kind, 0)", {}), "SetIndices": ("is_own_with(a[0], a[1], buffer_kind, 1)", {})},
    # Direct3D 11's context answers none of these. (Its arrays are at most as long as Tezhip has places for: MOST.)
    "ID3D11DeviceContext4": {
        **{f"{stage}Set{what}": (f"a[2] <= {most}", {3: "a[2] * 4"}) for stage in ("VS", "HS", "DS", "GS", "PS", "CS")
           for what, most in (("ShaderResources", 128), ("Samplers", 16), ("ConstantBuffers", 32))},
        **{f"{stage}SetShader": ("a[3] == 0", {}) for stage in ("VS", "HS", "DS", "GS", "PS", "CS")},
        **{name: ("true", {}) for name in ("Draw", "DrawIndexed", "DrawInstanced", "DrawIndexedInstanced", "DrawAuto", "DrawInstancedIndirect", "DrawIndexedInstancedIndirect",
           "Dispatch", "DispatchIndirect", "Unmap", "IASetInputLayout", "IASetIndexBuffer", "IASetPrimitiveTopology", "RSSetState", "OMSetDepthStencilState",
           "ClearDepthStencilView", "Begin", "End")},
        "IASetVertexBuffers": ("a[2] <= 32", {3: "a[2] * 4", 4: "a[2] * 4", 5: "a[2] * 4"}), "OMSetRenderTargets": ("a[1] <= 8", {2: "a[1] * 4"}),
        "OMSetBlendState": ("true", {2: "16"}), "RSSetViewports": ("a[1] <= 16", {2: "a[1] * 24"}), "RSSetScissorRects": ("a[1] <= 16", {2: "a[1] * 16"}),
        "ClearRenderTargetView": ("true", {2: "16"})},
}
# Which of an interface's tables: not a multithreaded device's, whose lock another thread may hold, nor a deferred context's, as those are for
# threads of their own.
BATCHED_TABLES = {"device_methods", "device8_methods", "context_methods"}
OBJECT = re.compile(r"I(Direct3D\w+|Unknown)$")

# Structures of another size in 32 bits (their pointers; the identifier for its packing), which abi/windows32/direct3d.windows.yugo reads
# (load_X) and writes (store_X), as Direct3D 9's; those of ALTERED have a form of their own in the API of that prefix.
RESHAPED = {"_D3DPRESENT_PARAMETERS_": "parameters", "_D3DLOCKED_RECT": "locked_rect", "_D3DLOCKED_BOX": "locked_box",
            "_D3DDEVICE_CREATION_PARAMETERS": "creation", "_D3DADAPTER_IDENTIFIER9": "identifier"}
ALTERED = {("d8", "_D3DPRESENT_PARAMETERS_"): "parameters8", ("d8", "_D3DADAPTER_IDENTIFIER8"): "identifier8"}


def methods(source, interface):
    body = re.search(rf"public struct {interface}Vtbl \{{(.*?)\n\}}", source, re.S)
    if not body:
        sys.exit(f"direct3d32: the bindings have no {interface}Vtbl")
    found = re.findall(r"public var (\w+): unsafe \((.*)\) -> (.+)$", body[1], re.M)
    if len(found) != body[1].count("public var "):
        sys.exit(f"direct3d32: {interface}'s methods do not read as they did")
    return [(name, split(arguments), result) for name, arguments, result in found]


def split(text):
    out, depth, start = [], 0, 0
    for k, c in enumerate(text):
        depth += (c == "<") - (c == ">")
        if c == "," and not depth:
            out.append(text[start:k].strip())
            start = k + 1
    return [*out, text[start:].strip()]


def named(kind, prefix):
    """The type as another module spells it."""
    return re.sub(r"\b(?!Unsafe|Void\b|u8\b|u16\b|u32\b|i32\b|f32\b|i8\b|i64\b|u64\b)(\w+)", prefix + r".\1", kind)


def argument(kind, at, method, where, prefix):
    """(statements before the call, the argument, statements after it)"""
    a = f"a[{at}]"
    if kind == "u32":
        return [], a, []
    if kind == "i32":
        return [], f"i32(truncating: {a})", []
    if kind == "f32":
        return [], f"core.f32_from_bits({a})", []
    pointer = re.match(r"Unsafe(Mutable)?Pointer<(.*)>$", kind)
    if not pointer:
        sys.exit(f"direct3d32: {where}: {kind} has no 32-bit form")
    mutable, to = bool(pointer[1]), pointer[2]
    if own := ALTERED.get((prefix, to)) or RESHAPED.get(to):
        shape, place = own, f"&v{at}"
        if prefix != "dx" and (prefix, to) not in ALTERED:
            place = f"raw.cast<dx.{to}, {prefix}.{to}>({place})"
        return ([f"    var v{at} = load_{shape}({a})"], f"if {a} == 0 {{ nil }} else {{ {place} }}", [f"    store_{shape}({a}, &v{at})"] if mutable else [])
    if inner := re.match(r"UnsafeMutablePointer<(\w+)>$", to):
        if not mutable:
            sys.exit(f"direct3d32: {where}: an array of pointers")
        # An object given to the program gets its 32-bit method table; memory and handles are words.
        given = OBJECT.match(inner[1]) or (inner[1] == "Void" and method in ("QueryInterface", "GetContainer"))
        if inner[1] == "Void" and not given and method != "Lock" and not method.startswith("Create"):
            sys.exit(f"direct3d32: {where}: what its pointer is given is not known")
        return ([f"    var v{at} = word_at({a})"], f"if {a} == 0 {{ nil }} else {{ raw.cast<UInt, {named(to, prefix)}>(&v{at}) }}",
                [f"    {f'give_object({a}, v{at}, r)' if given else f'give_word({a}, v{at})'}"])
    if "Pointer" in to:
        sys.exit(f"direct3d32: {where}: {kind} has no 32-bit form")
    plain = f"raw.erase(pointer<u8>({a}))" if to == "Void" else f"pointer<{named(to, prefix)}>({a})"
    return [], plain if mutable else f"raw.as_const({plain})", []


# ---- Direct3D 11, its objects' Direct3D 10 faces, and DXGI ----

class Com:
    """Interfaces whose methods are called through the object's own table, which 64-bit code reads as before (src/conversion/target/
    below.yugo): `tables` are (interface, module) in the order of `listed`'s switch in the frontend."""
    def __init__(self, modules, listed):
        aliases = {"d10": "d3d10_api", "dx": "d3d11_api" if "src/d3d11" in listed else "dxgi_api"}
        source = (ROOT / listed).read_text()
        self.tables = [(name, aliases[alias], table) for alias, name, table in re.findall(r"return raw\.cast_const<(\w+)\.(\w+)Vtbl, Void>\(&(\w+_methods)\)", source)]
        self.sources = {module: (modules / f"{module}.yugo").read_text() for _, module, _ in self.tables}


PREFIX = {"d3d11_api": "d11", "d3d10_api": "d10", "dxgi_api": "dg"}
# Bytecode's and other sizes: SIZE_T, a word. Every other 64-bit integer takes two.
SIZES = re.compile(r"Create\w+Shader\w*|CreateInputLayout$")
SIZE_FIELDS = {"IAInputSignatureSize", "DedicatedVideoMemory", "DedicatedSystemMemory", "SharedSystemMemory", "DescriptionByteLength"}
# Pointers to pointers that are given a handle or memory rather than an object.
WORDS = {"CreateSharedHandle", "GetSharedHandle", "Map"}
# Arrays of objects: which argument has how many, by the argument they are, and the most of each kind there are places for.
ARRAYS = [(re.compile(r"(VS|HS|DS|GS|PS|CS|IA)(Set|Get)(ConstantBuffers1?|ShaderResources|Samplers|VertexBuffers|UnorderedAccessViews)$"), {3: 2}),
          (re.compile(r"SO[SG]etTargets$|OM[SG]etRenderTargets$"), {2: 1}),
          (re.compile(r"OM[SG]etRenderTargetsAndUnorderedAccessViews$"), {2: 1, 6: 5}), (re.compile(r"CreateSurface$"), {5: 2})]
MOST = {"Buffer": 32, "ShaderResourceView": 128, "SamplerState": 16, "RenderTargetView": 8, "UnorderedAccessView": 64, "IDXGISurface": 16}
# Arrays of an effect's, of any length: an offset and how many come after them.
LONG = re.compile(r"(Set|Get)(Resource|RenderTarget|DepthStencil|String)Array$")
# Arrays Tezhip only compares with null: class instances (class linkage is refused), and what residency methods are given.
UNREAD = re.compile(r"..[SG]etShader$|QueryResourceResidency$|OfferResources$|ReclaimResources$|ResizeBuffers1$")
FILTER = """    if a[2] == 0 { return 0x8007_0057 }
    let size = pointer<u32>(a[2])
    if a[1] != 0 {
        if size.pointee < 48 { return 0x8007_0057 }
        raw.fill_bytes(pointer<u8>(a[1]), with: 0, count: 48)
    }
    size.pointee = 48
    return 0"""
BODIES = {"ID3D11InfoQueue_GetStorageFilter": FILTER, "ID3D11InfoQueue_GetRetrievalFilter": FILTER,       # empty, as src/d3d11/debug.yugo's
          "ID3D11InfoQueue_GetMessage": "    return 0x8007_0057"}                                           # there are none
UNREAD_STRUCTURES = {"D3D11_INFO_QUEUE_FILTER", "_SECURITY_ATTRIBUTES"}


class Shapes:
    """Structures of another size or layout in 32 bits: their fields' runs of bytes, (32-bit offset, 64-bit offset, bytes, kind), of
    which kind 1 is a pointer, 2 a size and 3 an object, 4 bytes in one and 8 in the other."""
    BASIC = {"u8": 1, "i8": 1, "u16": 2, "u32": 4, "i32": 4, "f32": 4, "UInt": 8, "u64": 8, "i64": 8, "Int": 8}

    def __init__(self, sources):
        self.fields, self.sizes, self.unions, self.found = {}, {}, set(), {}
        for module, source in sources.items():
            for size, form, name, body in re.findall(r"@c_layout\(size: (\d+)[^\n]*\npublic (struct|union) (\w+) \{(.*?)\n\}", source, re.S):
                self.sizes[module, name] = int(size)
                if form == "union":
                    self.unions.add((module, name))
                self.fields[module, name] = [(f, int(o), k) for o, f, k in re.findall(r"@c_field\(offset: (\d+)\) public var (\w+): (.+)$", body, re.M)]

    def layout(self, module, kind, field=""):
        """(size in 32 bits, alignment, its size in 64 bits, runs)"""
        if "Pointer<" in kind:
            return 4, 4, 8, [(0, 0, 4, 3 if re.match(r"UnsafeMutablePointer<I(D3D|DXGI)", kind) else 1)]
        if field in SIZE_FIELDS:
            return 4, 4, 8, [(0, 0, 4, 2)]
        if kind in self.BASIC:
            return (self.BASIC[kind],) * 3 + ([(0, 0, self.BASIC[kind], 0)],)
        if array := re.match(r"\[(.+); (\d+)\]$", kind):
            size, align, wide, runs = self.layout(module, array[1])
            return size * int(array[2]), align, wide * int(array[2]), merged([(n + k * size, w + k * wide, b, t) for k in range(int(array[2])) for n, w, b, t in runs])
        if (module, kind) not in self.fields:
            sys.exit(f"direct3d32: {module}'s {kind} has no layout")
        if (module, kind) in self.unions:
            # Its bytes, whichever member they are: none may differ.
            size, members = self.sizes[module, kind], [self.layout(module, inner, name) for name, _, inner in self.fields[module, kind]]
            if any(small != wide or any(n != w or t for n, w, _, t in runs) for small, _, wide, runs in members):
                sys.exit(f"direct3d32: {module}'s {kind} is a union of another layout in 32 bits")
            return size, max(member[1] for member in members), size, [(0, 0, size, 0)]
        at, most, out = 0, 1, []
        for name, wide, inner in self.fields[module, kind]:
            size, align, _, runs = self.layout(module, inner, name)
            at, most = (at + align - 1) // align * align, max(most, align)
            out += [(at + n, wide + w, b, t) for n, w, b, t in runs]
            at += size
        return (at + most - 1) // most * most, most, self.sizes[module, kind], merged(out)

    def of(self, module, kind):
        """The name of its shape, None when 64-bit code reads it where it is, or it is an object or a handle."""
        if re.match(r"I(D3D|DXGI|Unknown)|\w+__$", kind):
            return None
        if (module, kind) not in self.fields or not self.fields[module, kind]:
            return None
        small, _, wide, runs = self.layout(module, kind)
        if small == wide and all(n == w and not t for n, w, _, t in runs):
            return None
        self.found[f"shape_{PREFIX[module]}_{kind}"] = (small, wide, runs)
        return f"shape_{PREFIX[module]}_{kind}"

    def written(self):
        out = ["// What another size in 32 bits makes of a structure: its two sizes, how many runs of bytes, then each run: where in 32 and in 64",
               "// bits, how many bytes, and whether a pointer (1), a size (2) or an object (3)."]
        for name, (small, wide, runs) in sorted(self.found.items()):
            values = [small, wide, len(runs), *(v for run in runs for v in run)]
            out.append(f"static let {name}: [u16; {len(values)}] = {values}")
        return out


def merged(runs):
    out = []
    for n, w, b, t in runs:
        if out and not t and not out[-1][3] and out[-1][0] + out[-1][2] == n and out[-1][1] + out[-1][2] == w:
            out[-1] = (out[-1][0], out[-1][1], out[-1][2] + b, 0)
        else:
            out.append((n, w, b, t))
    return out


def is_size(method):
    """Whether its 64-bit integers are sizes; those of the DLLs' functions, whose names begin with the API's, all are."""
    return bool(SIZES.match(method) or method.startswith("D3D10"))


def com_words(method, kinds):
    """Where each argument's words begin, and how many there are."""
    at, starts = 0, []
    for kind in kinds:
        starts.append(at)
        at += 2 if kind == "LUID" or (kind == "UInt" and not is_size(method)) else 1
    return starts, at


def com_function(module, shapes, interface, method, kinds, result):
    """The 64-bit half's of a method, or without an interface of a function."""
    where, prefix = f"{interface}_{method}" if interface else method, PREFIX[module]
    head = f"unsafe func wide_{where}(_ a: *u32) -> u64 {{"
    if where in BODIES:
        return [head, BODIES[where], "}"]
    starts, _ = com_words(method, kinds)
    arrays = next((places for pattern, places in ARRAYS if pattern.match(method)), {})
    before, given, after, last = [], [], [], []
    for k, kind in enumerate(kinds):
        a, v = f"a[{starts[k]}]", f"v{k}"
        pointer = re.match(r"Unsafe(Mutable)?Pointer<(.*)>$", kind)
        if not pointer:
            scalars = {"u32": a, "u8": f"u8(truncating: {a})", "i32": f"i32(truncating: {a})", "f32": f"core.f32_from_bits({a})", "LUID": f"{prefix}.LUID(LowPart: {a}, HighPart: i32(truncating: a[{starts[k] + 1}]))",
                       "UInt": f"UInt({a})" if is_size(method) else f"UInt({a}) | (UInt(a[{starts[k] + 1}]) << 32)"}
            if kind not in scalars:
                sys.exit(f"direct3d32: {where}: {kind} has no 32-bit form")
            given.append(scalars[kind])
            continue
        mutable, to = bool(pointer[1]), pointer[2]
        inner = re.match(r"UnsafeMutablePointer<(\w+)>$", to)
        to_named = named(to, prefix)
        if long := LONG.match(method) if k == 1 and to.startswith("Unsafe") else None:
            before.append(f"    let {v} = pointers_in({a}, a[{starts[3]}], {'true' if long[1] == 'Set' else 'false'})")
            given.append(f"raw.cast<u8, {to_named}>({v}.bytes)")
            if long[1] == "Get":
                after.append(f"    give_{'texts' if long[2] == 'String' else 'objects'}({a}, raw.cast<u8, UInt>({v}.bytes), {v}.size / 8)")
            last.append(f"    {v}.drop()")
        elif to == "UnsafePointer<i8>" and mutable:
            before.append(f"    var {v} = untouched")
            given.append(f"if {a} == 0 {{ nil }} else {{ raw.cast<UInt, {to_named}>(&{v}) }}")
            after.append(f"    give_texts({a}, &{v}, 1)")
        elif inner and k in arrays:
            most, count = MOST[re.sub(r"^ID3D1[01]|1$", "", inner[1])], f"a[{starts[arrays[k]]}]"
            before.append(f"    var {v} = [untouched; {most}]")
            before.append(f"    let n{k} = {'places' if mutable else 'words'}_in({a}, {count}, &{v}[0], {most})")
            before.append(f"    if n{k} < 0 {{ return {'0x8007_0057' if result == 'i32' else 0} }}")
            at = f"raw.cast<UInt, {to_named}>(&{v}[0])"
            given.append(f"if {a} == 0 {{ nil }} else {{ {at if mutable else f'raw.as_const({at})'} }}")
            if mutable:
                after.append(f"    give_objects({a}, &{v}[0], n{k})")
        elif inner and (UNREAD.match(method) and (inner[1] == "ID3D11ClassInstance" or not mutable)):
            place = f"raw.cast<u8, {to_named}>(pointer<u8>({a}))"
            given.append(place if mutable else f"raw.as_const({place})")
        elif inner:
            if not mutable:
                sys.exit(f"direct3d32: {where}: an array of pointers")
            thing = re.match(r"I(D3D|DXGI|Unknown)", inner[1]) or (inner[1] == "Void" and method not in WORDS)
            before.append(f"    var {v} = untouched")
            given.append(f"if {a} == 0 {{ nil }} else {{ raw.cast<UInt, {to_named}>(&{v}) }}")
            after.append(f"    {'give_objects' if thing else 'give_words'}({a}, &{v}, 1)")
        elif "Pointer" in to or to == "UInt":
            sys.exit(f"direct3d32: {where}: {kind} has no 32-bit form")
        elif to not in UNREAD_STRUCTURES and (shape := shapes.of(module, to)):
            if to.endswith(("_SUBRESOURCE_DATA", "_INPUT_ELEMENT_DESC", "_SO_DECLARATION_ENTRY")):
                texture = re.match(r"CreateTexture([123])D", method)
                count = f"subresources({texture[1]}, {'a[1]'})" if texture else "1" if method == "CreateBuffer" else f"a[{starts[k + 1]}]"
                before.append(f"    let {v} = widened({a}, {count}, &{shape}[0])")
                last.append(f"    {v}.drop()")
                given.append(f"raw.as_const(raw.cast<u8, {to_named}>({v}.bytes))")
            else:
                before += [f"    var {v} = raw.zero_value<{to_named}>()", f"    widen(raw.cast<{to_named}, u8>(&{v}), {a}, &{shape}[0])"]
                given.append(f"if {a} == 0 {{ nil }} else {{ {f'&{v}' if mutable else f'raw.as_const(&{v})'} }}")
                if mutable:
                    after.append(f"    narrow({a}, raw.as_const(raw.cast<{to_named}, u8>(&{v})), &{shape}[0])")
        else:
            plain = f"raw.erase(pointer<u8>({a}))" if to == "Void" else f"pointer<{to_named}>({a})"
            given.append(plain if mutable else f"raw.as_const({plain})")
    call = f"object.pointee.lpVtbl.pointee.{method}(object{''.join(f', {g}' for g in given[1:])})" if interface else f"{method}({', '.join(given)})"
    answer = {"Void": "0", "i32": "u64(u32(truncating: r))", "u32": "u64(r)", "f32": "u64(core.bit_pattern32(r))", "UInt": "u64(r)"}.get(result)
    if not answer:
        text, thing = re.match(r"UnsafePointer<[iu]8>$", result), re.match(r"UnsafeMutablePointer<I(D3D|DXGI)", result)
        answer = "u64(text_word(raw.address(r)))" if text else "u64(object_word(UInt(small(r))))" if thing else "u64(small(r))"
    return [head, *([f"    let object = {given[0]}"] if interface else []), *before, f"    {'' if result == 'Void' else 'let r = '}{call}", *after, *last, f"    return {answer}", "}"]


# DLLs of these: their groups of interfaces, and their exported functions as APIS' have them.
UNSUPPORTED = 0x887a0004 - (1 << 32)
COM = {
    "dxgi": (["dxgi"], {"CreateDXGIFactory": (2, "wide_create_factory0"), "CreateDXGIFactory1": (2, "wide_create_factory1"), "CreateDXGIFactory2": (3, "wide_create_factory2"),
        "DXGIDeclareAdapterRemovalSupport": (0, "wide_declare_removal"), "tezhip_dxgi_window_from_layer": (0, "wide_window_from_layer"),
        "tezhip_dxgi_window_release": (0, "wide_window_release"), "tezhip_dxgi_set_event_signal": (0, "wide_set_event_signal"), "tezhip_dxgi_close_handle": (0, "wide_close_handle")}),
    "d3d11": (["dxgi", "d3d11"], {"D3D11CreateDevice": (10, "wide_create_device11"), "D3D11CreateDeviceAndSwapChain": (12, "wide_create_device_and_swapchain11"),
        # (Direct3D 12 is the 64-bit programs' alone.)
        "D3D11On12CreateDevice": (10, UNSUPPORTED), "CreateDXGIFactory": (2, "wide_create_factory0"), "CreateDXGIFactory1": (2, "wide_create_factory1"),
        "CreateDXGIFactory2": (3, "wide_create_factory2"), "tezhip_d3d11_window_from_layer": (0, "wide_window_from_layer"),
        "tezhip_d3d11_window_release": (0, "wide_window_release"), "tezhip_d3d11_close_handle": (0, "wide_close_handle")}),
}

# Direct3D 10's own functions: d3d10.dll's as abi/d3d10.yugo has them. Those that need an HLSL compiler are the 32-bit half's
# (abi/windows32/entry_d3d10.windows.yugo).
COMPILER = {"D3D10CompileShader", "D3D10PreprocessShader", "D3D10DisassembleShader", "D3D10GetShaderDebugInfo", "D3D10CompileEffectFromMemory"}


def exported(source):
    """(name, its parameters and result as written, their types and the result's as the bindings have them) of each exported function."""
    def spelled(kind):
        if kind.startswith("*"):
            mutable = kind.startswith("*mut ")
            return f"Unsafe{'Mutable' if mutable else ''}Pointer<{spelled(kind[5 if mutable else 1:])}>"
        return kind.removeprefix("d10.")
    for name, parameters, result in re.findall(r'@export\("C", name: "(\w+)"\)\s*unsafe func \w+\((.*?)\) -> ([^{]+?) \{', source, re.S):
        if name not in COMPILER:
            yield name, f"({' '.join(parameters.split())}) -> {result}", [spelled(p.split(": ")[1].strip()) for p in split(parameters)], spelled(result)


def main():
    modules, out = Path(sys.argv[1]), Path(sys.argv[2])
    made = "// Generated by tools/direct3d32.py from the bindings of include/tezhip's headers; do not edit."
    # Every API's functions in one table. Every kind of object's method table has a number, direct3d.windows.yugo's table64's; of each DLL,
    # which of them it has, and the first of its methods in the DLL's own list.
    wide = [made, "import core", "import d3d10_api as d10", "import d3d11_api as d11", "import d3d8_api as d8", "import d3d9", "import d3d9_api as dx", "import dxgi_api as dg",
            "import raw", ""]
    commands, numbers, methods_of = [], {}, []
    halves, pairs, ends = {}, [], []

    def half(name, exports, listed):
        """Writes a 32-bit DLL's methods; `listed`: (table's number, its interface, its methods: (symbol, words of arguments, result),
        whether calls may wait: BATCHED)."""
        near, slots, places, waiting = [made, ""], [], {}, []

        def code(symbol, entry, words, result=None):
            if symbol not in numbers:
                numbers[symbol] = len(commands)
                commands.append(entry)
            # A float comes back on the x87 stack.
            after = "push eax\\nfld dword ptr [esp]\\nadd esp, 4\\n" if result == "f32" else ""
            return f"mov eax, {numbers[symbol]}\\nlea ecx, [esp + 4]\\ncall [_tezhip_enter]\\n{after}" + (f"ret {4 * words}" if words else "ret")

        for symbol, (words, entry) in exports.items():
            text = code(symbol, entry, words) if isinstance(entry, str) else f"mov eax, {entry}\\nret{f' {4 * words}' if words else ''}"
            near.append(f'@export("C", name: "{symbol}") @naked unsafe func {symbol}() {{ asm("{text}") }}')
        def waits(symbol, words, rule):
            """The function of a method whose calls may wait."""
            number = numbers[symbol]
            if rule is None:
                body = f"    return set_format({number}, a, {words})"
            else:
                when, copied = rule
                wait = (f"wait_with({number}, a, {words}, [{', '.join(map(str, copied))}], [{', '.join(copied.values())}])" if copied else f"wait({number}, a, {words})")
                body = f"    return {wait}" if when == "true" else f"    return if {when} {{ {wait} }} else {{ run_command({number}, a) }}"
            waiting.append(f'@export("C", name: "tezhip_wait_{symbol}") unsafe func wait_{symbol}(_ a: *u32) -> u32 {{\n{body}\n}}')
            return f"lea eax, [esp + 4]\\npush eax\\ncall _tezhip_wait_{symbol}\\nadd esp, 4\\nret {4 * words}"

        for table, interface, entries, may_wait in listed:
            rules = BATCHED.get(interface, {}) if may_wait else {}
            if (interface, bool(rules)) not in places:
                places[interface, bool(rules)] = len(slots)
                if unknown := [name for name in rules if f"{interface}_{name}" not in {symbol for symbol, _, _ in entries} and not re.search("Constant", name)]:
                    sys.exit(f"direct3d32: {interface} has no {', '.join(unknown)}")
                for symbol, words, result in entries:
                    text, method = code(symbol, f"wide_{symbol}", words, result), symbol.removeprefix(f"{interface}_")
                    if method in rules:
                        text = waits(symbol, words, rules[method])
                    slots.append(f".p2align 5, 0xcc\\n{text}\\n")
            pairs.extend((table, places[interface, bool(rules)]))
        ends.append(len(pairs) // 2)
        # 64 methods to a function, each in 32 bytes of it: Yugo takes the addresses of exported functions alone, and 512 lines of assembly.
        blocks = ["".join(slots[k:k + 64]) for k in range(0, len(slots), 64)]
        near += ["", *waiting, "", f"static var method_blocks: [u32; {len(blocks)}] = [0; {len(blocks)}]"]
        near += [f'@export("C", name: "tezhip_methods{k}") @naked unsafe func methods{k}() {{ asm("{block}") }}' for k, block in enumerate(blocks)]
        # (The first method's code is at the function's next whole 32 bytes.)
        near += ["unsafe func find_methods() -> u32 {", *(f"    method_blocks[{k}] = (address_of(methods{k}) + 31) & ~31" for k in range(len(blocks))),
                 "    return address_of(&method_blocks)", "}", f"const own_api: u32 = {len(ends) - 1}"]
        halves[name] = near

    for name, api in APIS.items():
        source, found = (modules / f"{api.module}.yugo").read_text(), {}
        for interface, module_table in api.interfaces.items():
            found[interface] = []
            for method, arguments, result in methods(source, interface):
                where = f"{interface}_{method}"
                found[interface].append((where, len(arguments), result))
                if where not in api.by_hand:
                    wide += function(api, module_table, where, method, arguments, result)
        for interface, entries in api.raw.items():
            found[interface] = [(method, words, None) for method, words in entries.items()]
        # (Of a device's two tables the first is not the multithreaded one's.)
        listed = [(len(methods_of) + k, interface, found[interface], interface not in api.tables[:k]) for k, interface in enumerate(api.tables)]
        methods_of += [len(found[interface]) for interface in api.tables]
        half(name, api.exports, listed)

    groups = {"dxgi": Com(modules, "src/dxgi/native.windows.yugo"), "d3d11": Com(modules, "src/d3d11/method_tables.windows.yugo"),
              "d3d10": Com(modules, "src/d3d10/method_tables.windows.yugo")}
    shapes = Shapes({module: source for group in groups.values() for module, source in group.sources.items()})
    lists, starts = {}, {}
    for name, group in groups.items():
        lists[name], starts[name], found = [], len(methods_of), {}
        for interface, module, table in group.tables:
            if interface not in found:
                found[interface] = []
                for method, kinds, result in methods(group.sources[module], interface):
                    found[interface].append((f"{interface}_{method}", com_words(method, kinds)[1], result))
                    wide += com_function(module, shapes, interface, method, kinds, result)
            lists[name].append((len(methods_of), interface, found[interface], table in BATCHED_TABLES))
            methods_of.append(len(found[interface]))
    # What CheckFeatureSupport and GetData fill is given as it is.
    for module, kind in list(shapes.fields):
        if re.search(r"_(FEATURE|QUERY)_DATA_", kind) and shapes.of(module, kind):
            sys.exit(f"direct3d32: {kind} has another layout in 32 bits")
    shapes.of("dxgi_api", "DXGI_SWAP_CHAIN_DESC")
    functions = {}
    for name, declared, kinds, result in exported((ROOT / "abi/d3d10.yugo").read_text()):
        wide += [f'@extern("C") unsafe func {name}{declared}', *com_function("d3d10_api", shapes, "", name, kinds, result)]
        functions[name] = (com_words(name, kinds)[1], f"wide_{name}")
    for name, (used, exports) in [*COM.items(), ("d3d10", (["dxgi", "d3d11", "d3d10"], functions))]:
        half(name, exports, [entry for group in used for entry in lists[group]])

    # Each table's place among the program's: 4 bytes a method there and 8 in the 64-bit copy at the same address higher up, which has the
    # original's address before it.
    places = []
    at = 8
    for count in methods_of:
        places.append(at)
        at += 8 * count + 8
    if at > 0xffff:
        sys.exit("direct3d32: the method tables' places do not fit 16 bits")
    wide += ["", *shapes.written(), "", f"public const command_count: u32 = {len(commands)}", f"static let commands32: [Command32; {len(commands) + 1}] = [", *(f"    {c}," for c in commands), "    tezhip_run_thread,", "]",
             f"const table_count: Int = {len(methods_of)}", f"const dxgi_tables: Int = {starts['dxgi']}", f"const d3d11_tables: Int = {starts['d3d11']}", f"const d3d10_tables: Int = {starts['d3d10']}",
             f"static let table_methods: [u16; {len(methods_of)}] = {methods_of}", f"static let table_place: [u16; {len(places)}] = {places}",
             "// Each DLL's tables: a table, and the first of its methods; and where those of each end.",
             f"static let api_tables: [u16; {len(pairs)}] = {pairs}", f"static let api_end: [u16; {len(ends)}] = {ends}"]
    (out / "methods64.windows.yugo").write_text("\n".join(wide) + "\n")
    for name, near in halves.items():
        (out / f"methods32_{name}.windows.yugo").write_text("\n".join([*near, f"public const command_count: u32 = {len(commands)}"]) + "\n")


def function(api, module_table, where, method, arguments, result):
    """The 64-bit half's of a method."""
    before, given, after = [], [], []
    for at, kind in enumerate(arguments):
        b, g, f = argument(kind, at, method, where, api.prefix)
        before += b
        given.append(g)
        after += f
    device = "raw.erase(pointer<u8>(a[0]))" if module_table.startswith("device") else ""
    call = f"d3d9.{module_table}_table({device}).pointee.{method}({', '.join(given)})"
    answer = {"Void": "0", "i32": "u64(u32(truncating: r))", "u32": "u64(r)", "f32": "u64(core.bit_pattern32(r))"}.get(result) or f"u64(small(r))"
    return [f"unsafe func wide_{where}(_ a: *u32) -> u64 {{", *before, f"    {'' if result == 'Void' else 'let r = '}{call}", *after, f"    return {answer}", "}"]


if __name__ == "__main__":
    main()
