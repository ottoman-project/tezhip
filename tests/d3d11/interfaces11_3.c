/* Direct3D 11.2 to 11.4's interfaces: both targets.
 * - The device answers ID3D11Device2 to 5 and its contexts ID3D11DeviceContext2 to 4 (fences: tests/d3d11/fences.c);
 *   GetImmediateContext2 and 3 give the immediate context, CreateDeferredContext2 and 3 deferred ones.
 * - Objects made the D3D11.0 way answer their D3D11.3 interfaces; Device3's make them from D3D11.3 descriptions:
 *   textures of the UNDEFINED layout alone, rasterizer states without conservative rasterization, views of plane 0,
 *   queries of a context type GetDesc1 gives back.
 * - CheckFeatureSupport's data past D3D11_OPTIONS answer what Tezhip does; wrong sizes are refused.
 * - DEFAULT UAV buffers with CPU access (D3D11.2's MapOnDefaultBuffers) map WRITE and READ, a GPU copy between two read
 *   back; other DEFAULT buffers with CPU access are refused.
 * - Context2's tiled methods refuse (no tiled resources yet) and GetResourceTiling gives nothing; annotations are off.
 * - Context3's Flush1 signals its event (through tezhip_dxgi_set_event_signal's function); Device4's removal event is
 *   registered and unregistered without being signaled. */
#define INITGUID
#include <tezhip/d3d11.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__) || defined(HOST_LINUX)
#define CONSERVATIVE_TIER D3D11_CONSERVATIVE_RASTERIZATION_TIER_2
#else
#define CONSERVATIVE_TIER D3D11_CONSERVATIVE_RASTERIZATION_TIER_1
#endif
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

static int signaled[4];
static HRESULT signal_event(HANDLE event) {
    int k = (int)(intptr_t)event;
    if (k >= 1 && k <= 3) signaled[k]++;
    return S_OK;
}

static int answers(IUnknown *object, REFIID iid) {
    void *out = NULL;
    HRESULT hr = object->lpVtbl->QueryInterface(object, iid, &out);
    if (SUCCEEDED(hr)) ((IUnknown *)out)->lpVtbl->Release((IUnknown *)out);
    return SUCCEEDED(hr);
}

int main(void) {
    /* libtezhip_dxgi, loaded with libtezhip_d3d11, holds the function events are signaled with. */
    void (*set_signal)(HRESULT (*)(HANDLE)) = (void (*)(HRESULT (*)(HANDLE)))dlsym(RTLD_DEFAULT, "tezhip_dxgi_set_event_signal");
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    ID3D11DeviceContext *ctx = NULL;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    set_signal = (void (*)(HRESULT (*)(HANDLE)))dlsym(RTLD_DEFAULT, "tezhip_dxgi_set_event_signal");
    EXPECT(set_signal);
    set_signal(signal_event);

    /* Interfaces. */
    EXPECT(answers((IUnknown *)d, &IID_ID3D11Device2) && answers((IUnknown *)d, &IID_ID3D11Device3) && answers((IUnknown *)d, &IID_ID3D11Device4));
    EXPECT(answers((IUnknown *)d, &IID_ID3D11Device5));
    EXPECT(answers((IUnknown *)ctx, &IID_ID3D11DeviceContext2) && answers((IUnknown *)ctx, &IID_ID3D11DeviceContext3));
    EXPECT(answers((IUnknown *)ctx, &IID_ID3D11DeviceContext4));
    ID3D11Device3 *d3 = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_ID3D11Device3, (void **)&d3) == S_OK && (void *)d3 == (void *)d);
    ID3D11DeviceContext2 *c2 = NULL;
    ID3D11DeviceContext3 *c3 = NULL;
    d3->lpVtbl->GetImmediateContext2(d3, &c2);
    d3->lpVtbl->GetImmediateContext3(d3, &c3);
    EXPECT((void *)c2 == (void *)ctx && (void *)c3 == (void *)ctx);
    c2->lpVtbl->Release(c2);
    ID3D11DeviceContext3 *deferred = NULL;
    EXPECT(d3->lpVtbl->CreateDeferredContext3(d3, 0, &deferred) == S_OK && deferred);
    EXPECT(deferred->lpVtbl->GetType(deferred) == D3D11_DEVICE_CONTEXT_DEFERRED);
    EXPECT(answers((IUnknown *)deferred, &IID_ID3D11DeviceContext2) && answers((IUnknown *)deferred, &IID_ID3D11DeviceContext4));
    deferred->lpVtbl->Release(deferred);

    /* Textures. */
    D3D11_TEXTURE2D_DESC1 td = {.Width = 8, .Height = 4, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT,
                                .BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS,
                                .TextureLayout = D3D11_TEXTURE_LAYOUT_ROW_MAJOR};
    ID3D11Texture2D1 *t = NULL;
    EXPECT(d3->lpVtbl->CreateTexture2D1(d3, &td, NULL, &t) == E_INVALIDARG && !t);
    td.TextureLayout = D3D11_TEXTURE_LAYOUT_64K_STANDARD_SWIZZLE;
    EXPECT(d3->lpVtbl->CreateTexture2D1(d3, &td, NULL, &t) == E_INVALIDARG && !t);
    td.TextureLayout = D3D11_TEXTURE_LAYOUT_UNDEFINED;
    EXPECT(d3->lpVtbl->CreateTexture2D1(d3, &td, NULL, &t) == S_OK && t);
    D3D11_TEXTURE2D_DESC1 got = {0};
    t->lpVtbl->GetDesc1(t, &got);
    EXPECT(got.Width == 8 && got.Height == 4 && got.Format == DXGI_FORMAT_R8G8B8A8_UNORM && got.TextureLayout == D3D11_TEXTURE_LAYOUT_UNDEFINED);
    D3D11_TEXTURE2D_DESC plain = {.Width = 4, .Height = 4, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                  .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
    ID3D11Texture2D *old = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &plain, NULL, &old) == S_OK && answers((IUnknown *)old, &IID_ID3D11Texture2D1));
    old->lpVtbl->Release(old);
    D3D11_TEXTURE3D_DESC1 vd = {.Width = 4, .Height = 4, .Depth = 2, .MipLevels = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
                                .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
    ID3D11Texture3D1 *volume = NULL;
    EXPECT(d3->lpVtbl->CreateTexture3D1(d3, &vd, NULL, &volume) == S_OK);
    D3D11_TEXTURE3D_DESC1 vgot = {0};
    volume->lpVtbl->GetDesc1(volume, &vgot);
    EXPECT(vgot.Depth == 2 && vgot.TextureLayout == D3D11_TEXTURE_LAYOUT_UNDEFINED);
    volume->lpVtbl->Release(volume);

    /* Views of plane 0. */
    D3D11_SHADER_RESOURCE_VIEW_DESC1 sd = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D,
                                           .Texture2D = {0, 1, 1}};
    ID3D11ShaderResourceView1 *srv = NULL;
    EXPECT(d3->lpVtbl->CreateShaderResourceView1(d3, (ID3D11Resource *)t, &sd, &srv) == E_INVALIDARG && !srv);
    sd.Texture2D.PlaneSlice = 0;
    EXPECT(d3->lpVtbl->CreateShaderResourceView1(d3, (ID3D11Resource *)t, &sd, &srv) == S_OK && srv);
    D3D11_SHADER_RESOURCE_VIEW_DESC1 sgot;
    memset(&sgot, 0xab, sizeof sgot);
    srv->lpVtbl->GetDesc1(srv, &sgot);
    EXPECT(sgot.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D && sgot.Texture2D.MipLevels == 1 && sgot.Texture2D.PlaneSlice == 0);
    srv->lpVtbl->Release(srv);
    D3D11_RENDER_TARGET_VIEW_DESC1 rd = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D, .Texture2D = {0, 2}};
    ID3D11RenderTargetView1 *rtv = NULL;
    EXPECT(d3->lpVtbl->CreateRenderTargetView1(d3, (ID3D11Resource *)t, &rd, &rtv) == E_INVALIDARG && !rtv);
    EXPECT(d3->lpVtbl->CreateRenderTargetView1(d3, (ID3D11Resource *)t, NULL, &rtv) == S_OK && rtv);
    D3D11_RENDER_TARGET_VIEW_DESC1 rgot;
    rtv->lpVtbl->GetDesc1(rtv, &rgot);
    EXPECT(rgot.ViewDimension == D3D11_RTV_DIMENSION_TEXTURE2D && rgot.Texture2D.PlaneSlice == 0);
    rtv->lpVtbl->Release(rtv);
    D3D11_UNORDERED_ACCESS_VIEW_DESC1 ud = {.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D,
                                            .Texture2D = {0, 0}};
    ID3D11UnorderedAccessView1 *uav = NULL;
    EXPECT(d3->lpVtbl->CreateUnorderedAccessView1(d3, (ID3D11Resource *)t, &ud, &uav) == S_OK && uav);
    EXPECT(answers((IUnknown *)uav, &IID_ID3D11UnorderedAccessView));
    uav->lpVtbl->Release(uav);
    t->lpVtbl->Release(t);

    /* Rasterizer states and queries: conservative rasterization (tier 1) on Metal (tests/d3d11/forced.c),
     * none on host Vulkan. */
    const char *where = getenv("TEZHIP_D3D11_TARGET");
#if defined(__linux__) || defined(HOST_LINUX)
    const int native = 1;
    (void)where;
#else
    const int native = !where || strcmp(where, "vulkan");    /* Metal; MoltenVK has none */
#endif
    D3D11_RASTERIZER_DESC2 raster = {.FillMode = D3D11_FILL_SOLID, .CullMode = D3D11_CULL_BACK, .DepthClipEnable = 1,
                                     .ConservativeRaster = D3D11_CONSERVATIVE_RASTERIZATION_MODE_ON};
    ID3D11RasterizerState2 *rs = NULL;
    EXPECT(d3->lpVtbl->CreateRasterizerState2(d3, &raster, &rs) == (native ? S_OK : E_INVALIDARG) && !rs == !native);
    if (rs) {
        D3D11_RASTERIZER_DESC2 on = {0};
        rs->lpVtbl->GetDesc2(rs, &on);
        EXPECT(on.ConservativeRaster == D3D11_CONSERVATIVE_RASTERIZATION_MODE_ON);
        rs->lpVtbl->Release(rs);
        rs = NULL;
    }
    raster.ConservativeRaster = D3D11_CONSERVATIVE_RASTERIZATION_MODE_OFF;
    EXPECT(d3->lpVtbl->CreateRasterizerState2(d3, &raster, &rs) == S_OK && rs);
    D3D11_RASTERIZER_DESC2 rsgot = {0};
    rs->lpVtbl->GetDesc2(rs, &rsgot);
    EXPECT(rsgot.CullMode == D3D11_CULL_BACK && rsgot.DepthClipEnable && rsgot.ConservativeRaster == D3D11_CONSERVATIVE_RASTERIZATION_MODE_OFF);
    rs->lpVtbl->Release(rs);
    D3D11_QUERY_DESC1 qd = {D3D11_QUERY_EVENT, 0, (D3D11_CONTEXT_TYPE)5};
    ID3D11Query1 *q = NULL;
    EXPECT(d3->lpVtbl->CreateQuery1(d3, &qd, &q) == E_INVALIDARG && !q);
    qd.ContextType = D3D11_CONTEXT_TYPE_COPY;
    EXPECT(d3->lpVtbl->CreateQuery1(d3, &qd, &q) == S_OK && q);
    D3D11_QUERY_DESC1 qgot = {0};
    q->lpVtbl->GetDesc1(q, &qgot);
    EXPECT(qgot.Query == D3D11_QUERY_EVENT && qgot.ContextType == D3D11_CONTEXT_TYPE_COPY);
    q->lpVtbl->Release(q);

    D3D11_FEATURE_DATA_D3D11_OPTIONS2 o2;
    memset(&o2, 0xab, sizeof o2);
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS2, &o2, sizeof o2) == S_OK);
    /* ROVs and typed UAV loads of the additional formats on Metal. */
#if !defined(__linux__) && !defined(HOST_LINUX)
    EXPECT(o2.UnifiedMemoryArchitecture);    /* a discrete GPU's is not */
#endif
    EXPECT(!o2.MapOnDefaultTextures && !o2.StandardSwizzle && !o2.ROVsSupported == !native &&
           !o2.TypedUAVLoadAdditionalFormats == !native &&
           o2.ConservativeRasterizationTier == (native ? CONSERVATIVE_TIER : D3D11_CONSERVATIVE_RASTERIZATION_NOT_SUPPORTED));
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS2, &o2, sizeof o2 - 4) == E_INVALIDARG);
    D3D11_FEATURE_DATA_SHADER_CACHE cache = {0};
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_SHADER_CACHE, &cache, sizeof cache) == S_OK &&
           cache.SupportFlags == D3D11_SHADER_CACHE_SUPPORT_AUTOMATIC_INPROC_CACHE);
    D3D11_FEATURE_DATA_GPU_VIRTUAL_ADDRESS_SUPPORT va = {0};
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_GPU_VIRTUAL_ADDRESS_SUPPORT, &va, sizeof va) == S_OK &&
           va.MaxGPUVirtualAddressBitsPerResource == 40 && va.MaxGPUVirtualAddressBitsPerProcess == 40);
    D3D11_FEATURE_DATA_D3D9_OPTIONS1 nine = {0};
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D9_OPTIONS1, &nine, sizeof nine) == S_OK && nine.FullNonPow2TextureSupported);
    D3D11_FEATURE_DATA_DISPLAYABLE displayable = {1, D3D11_SHARED_RESOURCE_TIER_3};
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_DISPLAYABLE, &displayable, sizeof displayable) == S_OK &&
           !displayable.DisplayableTexture && displayable.SharedResourceTier == D3D11_SHARED_RESOURCE_TIER_0);
    D3D11_FEATURE_DATA_D3D11_OPTIONS6 six = {1};
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS6, &six, sizeof six) == S_OK && !six.ShaderAccessRestrictedResourceTier);
    ID3D11Device2 *d2 = (ID3D11Device2 *)d3;
    UINT levels = 7;
    EXPECT(d2->lpVtbl->CheckMultisampleQualityLevels1(d2, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 0, &levels) == S_OK && levels == 1);
    EXPECT(d2->lpVtbl->CheckMultisampleQualityLevels1(d2, DXGI_FORMAT_R8G8B8A8_UNORM, 4, D3D11_CHECK_MULTISAMPLE_QUALITY_LEVELS_TILED_RESOURCE,
                                                      &levels) == S_OK && levels == 0);

    /* DEFAULT buffers the CPU maps (D3D11.2): written through Map, copied on the GPU, read back through Map. */
    D3D11_FEATURE_DATA_D3D11_OPTIONS1 o1 = {0};
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS1, &o1, sizeof o1) == S_OK && o1.MapOnDefaultBuffers &&
           (o1.TiledResourcesTier == D3D11_TILED_RESOURCES_NOT_SUPPORTED || (o1.TiledResourcesTier == D3D11_TILED_RESOURCES_TIER_2 && o1.MinMaxFiltering)));
    {
        D3D11_BUFFER_DESC md = {.ByteWidth = 256, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_UNORDERED_ACCESS,
                                .CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE};
        ID3D11Buffer *from = NULL, *to = NULL, *wrong = NULL;
        EXPECT(d->lpVtbl->CreateBuffer(d, &md, NULL, &from) == S_OK && d->lpVtbl->CreateBuffer(d, &md, NULL, &to) == S_OK);
        md.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        EXPECT(d->lpVtbl->CreateBuffer(d, &md, NULL, &wrong) == E_INVALIDARG && !wrong);
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)from, 0, D3D11_MAP_WRITE, 0, &mapped) == S_OK);
        for (unsigned k = 0; k < 64; k++) ((unsigned *)mapped.pData)[k] = 0x1000 + k;
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)from, 0);
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)from, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == E_INVALIDARG);
        ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)to, (ID3D11Resource *)from);
        EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)to, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        for (unsigned k = 0; k < 64; k++) EXPECT(((const unsigned *)mapped.pData)[k] == 0x1000 + k);
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)to, 0);
        from->lpVtbl->Release(from);
        to->lpVtbl->Release(to);
    }

    /* Context2 and 3. */
    EXPECT(!c3->lpVtbl->IsAnnotationEnabled(c3));
    c3->lpVtbl->BeginEventInt(c3, (const WCHAR *)u"tezhip", 1);
    c3->lpVtbl->SetMarkerInt(c3, (const WCHAR *)u"tezhip", 2);
    c3->lpVtbl->EndEvent(c3);
    D3D11_TILED_RESOURCE_COORDINATE start = {0};
    D3D11_TILE_REGION_SIZE size = {1, 0, 0, 0, 0};
    ID3D11Buffer *buffer = NULL;
    D3D11_BUFFER_DESC bd = {.ByteWidth = 65536, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &buffer) == S_OK);
    EXPECT(c3->lpVtbl->UpdateTileMappings(c3, (ID3D11Resource *)buffer, 1, &start, &size, NULL, 0, NULL, NULL, NULL, 0) == E_INVALIDARG);
    EXPECT(c3->lpVtbl->ResizeTilePool(c3, buffer, 131072) == E_INVALIDARG);
    UINT tiles = 9, count = 3;
    D3D11_PACKED_MIP_DESC mips;
    D3D11_TILE_SHAPE shape;
    D3D11_SUBRESOURCE_TILING tiling;
    d2->lpVtbl->GetResourceTiling(d2, (ID3D11Resource *)buffer, &tiles, &mips, &shape, &count, 0, &tiling);
    EXPECT(tiles == 0 && count == 0 && shape.WidthInTexels == 0 && mips.NumPackedMips == 0);
    buffer->lpVtbl->Release(buffer);
    BOOL protection = 1;
    c3->lpVtbl->GetHardwareProtectionState(c3, &protection);
    EXPECT(!protection);
    c3->lpVtbl->Flush1(c3, D3D11_CONTEXT_TYPE_ALL, (HANDLE)(intptr_t)1);
    EXPECT(signaled[1] == 1);
    c3->lpVtbl->Release(c3);

    /* Device4: removal events, not signaled while the device stands. */
    ID3D11Device4 *d4 = (ID3D11Device4 *)d3;
    DWORD cookie = 0, second = 0;
    EXPECT(d4->lpVtbl->RegisterDeviceRemovedEvent(d4, (HANDLE)(intptr_t)2, &cookie) == S_OK);
    EXPECT(d4->lpVtbl->RegisterDeviceRemovedEvent(d4, (HANDLE)(intptr_t)3, &second) == S_OK && second != cookie);
    EXPECT(d4->lpVtbl->RegisterDeviceRemovedEvent(d4, NULL, &second) == E_INVALIDARG);
    d4->lpVtbl->UnregisterDeviceRemoved(d4, cookie);
    EXPECT(d->lpVtbl->GetDeviceRemovedReason(d) == S_OK && signaled[2] == 0 && signaled[3] == 0);
    d3->lpVtbl->Release(d3);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("interfaces11_3: ok\n");
    return 0;
}
