/* Feature levels 9_1 to 9_3, on D3D11 devices and Direct3D 10.1 devices:
 * - creation: the first level of the list Tezhip offers (9_3 for D3D11CreateDevice's default list), reported by
 *   GetFeatureLevel; a list of levels Tezhip does not make is DXGI_ERROR_UNSUPPORTED;
 * - shaders: Shader Model 4.0 vertex and pixel programs carrying an Aon9 chunk alone (tests/d3d10/aon9.py's
 *   fixtures), others E_INVALIDARG; no geometry stage;
 * - format support: Direct3D 9-class formats, no buffers, gather or comparison; 32-bit indices from 9_2;
 *   CheckFeatureSupport answering as CheckFormatSupport;
 * - limits: texture and cube sizes, no arrays, no unordered access; buffers without views; anisotropy and
 *   MIRROR_ONCE from 9_2; separate alpha blending from 9_2; occlusion queries from 9_2, no pipeline statistics;
 * - a quad drawn at 9_1 with the level 9 programs, sampling a texture, read back. */
#include <tezhip/d3d10.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

struct shader { void *bytes; size_t size; };
static struct shader load(const char *path) {
    struct shader s = {NULL, 0};
    FILE *f = fopen(path, "rb");
    if (!f) return s;
    fseek(f, 0, SEEK_END);
    s.size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    s.bytes = malloc(s.size);
    if (fread(s.bytes, 1, s.size, f) != s.size) { free(s.bytes); s.bytes = NULL; }
    fclose(f);
    return s;
}

static ID3D11Device *make(const D3D_FEATURE_LEVEL *levels, UINT count, D3D_FEATURE_LEVEL *chosen, HRESULT *hr) {
    ID3D11Device *device = NULL;
    *hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, levels, count, D3D11_SDK_VERSION, &device, chosen, NULL);
    return device;
}

static ID3D11Texture2D *texture(ID3D11Device *device, UINT side, UINT slices, UINT bind, UINT misc, DXGI_FORMAT format, HRESULT *hr) {
    D3D11_TEXTURE2D_DESC desc = {side, side, 1, slices, format, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, misc};
    ID3D11Texture2D *made = NULL;
    *hr = device->lpVtbl->CreateTexture2D(device, &desc, NULL, &made);
    return made;
}

/* The checks on one 9_x device. */
static int at_level(ID3D11Device *device, D3D_FEATURE_LEVEL level, struct shader vs9, struct shader ps9, struct shader vs4, struct shader vs5) {
    HRESULT hr;
    EXPECT(device->lpVtbl->GetFeatureLevel(device) == level);

    ID3D11VertexShader *vs = (ID3D11VertexShader *)1;
    ID3D11PixelShader *ps = NULL;
    ID3D11GeometryShader *gs = (ID3D11GeometryShader *)1;
    EXPECT(device->lpVtbl->CreateVertexShader(device, vs4.bytes, vs4.size, NULL, &vs) == E_INVALIDARG && !vs);
    EXPECT(device->lpVtbl->CreateVertexShader(device, vs5.bytes, vs5.size, NULL, &vs) == E_INVALIDARG && !vs);
    EXPECT(device->lpVtbl->CreateGeometryShader(device, vs9.bytes, vs9.size, NULL, &gs) == E_INVALIDARG && !gs);
    EXPECT(device->lpVtbl->CreateVertexShader(device, vs9.bytes, vs9.size, NULL, &vs) == S_OK && vs);
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps9.bytes, ps9.size, NULL, &ps) == S_OK && ps);
    vs->lpVtbl->Release(vs);
    ps->lpVtbl->Release(ps);

    /* Format support. */
    UINT support = 0;
    EXPECT(device->lpVtbl->CheckFormatSupport(device, DXGI_FORMAT_R8G8B8A8_UNORM, &support) == S_OK);
    UINT wanted = D3D11_FORMAT_SUPPORT_TEXTURE2D | D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_BLENDABLE |
        D3D11_FORMAT_SUPPORT_DISPLAY | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE;
    EXPECT((support & wanted) == wanted);
    EXPECT(!(support & (D3D11_FORMAT_SUPPORT_BUFFER | D3D11_FORMAT_SUPPORT_SHADER_GATHER | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE_COMPARISON |
        D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW)));
    D3D11_FEATURE_DATA_FORMAT_SUPPORT feature = {DXGI_FORMAT_R8G8B8A8_UNORM, 0};
    EXPECT(device->lpVtbl->CheckFeatureSupport(device, D3D11_FEATURE_FORMAT_SUPPORT, &feature, sizeof(feature)) == S_OK &&
           feature.OutFormatSupport == support);
    EXPECT(device->lpVtbl->CheckFormatSupport(device, DXGI_FORMAT_R32_UINT, &support) == (level >= D3D_FEATURE_LEVEL_9_2 ? S_OK : E_FAIL));
    EXPECT(!!(support & D3D11_FORMAT_SUPPORT_IA_INDEX_BUFFER) == (level >= D3D_FEATURE_LEVEL_9_2));
    EXPECT(device->lpVtbl->CheckFormatSupport(device, DXGI_FORMAT_R32G32B32A32_UINT, &support) == E_FAIL && !support);
    EXPECT(device->lpVtbl->CheckFormatSupport(device, DXGI_FORMAT_R16G16B16A16_FLOAT, &support) == S_OK);
    EXPECT(!!(support & D3D11_FORMAT_SUPPORT_BLENDABLE) == (level >= D3D_FEATURE_LEVEL_9_3) && !(support & D3D11_FORMAT_SUPPORT_DISPLAY));

    /* Textures. */
    UINT side = level >= D3D_FEATURE_LEVEL_9_3 ? 4096 : 2048, cube = level >= D3D_FEATURE_LEVEL_9_3 ? 4096 : 512;
    ID3D11Texture2D *t = texture(device, side, 1, D3D11_BIND_SHADER_RESOURCE, 0, DXGI_FORMAT_R8G8B8A8_UNORM, &hr);
    EXPECT(hr == S_OK && t);
    t->lpVtbl->Release(t);
    t = texture(device, side + 1, 1, D3D11_BIND_SHADER_RESOURCE, 0, DXGI_FORMAT_R8G8B8A8_UNORM, &hr);
    EXPECT(hr == E_INVALIDARG && !t);
    t = texture(device, 16, 2, D3D11_BIND_SHADER_RESOURCE, 0, DXGI_FORMAT_R8G8B8A8_UNORM, &hr);
    EXPECT(hr == E_INVALIDARG && !t);
    t = texture(device, cube, 6, D3D11_BIND_SHADER_RESOURCE, D3D11_RESOURCE_MISC_TEXTURECUBE, DXGI_FORMAT_R8G8B8A8_UNORM, &hr);
    EXPECT(hr == S_OK && t);
    t->lpVtbl->Release(t);
    if (cube < side) {
        t = texture(device, cube * 2, 6, D3D11_BIND_SHADER_RESOURCE, D3D11_RESOURCE_MISC_TEXTURECUBE, DXGI_FORMAT_R8G8B8A8_UNORM, &hr);
        EXPECT(hr == E_INVALIDARG && !t);
    }
    t = texture(device, 16, 12, D3D11_BIND_SHADER_RESOURCE, D3D11_RESOURCE_MISC_TEXTURECUBE, DXGI_FORMAT_R8G8B8A8_UNORM, &hr);
    EXPECT(hr == E_INVALIDARG && !t);
    t = texture(device, 16, 1, D3D11_BIND_UNORDERED_ACCESS, 0, DXGI_FORMAT_R8G8B8A8_UNORM, &hr);
    EXPECT(hr == E_INVALIDARG && !t);
    t = texture(device, 16, 1, D3D11_BIND_RENDER_TARGET, 0, DXGI_FORMAT_R8G8B8A8_SNORM, &hr);
    EXPECT(hr == E_INVALIDARG && !t);
    t = texture(device, 16, 1, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, DXGI_FORMAT_R24G8_TYPELESS, &hr);
    EXPECT(hr == S_OK && t);
    t->lpVtbl->Release(t);

    /* Buffers. */
    D3D11_BUFFER_DESC buffer_desc = {256, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    ID3D11Buffer *buffer = NULL;
    EXPECT(device->lpVtbl->CreateBuffer(device, &buffer_desc, NULL, &buffer) == S_OK && buffer);
    buffer->lpVtbl->Release(buffer);
    buffer_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    buffer = (ID3D11Buffer *)1;
    EXPECT(device->lpVtbl->CreateBuffer(device, &buffer_desc, NULL, &buffer) == E_INVALIDARG && !buffer);

    /* Samplers. */
    D3D11_SAMPLER_DESC sampler_desc;
    memset(&sampler_desc, 0, sizeof(sampler_desc));
    sampler_desc.Filter = D3D11_FILTER_ANISOTROPIC;
    sampler_desc.AddressU = sampler_desc.AddressV = sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sampler_desc.MaxAnisotropy = 4;
    sampler_desc.MaxLOD = 1000.0f;
    ID3D11SamplerState *sampler = NULL;
    EXPECT(device->lpVtbl->CreateSamplerState(device, &sampler_desc, &sampler) == (level >= D3D_FEATURE_LEVEL_9_2 ? S_OK : E_INVALIDARG));
    if (sampler) sampler->lpVtbl->Release(sampler);
    sampler_desc.MaxAnisotropy = 2;
    sampler_desc.AddressU = D3D11_TEXTURE_ADDRESS_MIRROR_ONCE;
    sampler = NULL;
    EXPECT(device->lpVtbl->CreateSamplerState(device, &sampler_desc, &sampler) == (level >= D3D_FEATURE_LEVEL_9_2 ? S_OK : E_INVALIDARG));
    if (sampler) sampler->lpVtbl->Release(sampler);

    /* Blending: separate alpha from 9_2; alpha following colour (SRC_COLOR's alpha is SRC_ALPHA) everywhere. */
    D3D11_BLEND_DESC blend_desc;
    memset(&blend_desc, 0, sizeof(blend_desc));
    D3D11_RENDER_TARGET_BLEND_DESC *rt = &blend_desc.RenderTarget[0];
    rt->BlendEnable = 1;
    rt->SrcBlend = D3D11_BLEND_SRC_COLOR;
    rt->DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    rt->SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
    rt->DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    rt->BlendOp = rt->BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt->RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11BlendState *blend = NULL;
    EXPECT(device->lpVtbl->CreateBlendState(device, &blend_desc, &blend) == S_OK && blend);
    blend->lpVtbl->Release(blend);
    rt->SrcBlendAlpha = D3D11_BLEND_ONE;
    blend = NULL;
    EXPECT(device->lpVtbl->CreateBlendState(device, &blend_desc, &blend) == (level >= D3D_FEATURE_LEVEL_9_2 ? S_OK : E_INVALIDARG));
    if (blend) blend->lpVtbl->Release(blend);

    /* Queries. */
    D3D11_QUERY_DESC query_desc = {D3D11_QUERY_EVENT, 0};
    ID3D11Query *query = NULL;
    EXPECT(device->lpVtbl->CreateQuery(device, &query_desc, &query) == S_OK && query);
    query->lpVtbl->Release(query);
    query_desc.Query = D3D11_QUERY_OCCLUSION;
    query = NULL;
    EXPECT(device->lpVtbl->CreateQuery(device, &query_desc, &query) == (level >= D3D_FEATURE_LEVEL_9_2 ? S_OK : E_INVALIDARG));
    if (query) query->lpVtbl->Release(query);
    query_desc.Query = D3D11_QUERY_PIPELINE_STATISTICS;
    query = (ID3D11Query *)1;
    EXPECT(device->lpVtbl->CreateQuery(device, &query_desc, &query) == E_INVALIDARG && !query);
    return 0;
}

/* A quad at 9_1 through the level 9 programs: tests/scene/tile.hlsl samples its texture, here one colour. */
static int draw_at_9_1(ID3D11Device *device, struct shader vs9, struct shader ps9) {
    ID3D11DeviceContext *context = NULL;
    device->lpVtbl->GetImmediateContext(device, &context);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, vs9.bytes, vs9.size, NULL, &vs) == S_OK);
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps9.bytes, ps9.size, NULL, &ps) == S_OK);
    D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    ID3D11InputLayout *layout = NULL;
    EXPECT(device->lpVtbl->CreateInputLayout(device, &element, 1, vs9.bytes, vs9.size, &layout) == S_OK);
    /* tile.hlsl flips y: this strip is clockwise, front-facing, after it. */
    static const float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
    D3D11_BUFFER_DESC buffer_desc = {sizeof(quad), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA vertices = {quad, 0, 0};
    ID3D11Buffer *buffer = NULL;
    EXPECT(device->lpVtbl->CreateBuffer(device, &buffer_desc, &vertices, &buffer) == S_OK);
    static const unsigned int texel = 0xff20c040;
    D3D11_TEXTURE2D_DESC desc = {1, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_SUBRESOURCE_DATA texels = {&texel, 4, 0};
    ID3D11Texture2D *source = NULL, *target = NULL, *staging = NULL;
    EXPECT(device->lpVtbl->CreateTexture2D(device, &desc, &texels, &source) == S_OK);
    ID3D11ShaderResourceView *view = NULL;
    EXPECT(device->lpVtbl->CreateShaderResourceView(device, (ID3D11Resource *)source, NULL, &view) == S_OK);
    D3D11_SAMPLER_DESC sampler_desc;
    memset(&sampler_desc, 0, sizeof(sampler_desc));
    sampler_desc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sampler_desc.AddressU = sampler_desc.AddressV = sampler_desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler_desc.MaxLOD = 1000.0f;
    ID3D11SamplerState *sampler = NULL;
    EXPECT(device->lpVtbl->CreateSamplerState(device, &sampler_desc, &sampler) == S_OK);
    desc.Width = desc.Height = 8;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    EXPECT(device->lpVtbl->CreateTexture2D(device, &desc, NULL, &target) == S_OK);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(device->lpVtbl->CreateRenderTargetView(device, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(device->lpVtbl->CreateTexture2D(device, &desc, NULL, &staging) == S_OK);

    const float black[4] = {0, 0, 0, 0};
    context->lpVtbl->ClearRenderTargetView(context, rtv, black);
    UINT stride = 8, offset = 0;
    D3D11_VIEWPORT viewport = {0, 0, 8, 8, 0, 1};
    context->lpVtbl->IASetInputLayout(context, layout);
    context->lpVtbl->IASetVertexBuffers(context, 0, 1, &buffer, &stride, &offset);
    context->lpVtbl->IASetPrimitiveTopology(context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    context->lpVtbl->VSSetShader(context, vs, NULL, 0);
    context->lpVtbl->PSSetShader(context, ps, NULL, 0);
    context->lpVtbl->PSSetShaderResources(context, 0, 1, &view);
    context->lpVtbl->PSSetSamplers(context, 0, 1, &sampler);
    context->lpVtbl->RSSetViewports(context, 1, &viewport);
    context->lpVtbl->OMSetRenderTargets(context, 1, &rtv, NULL);
    context->lpVtbl->Draw(context, 4, 0);
    context->lpVtbl->CopyResource(context, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(context->lpVtbl->Map(context, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    unsigned int corner = ((const unsigned int *)mapped.pData)[0];
    unsigned int centre = ((const unsigned int *)((const char *)mapped.pData + 4 * mapped.RowPitch))[4];
    context->lpVtbl->Unmap(context, (ID3D11Resource *)staging, 0);
    if (corner != texel || centre != texel) fprintf(stderr, "drew %08x and %08x, wanted %08x\n", corner, centre, texel);
    EXPECT(corner == texel && centre == texel);

    context->lpVtbl->ClearState(context);
    staging->lpVtbl->Release(staging);
    rtv->lpVtbl->Release(rtv);
    target->lpVtbl->Release(target);
    sampler->lpVtbl->Release(sampler);
    view->lpVtbl->Release(view);
    source->lpVtbl->Release(source);
    buffer->lpVtbl->Release(buffer);
    layout->lpVtbl->Release(layout);
    ps->lpVtbl->Release(ps);
    vs->lpVtbl->Release(vs);
    context->lpVtbl->Release(context);
    return 0;
}

int main(void) {
    struct shader vs9 = load("tests/d3d10/tile_l9.vert.dxbc"), ps9 = load("tests/d3d10/tile_l9.frag.dxbc");
    struct shader vs4 = load("tests/d3d10/tile.vert.dxbc"), vs5 = load("tests/scene/tile.vert.dxbc");
    EXPECT(vs9.bytes && ps9.bytes && vs4.bytes && vs5.bytes);

    /* Creation. */
    HRESULT hr;
    D3D_FEATURE_LEVEL chosen = 0;
    /* The default list's first level Tezhip makes: 11_0 on Metal and Linux's
     * drivers, 9_3 on MoltenVK. */
    const char *route = getenv("TEZHIP_D3D11_TARGET");
    const int metal = !route || strcmp(route, "vulkan") != 0;
#if defined(__linux__) || defined(HOST_LINUX)
    const int ten = 1;    /* drivers with geometry stages, stream output and null descriptors */
#else
    const int ten = metal;
#endif
    (void)metal;
    ID3D11Device *device = make(NULL, 0, &chosen, &hr);
    EXPECT(hr == S_OK && device && chosen == (ten ? D3D_FEATURE_LEVEL_11_0 : D3D_FEATURE_LEVEL_9_3));
    EXPECT(device->lpVtbl->Release(device) == 0);
    const D3D_FEATURE_LEVEL first_9_1[] = {D3D_FEATURE_LEVEL_9_1, D3D_FEATURE_LEVEL_9_3};
    device = make(first_9_1, 2, &chosen, &hr);
    EXPECT(hr == S_OK && chosen == D3D_FEATURE_LEVEL_9_1);
    EXPECT(device->lpVtbl->Release(device) == 0);
    /* 10_0 first: made on Metal and Linux's drivers; on MoltenVK the next level, or none alone. */
    const D3D_FEATURE_LEVEL then_9_2[] = {D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_2};
    device = make(then_9_2, 2, &chosen, &hr);
    EXPECT(hr == S_OK && chosen == (ten ? D3D_FEATURE_LEVEL_10_0 : D3D_FEATURE_LEVEL_9_2));
    EXPECT(device->lpVtbl->Release(device) == 0);
    const D3D_FEATURE_LEVEL only_10_0[] = {D3D_FEATURE_LEVEL_10_0};
    device = make(only_10_0, 1, &chosen, &hr);
    EXPECT(ten ? hr == S_OK && chosen == D3D_FEATURE_LEVEL_10_0 : hr == DXGI_ERROR_UNSUPPORTED && !device);
    if (device) EXPECT(device->lpVtbl->Release(device) == 0);
    const D3D_FEATURE_LEVEL tezhip = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    device = make(&tezhip, 1, &chosen, &hr);
    EXPECT(hr == S_OK && chosen == tezhip);
    /* The private level stands for 11_0: Shader Model 5, without Aon9. */
    ID3D11VertexShader *vs = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, vs5.bytes, vs5.size, NULL, &vs) == S_OK);
    vs->lpVtbl->Release(vs);
    EXPECT(device->lpVtbl->Release(device) == 0);

    /* Each 9_x level. */
    static const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_9_1, D3D_FEATURE_LEVEL_9_2, D3D_FEATURE_LEVEL_9_3};
    for (int i = 0; i < 3; ++i) {
        device = make(&levels[i], 1, &chosen, &hr);
        EXPECT(hr == S_OK && chosen == levels[i]);
        if (at_level(device, levels[i], vs9, ps9, vs4, vs5)) return 1;
        if (i == 0 && draw_at_9_1(device, vs9, ps9)) return 1;
        EXPECT(device->lpVtbl->Release(device) == 0);
    }

    /* Direct3D 10.1 at 9_1: reported by both devices; Shader Model 4.0 with Aon9 alone. */
    ID3D10Device1 *d = NULL;
    EXPECT(D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, D3D10_FEATURE_LEVEL_9_1, D3D10_1_SDK_VERSION, &d) == S_OK);
    EXPECT(d->lpVtbl->GetFeatureLevel(d) == D3D10_FEATURE_LEVEL_9_1);
    ID3D11Device *d11 = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_ID3D11Device, (void **)&d11) == S_OK);
    EXPECT(d11->lpVtbl->GetFeatureLevel(d11) == D3D_FEATURE_LEVEL_9_1);
    d11->lpVtbl->Release(d11);
    ID3D10VertexShader *vs10 = (ID3D10VertexShader *)1;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs4.bytes, vs4.size, &vs10) == E_INVALIDARG && !vs10);
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs9.bytes, vs9.size, &vs10) == S_OK && vs10);
    vs10->lpVtbl->Release(vs10);
    UINT support = 0;
    EXPECT(d->lpVtbl->CheckFormatSupport(d, DXGI_FORMAT_R8G8B8A8_UNORM, &support) == S_OK);
    EXPECT(!(support & (D3D10_FORMAT_SUPPORT_BUFFER | D3D10_FORMAT_SUPPORT_SHADER_GATHER)));
    EXPECT(d->lpVtbl->Release(d) == 0);

    free(vs9.bytes); free(ps9.bytes); free(vs4.bytes); free(vs5.bytes);
    printf("feature levels 9_1 to 9_3: passed\n");
    return 0;
}
