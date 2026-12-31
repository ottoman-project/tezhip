// GPU time of stages.hlsl's geometry and tessellation shapes through D3D11, by timestamp queries: the
// median and the best of 15 batches of 6 draws, in milliseconds a draw, on a 64 x 64 target so that the stages before the rasterizer are what costs.
// gpu.py builds it, compiles the shaders and pairs two builds. Argument: the shaders' directory.
#include <tezhip/d3d11.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define OK(x) do { HRESULT r_ = (x); if (r_ < 0) { fprintf(stderr, "line %d: %x\n", __LINE__, (unsigned)r_); exit(1); } } while (0)
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return x < y ? -1 : x > y; }
static size_t load(const char *dir, const char *name, char *code) { char path[512]; snprintf(path, sizeof path, "%s/stages.%s.dxbc", dir, name); FILE *f = fopen(path, "rb"); if (!f) { perror(path); exit(1); } size_t n = fread(code, 1, 65536, f); fclose(f); return n; }
int main(int argc, char **argv) {
    static const struct { const char *name, *vs, *hs, *ds, *gs; UINT count; } shapes[] = {
        {"particles", "vs_particle", 0, 0, "gs_quad", 400000}, {"gs-fetch", "vs_id", 0, 0, "gs_fetch", 400000}, {"gs-skin", "vs_skin", 0, 0, "gs_face", 600000},
        {"terrain", "vs_corner", "hs_main", "ds_sampled", 0, 16384}, {"terrain-load", "vs_corner", "hs_main", "ds_loaded", 0, 16384}, {"tess-buffer", "vs_corner", "hs_main", "ds_buffer", 0, 16384}, {"tess-skin", "vs_corner", "hs_main", "ds_skin", 0, 16384}, {"tess-gs", "vs_corner", "hs_main", "ds_buffer", "gs_through", 16384}, {0}};
    ID3D11Device *d; ID3D11DeviceContext *c; D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0; static char code[65536]; size_t n;
    OK(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &fl, 1, D3D11_SDK_VERSION, &d, NULL, &c));
    D3D11_TEXTURE2D_DESC td = {64, 64, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *target, *height; ID3D11RenderTargetView *rtv; OK(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target)); OK(d->lpVtbl->CreateRenderTargetView(d, (void *)target, NULL, &rtv));
    float *data = malloc(4 << 20); for (int k = 0; k < 1 << 20; k++) data[k] = (float)((k * 7919) % 1000) / 1000; D3D11_SUBRESOURCE_DATA sd = {data, 4096, 0};
    td.Width = td.Height = 1024; td.Format = DXGI_FORMAT_R32_FLOAT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE; OK(d->lpVtbl->CreateTexture2D(d, &td, &sd, &height));
    ID3D11ShaderResourceView *srv[2]; OK(d->lpVtbl->CreateShaderResourceView(d, (void *)height, NULL, &srv[1])); ID3D11Buffer *b, *cb;
    D3D11_BUFFER_DESC bd = {16384 * 48, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 48}; OK(d->lpVtbl->CreateBuffer(d, &bd, &sd, &b)); OK(d->lpVtbl->CreateShaderResourceView(d, (void *)b, NULL, &srv[0]));
    float consts[800] = {0}; for (int k = 32; k < 800; k++) consts[k] = data[k] - .5f; consts[0] = consts[5] = consts[10] = consts[15] = 1; for (int k = 16; k < 32; k++) consts[k] = data[k];
    D3D11_BUFFER_DESC cd = {sizeof consts, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0}; sd.pSysMem = consts; OK(d->lpVtbl->CreateBuffer(d, &cd, &sd, &cb));
    D3D11_SAMPLER_DESC pd = {.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, .AddressU = D3D11_TEXTURE_ADDRESS_CLAMP, .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP, .AddressW = D3D11_TEXTURE_ADDRESS_CLAMP, .MaxAnisotropy = 1, .ComparisonFunc = D3D11_COMPARISON_NEVER, .MaxLOD = 100}; ID3D11SamplerState *smp; OK(d->lpVtbl->CreateSamplerState(d, &pd, &smp));
    ID3D11PixelShader *ps; n = load(argv[1], "ps_main", code); OK(d->lpVtbl->CreatePixelShader(d, code, n, NULL, &ps));
    c->lpVtbl->VSSetConstantBuffers(c, 0, 1, &cb); c->lpVtbl->HSSetConstantBuffers(c, 0, 1, &cb); c->lpVtbl->DSSetConstantBuffers(c, 0, 1, &cb); c->lpVtbl->GSSetConstantBuffers(c, 0, 1, &cb);
    c->lpVtbl->VSSetShaderResources(c, 0, 2, srv); c->lpVtbl->DSSetShaderResources(c, 0, 2, srv); c->lpVtbl->GSSetShaderResources(c, 0, 2, srv); c->lpVtbl->DSSetSamplers(c, 0, 1, &smp);
    D3D11_VIEWPORT vp = {0, 0, 64, 64, 0, 1}; c->lpVtbl->RSSetViewports(c, 1, &vp); c->lpVtbl->OMSetRenderTargets(c, 1, &rtv, NULL); c->lpVtbl->PSSetShader(c, ps, NULL, 0);
    ID3D11Query *q[3]; D3D11_QUERY_DESC qd = {D3D11_QUERY_TIMESTAMP, 0}; for (int k = 0; k < 3; k++) { if (k == 2) qd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT; OK(d->lpVtbl->CreateQuery(d, &qd, &q[k])); }
    for (int m = 0; shapes[m].count; m++) {
        ID3D11VertexShader *vs; ID3D11HullShader *hs = NULL; ID3D11DomainShader *ds = NULL; ID3D11GeometryShader *gs = NULL;
        n = load(argv[1], shapes[m].vs, code); OK(d->lpVtbl->CreateVertexShader(d, code, n, NULL, &vs));
        if (shapes[m].hs) { n = load(argv[1], shapes[m].hs, code); OK(d->lpVtbl->CreateHullShader(d, code, n, NULL, &hs)); n = load(argv[1], shapes[m].ds, code); OK(d->lpVtbl->CreateDomainShader(d, code, n, NULL, &ds)); }
        if (shapes[m].gs) { n = load(argv[1], shapes[m].gs, code); OK(d->lpVtbl->CreateGeometryShader(d, code, n, NULL, &gs)); }
        c->lpVtbl->VSSetShader(c, vs, NULL, 0); c->lpVtbl->HSSetShader(c, hs, NULL, 0); c->lpVtbl->DSSetShader(c, ds, NULL, 0); c->lpVtbl->GSSetShader(c, gs, NULL, 0);
        c->lpVtbl->IASetPrimitiveTopology(c, hs ? D3D11_PRIMITIVE_TOPOLOGY_4_CONTROL_POINT_PATCHLIST : m < 2 ? D3D11_PRIMITIVE_TOPOLOGY_POINTLIST : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        double ms[15]; const float black[4] = {0};
        for (int r = -4; r < 15; r++) { UINT64 v[2]; D3D11_QUERY_DATA_TIMESTAMP_DISJOINT j; c->lpVtbl->Begin(c, (void *)q[2]); c->lpVtbl->ClearRenderTargetView(c, rtv, black); c->lpVtbl->End(c, (void *)q[0]); for (int k = 0; k < 6; k++) c->lpVtbl->Draw(c, shapes[m].count, 0); c->lpVtbl->End(c, (void *)q[1]); c->lpVtbl->End(c, (void *)q[2]);
            for (int k = 0; k < 2; k++) while (c->lpVtbl->GetData(c, (void *)q[k], &v[k], 8, 0) != S_OK) {} while (c->lpVtbl->GetData(c, (void *)q[2], &j, sizeof j, 0) != S_OK) {}
            if (r >= 0) ms[r] = (double)(v[1] - v[0]) * 1e3 / (double)j.Frequency / 6; }
        qsort(ms, 15, 8, cmp); printf("%s %.4f %.4f\n", shapes[m].name, ms[7], ms[2]);
    }
    return 0;
}
