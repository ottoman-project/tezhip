// Tezhip's D3D10 header in C++ (tools/com_cxx.py): the interfaces as classes laid out as d3d10.dll's
// objects are (the effect variables deriving from ID3D10EffectVariable, the six Microsoft declares
// without IsValid keeping it as slot 0), IIDs by reference and __uuidof, and the entry points callable.
#ifdef __linux__
#define METAL_DEFAULT 0
#else
#define METAL_DEFAULT 1
#endif
#include <tezhip/d3d10.h>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                               \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

// The classes' hierarchy follows the C vtables' bases.
static_assert(std::is_base_of<ID3D10EffectVariable, ID3D10EffectConstantBuffer>::value, "constant buffers are variables");
static_assert(std::is_base_of<ID3D10EffectVariable, ID3D10EffectSamplerVariable>::value, "sampler variables are variables");
static_assert(std::is_base_of<ID3D10Device, ID3D10Device1>::value && std::is_base_of<IUnknown, ID3D10Device>::value, "devices");
static_assert(std::is_base_of<ID3D10Query, ID3D10Predicate>::value && std::is_base_of<ID3D10Resource, ID3D10Texture2D>::value, "children");
static_assert(!std::is_base_of<IUnknown, ID3D10EffectType>::value && !std::is_base_of<IUnknown, ID3D10ShaderReflectionType>::value,
    "the effect and reflection types are no COM objects");

// A class whose vtable is the C one: a C++ object of it is called through the C vtable's slots.
struct Variable final : ID3D10EffectSamplerVariable {
    BOOL STDMETHODCALLTYPE IsValid() override { return 1; }
    ID3D10EffectType *STDMETHODCALLTYPE GetType() override { return nullptr; }
    HRESULT STDMETHODCALLTYPE GetDesc(D3D10_EFFECT_VARIABLE_DESC *) override { return E_NOTIMPL; }
    ID3D10EffectVariable *STDMETHODCALLTYPE GetAnnotationByIndex(UINT) override { return nullptr; }
    ID3D10EffectVariable *STDMETHODCALLTYPE GetAnnotationByName(LPCSTR) override { return nullptr; }
    ID3D10EffectVariable *STDMETHODCALLTYPE GetMemberByIndex(UINT) override { return nullptr; }
    ID3D10EffectVariable *STDMETHODCALLTYPE GetMemberByName(LPCSTR) override { return nullptr; }
    ID3D10EffectVariable *STDMETHODCALLTYPE GetMemberBySemantic(LPCSTR) override { return nullptr; }
    ID3D10EffectVariable *STDMETHODCALLTYPE GetElement(UINT) override { return nullptr; }
    ID3D10EffectConstantBuffer *STDMETHODCALLTYPE GetParentConstantBuffer() override { return nullptr; }
    ID3D10EffectScalarVariable *STDMETHODCALLTYPE AsScalar() override { return nullptr; }
    ID3D10EffectVectorVariable *STDMETHODCALLTYPE AsVector() override { return nullptr; }
    ID3D10EffectMatrixVariable *STDMETHODCALLTYPE AsMatrix() override { return nullptr; }
    ID3D10EffectStringVariable *STDMETHODCALLTYPE AsString() override { return nullptr; }
    ID3D10EffectShaderResourceVariable *STDMETHODCALLTYPE AsShaderResource() override { return nullptr; }
    ID3D10EffectRenderTargetViewVariable *STDMETHODCALLTYPE AsRenderTargetView() override { return nullptr; }
    ID3D10EffectDepthStencilViewVariable *STDMETHODCALLTYPE AsDepthStencilView() override { return nullptr; }
    ID3D10EffectConstantBuffer *STDMETHODCALLTYPE AsConstantBuffer() override { return nullptr; }
    ID3D10EffectShaderVariable *STDMETHODCALLTYPE AsShader() override { return nullptr; }
    ID3D10EffectBlendVariable *STDMETHODCALLTYPE AsBlend() override { return nullptr; }
    ID3D10EffectDepthStencilVariable *STDMETHODCALLTYPE AsDepthStencil() override { return nullptr; }
    ID3D10EffectRasterizerVariable *STDMETHODCALLTYPE AsRasterizer() override { return nullptr; }
    ID3D10EffectSamplerVariable *STDMETHODCALLTYPE AsSampler() override { return this; }
    HRESULT STDMETHODCALLTYPE SetRawValue(void *, UINT, UINT) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetRawValue(void *, UINT, UINT) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetSampler(UINT, ID3D10SamplerState **) override { return S_FALSE; }
    HRESULT STDMETHODCALLTYPE GetBackingStore(UINT, D3D10_SAMPLER_DESC *) override { return E_NOTIMPL; }
};

int main() {
    EXPECT(&__uuidof(ID3D10Device1) == &IID_ID3D10Device1);
    EXPECT(&__uuidof(ID3D10Blob) == &IID_ID3D10Blob && &IID_ID3DBlob == &IID_ID3D10Blob);

    // The C++ object called through the C vtable: IsValid at slot 0, AsSampler at slot 22, GetSampler at 25.
    Variable variable;
    ID3D10EffectVariable *base = &variable;
    struct Raw { const ID3D10EffectSamplerVariableVtbl *lpVtbl; };
    const ID3D10EffectSamplerVariableVtbl *vtbl = reinterpret_cast<Raw *>(base)->lpVtbl;
    auto *c = reinterpret_cast<::ID3D10EffectSamplerVariable *>(base);
    EXPECT(vtbl->IsValid(c) == 1);
    EXPECT(vtbl->AsSampler(c) == c);
    EXPECT(vtbl->GetSampler(c, 0, nullptr) == S_FALSE);
    EXPECT(offsetof(ID3D10EffectSamplerVariableVtbl, AsSampler) == 22 * sizeof(void *));
    EXPECT(offsetof(ID3D10EffectSamplerVariableVtbl, GetSampler) == 25 * sizeof(void *));

    // The entry points from C++.
    // 10_1 on Metal and Linux's drivers, unsupported on MoltenVK.
    const char *route = std::getenv("TEZHIP_D3D11_TARGET");
#ifdef __linux__
    const bool ten = true;
    (void)route;
#else
    const bool ten = route ? std::strcmp(route, "vulkan") != 0 : METAL_DEFAULT;
#endif
    ID3D10Device1 *device = nullptr;
    HRESULT made = D3D10CreateDevice1(nullptr, D3D10_DRIVER_TYPE_HARDWARE, nullptr, 0, D3D10_FEATURE_LEVEL_10_1, D3D10_1_SDK_VERSION, &device);
    EXPECT(ten ? made == S_OK && device && device->GetFeatureLevel() == D3D10_FEATURE_LEVEL_10_1
                 : made == DXGI_ERROR_UNSUPPORTED && !device);
    if (device) device->Release();
    std::printf("d3d10 C++ header: ok\n");
    return 0;
}
