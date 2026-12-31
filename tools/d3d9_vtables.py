#!/usr/bin/env python3
"""Generate src/d3d9/device_vtables.yugo: IDirect3DDevice9Ex's two vtables.

A device made D3DCREATE_MULTITHREADED answers through device_locked_methods, any other through
device_methods: the same functions, those reaching the device's state instantiated with Locked 1 (taking
the device's lock) or 0. IMPLEMENTED names each slot's function (`<I>` alone, or `<I, L>` for a function
generic over Locked); every other slot refuses (stubs.yugo's refuseN, D3DERR_INVALIDCALL), its parameter
types read from the generated bindings (build/.yugo/.../d3d9_api.yugo), so the compiler checks each.

Usage: tools/d3d9_vtables.py [--check]   (after a build, so the bindings exist)"""
import glob, os, re, sys
from pathlib import Path

root = Path(__file__).resolve().parent.parent
IMPLEMENTED = {
    "QueryInterface": "device_query<I>", "AddRef": "device_add_ref_method<I>", "Release": "device_release_method<I>",
    "TestCooperativeLevel": "test_cooperative_level<I>", "GetAvailableTextureMem": "available_texture_mem<I>",
    "EvictManagedResources": "evict_managed_resources<I, L>", "GetDirect3D": "get_direct3d<I>", "GetDeviceCaps": "get_device_caps<I>",
    "GetDisplayMode": "get_display_mode<I>", "GetCreationParameters": "get_creation_parameters<I>",
    "SetCursorProperties": "set_cursor_properties<I>", "SetCursorPosition": "set_cursor_position<I>", "ShowCursor": "show_cursor<I>",
    "GetSwapChain": "get_swapchain<I, L>", "GetNumberOfSwapChains": "number_of_swapchains<I>",
    "Present": "present<I, L>", "GetBackBuffer": "get_back_buffer<I, L>", "SetDialogBoxMode": "accept1<I, i32>",
    "SetGammaRamp": "set_gamma_ramp<I, L>", "GetGammaRamp": "get_gamma_ramp<I, L>",
    "CreateRenderTarget": "create_render_target<I, L>", "CreateDepthStencilSurface": "create_depth_stencil<I, L>",
    "GetRenderTargetData": "get_render_target_data<I, L>", "CreateOffscreenPlainSurface": "create_offscreen_plain<I, L>",
    "SetRenderTarget": "set_render_target<I, L>", "GetRenderTarget": "get_render_target<I, L>",
    "SetDepthStencilSurface": "set_depth_stencil<I, L>", "GetDepthStencilSurface": "get_depth_stencil<I, L>",
    "BeginScene": "begin_scene<I, L>", "EndScene": "end_scene<I, L>", "Clear": "clear<I, L>",
    "SetViewport": "set_viewport<I, L>", "GetViewport": "get_viewport<I, L>",
    "SetRenderState": "set_render_state<I, L>", "GetRenderState": "get_render_state<I, L>",
    "SetScissorRect": "set_scissor_rect<I, L>", "GetScissorRect": "get_scissor_rect<I, L>",
    "GetSoftwareVertexProcessing": "get_software_vertex_processing<I, L>", "ProcessVertices": "process_vertices<I, L>", "GetNPatchMode": "get_npatch_mode<I>",
    "PresentEx": "present_ex<I, L>", "GetGPUThreadPriority": "get_gpu_thread_priority<I, L>",
    "SetGPUThreadPriority": "set_gpu_thread_priority<I, L>", "WaitForVBlank": "wait_for_vblank<I>",
    "CheckResourceResidency": "check_resource_residency<I>", "SetMaximumFrameLatency": "set_maximum_frame_latency<I, L>",
    "GetMaximumFrameLatency": "get_maximum_frame_latency<I, L>", "CheckDeviceState": "check_device_state<I>",
    "CreateRenderTargetEx": "create_render_target_ex<I, L>", "CreateOffscreenPlainSurfaceEx": "create_offscreen_plain_ex<I, L>",
    "CreateDepthStencilSurfaceEx": "create_depth_stencil_ex<I, L>", "GetDisplayModeEx": "get_display_mode_ex<I>",
    "CreateVertexBuffer": "create_vertex_buffer<I, L>", "CreateIndexBuffer": "create_index_buffer<I, L>",
    "SetStreamSource": "set_stream_source<I, L>", "GetStreamSource": "get_stream_source<I, L>",
    "SetStreamSourceFreq": "set_stream_frequency<I, L>", "GetStreamSourceFreq": "get_stream_frequency<I, L>",
    "SetIndices": "set_indices<I, L>", "GetIndices": "get_indices<I, L>",
    "CreateVertexDeclaration": "create_vertex_declaration<I>", "SetVertexDeclaration": "set_vertex_declaration<I, L>",
    "GetVertexDeclaration": "get_vertex_declaration<I, L>", "SetFVF": "set_fvf<I, L>", "GetFVF": "get_fvf<I, L>",
    "CreateVertexShader": "create_vertex_shader<I>", "CreatePixelShader": "create_pixel_shader<I>",
    "SetVertexShader": "set_vertex_shader<I, L>", "GetVertexShader": "get_vertex_shader<I, L>",
    "SetPixelShader": "set_pixel_shader<I, L>", "GetPixelShader": "get_pixel_shader<I, L>",
    "SetVertexShaderConstantF": "set_vertex_constant_f<I, L>", "GetVertexShaderConstantF": "get_vertex_constant_f<I, L>",
    "SetVertexShaderConstantI": "set_vertex_constant_i<I, L>", "GetVertexShaderConstantI": "get_vertex_constant_i<I, L>",
    "SetVertexShaderConstantB": "set_vertex_constant_b<I, L>", "GetVertexShaderConstantB": "get_vertex_constant_b<I, L>",
    "SetPixelShaderConstantF": "set_pixel_constant_f<I, L>", "GetPixelShaderConstantF": "get_pixel_constant_f<I, L>",
    "SetPixelShaderConstantI": "set_pixel_constant_i<I, L>", "GetPixelShaderConstantI": "get_pixel_constant_i<I, L>",
    "SetPixelShaderConstantB": "set_pixel_constant_b<I, L>", "GetPixelShaderConstantB": "get_pixel_constant_b<I, L>",
    "DrawPrimitive": "draw_primitive<I, L>", "DrawIndexedPrimitive": "draw_indexed_primitive<I, L>",
    "CreateTexture": "create_texture_method<I, L>", "SetTexture": "set_texture<I, L>", "GetTexture": "get_texture<I, L>",
    "SetSamplerState": "set_sampler_state<I, L>", "GetSamplerState": "get_sampler_state<I, L>",
    "CreateQuery": "create_query_method<I>",
    "DrawPrimitiveUP": "draw_primitive_up<I, L>", "DrawIndexedPrimitiveUP": "draw_indexed_primitive_up<I, L>",
    "SetTransform": "set_transform_method<I, L>", "GetTransform": "get_transform_method<I, L>",
    "MultiplyTransform": "multiply_transform_method<I, L>", "SetTextureStageState": "set_stage_state_method<I, L>",
    "GetTextureStageState": "get_stage_state_method<I, L>",
    "StretchRect": "stretch_rect_method<I, L>", "ColorFill": "color_fill_method<I, L>", "UpdateSurface": "update_surface_method<I, L>",
    "UpdateTexture": "update_texture_method<I, L>", "SetMaterial": "set_material_method<I, L>", "GetMaterial": "get_material_method<I, L>",
    "SetLight": "set_light_method<I, L>", "GetLight": "get_light_method<I, L>", "LightEnable": "light_enable_method<I, L>",
    "GetLightEnable": "get_light_enable_method<I, L>", "ValidateDevice": "validate_device<I>",
    "CreateCubeTexture": "create_cube_texture_method<I, L>", "CreateVolumeTexture": "create_volume_texture_method<I, L>",
    "SetClipPlane": "set_clip_plane<I, L>", "GetClipPlane": "get_clip_plane<I, L>",
    "CreateStateBlock": "create_state_block<I, L>", "BeginStateBlock": "begin_state_block<I, L>", "EndStateBlock": "end_state_block<I, L>",
    "CreateAdditionalSwapChain": "create_additional_swapchain<I, L>",
    "Reset": "reset_device<I, L>",
    "GetRasterStatus": "device_raster_status<I>",
    "GetFrontBufferData": "device_front_buffer<I>",
    "SetPaletteEntries": "set_palette_entries<I, L>",
    "GetPaletteEntries": "get_palette_entries<I, L>",
    "SetCurrentTexturePalette": "set_current_palette<I, L>",
    "GetCurrentTexturePalette": "current_palette<I, L>",
    "SetSoftwareVertexProcessing": "set_software_vertex_processing<I, L>",
    "ResetEx": "reset_device_ex<I, L>",
}
PRIMITIVES = {"u8", "u16", "u32", "u64", "i8", "i16", "i32", "i64", "f32", "f64", "Void", "Int", "UInt"}

def yugo_type(text):
    text = text.strip()
    for wrapper, prefix in (("UnsafeMutablePointer<", "*mut "), ("UnsafePointer<", "*")):
        if text.startswith(wrapper) and text.endswith(">"):
            return prefix + yugo_type(text[len(wrapper):-1])
    return text if text in PRIMITIVES else "dx." + text

candidates = sorted(glob.glob(str(root / "build/.yugo/*/*/*/actions/d3d9_api/out/bindings/d3d9_api.yugo")), key=os.path.getmtime)
if not candidates:
    sys.exit("build libtezhip_d3d9 first: no d3d9_api bindings")
bindings = Path(candidates[-1]).read_text()
body = re.search(r"public struct IDirect3DDevice9ExVtbl \{(.*?)\n\}", bindings, re.S).group(1) + "\n"
slots = re.findall(r"public var (\w+): unsafe \((.*?)\) -> (\w+)\n", body)

I = "dx.IDirect3DDevice9Ex"
def entry(name, params, ret, locked):
    if name in IMPLEMENTED:
        return IMPLEMENTED[name].replace("<I, L>", f"<{I}, {locked}>").replace("<I>", f"<{I}>").replace("<I,", f"<{I},")
    types = [yugo_type(t) for t in re.split(r",\s*(?![^<]*>)", params)][1:]
    if ret != "i32":
        sys.exit(f"{name}: returns {ret}; give it an implementation in IMPLEMENTED")
    return f"refuse{len(types)}<{', '.join([I] + types)}>"

def table(variable, locked):
    lines = [f"static let {variable}: dx.IDirect3DDevice9ExVtbl = dx.IDirect3DDevice9ExVtbl("]
    entries = [f"    {name}: {entry(name, params, ret, locked)}" for name, params, ret in slots]
    lines.append(",\n".join(entries) + ")")
    return "\n".join(lines)

out = ["// Generated by tools/d3d9_vtables.py from the d3d9_api bindings; do not edit. IDirect3DDevice9Ex's vtables:",
       "// device_methods for devices made without D3DCREATE_MULTITHREADED (no lock), device_locked_methods for",
       "// those made with it (device_methods.yugo).",
       "import d3d9_api as dx", "", table("device_methods", 0), "", table("device_locked_methods", 1), ""]
text = "\n".join(out)
path = root / "src/d3d9/device_vtables.yugo"
if "--check" in sys.argv[1:]:
    if not path.exists() or path.read_text() != text:
        sys.exit(f"{path} is out of date: run tools/d3d9_vtables.py")
    print("device vtables up to date")
else:
    path.write_text(text)
    print(f"{len(slots)} slots, {sum(1 for s in slots if s[0] in IMPLEMENTED)} implemented")
