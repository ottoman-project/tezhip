/* Logic operations (D3D11_BLEND_DESC1's LogicOpEnable) on Metal: a pixel stage writes integers to
 * four 4 x 4 targets of different channel widths and signedness, R8G8B8A8_UINT, R16G16B16A16_SINT, R10G10B10A2_UINT and
 * R32G32_UINT, each holding known values. For each of the 16 operations, every target holds op(source, destination)
 * on its own channels' bits, with all channels written and then red and blue alone (the others keep the destination).
 * GetDesc1 reports the operation on every target; blending with one, or blending independently, is refused.
 * On host Vulkan the device has none: OutputMergerLogicOp is 0 and the blend state is refused. */
#include <tezhip/d3d11.h>
#include <stdint.h>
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
#define SIDE 4
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif

static const char *directory = "tests/d3d11";

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/logic.%s.dxbc", directory, name);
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

/* The targets: format, bytes a texel, channels and each channel's bits. */
static const struct { DXGI_FORMAT format; unsigned bytes, channels, bits[4]; } kinds[4] = {
    {DXGI_FORMAT_R8G8B8A8_UINT, 4, 4, {8, 8, 8, 8}},
    {DXGI_FORMAT_R16G16B16A16_SINT, 8, 4, {16, 16, 16, 16}},
    {DXGI_FORMAT_R10G10B10A2_UINT, 4, 4, {10, 10, 10, 2}},
    {DXGI_FORMAT_R32G32_UINT, 8, 2, {32, 32, 0, 0}},
};
/* The pixel stage's values (the constant buffer: a, b, e, f) and the targets' own, in range of each channel. */
static const uint32_t sources[4][4] = {
    {0x0f, 0xa5, 0x3c, 0x81},
    {0x1234, (uint32_t)-2, 0x00ff, (uint32_t)-32768},
    {0x2aa, 0x155, 0x3ff, 2},
    {0xdeadbeef, 0x01234567, 0, 0},
};
static const uint32_t destinations[4][4] = {
    {0x33, 0x5a, 0xf0, 0x01},
    {0x0f0f, 0x7fff, (uint32_t)-1, 0x5555},
    {0x0f0, 0x30f, 0x001, 1},
    {0xffff0000, 0x0f0f0f0f, 0, 0},
};

static uint32_t apply(unsigned op, uint32_t s, uint32_t d) {
    switch (op) {
    case D3D11_LOGIC_OP_CLEAR: return 0;
    case D3D11_LOGIC_OP_SET: return ~0u;
    case D3D11_LOGIC_OP_COPY: return s;
    case D3D11_LOGIC_OP_COPY_INVERTED: return ~s;
    case D3D11_LOGIC_OP_NOOP: return d;
    case D3D11_LOGIC_OP_INVERT: return ~d;
    case D3D11_LOGIC_OP_AND: return s & d;
    case D3D11_LOGIC_OP_NAND: return ~(s & d);
    case D3D11_LOGIC_OP_OR: return s | d;
    case D3D11_LOGIC_OP_NOR: return ~(s | d);
    case D3D11_LOGIC_OP_XOR: return s ^ d;
    case D3D11_LOGIC_OP_EQUIV: return ~(s ^ d);
    case D3D11_LOGIC_OP_AND_REVERSE: return s & ~d;
    case D3D11_LOGIC_OP_AND_INVERTED: return ~s & d;
    case D3D11_LOGIC_OP_OR_REVERSE: return s | ~d;
    default: return ~s | d;
    }
}

static uint32_t mask_of(unsigned bits) { return bits >= 32 ? ~0u : (1u << bits) - 1; }

/* Target t's texel of channel values `v`, packed as its format holds them. */
static void pack(int t, const uint32_t v[4], uint8_t *out) {
    memset(out, 0, 8);
    if (t == 0) for (int c = 0; c < 4; c++) out[c] = (uint8_t)v[c];
    if (t == 1) for (int c = 0; c < 4; c++) { uint16_t h = (uint16_t)v[c]; memcpy(out + 2 * c, &h, 2); }
    if (t == 2) {
        uint32_t w = (v[0] & 0x3ff) | ((v[1] & 0x3ff) << 10) | ((v[2] & 0x3ff) << 20) | ((v[3] & 3) << 30);
        memcpy(out, &w, 4);
    }
    if (t == 3) memcpy(out, v, 8);
}

static ID3D11Device *d;
static ID3D11DeviceContext *ctx;
static ID3D11Texture2D *targets[4], *staging[4];
static ID3D11RenderTargetView *views[4];

/* Fills the targets with their own values. */
static void fill(void) {
    for (int t = 0; t < 4; t++) {
        uint8_t texel[8], texels[SIDE * SIDE * 8];
        pack(t, destinations[t], texel);
        for (int k = 0; k < SIDE * SIDE; k++) memcpy(texels + k * kinds[t].bytes, texel, kinds[t].bytes);
        ctx->lpVtbl->UpdateSubresource(ctx, (ID3D11Resource *)targets[t], 0, NULL, texels, SIDE * kinds[t].bytes, 0);
    }
}

/* Checks every target's texels after operation `op` with write mask `mask`; answers the mismatches. */
static int check(unsigned op, unsigned mask) {
    int wrong = 0;
    for (int t = 0; t < 4; t++) {
        uint32_t want[4] = {0, 0, 0, 0};
        for (unsigned c = 0; c < kinds[t].channels; c++) {
            uint32_t m = mask_of(kinds[t].bits[c]);
            want[c] = mask & (1u << c) ? apply(op, sources[t][c], destinations[t][c]) & m : destinations[t][c] & m;
        }
        uint8_t expected[8];
        pack(t, want, expected);
        ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging[t], (ID3D11Resource *)targets[t]);
        D3D11_MAPPED_SUBRESOURCE mapped;
        if (ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging[t], 0, D3D11_MAP_READ, 0, &mapped) != S_OK) return 100;
        for (int y = 0; y < SIDE; y++)
            for (int x = 0; x < SIDE; x++) {
                const uint8_t *texel = (const uint8_t *)mapped.pData + y * mapped.RowPitch + x * kinds[t].bytes;
                if (memcmp(texel, expected, kinds[t].bytes)) {
                    if (!wrong) {
                        fprintf(stderr, "op %u mask %#x target %d (%d,%d):", op, mask, t, x, y);
                        for (unsigned k = 0; k < kinds[t].bytes; k++) fprintf(stderr, " %02x/%02x", texel[k], expected[k]);
                        fprintf(stderr, "\n");
                    }
                    wrong++;
                }
            }
        ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging[t], 0);
    }
    return wrong;
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const char *where = getenv("TEZHIP_D3D11_TARGET");
#if defined(__linux__) || defined(HOST_LINUX)
    const int native = 1;
    (void)where;
#else
    const int native = !where || strcmp(where, "vulkan");    /* Metal; MoltenVK has none */
#endif
    const D3D_FEATURE_LEVEL level = native ? D3D_FEATURE_LEVEL_11_0 : TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    ID3D11Device1 *d1 = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_ID3D11Device1, (void **)&d1) == S_OK);
    D3D11_FEATURE_DATA_D3D11_OPTIONS options;
    EXPECT(d->lpVtbl->CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof(options)) == S_OK);
    EXPECT(!options.OutputMergerLogicOp == !native);

    D3D11_BLEND_DESC1 bd = {FALSE, FALSE, {{FALSE, TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE,
                                            D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_LOGIC_OP_XOR, D3D11_COLOR_WRITE_ENABLE_ALL}}};
    ID3D11BlendState1 *blend = NULL;
    if (!native) {
        EXPECT(d1->lpVtbl->CreateBlendState1(d1, &bd, &blend) == E_INVALIDARG && !blend);
        d1->lpVtbl->Release(d1);
        ctx->lpVtbl->Release(ctx);
        EXPECT(d->lpVtbl->Release(d) == 0);
        printf("logic: none on host Vulkan\n");
        return 0;
    }
    /* Refused: blending with a logic operation, or blending independently. */
    bd.RenderTarget[0].BlendEnable = TRUE;
    EXPECT(d1->lpVtbl->CreateBlendState1(d1, &bd, &blend) == E_INVALIDARG && !blend);
    bd.RenderTarget[0].BlendEnable = FALSE;
    bd.IndependentBlendEnable = TRUE;
    EXPECT(d1->lpVtbl->CreateBlendState1(d1, &bd, &blend) == E_INVALIDARG && !blend);
    bd.IndependentBlendEnable = FALSE;
    /* Reported on every target. */
    EXPECT(d1->lpVtbl->CreateBlendState1(d1, &bd, &blend) == S_OK && blend);
    D3D11_BLEND_DESC1 back;
    memset(&back, 0xcc, sizeof(back));
    blend->lpVtbl->GetDesc1(blend, &back);
    for (int t = 0; t < 8; t++) EXPECT(back.RenderTarget[t].LogicOpEnable && back.RenderTarget[t].LogicOp == D3D11_LOGIC_OP_XOR);
    blend->lpVtbl->Release(blend);

    size_t vs_size = 0, ps_size = 0;
    void *vs_code = load("vs_main", &vs_size), *ps_code = load("ps_main", &ps_size);
    EXPECT(vs_code && ps_code);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, ps_code, ps_size, NULL, &ps) == S_OK);
    uint32_t constants[16];
    for (int t = 0; t < 4; t++) memcpy(constants + 4 * t, sources[t], 16);
    D3D11_BUFFER_DESC cd = {sizeof(constants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA cdata = {constants, 0, 0};
    ID3D11Buffer *cb = NULL;
    EXPECT(d->lpVtbl->CreateBuffer(d, &cd, &cdata, &cb) == S_OK);
    for (int t = 0; t < 4; t++) {
        D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 1, kinds[t].format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
        EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &targets[t]) == S_OK);
        EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)targets[t], NULL, &views[t]) == S_OK);
        td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = 0;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &staging[t]) == S_OK);
    }
    ctx->lpVtbl->OMSetRenderTargets(ctx, 4, views, NULL);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &cb);

    int wrong = 0, checked = 0;
    const unsigned masks[2] = {D3D11_COLOR_WRITE_ENABLE_ALL, D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_BLUE};
    for (int m = 0; m < 2; m++)
        for (unsigned op = 0; op < 16; op++) {
            bd.RenderTarget[0].LogicOp = (D3D11_LOGIC_OP)op;
            bd.RenderTarget[0].RenderTargetWriteMask = (UINT8)masks[m];
            EXPECT(d1->lpVtbl->CreateBlendState1(d1, &bd, &blend) == S_OK);
            ctx->lpVtbl->OMSetBlendState(ctx, (ID3D11BlendState *)blend, NULL, 0xffffffff);
            fill();
            ctx->lpVtbl->Draw(ctx, 3, 0);
            wrong += check(op, masks[m]);
            checked += 4;
            blend->lpVtbl->Release(blend);
        }
    printf("logic: %d target checks, %d wrong texels\n", checked, wrong);
    EXPECT(wrong == 0);

    for (int t = 0; t < 4; t++) {
        views[t]->lpVtbl->Release(views[t]);
        targets[t]->lpVtbl->Release(targets[t]);
        staging[t]->lpVtbl->Release(staging[t]);
    }
    cb->lpVtbl->Release(cb);
    vs->lpVtbl->Release(vs);
    ps->lpVtbl->Release(ps);
    free(vs_code);
    free(ps_code);
    d1->lpVtbl->Release(d1);
    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->Release(ctx);
    EXPECT(d->lpVtbl->Release(d) == 0);
    printf("logic: ok\n");
    return 0;
}
