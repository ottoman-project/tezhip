/* Direct3D 10's other DLLs, as programs load them: d3d10_1.dll and d3d10core.dll, whose functions are d3d10.dll's, and
 * D3DX10, which is Windows' (Wine's here) and makes its effects and textures through them. */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <d3d10_1.h>
#include <stdio.h>

#define EXPECT(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

typedef HRESULT(WINAPI *CreateDevice1)(IDXGIAdapter *, D3D10_DRIVER_TYPE, HMODULE, UINT, D3D10_FEATURE_LEVEL1, UINT, ID3D10Device1 **);
typedef HRESULT(WINAPI *CoreCreateDevice)(IDXGIFactory *, IDXGIAdapter *, UINT, UINT, ID3D10Device **);
typedef HRESULT(WINAPI *CreateBlob)(SIZE_T, ID3D10Blob **);
typedef HRESULT(WINAPI *CreateEffect)(const void *, SIZE_T, const char *, const D3D10_SHADER_MACRO *, ID3D10Include *, const char *, UINT, UINT,
    ID3D10Device *, ID3D10EffectPool *, void *, ID3D10Effect **, ID3D10Blob **, HRESULT *);
typedef HRESULT(WINAPI *CreateTexture)(ID3D10Device *, const void *, SIZE_T, void *, void *, ID3D10Resource **, HRESULT *);

static const char source[] = "float4 tint; float4 vs() : SV_Position { return 0; } float4 ps() : SV_Target { return tint; }"
    "technique10 draw { pass first { SetVertexShader(CompileShader(vs_4_0, vs())); SetPixelShader(CompileShader(ps_4_0, ps())); } }";

int main(void) {
    HMODULE later = LoadLibraryW(L"d3d10_1.dll"), core = LoadLibraryW(L"d3d10core.dll"), first = GetModuleHandleW(L"d3d10.dll");
    EXPECT(later && core);
    CreateDevice1 create = (CreateDevice1)(void *)GetProcAddress(later, "D3D10CreateDevice1");
    CoreCreateDevice core_create = (CoreCreateDevice)(void *)GetProcAddress(core, "D3D10CoreCreateDevice");
    CreateBlob blob_create = (CreateBlob)(void *)GetProcAddress(later, "D3D10CreateBlob");
    first = first ? first : GetModuleHandleW(L"d3d10.dll");
    EXPECT(create && core_create && blob_create && first && (void *)blob_create == (void *)GetProcAddress(first, "D3D10CreateBlob"));
    EXPECT(!GetProcAddress(later, "D3D10CreateDevice"));

    ID3D10Device1 *device = NULL;
    ID3D10Device *plain = NULL;
    ID3D10Blob *blob = NULL;
    EXPECT(create(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, D3D10_FEATURE_LEVEL_10_1, D3D10_1_SDK_VERSION, &device) == S_OK);
    EXPECT(ID3D10Device1_GetFeatureLevel(device) == D3D10_FEATURE_LEVEL_10_1);
    EXPECT(blob_create(5, &blob) == S_OK && ID3D10Blob_GetBufferSize(blob) == 5 && ID3D10Blob_Release(blob) == 0);
    IDXGIDevice *dxgi = NULL;
    IDXGIAdapter *adapter = NULL;
    IDXGIFactory *factory = NULL;
    EXPECT(ID3D10Device1_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi) == S_OK && IDXGIDevice_GetAdapter(dxgi, &adapter) == S_OK);
    EXPECT(IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory, (void **)&factory) == S_OK);
    EXPECT(core_create(factory, adapter, 0, 0xa000, &plain) == S_OK);
    ID3D10Device_Release(plain);
    IDXGIFactory_Release(factory);
    IDXGIAdapter_Release(adapter);
    IDXGIDevice_Release(dxgi);

    HMODULE helper = LoadLibraryW(L"d3dx10_43.dll");
    EXPECT(helper);
    CreateEffect effect_create = (CreateEffect)(void *)GetProcAddress(helper, "D3DX10CreateEffectFromMemory");
    CreateTexture texture_create = (CreateTexture)(void *)GetProcAddress(helper, "D3DX10CreateTextureFromMemory");
    EXPECT(effect_create && texture_create);
    ID3D10Effect *effect = NULL;
    ID3D10Blob *errors = NULL;
    HRESULT made = effect_create(source, sizeof source - 1, NULL, NULL, NULL, "fx_4_0", 0, 0, (ID3D10Device *)device, NULL, NULL, &effect, &errors, NULL);
    if (errors) fprintf(stderr, "%s\n", (const char *)ID3D10Blob_GetBufferPointer(errors));
    EXPECT(made == S_OK && effect);
    ID3D10EffectTechnique *technique = effect->lpVtbl->GetTechniqueByName(effect, "draw");
    D3D10_TECHNIQUE_DESC desc;
    EXPECT(technique->lpVtbl->GetDesc(technique, &desc) == S_OK && !strcmp(desc.Name, "draw") && desc.Passes == 1);
    ID3D10EffectPass *pass = technique->lpVtbl->GetPassByIndex(technique, 0);
    EXPECT(pass->lpVtbl->Apply(pass, 0) == S_OK);
    ID3D10PixelShader *bound = NULL;
    ID3D10Device1_PSGetShader(device, &bound);
    EXPECT(bound);
    ID3D10PixelShader_Release(bound);
    effect->lpVtbl->Release(effect);

    /* A bitmap of 2 by 2, 24 bits a pixel. */
    static const unsigned char bitmap[70] = {'B', 'M', 70, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0, 2, 0, 0, 0, 2, 0, 0, 0, 1, 0, 24, 0, 0, 0, 0, 0, 16,
        [54] = 1, 2, 3, 4, 5, 6, 0, 0, 7, 8, 9, 10, 11, 12};
    ID3D10Resource *texture = NULL;
    EXPECT(texture_create((ID3D10Device *)device, bitmap, sizeof bitmap, NULL, NULL, &texture, NULL) == S_OK && texture);
    D3D10_TEXTURE2D_DESC size;
    ID3D10Texture2D_GetDesc((ID3D10Texture2D *)texture, &size);
    EXPECT(size.Width == 2 && size.Height == 2);
    ID3D10Resource_Release(texture);
    ID3D10Device1_ClearState(device);
    EXPECT(ID3D10Device1_Release(device) == 0);
    puts("d3d10_1 ok");
    return 0;
}
