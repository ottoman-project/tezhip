/* D3D11 draws through geometry, hull and domain shaders (geometry.hlsl), whose registers bind with
 * the vertex stage's:
 * - a pass-through geometry shader reading its own constant buffer, after a vertex shader reading
 *   its constant buffer;
 * - a geometry shader writing each triangle twice, to viewports 0 and 1 and layers 0 and 1 of a
 *   two-layer target, the pixel shader reading SV_ViewportArrayIndex and SV_RenderTargetArrayIndex;
 * - tessellation of triangle patches, the domain shader reading its constant buffer, alone and with
 *   the pass-through geometry shader after it.
 * Metal alone: host Vulkan draws neither yet. Every pixel of the 8x8 RGBA32F targets is checked. */
#include <tezhip/d3d11.h>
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

enum { SIDE = 8 };

static const char *directory;
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;
static float pixels[SIDE][SIDE][4];

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/geometry.%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *bytes = malloc(*size);
    if (fread(bytes, 1, *size, f) != *size) { free(bytes); bytes = NULL; }
    fclose(f);
    return bytes;
}

static ID3D11Buffer *constants(float x, float y, float z, float w) {
    const float values[4] = {x, y, z, w};
    D3D11_BUFFER_DESC desc = {.ByteWidth = 16, .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_CONSTANT_BUFFER};
    D3D11_SUBRESOURCE_DATA init = {values, 0, 0};
    ID3D11Buffer *b = NULL;
    return d->lpVtbl->CreateBuffer(d, &desc, &init, &b) == S_OK ? b : NULL;
}

/* Layer `layer` of `texture` into `pixels`. */
static int read_back(ID3D11Texture2D *texture, ID3D11Texture2D *staging, unsigned layer) {
    ctx->lpVtbl->CopySubresourceRegion(ctx, (ID3D11Resource *)staging, 0, 0, 0, 0, (ID3D11Resource *)texture, layer, NULL);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    for (unsigned y = 0; y < SIDE; y++) memcpy(pixels[y], (const char *)mapped.pData + y * mapped.RowPitch, sizeof(pixels[y]));
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    return 0;
}

/* Every pixel of columns [left, right) of the top half is (r, g, b, a), the others zero. */
static int columns(const char *check, unsigned left, unsigned right, float r, float g, float b, float a) {
    for (unsigned y = 0; y < SIDE; y++)
        for (unsigned x = 0; x < SIDE; x++) {
            const int inside = x >= left && x < right && y < SIDE / 2;
            const float expected[4] = {inside ? r : 0, inside ? g : 0, inside ? b : 0, inside ? a : 0};
            const float *p = pixels[y][x];
            if (memcmp(p, expected, sizeof(expected)) != 0) {
                fprintf(stderr, "%s: pixel (%u, %u) is (%g, %g, %g, %g), expected (%g, %g, %g, %g)\n", check, x, y, p[0], p[1], p[2], p[3],
                        expected[0], expected[1], expected[2], expected[3]);
                return 1;
            }
        }
    return 0;
}

int main(int argc, char **argv) {
    directory = argc > 1 ? argv[1] : "tests/d3d11";
    const char *route = getenv("TEZHIP_D3D11_TARGET");
#if !defined(__linux__) && !defined(HOST_LINUX)    /* MoltenVK has no geometry stage. */
    if (route && strcmp(route, "vulkan") == 0) {
        printf("geometry: host Vulkan draws no geometry or tessellation stages yet\n");
        return 0;
    }
#else
    (void)route;
#endif
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);

    const char *names[7] = {"vs_main", "gs_pass", "gs_twice", "hs_main", "ds_main", "ps_main", "ps_plain"};
    void *code[7];
    size_t sizes[7];
    for (int i = 0; i < 7; i++) EXPECT((code[i] = load(names[i], &sizes[i])) != NULL);
    ID3D11VertexShader *vs = NULL;
    ID3D11GeometryShader *pass = NULL, *twice = NULL;
    ID3D11HullShader *hs = NULL;
    ID3D11DomainShader *ds = NULL;
    ID3D11PixelShader *ps = NULL, *plain = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, code[0], sizes[0], NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreateGeometryShader(d, code[1], sizes[1], NULL, &pass) == S_OK);
    EXPECT(d->lpVtbl->CreateGeometryShader(d, code[2], sizes[2], NULL, &twice) == S_OK);
    EXPECT(d->lpVtbl->CreateHullShader(d, code[3], sizes[3], NULL, &hs) == S_OK);
    EXPECT(d->lpVtbl->CreateDomainShader(d, code[4], sizes[4], NULL, &ds) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, code[5], sizes[5], NULL, &ps) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, code[6], sizes[6], NULL, &plain) == S_OK);
    /* A hull shader is no geometry shader; a vertex shader may choose its layer on Metal (OPTIONS3's
     * VPAndRTArrayIndexFromAnyShaderFeedingRasterizer; tests/d3d11/layers.c draws with one). */
    ID3D11GeometryShader *wrong = NULL;
    EXPECT(d->lpVtbl->CreateGeometryShader(d, code[3], sizes[3], NULL, &wrong) == E_INVALIDARG && !wrong);
    {
        size_t size;
        void *layer_code = load("vs_layer", &size);
        EXPECT(layer_code);
        ID3D11VertexShader *layer_vs = NULL;
        EXPECT(d->lpVtbl->CreateVertexShader(d, layer_code, size, NULL, &layer_vs) == S_OK && layer_vs);
        layer_vs->lpVtbl->Release(layer_vs);
        free(layer_code);
    }

    /* Two layers of 8x8 RGBA32F, and views of the first and of both. */
    D3D11_TEXTURE2D_DESC desc = {.Width = SIDE, .Height = SIDE, .MipLevels = 1, .ArraySize = 2, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                 .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
    ID3D11Texture2D *target = NULL, *staging = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &target) == S_OK);
    desc.ArraySize = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &staging) == S_OK);
    D3D11_RENDER_TARGET_VIEW_DESC first_layer = {.Format = DXGI_FORMAT_R32G32B32A32_FLOAT, .ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY,
                                                 .Texture2DArray = {0, 0, 1}};
    ID3D11RenderTargetView *layer0 = NULL, *layers = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, &first_layer, &layer0) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &layers) == S_OK);

    /* Two clockwise triangles over the whole target, which the vertex stage moves up by half (the
     * default rasterizer state culling counterclockwise ones): each draw's top half is covered. */
    const float quad[6][2] = {{-1, -1}, {-1, 1}, {1, -1}, {1, -1}, {-1, 1}, {1, 1}};
    D3D11_BUFFER_DESC vb = {.ByteWidth = sizeof(quad), .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_VERTEX_BUFFER};
    D3D11_SUBRESOURCE_DATA vdata = {quad, 0, 0};
    ID3D11Buffer *vertices = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &vb, &vdata, &vertices) == S_OK);
    const D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    ID3D11InputLayout *layout = NULL;
    EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, code[0], sizes[0], &layout) == S_OK);
    UINT stride = 8, offset = 0;
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vertices, &stride, &offset);
    ctx->lpVtbl->IASetInputLayout(ctx, layout);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11Buffer *vertex_constants = constants(0, 1, 0.25f, 0.5f), *geometry_constants = constants(0.75f, 0, 0, 0),
                 *domain_constants = constants(0.125f, 0, 0, 0);
    EXPECT(vertex_constants && geometry_constants && domain_constants);
    ctx->lpVtbl->VSSetConstantBuffers(ctx, 0, 1, &vertex_constants);
    ctx->lpVtbl->GSSetConstantBuffers(ctx, 1, 1, &geometry_constants);
    ctx->lpVtbl->DSSetConstantBuffers(ctx, 2, 1, &domain_constants);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    const float zero[4] = {0, 0, 0, 0};
    D3D11_VIEWPORT whole = {0, 0, SIDE, SIDE, 0, 1};

    /* Without a geometry stage. */
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &layer0, NULL);
    ctx->lpVtbl->RSSetViewports(ctx, 1, &whole);
    ctx->lpVtbl->ClearRenderTargetView(ctx, layers, zero);
    ctx->lpVtbl->PSSetShader(ctx, plain, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 6, 0);
    if (read_back(target, staging, 0) || columns("vertex and pixel stages", 0, SIDE, 0.25f, 0.5f, 0, 2)) return 1;

    /* The pass-through geometry stage, blue its constant buffer's. */
    ctx->lpVtbl->ClearRenderTargetView(ctx, layers, zero);
    ctx->lpVtbl->GSSetShader(ctx, pass, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 6, 0);
    if (read_back(target, staging, 0) || columns("geometry stage", 0, SIDE, 0.25f, 0.5f, 0.75f, 2)) return 1;
    /* The same through a triangle strip of the first four vertices' order (-1,-1), (-1,1), (1,-1),
     * (1,1): the strip's second triangle is the list's second. */
    const float strip[4][2] = {{-1, -1}, {-1, 1}, {1, -1}, {1, 1}};
    D3D11_SUBRESOURCE_DATA sdata = {strip, 0, 0};
    D3D11_BUFFER_DESC sb = {.ByteWidth = sizeof(strip), .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_VERTEX_BUFFER};
    ID3D11Buffer *strip_vertices = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &sb, &sdata, &strip_vertices) == S_OK);
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &strip_vertices, &stride, &offset);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->lpVtbl->ClearRenderTargetView(ctx, layers, zero);
    ctx->lpVtbl->Draw(ctx, 4, 0);
    if (read_back(target, staging, 0) || columns("geometry stage after a strip", 0, SIDE, 0.25f, 0.5f, 0.75f, 2)) return 1;
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vertices, &stride, &offset);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11GeometryShader *got = NULL;
    ctx->lpVtbl->GSGetShader(ctx, &got, NULL, NULL);
    EXPECT(got == pass);
    got->lpVtbl->Release(got);

    /* The same recorded by a deferred context, whose geometry stage is its own until the list runs;
     * the immediate context's state is restored after it. */
    {
        ID3D11DeviceContext *deferred = NULL;
        EXPECT(d->lpVtbl->CreateDeferredContext(d, 0, &deferred) == S_OK);
        deferred->lpVtbl->IASetVertexBuffers(deferred, 0, 1, &vertices, &stride, &offset);
        deferred->lpVtbl->IASetInputLayout(deferred, layout);
        deferred->lpVtbl->IASetPrimitiveTopology(deferred, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        deferred->lpVtbl->VSSetConstantBuffers(deferred, 0, 1, &vertex_constants);
        deferred->lpVtbl->GSSetConstantBuffers(deferred, 1, 1, &geometry_constants);
        deferred->lpVtbl->VSSetShader(deferred, vs, NULL, 0);
        deferred->lpVtbl->GSSetShader(deferred, pass, NULL, 0);
        deferred->lpVtbl->PSSetShader(deferred, ps, NULL, 0);
        deferred->lpVtbl->OMSetRenderTargets(deferred, 1, &layer0, NULL);
        deferred->lpVtbl->RSSetViewports(deferred, 1, &whole);
        deferred->lpVtbl->ClearRenderTargetView(deferred, layers, zero);
        deferred->lpVtbl->Draw(deferred, 6, 0);
        ID3D11CommandList *list = NULL;
        EXPECT(deferred->lpVtbl->FinishCommandList(deferred, 0, &list) == S_OK);
        ctx->lpVtbl->GSSetShader(ctx, NULL, NULL, 0);
        ctx->lpVtbl->ExecuteCommandList(ctx, list, 1);
        if (read_back(target, staging, 0) || columns("geometry stage in a command list", 0, SIDE, 0.25f, 0.5f, 0.75f, 2)) return 1;
        got = pass;
        ctx->lpVtbl->GSGetShader(ctx, &got, NULL, NULL);
        EXPECT(!got);
        list->lpVtbl->Release(list);
        deferred->lpVtbl->Release(deferred);
    }

    /* Each triangle twice: copy 0 to the left half's viewport in layer 0, copy 1 to the right
     * half's in layer 1. */
    D3D11_VIEWPORT halves[2] = {{0, 0, SIDE / 2, SIDE, 0, 1}, {SIDE / 2, 0, SIDE / 2, SIDE, 0, 1}};
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &layers, NULL);
    ctx->lpVtbl->RSSetViewports(ctx, 2, halves);
    UINT count = 0;
    ctx->lpVtbl->RSGetViewports(ctx, &count, NULL);
    EXPECT(count == 2);
    ctx->lpVtbl->ClearRenderTargetView(ctx, layers, zero);
    ctx->lpVtbl->GSSetShader(ctx, twice, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 6, 0);
    if (read_back(target, staging, 0) || columns("viewport 0, layer 0", 0, SIDE / 2, 0.25f, 0.5f, 0, 2)) return 1;
    if (read_back(target, staging, 1) || columns("viewport 1, layer 1", SIDE / 2, SIDE, 0.25f, 0.5f, 1, 7)) return 1;

    /* The same to viewports alone, into one layer, the pixel stage reading the viewport index alone. */
    {
        size_t gs_size, ps_size;
        void *gs_code = load("gs_viewports", &gs_size), *ps_code = load("ps_viewport", &ps_size);
        EXPECT(gs_code && ps_code);
        ID3D11GeometryShader *viewports_gs = NULL;
        ID3D11PixelShader *viewport_ps = NULL;
        EXPECT(d->lpVtbl->CreateGeometryShader(d, gs_code, gs_size, NULL, &viewports_gs) == S_OK);
        EXPECT(d->lpVtbl->CreatePixelShader(d, ps_code, ps_size, NULL, &viewport_ps) == S_OK);
        ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &layer0, NULL);
        ctx->lpVtbl->GSSetShader(ctx, viewports_gs, NULL, 0);
        ctx->lpVtbl->PSSetShader(ctx, viewport_ps, NULL, 0);
        ctx->lpVtbl->ClearRenderTargetView(ctx, layers, zero);
        ctx->lpVtbl->Draw(ctx, 6, 0);
        if (read_back(target, staging, 0)) return 1;
        for (unsigned y = 0; y < SIDE; y++)
            for (unsigned x = 0; x < SIDE; x++) {
                const float *p = pixels[y][x];
                const int inside = y < SIDE / 2;
                const float index = inside && x >= SIDE / 2 ? 1 : 0, green = inside ? 3 : 0, alpha = inside ? 1 : 0;
                if (p[0] != index || p[1] != green || p[2] != 0 || p[3] != alpha) {
                    fprintf(stderr, "viewports alone: pixel (%u, %u) is (%g, %g, %g, %g), expected (%g, %g, 0, %g)\n", x, y, p[0], p[1], p[2],
                            p[3], index, green, alpha);
                    return 1;
                }
            }
        free(gs_code);
        free(ps_code);
    }

    /* Tessellation of the two triangles as patches, blue the domain stage's constant buffer's;
     * then the pass-through geometry stage after it. */
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &layer0, NULL);
    ctx->lpVtbl->RSSetViewports(ctx, 1, &whole);
    ctx->lpVtbl->GSSetShader(ctx, NULL, NULL, 0);
    ctx->lpVtbl->HSSetShader(ctx, hs, NULL, 0);
    ctx->lpVtbl->DSSetShader(ctx, ds, NULL, 0);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
    ctx->lpVtbl->PSSetShader(ctx, plain, NULL, 0);
    ctx->lpVtbl->ClearRenderTargetView(ctx, layers, zero);
    ctx->lpVtbl->Draw(ctx, 6, 0);
    if (read_back(target, staging, 0) || columns("tessellation", 0, SIDE, 0.25f, 0.5f, 0.125f, 2)) return 1;
    ctx->lpVtbl->GSSetShader(ctx, pass, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->ClearRenderTargetView(ctx, layers, zero);
    ctx->lpVtbl->Draw(ctx, 6, 0);
    if (read_back(target, staging, 0) || columns("tessellation and geometry stage", 0, SIDE, 0.25f, 0.5f, 0.75f, 2)) return 1;

    /* Quad patches of the strip's four vertices, clockwise triangles: with factors of 1, then with
     * the hull stage's constant buffer's; then with the control points' SV_Position as fxc
     * signs it (no system value), in both stages and in either. */
    {
        const char *quad_names[5] = {"hs_quad_ones", "hs_quad", "ds_quad", "hs_quad_fxc", "ds_quad_fxc"};
        void *quad_code[5];
        size_t quad_sizes[5];
        for (int i = 0; i < 5; i++) EXPECT((quad_code[i] = load(quad_names[i], &quad_sizes[i])) != NULL);
        ID3D11HullShader *ones = NULL, *read = NULL, *fxc_hs = NULL;
        ID3D11DomainShader *quad_ds = NULL, *fxc_ds = NULL;
        EXPECT(d->lpVtbl->CreateHullShader(d, quad_code[0], quad_sizes[0], NULL, &ones) == S_OK);
        EXPECT(d->lpVtbl->CreateHullShader(d, quad_code[1], quad_sizes[1], NULL, &read) == S_OK);
        EXPECT(d->lpVtbl->CreateDomainShader(d, quad_code[2], quad_sizes[2], NULL, &quad_ds) == S_OK);
        EXPECT(d->lpVtbl->CreateHullShader(d, quad_code[3], quad_sizes[3], NULL, &fxc_hs) == S_OK);
        EXPECT(d->lpVtbl->CreateDomainShader(d, quad_code[4], quad_sizes[4], NULL, &fxc_ds) == S_OK);
        const float factors[8] = {1, 1, 1, 1, 1, 1, 0, 0};
        D3D11_BUFFER_DESC fdesc = {.ByteWidth = sizeof(factors), .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_CONSTANT_BUFFER};
        D3D11_SUBRESOURCE_DATA fdata = {factors, 0, 0};
        ID3D11Buffer *hull_constants = NULL;
        EXPECT(d->lpVtbl->CreateBuffer(d, &fdesc, &fdata, &hull_constants) == S_OK);
        ctx->lpVtbl->HSSetConstantBuffers(ctx, 3, 1, &hull_constants);
        ctx->lpVtbl->GSSetShader(ctx, NULL, NULL, 0);
        ctx->lpVtbl->DSSetShader(ctx, quad_ds, NULL, 0);
        ctx->lpVtbl->PSSetShader(ctx, plain, NULL, 0);
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &strip_vertices, &stride, &offset);
        ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_4_CONTROL_POINT_PATCHLIST);
        ctx->lpVtbl->HSSetShader(ctx, ones, NULL, 0);
        ctx->lpVtbl->ClearRenderTargetView(ctx, layers, zero);
        ctx->lpVtbl->Draw(ctx, 4, 0);
        if (read_back(target, staging, 0) || columns("quad patches", 0, SIDE, 0.25f, 0.5f, 0.125f, 2)) return 1;
        ctx->lpVtbl->HSSetShader(ctx, read, NULL, 0);
        ctx->lpVtbl->ClearRenderTargetView(ctx, layers, zero);
        ctx->lpVtbl->Draw(ctx, 4, 0);
        if (read_back(target, staging, 0) || columns("quad patches, factors read", 0, SIDE, 0.25f, 0.5f, 0.125f, 2)) return 1;
        ID3D11HullShader *hulls[3] = {fxc_hs, fxc_hs, ones};
        ID3D11DomainShader *domains[3] = {fxc_ds, quad_ds, fxc_ds};
        const char *pairs[3] = {"quad patches, fxc's signatures", "quad patches, fxc's hull signature", "quad patches, fxc's domain signature"};
        for (int i = 0; i < 3; i++) {
            ctx->lpVtbl->HSSetShader(ctx, hulls[i], NULL, 0);
            ctx->lpVtbl->DSSetShader(ctx, domains[i], NULL, 0);
            ctx->lpVtbl->ClearRenderTargetView(ctx, layers, zero);
            ctx->lpVtbl->Draw(ctx, 4, 0);
            if (read_back(target, staging, 0) || columns(pairs[i], 0, SIDE, 0.25f, 0.5f, 0.125f, 2)) return 1;
        }
        ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &vertices, &stride, &offset);
        ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
        ctx->lpVtbl->HSSetShader(ctx, hs, NULL, 0);
        ctx->lpVtbl->DSSetShader(ctx, ds, NULL, 0);
        for (int i = 0; i < 5; i++) free(quad_code[i]);
    }

    /* A patch list draws nothing without hull and domain shaders. */
    ctx->lpVtbl->HSSetShader(ctx, NULL, NULL, 0);
    ctx->lpVtbl->DSSetShader(ctx, NULL, NULL, 0);
    ctx->lpVtbl->ClearRenderTargetView(ctx, layers, zero);
    ctx->lpVtbl->Draw(ctx, 6, 0);
    if (read_back(target, staging, 0) || columns("patches without tessellation", 0, 0, 0, 0, 0, 0)) return 1;

    ctx->lpVtbl->ClearState(ctx);
    ID3D11HullShader *no_hull = hs;
    ctx->lpVtbl->HSGetShader(ctx, &no_hull, NULL, NULL);
    EXPECT(!no_hull);
    for (int i = 0; i < 7; i++) free(code[i]);
    printf("geometry: ok\n");
    return 0;
}
