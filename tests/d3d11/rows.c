/* D3D11 constant buffers read past what is bound, in every graphics stage, on Metal: the
 * vertex, hull, domain, geometry and pixel stages each read row `pick` of a buffer holding k + 1 in row k, drawn with the
 * vertex stage alone, with a geometry stage, with tessellation, and with both. A row past the buffer's end, or past the
 * range VSSetConstantBuffers1 and its kin bind of a larger buffer (whose next rows are not zero), reads zeros; the last row
 * inside reads itself; an unbound buffer reads zeros. (Row 2^28, whose byte offset is 2^32, wraps to row 0: a deviation.) */
#include <tezhip/d3d11.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define EXPECT(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static void *load(const char *directory, const char *name, SIZE_T *size) {
    static char bytes[5][65536];
    static int which;
    char path[1024], *to = bytes[which++ % 5];
    snprintf(path, sizeof(path), "%s/rows.%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    *size = fread(to, 1, sizeof(bytes[0]), f);
    fclose(f);
    return to;
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    ID3D11Device *d;
    ID3D11DeviceContext *c;
    ID3D11DeviceContext1 *c1;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &c) == S_OK);
    EXPECT(c->lpVtbl->QueryInterface(c, &IID_ID3D11DeviceContext1, (void **)&c1) == S_OK);
    SIZE_T size;
    void *code;
    ID3D11VertexShader *vs;
    ID3D11HullShader *hs;
    ID3D11DomainShader *ds;
    ID3D11GeometryShader *gs;
    ID3D11PixelShader *ps;
    EXPECT((code = load(directory, "vs_main", &size)) && d->lpVtbl->CreateVertexShader(d, code, size, NULL, &vs) == S_OK);
    EXPECT((code = load(directory, "hs_main", &size)) && d->lpVtbl->CreateHullShader(d, code, size, NULL, &hs) == S_OK);
    EXPECT((code = load(directory, "ds_main", &size)) && d->lpVtbl->CreateDomainShader(d, code, size, NULL, &ds) == S_OK);
    EXPECT((code = load(directory, "gs_main", &size)) && d->lpVtbl->CreateGeometryShader(d, code, size, NULL, &gs) == S_OK);
    EXPECT((code = load(directory, "ps_main", &size)) && d->lpVtbl->CreatePixelShader(d, code, size, NULL, &ps) == S_OK);

    /* 5 rows, 64 rows and the picked row. */
    float values[64][4];
    for (int k = 0; k < 64; k++) for (int w = 0; w < 4; w++) values[k][w] = (float)(k + 1);
    D3D11_BUFFER_DESC bd = {5 * 16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA data = {values, 0, 0};
    ID3D11Buffer *small, *large, *pick;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, &data, &small) == S_OK);
    bd.ByteWidth = sizeof(values);
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, &data, &large) == S_OK);
    bd.ByteWidth = 16;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, NULL, &pick) == S_OK);

    ID3D11Texture2D *targets[2], *staging;
    ID3D11RenderTargetView *views[2];
    D3D11_TEXTURE2D_DESC td = {4, 4, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    for (int k = 0; k < 2; k++) {
        EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &targets[k]) == S_OK);
        EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)targets[k], NULL, &views[k]) == S_OK);
    }
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging) == S_OK);
    const D3D11_VIEWPORT viewport = {0, 0, 4, 4, 0, 1};
    c->lpVtbl->RSSetViewports(c, 1, &viewport);
    c->lpVtbl->OMSetRenderTargets(c, 2, views, NULL);
    c->lpVtbl->VSSetShader(c, vs, NULL, 0);
    c->lpVtbl->PSSetShader(c, ps, NULL, 0);
    D3D11_RASTERIZER_DESC rd = {.FillMode = D3D11_FILL_SOLID, .CullMode = D3D11_CULL_NONE, .DepthClipEnable = 1};
    ID3D11RasterizerState *rs;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &rd, &rs) == S_OK);
    c->lpVtbl->RSSetState(c, rs);

    /* Bindings: the small buffer whole; rows 16 to 31 of the large one; none. */
    static const struct { int binding; UINT row; float read; } cases[] = {
        {0, 0, 1}, {0, 4, 5}, {0, 5, 0}, {0, 200, 0}, {0, 0x0fffffff, 0}, {0, 0xffffffff, 0},
        {1, 0, 17}, {1, 15, 32}, {1, 16, 0}, {1, 17, 0}, {1, 40, 0}, {2, 0, 0}, {2, 3, 0}};
    int wrong = 0;
    for (size_t n = 0; n < sizeof(cases) / sizeof(cases[0]); n++) {
        ID3D11Buffer *buffer = cases[n].binding == 0 ? small : cases[n].binding == 1 ? large : NULL;
        const UINT first = cases[n].binding == 1 ? 16 : 0, count = cases[n].binding == 1 ? 16 : 4096;
        const UINT word[4] = {cases[n].row, 0, 0, 0};
        c->lpVtbl->UpdateSubresource(c, (ID3D11Resource *)pick, 0, NULL, word, 0, 0);
#define BIND(stage)                                                                    \
    if (buffer) c1->lpVtbl->stage##SetConstantBuffers1(c1, 0, 1, &buffer, &first, &count); \
    else c->lpVtbl->stage##SetConstantBuffers(c, 0, 1, &buffer);                       \
    c->lpVtbl->stage##SetConstantBuffers(c, 1, 1, &pick)
        BIND(VS); BIND(HS); BIND(DS); BIND(GS); BIND(PS);
        for (int stages = 0; stages < 4; stages++) {
            const int tessellated = stages & 1, geometric = stages >> 1;
            const float clear[4] = {-2, -2, -2, -2};
            c->lpVtbl->HSSetShader(c, tessellated ? hs : NULL, NULL, 0);
            c->lpVtbl->DSSetShader(c, tessellated ? ds : NULL, NULL, 0);
            c->lpVtbl->GSSetShader(c, geometric ? gs : NULL, NULL, 0);
            c->lpVtbl->IASetPrimitiveTopology(c, tessellated ? D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            for (int k = 0; k < 2; k++) c->lpVtbl->ClearRenderTargetView(c, views[k], clear);
            c->lpVtbl->Draw(c, 3, 0);
            const float r = cases[n].read, expected[2][4] = {{r, tessellated ? r : 0, tessellated ? r : 0, geometric ? r : 0}, {r, r, r, r}};
            for (int k = 0; k < 2; k++) {
                D3D11_MAPPED_SUBRESOURCE map;
                c->lpVtbl->CopyResource(c, (ID3D11Resource *)staging, (ID3D11Resource *)targets[k]);
                EXPECT(c->lpVtbl->Map(c, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &map) == S_OK);
                const float *got = (const float *)((const char *)map.pData + 2 * map.RowPitch) + 4 * 1;
                if (memcmp(got, expected[k], 16)) {
                    if (wrong++ < 8) fprintf(stderr, "binding %d row %#x, %s%s, target %d: %g %g %g %g, expected %g %g %g %g\n", cases[n].binding,
                        cases[n].row, tessellated ? "tessellated " : "", geometric ? "geometry" : "", k, got[0], got[1], got[2], got[3],
                        expected[k][0], expected[k][1], expected[k][2], expected[k][3]);
                }
                c->lpVtbl->Unmap(c, (ID3D11Resource *)staging, 0);
            }
        }
    }
    printf("rows: %d wrong\n", wrong);
    return wrong != 0;
}
