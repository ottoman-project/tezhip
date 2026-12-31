// GPU time of the shader shapes in gpu.hlsl through D3D11: the median and the best of 20 batches of
// 16 dispatches, in milliseconds a dispatch. gpu.py builds it, compiles the shaders and pairs two builds. Arguments: the
// shaders' directory, and optionally one shape's name.
#include <tezhip/d3d11.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define OK(x) do { HRESULT r_ = (x); if (r_ < 0) { fprintf(stderr, "line %d: %x\n", __LINE__, (unsigned)r_); exit(1); } } while (0)
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return x < y ? -1 : x > y; }
int main(int argc, char **argv) {
    static const char *names[] = {"blur", "bilateral", "copy", "inout_", "resolve", "nbody", "lights", "consts", "skin", "tiles", "cluster"};
    ID3D11Device *d; ID3D11DeviceContext *c; D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    OK(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &fl, 1, D3D11_SDK_VERSION, &d, NULL, &c));
    D3D11_TEXTURE2D_DESC td = {3840, 2160, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *t[5]; ID3D11RenderTargetView *rtv; const float grey[4] = {.5f, .4f, .3f, 1};
    for (int k = 0; k < 5; k++) { D3D11_TEXTURE2D_DESC x = td; if (k == 1 || k == 4) x.Format = DXGI_FORMAT_R32_FLOAT; if (k == 2) { x.SampleDesc.Count = 4; x.BindFlags &= ~D3D11_BIND_UNORDERED_ACCESS; }
        OK(d->lpVtbl->CreateTexture2D(d, &x, NULL, &t[k])); OK(d->lpVtbl->CreateRenderTargetView(d, (void *)t[k], NULL, &rtv)); c->lpVtbl->ClearRenderTargetView(c, rtv, grey); }
    ID3D11ShaderResourceView *srv[6]; ID3D11UnorderedAccessView *uav[3];
    for (int k = 0; k < 3; k++) OK(d->lpVtbl->CreateShaderResourceView(d, (void *)t[k], NULL, &srv[k]));
    OK(d->lpVtbl->CreateUnorderedAccessView(d, (void *)t[3], NULL, &uav[0])); OK(d->lpVtbl->CreateUnorderedAccessView(d, (void *)t[4], NULL, &uav[1]));
    float *data = malloc(1 << 20); for (int k = 0; k < 1 << 18; k++) data[k] = (float)((k * 7919) % 1000) / 250;
    D3D11_SUBRESOURCE_DATA sd = {data, 0, 0}; ID3D11Buffer *b;
    D3D11_BUFFER_DESC bd = {16384 * 16, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16};
    OK(d->lpVtbl->CreateBuffer(d, &bd, &sd, &b)); OK(d->lpVtbl->CreateShaderResourceView(d, (void *)b, NULL, &srv[3]));
    OK(d->lpVtbl->CreateBuffer(d, &bd, &sd, &b)); OK(d->lpVtbl->CreateUnorderedAccessView(d, (void *)b, NULL, &uav[2]));
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS; bd.StructureByteStride = 0; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    OK(d->lpVtbl->CreateBuffer(d, &bd, &sd, &b)); D3D11_SHADER_RESOURCE_VIEW_DESC rd = {.Format = DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX, .BufferEx = {0, 65536, D3D11_BUFFEREX_SRV_FLAG_RAW}};
    OK(d->lpVtbl->CreateShaderResourceView(d, (void *)b, &rd, &srv[4]));
    bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; bd.StructureByteStride = 64;
    OK(d->lpVtbl->CreateBuffer(d, &bd, &sd, &b)); OK(d->lpVtbl->CreateShaderResourceView(d, (void *)b, NULL, &srv[5]));
    D3D11_BUFFER_DESC cd = {4096, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0}; ID3D11Buffer *cb; OK(d->lpVtbl->CreateBuffer(d, &cd, &sd, &cb)); c->lpVtbl->CSSetConstantBuffers(c, 0, 1, &cb);
    ID3D11Query *q[2], *dis; D3D11_QUERY_DESC qd = {D3D11_QUERY_TIMESTAMP, 0}, jd = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    OK(d->lpVtbl->CreateQuery(d, &qd, &q[0])); OK(d->lpVtbl->CreateQuery(d, &qd, &q[1])); OK(d->lpVtbl->CreateQuery(d, &jd, &dis));
    for (int n = 0; n < 11; n++) {
        if (argc > 2 && !strstr(argv[2], names[n])) continue;
        char path[512]; static char code[1 << 18]; snprintf(path, sizeof path, "%s/gpu.%s.dxbc", argv[1], names[n]);
        FILE *f = fopen(path, "rb"); size_t size = fread(code, 1, sizeof code, f); fclose(f);
        ID3D11ComputeShader *cs; OK(d->lpVtbl->CreateComputeShader(d, code, size, NULL, &cs));
        double ms[20];
        for (int r = -5; r < 20; r++) {
            ID3D11Query *e; D3D11_QUERY_DESC ed = {D3D11_QUERY_EVENT, 0}; OK(d->lpVtbl->CreateQuery(d, &ed, &e)); BOOL done = 0;
            c->lpVtbl->CSSetShader(c, cs, NULL, 0); c->lpVtbl->CSSetShaderResources(c, 0, 6, srv); c->lpVtbl->CSSetUnorderedAccessViews(c, 0, 3, uav, NULL);
            struct timespec a, z; clock_gettime(CLOCK_MONOTONIC, &a);
            for (int k = 0; k < 16; k++) if (n == 5 || n == 9) c->lpVtbl->Dispatch(c, n == 5 ? 256 : 128, 1, 1); else c->lpVtbl->Dispatch(c, 480, 270, 1);
            c->lpVtbl->End(c, (void *)e); c->lpVtbl->Flush(c);
            while (c->lpVtbl->GetData(c, (void *)e, &done, sizeof done, 0) != S_OK) {}
            clock_gettime(CLOCK_MONOTONIC, &z); e->lpVtbl->Release(e);
            if (r >= 0) ms[r] = ((z.tv_sec - a.tv_sec) * 1e3 + (z.tv_nsec - a.tv_nsec) / 1e6) / 16;
        }
        qsort(ms, 20, 8, cmp); printf("%s %.4f %.4f\n", names[n], ms[10], ms[2]);
    }
    return 0;
}
