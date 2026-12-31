// Check Windows ABI layouts and COM identity. Failed calls must clear output pointers even when the caller supplied stale values.
#if defined(__linux__) || defined(HOST_LINUX)
#define METAL_DEFAULT 0
#else
#define METAL_DEFAULT 1
#endif
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d10.h"

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

// Windows' layouts (check_header.py --d3d10 --layout asserts all 81 structures; these are the ones the
// D3D10 faces translate to D3D11's).
_Static_assert(sizeof(D3D10_DEPTH_STENCIL_VIEW_DESC) == 20 && offsetof(D3D10_DEPTH_STENCIL_VIEW_DESC, Texture2D) == 8,
    "D3D10's DSV description has no Flags");
_Static_assert(sizeof(D3D10_BLEND_DESC) == 68 && offsetof(D3D10_BLEND_DESC, RenderTargetWriteMask) == 60, "D3D10_BLEND_DESC");
_Static_assert(sizeof(D3D10_QUERY_DATA_PIPELINE_STATISTICS) == 64, "eight counters");
_Static_assert(sizeof(D3D10_STATE_BLOCK_MASK) == 76, "D3D10_STATE_BLOCK_MASK");
_Static_assert(sizeof(D3D10_PASS_SHADER_DESC) == 2 * sizeof(void *), "D3D10_PASS_SHADER_DESC");
_Static_assert(D3D10_RESOURCE_MISC_SHARED_KEYEDMUTEX == 0x10 && D3D10_RESOURCE_MISC_GDI_COMPATIBLE == 0x20,
    "D3D10's misc flags, not D3D11's 0x100 and 0x200");
_Static_assert(D3D10_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP, "d3dcommon's D3D10 names");
_Static_assert(D3D10_1_SRV_DIMENSION_TEXTURECUBEARRAY == D3D11_SRV_DIMENSION_TEXTURECUBEARRAY, "d3dcommon's D3D10.1 names");
_Static_assert(D3D10_SDK_VERSION == 29 && D3D10_1_SDK_VERSION == 0x20, "SDK versions");

// A pointer a caller left in an output, which every refusal must clear.
#define STALE ((void *)(uintptr_t)0x1234)

int main(void) {
    // Interface identities: D3D10's (from Microsoft's d3d10.h) and the effects' (d3d10effect.h).
    static const IID device = { 0x9b7e4c0f, 0x342c, 0x4106, { 0xa1, 0x9f, 0x4f, 0x27, 0x04, 0xf6, 0x89, 0xf0 } };
    static const IID effect = { 0x51b0ca8b, 0xec0b, 0x4519, { 0x87, 0x0d, 0x8e, 0xe1, 0xcb, 0x50, 0x17, 0xc7 } };
    EXPECT(memcmp(&IID_ID3D10Device, &device, sizeof device) == 0);
    EXPECT(memcmp(&IID_ID3D10Effect, &effect, sizeof effect) == 0);

    // Devices (tests/d3d10/device.c makes them): 10_0 and 10_1 made on Metal and Linux's drivers, unsupported on MoltenVK; a swap
    // chain without a description invalid, the outputs cleared.
    const char *route = getenv("TEZHIP_D3D11_TARGET");
    const int metal = route ? strcmp(route, "vulkan") != 0 : METAL_DEFAULT;
#if defined(__linux__) || defined(HOST_LINUX)
    const int ten = 1;    /* drivers with geometry stages, stream output and null descriptors */
#else
    const int ten = metal;
#endif
    (void)metal;
    ID3D10Device *d10 = STALE;
    ID3D10Device1 *d101 = STALE;
    IDXGISwapChain *swapchain = STALE;
    HRESULT made = D3D10CreateDevice(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, D3D10_SDK_VERSION, &d10);
    EXPECT(ten ? made == S_OK && d10 : made == DXGI_ERROR_UNSUPPORTED && !d10);
    if (d10) d10->lpVtbl->Release(d10);
    d10 = STALE;
    EXPECT(D3D10CreateDeviceAndSwapChain(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, D3D10_SDK_VERSION, NULL, &swapchain, &d10)
        == E_INVALIDARG && !d10 && !swapchain);
    made = D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, D3D10_FEATURE_LEVEL_10_1, D3D10_1_SDK_VERSION, &d101);
    EXPECT(ten ? made == S_OK && d101 && d101->lpVtbl->GetFeatureLevel(d101) == D3D10_FEATURE_LEVEL_10_1
                 : made == DXGI_ERROR_UNSUPPORTED && !d101);
    if (d101) d101->lpVtbl->Release(d101);
    d101 = STALE;
    swapchain = STALE;
    EXPECT(D3D10CreateDeviceAndSwapChain1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, D3D10_FEATURE_LEVEL_10_1, D3D10_1_SDK_VERSION, NULL,
        &swapchain, &d101) == E_INVALIDARG && !d101 && !swapchain);

    // HLSL: never compiled by Tezhip; on Windows (and in Wine) by Windows' own compiler, through the same functions.
    static const char source[] = "float4 main() : SV_Target { return 1; }";
    ID3D10Blob *blob = STALE, *errors = STALE;
#ifdef _WIN32
    static const char effect_source[] = "float4 c; float4 ps() : SV_Target { return c; } technique10 t { pass p { SetPixelShader(CompileShader(ps_4_0, ps())); } }";
    EXPECT(D3D10CompileShader(source, sizeof source - 1, NULL, NULL, NULL, "main", "ps_4_0", 0, &blob, &errors) == S_OK && blob
        && !memcmp(blob->lpVtbl->GetBufferPointer(blob), "DXBC", 4) && blob->lpVtbl->GetBufferSize(blob) > 32);
    ID3D10Blob *text = STALE;
    EXPECT(D3D10DisassembleShader(blob->lpVtbl->GetBufferPointer(blob), blob->lpVtbl->GetBufferSize(blob), 0, NULL, &text) == S_OK && text);
    text->lpVtbl->Release(text);
    blob->lpVtbl->Release(blob);
    blob = STALE;
    EXPECT(D3D10CompileShader("nonsense", 8, NULL, NULL, NULL, "main", "ps_4_0", 0, &blob, &errors) < 0 && !blob && errors);
    errors->lpVtbl->Release(errors);
    blob = STALE;
    EXPECT(D3D10PreprocessShader(source, sizeof source - 1, NULL, NULL, NULL, &blob, NULL) == S_OK && blob);
    blob->lpVtbl->Release(blob);
    blob = STALE;
    EXPECT(D3D10CompileEffectFromMemory((void *)effect_source, sizeof effect_source - 1, NULL, NULL, NULL, 0, 0, &blob, NULL) == S_OK && blob
        && !memcmp(blob->lpVtbl->GetBufferPointer(blob), "DXBC", 4));
    blob->lpVtbl->Release(blob);
#else
    EXPECT(D3D10CompileShader(source, sizeof source - 1, NULL, NULL, NULL, "main", "ps_4_0", 0, &blob, &errors) == E_NOTIMPL && !blob && !errors);
    blob = STALE; errors = STALE;
    EXPECT(D3D10PreprocessShader(source, sizeof source - 1, NULL, NULL, NULL, &blob, &errors) == E_NOTIMPL && !blob && !errors);
    blob = STALE; errors = STALE;
    EXPECT(D3D10CompileEffectFromMemory((void *)source, sizeof source - 1, NULL, NULL, NULL, 0, 0, &blob, &errors) == E_NOTIMPL
        && !blob && !errors);
    blob = STALE;
    EXPECT(D3D10DisassembleShader(source, sizeof source, 0, NULL, &blob) == E_NOTIMPL && !blob);
    blob = STALE;
    EXPECT(D3D10GetShaderDebugInfo(source, sizeof source, &blob) == E_NOTIMPL && !blob);
#endif
    blob = STALE;
    EXPECT(D3D10DisassembleEffect(NULL, 0, &blob) == E_NOTIMPL && !blob);

    // Blobs, signatures and reflection (tests/d3d10/functions.c checks what they answer): here, refusals
    // clearing their outputs. Without a device, the profiles are Shader Model 4.0's.
    blob = STALE;
    EXPECT(D3D10CreateBlob(16, &blob) == S_OK && blob && blob->lpVtbl->GetBufferSize(blob) == 16);
    blob->lpVtbl->Release(blob);
    EXPECT(strcmp(D3D10GetVertexShaderProfile(NULL), "vs_4_0") == 0);
    EXPECT(strcmp(D3D10GetGeometryShaderProfile(NULL), "gs_4_0") == 0);
    EXPECT(strcmp(D3D10GetPixelShaderProfile(NULL), "ps_4_0") == 0);
    blob = STALE;
    EXPECT(D3D10GetInputSignatureBlob(source, sizeof source, &blob) == E_FAIL && !blob);
    blob = STALE;
    EXPECT(D3D10GetOutputSignatureBlob(source, sizeof source, &blob) == E_FAIL && !blob);
    blob = STALE;
    EXPECT(D3D10GetInputAndOutputSignatureBlob(source, sizeof source, &blob) == E_FAIL && !blob);
    ID3D10ShaderReflection *reflection = STALE;
    EXPECT(D3D10ReflectShader(source, sizeof source, &reflection) == E_INVALIDARG && !reflection);

    D3D10_STATE_BLOCK_MASK a, b, result;
    memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
    EXPECT(D3D10StateBlockMaskUnion(&a, &b, &result) == S_OK);
    EXPECT(D3D10StateBlockMaskIntersect(&a, &b, &result) == S_OK);
    EXPECT(D3D10StateBlockMaskDifference(&a, &b, &result) == S_OK);
    EXPECT(D3D10StateBlockMaskEnableCapture(&a, D3D10_DST_VS, 0, 1) == S_OK);
    EXPECT(D3D10StateBlockMaskDisableCapture(&a, D3D10_DST_VS, 0, 1) == S_OK);
    EXPECT(D3D10StateBlockMaskEnableAll(&a) == S_OK && D3D10StateBlockMaskDisableAll(&a) == S_OK);
    EXPECT(D3D10StateBlockMaskGetSetting(&a, D3D10_DST_VS, 0) == 0);
    ID3D10StateBlock *block = STALE;
    EXPECT(D3D10CreateStateBlock(NULL, &a, &block) == E_INVALIDARG && !block);

    // Effects: without a device, D3DERR_INVALIDCALL.
    ID3D10Effect *fx = STALE;
    ID3D10EffectPool *pool = STALE;
    EXPECT(D3D10CreateEffectFromMemory((void *)source, sizeof source, 0, NULL, NULL, &fx) == (HRESULT)0x8876086c && !fx);
    EXPECT(D3D10CreateEffectPoolFromMemory((void *)source, sizeof source, 0, NULL, &pool) == (HRESULT)0x8876086c && !pool);
    printf("d3d10 entry points: ok\n");
    return 0;
}
