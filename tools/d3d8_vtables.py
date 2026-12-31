#!/usr/bin/env python3
"""Generate src/d3d9/d3d8_vtables.yugo: Direct3D 8's vtables over the Direct3D 9 implementation.

A Direct3D 8 object is a Direct3D 9 object answering through a Direct3D 8 vtable. Each slot of a D3D8 interface
is one of:
- FORWARD: the Direct3D 9 function filling a named slot of the matching D3D9 interface (read from the D3D9
  vtables in src/d3d9), instantiated for the D3D8 interface. Where the two headers' bindings give a parameter
  different types (each header's structures are their own types; pointers to identical layouts) a thunk casts
  them; where they agree the vtable names the function itself.
- OWN: a function of src/d3d9's d3d8_* files, written for Direct3D 8 (`<I>`, or `<I, L>` for a device method
  generic over the lock).
- REFUSE: D3DERR_INVALIDCALL (stubs.yugo's refuseN), its parameter types read from the D3D8 bindings.
Every slot must be listed: no slot forwards because its name matches, since some do not mean the same
(SetRenderTarget takes a depth-stencil surface in Direct3D 8, an index in 9).

The device has two vtables, as Direct3D 9's (tools/d3d9_vtables.py): device8_methods, and device8_locked_methods
for a device made D3DCREATE_MULTITHREADED.

Usage: tools/d3d8_vtables.py [--check]   (after a build, so the bindings exist)"""
import glob, os, re, sys
from pathlib import Path

root = Path(__file__).resolve().parent.parent

# D3D8 interface: (D3D9 interface, the D3D9 vtable variable, the D3D8 vtable variable).
INTERFACES = {
    "IDirect3D8": ("IDirect3D9Ex", "direct3d_methods", "direct3d8_methods"),
    "IDirect3DDevice8": ("IDirect3DDevice9Ex", "device_methods", "device8_methods"),
    "IDirect3DSwapChain8": ("IDirect3DSwapChain9Ex", "swapchain_methods", "swapchain8_methods"),
    "IDirect3DTexture8": ("IDirect3DTexture9", "texture_methods", "texture8_methods"),
    "IDirect3DCubeTexture8": ("IDirect3DCubeTexture9", "cube_texture_methods", "cube_texture8_methods"),
    "IDirect3DVolumeTexture8": ("IDirect3DVolumeTexture9", "volume_texture_methods", "volume_texture8_methods"),
    "IDirect3DVertexBuffer8": ("IDirect3DVertexBuffer9", "vertex_buffer_methods", "vertex_buffer8_methods"),
    "IDirect3DIndexBuffer8": ("IDirect3DIndexBuffer9", "index_buffer_methods", "index_buffer8_methods"),
    "IDirect3DSurface8": ("IDirect3DSurface9", "surface_methods", "surface8_methods"),
    "IDirect3DVolume8": ("IDirect3DVolume9", "volume_methods", "volume8_methods"),
}
UNKNOWN = ["AddRef", "Release"]
RESOURCE = UNKNOWN + ["GetDevice", "SetPrivateData", "GetPrivateData", "FreePrivateData", "SetPriority", "GetPriority", "PreLoad", "GetType"]
BASE = RESOURCE + ["SetLOD", "GetLOD", "GetLevelCount"]
# D3D8 slot: D3D9 slot (the same name when given as a list).
def same(*names):
    return {n: n for n in names}
FORWARD = {
    "IDirect3D8": same(*UNKNOWN, "RegisterSoftwareDevice", "GetAdapterCount", "GetAdapterDisplayMode",
        "CheckDeviceFormat", "CheckDepthStencilMatch", "GetAdapterMonitor"),
    "IDirect3DDevice8": {**same(*UNKNOWN, "TestCooperativeLevel", "GetAvailableTextureMem", "GetDirect3D", "GetCreationParameters",
        "SetCursorProperties", "SetCursorPosition", "ShowCursor", "UpdateTexture", "GetDepthStencilSurface",
        "BeginScene", "EndScene", "Clear", "SetTransform", "GetTransform", "MultiplyTransform",
        "GetViewport", "SetMaterial", "GetMaterial", "SetLight", "GetLight", "LightEnable", "GetLightEnable", "SetClipPlane", "GetClipPlane",
        "BeginStateBlock", "SetClipStatus", "GetClipStatus", "GetTexture", "SetTexture", "ValidateDevice", "SetPaletteEntries",
        "GetPaletteEntries", "SetCurrentTexturePalette", "GetCurrentTexturePalette", "DrawPrimitive", "DrawPrimitiveUP",
        "DrawRectPatch", "DrawTriPatch", "DeletePatch"),
        "SetPixelShaderConstant": "SetPixelShaderConstantF", "GetPixelShaderConstant": "GetPixelShaderConstantF"},
    "IDirect3DSwapChain8": same(*UNKNOWN, "GetBackBuffer"),
    "IDirect3DTexture8": same(*BASE, "GetSurfaceLevel", "LockRect", "UnlockRect", "AddDirtyRect"),
    "IDirect3DCubeTexture8": same(*BASE, "GetCubeMapSurface", "LockRect", "AddDirtyRect"),
    "IDirect3DVolumeTexture8": same(*BASE, "GetVolumeLevel", "LockBox", "UnlockBox", "AddDirtyBox"),
    "IDirect3DVertexBuffer8": same(*RESOURCE, "Lock", "Unlock", "GetDesc"),
    "IDirect3DIndexBuffer8": same(*RESOURCE, "Lock", "Unlock", "GetDesc"),
    "IDirect3DSurface8": same(*UNKNOWN, "GetDevice", "SetPrivateData", "GetPrivateData", "FreePrivateData",
        "LockRect", "UnlockRect"),
    "IDirect3DVolume8": same(*UNKNOWN, "GetDevice", "SetPrivateData", "GetPrivateData", "FreePrivateData", "GetContainer",
        "LockBox", "UnlockBox"),
}
OWN = {
    "IDirect3D8": {"QueryInterface": "d8_direct3d_query<I>", "GetAdapterIdentifier": "d8_adapter_identifier<I>",
        "GetAdapterModeCount": "d8_adapter_mode_count<I>", "EnumAdapterModes": "d8_enum_adapter_modes<I>",
        "CheckDeviceMultiSampleType": "d8_check_multisample<I>", "CheckDeviceType": "d8_check_device_type<I>", "GetDeviceCaps": "d8_direct3d_caps<I>", "CreateDevice": "d8_create_device<I>"},
    "IDirect3DDevice8": {"QueryInterface": "d8_device_query<I>", "ResourceManagerDiscardBytes": "d8_discard_bytes<I, L>",
        "GetDeviceCaps": "d8_device_caps<I>", "GetDisplayMode": "d8_display_mode<I>",
        "CreateAdditionalSwapChain": "d8_create_swapchain<I, L>", "Reset": "d8_reset<I, L>", "GetBackBuffer": "d8_back_buffer<I, L>",
        "GetRasterStatus": "d8_raster_status<I>", "SetGammaRamp": "d8_set_gamma_ramp<I, L>", "GetGammaRamp": "d8_gamma_ramp<I, L>",
        "CreateTexture": "d8_create_texture<I, L>", "CreateVolumeTexture": "d8_create_volume_texture<I, L>",
        "CreateCubeTexture": "d8_create_cube_texture<I, L>", "CreateVertexBuffer": "d8_create_vertex_buffer<I, L>",
        "CreateIndexBuffer": "d8_create_index_buffer<I, L>", "CreateRenderTarget": "d8_create_render_target<I, L>",
        "CreateDepthStencilSurface": "d8_create_depth_stencil<I, L>", "CreateImageSurface": "d8_create_image_surface<I, L>",
        "CopyRects": "d8_copy_rects<I, L>", "GetFrontBuffer": "d8_front_buffer<I>", "SetRenderTarget": "d8_set_render_target<I, L>",
        "GetRenderTarget": "d8_render_target<I, L>", "SetRenderState": "d8_set_render_state<I, L>",
        "GetRenderState": "d8_render_state<I, L>", "EndStateBlock": "d8_end_state_block<I, L>",
        "ApplyStateBlock": "d8_apply_state_block<I, L>", "CaptureStateBlock": "d8_capture_state_block<I, L>",
        "DeleteStateBlock": "d8_delete_state_block<I, L>", "CreateStateBlock": "d8_create_state_block<I, L>",
        "GetTextureStageState": "d8_stage_state<I, L>", "SetTextureStageState": "d8_set_stage_state<I, L>",
        "GetInfo": "d8_info<I>", "DrawIndexedPrimitive": "d8_draw_indexed<I, L>",
        "DrawIndexedPrimitiveUP": "d8_draw_indexed_up<I, L>", "SetViewport": "d8_set_viewport<I, L>", "Present": "d8_present<I, L>",
        "CreateVertexShader": "d8_create_vertex_shader<I, L>", "SetVertexShader": "d8_set_vertex_shader<I, L>",
        "GetVertexShader": "d8_vertex_shader<I, L>", "DeleteVertexShader": "d8_delete_vertex_shader<I, L>",
        "SetVertexShaderConstant": "d8_set_vertex_constant<I, L>", "GetVertexShaderConstant": "d8_vertex_constant<I, L>",
        "GetVertexShaderDeclaration": "d8_vertex_declaration<I, L>", "GetVertexShaderFunction": "d8_vertex_function<I, L>",
        "SetStreamSource": "d8_set_stream_source<I, L>", "GetStreamSource": "d8_stream_source<I, L>",
        "SetIndices": "d8_set_indices<I, L>", "GetIndices": "d8_indices<I, L>",
        "ProcessVertices": "d8_process_vertices<I, L>",
        "CreatePixelShader": "d8_create_pixel_shader<I, L>", "SetPixelShader": "d8_set_pixel_shader<I, L>",
        "GetPixelShader": "d8_pixel_shader<I, L>", "DeletePixelShader": "d8_delete_pixel_shader<I, L>",
        "GetPixelShaderFunction": "d8_pixel_function<I, L>"},
    "IDirect3DSwapChain8": {"QueryInterface": "d8_swapchain_query<I>", "Present": "d8_swapchain_present<I>"},
    "IDirect3DTexture8": {"QueryInterface": "d8_texture_query<I>", "GetLevelDesc": "d8_texture_level_desc<I>"},
    "IDirect3DCubeTexture8": {"QueryInterface": "d8_texture_query<I>", "GetLevelDesc": "d8_texture_level_desc<I>",
        "UnlockRect": "d8_cube_unlock<I>"},
    "IDirect3DVolumeTexture8": {"QueryInterface": "d8_texture_query<I>", "GetLevelDesc": "d8_volume_level_desc<I>"},
    "IDirect3DVertexBuffer8": {"QueryInterface": "d8_buffer_query<I>"},
    "IDirect3DIndexBuffer8": {"QueryInterface": "d8_buffer_query<I>"},
    "IDirect3DSurface8": {"QueryInterface": "d8_surface_query<I>", "GetDesc": "d8_surface_desc<I>", "GetContainer": "d8_surface_container<I>"},
    "IDirect3DVolume8": {"QueryInterface": "d8_volume_query<I>", "GetDesc": "d8_volume_desc<I>"},
}
REFUSE: dict = {}
PRIMITIVES = {"u8", "u16", "u32", "u64", "i8", "i16", "i32", "i64", "f32", "f64", "Void", "Int", "UInt"}

def bindings(name):
    found = sorted(glob.glob(str(root / f"build/.yugo/*/*/*/actions/{name}/out/bindings/{name}.yugo")), key=os.path.getmtime)
    if not found:
        sys.exit(f"build libtezhip_d3d8 first: no {name} bindings")
    return Path(found[-1]).read_text()

def yugo_type(text, module):
    text = text.strip()
    for wrapper, prefix in (("UnsafeMutablePointer<", "*mut "), ("UnsafePointer<", "*")):
        if text.startswith(wrapper) and text.endswith(">"):
            return prefix + yugo_type(text[len(wrapper):-1], module)
    return text if text in PRIMITIVES else f"{module}.{text}"

def slots(text, interface, module):
    body = re.search(rf"public struct {interface}Vtbl \{{(.*?)\n\}}", text, re.S).group(1) + "\n"
    out = {}
    for name, params, ret in re.findall(r"public var (\w+): unsafe \((.*?)\) -> (\w+(?:<.*?>)?)\n", body):
        types = [yugo_type(t, module) for t in re.split(r",\s*(?![^<]*>)", params)]
        out[name] = (types, yugo_type(ret, module))
    return out

def d3d9_tables():
    """Each D3D9 vtable variable's slots: slot -> implementation, from src/d3d9's static vtables."""
    tables = {}
    for path in sorted((root / "src/d3d9").glob("*.yugo")):
        if path.name.startswith("d3d8_"):
            continue
        text = path.read_text()
        for m in re.finditer(r"static let (\w+): dx\.\w+ = dx\.\w+\((.*?)\)\n", text, re.S):
            entries, depth, current = {}, 0, ""
            for ch in m.group(2) + ",":
                if ch == "," and depth == 0:
                    if ":" in current:
                        key, value = current.split(":", 1)
                        entries[key.strip()] = value.strip()
                    current = ""
                    continue
                depth += (ch == "<") - (ch == ">")
                current += ch
            tables[m.group(1)] = entries
    return tables

d8 = bindings("d3d8_api")
d9 = bindings("d3d9_api")
tables = d3d9_tables()
for name in ("device_methods", "device_locked_methods"):
    if name not in tables:
        sys.exit(f"no {name} in src/d3d9")

def cast(value, mine, theirs):
    """`value` of the D3D8 binding's type `mine` as the D3D9 function's `theirs`."""
    if mine == theirs:
        return value
    if mine.startswith("*mut ") and theirs.startswith("*mut "):
        return f"raw.cast<{mine[5:]}, {theirs[5:]}>({value})"
    if mine.startswith("*") and theirs.startswith("*") and not mine.startswith("*mut ") and not theirs.startswith("*mut "):
        return f"raw.cast_const<{mine[1:]}, {theirs[1:]}>({value})"
    if (mine, theirs) == ("u32", "i32"):
        return f"i32(truncating: {value})"
    if (mine, theirs) == ("i32", "u32"):
        return f"u32(truncating: {value})"
    return None

thunks, tables_out, counts = [], [], {"forward": 0, "thunk": 0, "own": 0, "refuse": 0}
def entry(interface, slot, types8, ret8, locked):
    I8 = f"d8.{interface}"
    d9_interface, d9_table, _ = INTERFACES[interface]
    if slot in OWN.get(interface, {}):
        counts["own"] += 1
        impl = OWN[interface][slot]
        return impl.replace("<I, L>", f"<{I8}, {locked}>").replace("<I>", f"<{I8}>")
    if slot in REFUSE.get(interface, set()):
        counts["refuse"] += 1
        if ret8 != "i32":
            sys.exit(f"{interface}.{slot}: returns {ret8}; it cannot be refused")
        return f"refuse{len(types8) - 1}<{', '.join([I8] + types8[1:])}>"
    if slot not in FORWARD.get(interface, {}):
        sys.exit(f"{interface}.{slot}: neither FORWARD, OWN nor REFUSE")
    theirs = FORWARD[interface][slot]
    table = tables["device_locked_methods" if locked else "device_methods"] if interface == "IDirect3DDevice8" else tables[d9_table]
    if theirs not in table:
        sys.exit(f"{interface}.{slot}: no {theirs} in {d9_table}")
    impl = table[theirs]
    types9, ret9 = slots(d9, d9_interface, "dx")[theirs]
    if len(types9) != len(types8):
        sys.exit(f"{interface}.{slot}: {len(types8)} parameters where {d9_interface}.{theirs} has {len(types9)}")
    m = re.match(r"(\w+)<(.*)>$", impl)
    if not m:
        sys.exit(f"{interface}.{slot}: {impl} is not generic over its interface")
    function, args = m.group(1), [a.strip() for a in re.split(r",\s*(?![^<]*>)", m.group(2))]
    if function.startswith(("refuse", "accept", "ignore")):
        # The stubs are generic over the parameter types: the D3D8 binding's.
        counts["forward"] += 1
        return f"{function}<{', '.join([I8] + (types8[1:] if function.startswith(('refuse', 'accept')) else args[1:]))}>"
    if args[0] != f"dx.{d9_interface}":
        sys.exit(f"{interface}.{slot}: {impl} is not instantiated for dx.{d9_interface}")
    generics = [I8] + args[1:]
    instance = f"{function}<{', '.join(generics)}>"
    casts = [cast(f"_a{k}", t8, t9) for k, (t8, t9) in enumerate(zip(types8, types9))][1:]
    if any(c is None for c in casts):
        bad = [(t8, t9) for t8, t9 in zip(types8[1:], types9[1:]) if cast("x", t8, t9) is None]
        sys.exit(f"{interface}.{slot}: no cast for {bad}")
    if ret8 != ret9 and cast("x", ret9, ret8) is None:
        sys.exit(f"{interface}.{slot}: returns {ret8} where {d9_interface}.{theirs} returns {ret9}")
    if all(c == f"_a{k + 1}" for k, c in enumerate(casts)) and ret8 == ret9:
        counts["forward"] += 1
        return instance
    counts["thunk"] += 1
    name = f"d8_{INTERFACES[interface][2].replace('_methods', '')}_{slot}" + ("_locked" if locked else "")
    params = ", ".join([f"_ this: *mut {I8}"] + [f"_ _a{k}: {t}" for k, t in enumerate(types8) if k > 0])
    call = f"{instance}({', '.join(['this'] + casts)})"
    result = call if ret8 == ret9 else cast(call, ret9, ret8)
    body = f"return {result}" if ret8 != "Void" else call
    thunks.append(f"unsafe func {name}({params}) -> {ret8} {{ {body} }}")
    return name

for interface, (d9_interface, d9_table, variable) in INTERFACES.items():
    slots8 = slots(d8, interface, "d8")
    for locked, var in ((0, variable), (1, "device8_locked_methods")) if interface == "IDirect3DDevice8" else ((0, variable),):
        lines = [f"static let {var}: d8.{interface}Vtbl = d8.{interface}Vtbl("]
        lines.append(",\n".join(f"    {slot}: {entry(interface, slot, types, ret, locked)}" for slot, (types, ret) in slots8.items()) + ")")
        tables_out.append("\n".join(lines))

out = ["// Generated by tools/d3d8_vtables.py from the d3d8_api and d3d9_api bindings and src/d3d9's Direct3D 9 vtables; do not",
       "// edit. Direct3D 8's vtables over the Direct3D 9 implementation: each slot forwards to the Direct3D 9",
       "// function for the same work (through a thunk casting what the two headers type apart), or is Direct3D 8's own (d3d8_*.yugo).",
       "import d3d8_api as d8", "import d3d9_api as dx", "import raw", ""]
out += thunks + [""] + ["\n\n".join(tables_out), ""]
text = "\n".join(out)
path = root / "src/d3d9/d3d8_vtables.yugo"
if "--check" in sys.argv[1:]:
    if not path.exists() or path.read_text() != text:
        sys.exit(f"{path} is out of date: run tools/d3d8_vtables.py")
    print("Direct3D 8 vtables up to date")
else:
    path.write_text(text)
    print(", ".join(f"{v} {k}" for k, v in counts.items()))
