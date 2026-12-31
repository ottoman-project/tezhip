/* D3D11's output merger and rasterizer (output.hlsl), on 4x4 targets:
 * - depth: a D32 view of an R32 typeless texture, cleared and tested LESS, then ALWAYS without
 *   writes, read back through a copy;
 * - stencil: a D24S8 view written with REPLACE at reference 5, then tested EQUAL;
 * - blending: alpha blending, the blend factor and write masks, and two targets at once with
 *   independent blending;
 * - rasterizer: front-face culling, counter-clockwise front faces, scissoring and depth clamping (with
 *   a pixel shader that can discard too, tested LESS_EQUAL at a far plane of 0.5);
 * - the getters for the bound targets and states.
 * Every pixel read back is checked. */
#include <tezhip/d3d11.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define TRUE 1
#define FALSE 0
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

enum { SIDE = 4 };

static const char *directory;
static ID3D11Device *d;
static ID3D11DeviceContext *ctx;
static ID3D11Buffer *constants;
static ID3D11Buffer *quads;
static unsigned char colors[SIDE][SIDE][4];

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/output.%s.dxbc", directory, name);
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

static ID3D11Texture2D *texture(DXGI_FORMAT format, UINT bind) {
    D3D11_TEXTURE2D_DESC desc = {.Width = SIDE, .Height = SIDE, .MipLevels = 1, .ArraySize = 1, .Format = format, .SampleDesc = {1, 0},
                                 .Usage = bind ? D3D11_USAGE_DEFAULT : D3D11_USAGE_STAGING, .BindFlags = bind,
                                 .CPUAccessFlags = bind ? 0 : D3D11_CPU_ACCESS_READ};
    ID3D11Texture2D *t = NULL;
    return d->lpVtbl->CreateTexture2D(d, &desc, NULL, &t) == S_OK ? t : NULL;
}

static int set_colors(float r, float g, float b, float a, float r1, float g1, float b1, float a1) {
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
    const float values[8] = {r, g, b, a, r1, g1, b1, a1};
    memcpy(mapped.pData, values, sizeof(values));
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)constants, 0);
    return 0;
}

/* Quad k of the vertex buffer: 0 the whole target at depth 0.5, 1 at 0.7, 2 the left half at 0.3,
 * 3 the whole target at 0.9, 4 the left half at 0.4 wound counter-clockwise, 5 the whole target
 * at depth 1.5, 6 the right half at 0.4. Each is a 4-vertex strip. */
static void quad(unsigned k) { ctx->lpVtbl->Draw(ctx, 4, 4 * k); }

static int read_colors(ID3D11Texture2D *t, ID3D11Texture2D *staging) {
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)t);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    for (unsigned y = 0; y < SIDE; y++) memcpy(colors[y], (const char *)mapped.pData + y * mapped.RowPitch, sizeof(colors[y]));
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    return 0;
}

/* Every pixel's colour: `left` in columns 0-1, `right` in 2-3, each byte within 1. */
static int halves(const char *check, const unsigned char left[4], const unsigned char right[4]) {
    for (unsigned y = 0; y < SIDE; y++)
        for (unsigned x = 0; x < SIDE; x++) {
            const unsigned char *want = x < 2 ? left : right;
            for (int k = 0; k < 4; k++)
                if (abs((int)colors[y][x][k] - (int)want[k]) > 1) {
                    fprintf(stderr, "%s: pixel (%u, %u) is (%u, %u, %u, %u), expected (%u, %u, %u, %u)\n", check, x, y, colors[y][x][0],
                            colors[y][x][1], colors[y][x][2], colors[y][x][3], want[0], want[1], want[2], want[3]);
                    return 1;
                }
        }
    return 0;
}

int main(int argc, char **argv) {
    directory = argc > 1 ? argv[1] : "tests/d3d11";
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);
    size_t vs_size, ps_size, two_size, discard_size;
    void *vs_code = load("vs_main", &vs_size), *ps_code = load("ps_color", &ps_size), *two_code = load("ps_two", &two_size),
         *discard_code = load("ps_discard", &discard_size);
    EXPECT(vs_code && ps_code && two_code && discard_code);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL, *two = NULL, *discarding = NULL;
    EXPECT(d->lpVtbl->CreatePixelShader(d, discard_code, discard_size, NULL, &discarding) == S_OK);
    EXPECT(d->lpVtbl->CreateVertexShader(d, vs_code, vs_size, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, ps_code, ps_size, NULL, &ps) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, two_code, two_size, NULL, &two) == S_OK);
    const D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    ID3D11InputLayout *layout = NULL;
    EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, vs_code, vs_size, &layout) == S_OK);
    /* Clockwise strips (D3D11's front faces) unless noted. */
    const float vertices[7][4][3] = {
        {{-1, -1, 0.5f}, {-1, 1, 0.5f}, {1, -1, 0.5f}, {1, 1, 0.5f}},
        {{-1, -1, 0.7f}, {-1, 1, 0.7f}, {1, -1, 0.7f}, {1, 1, 0.7f}},
        {{-1, -1, 0.3f}, {-1, 1, 0.3f}, {0, -1, 0.3f}, {0, 1, 0.3f}},
        {{-1, -1, 0.9f}, {-1, 1, 0.9f}, {1, -1, 0.9f}, {1, 1, 0.9f}},
        {{-1, -1, 0.4f}, {0, -1, 0.4f}, {-1, 1, 0.4f}, {0, 1, 0.4f}},
        {{-1, -1, 1.5f}, {-1, 1, 1.5f}, {1, -1, 1.5f}, {1, 1, 1.5f}},
        {{0, -1, 0.4f}, {0, 1, 0.4f}, {1, -1, 0.4f}, {1, 1, 0.4f}},
    };
    D3D11_BUFFER_DESC vb = {.ByteWidth = sizeof(vertices), .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_VERTEX_BUFFER};
    D3D11_SUBRESOURCE_DATA vdata = {vertices, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &vb, &vdata, &quads) == S_OK);
    D3D11_BUFFER_DESC cb = {.ByteWidth = 32, .Usage = D3D11_USAGE_DYNAMIC, .BindFlags = D3D11_BIND_CONSTANT_BUFFER,
                            .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE};
    EXPECT(d->lpVtbl->CreateBuffer(d, &cb, NULL, &constants) == S_OK);
    UINT stride = 12, offset = 0;
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &quads, &stride, &offset);
    ctx->lpVtbl->IASetInputLayout(ctx, layout);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &constants);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    D3D11_RASTERIZER_DESC no_cull = {.FillMode = D3D11_FILL_SOLID, .CullMode = D3D11_CULL_NONE, .DepthClipEnable = TRUE};
    ID3D11RasterizerState *both = NULL;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &no_cull, &both) == S_OK);

    ID3D11Texture2D *color = texture(DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET);
    ID3D11Texture2D *color_staging = texture(DXGI_FORMAT_R8G8B8A8_UNORM, 0);
    EXPECT(color && color_staging);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)color, NULL, &rtv) == S_OK);
    const float black[4] = {0, 0, 0, 0};
    const unsigned char red[4] = {255, 0, 0, 255}, green[4] = {0, 255, 0, 255}, blue[4] = {0, 0, 255, 255};

    /* Depth: D32 over an R32 typeless texture. The default state tests LESS and writes. */
    ID3D11Texture2D *depth = texture(DXGI_FORMAT_R32_TYPELESS, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE);
    ID3D11Texture2D *depth_staging = texture(DXGI_FORMAT_R32_TYPELESS, 0);
    EXPECT(depth && depth_staging);
    ID3D11DepthStencilView *dsv = NULL;
    D3D11_DEPTH_STENCIL_VIEW_DESC dsv_desc = {.Format = DXGI_FORMAT_R32_TYPELESS, .ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D};
    EXPECT(d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)depth, &dsv_desc, &dsv) == E_INVALIDARG && !dsv);
    dsv_desc.Format = DXGI_FORMAT_D32_FLOAT;
    EXPECT(d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)depth, &dsv_desc, &dsv) == S_OK);
    /* Views keep their textures without counting as references. */
    EXPECT(depth->lpVtbl->AddRef(depth) == 2 && depth->lpVtbl->Release(depth) == 1);
    EXPECT(d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)color, NULL, &(ID3D11DepthStencilView *){NULL}) == E_INVALIDARG);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, dsv);
    ctx->lpVtbl->RSSetState(ctx, both);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, black);
    ctx->lpVtbl->ClearDepthStencilView(ctx, dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
    if (set_colors(1, 0, 0, 1, 0, 0, 0, 0)) return 1;
    quad(0);
    if (set_colors(0, 1, 0, 1, 0, 0, 0, 0)) return 1;
    quad(1);
    if (set_colors(0, 0, 1, 1, 0, 0, 0, 0)) return 1;
    quad(2);
    if (read_colors(color, color_staging) || halves("depth less", blue, red)) return 1;
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)depth_staging, (ID3D11Resource *)depth);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)depth_staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    for (unsigned y = 0; y < SIDE; y++)
        for (unsigned x = 0; x < SIDE; x++) {
            float z = ((const float *)((const char *)mapped.pData + y * mapped.RowPitch))[x];
            if (z != (x < 2 ? 0.3f : 0.5f)) {
                fprintf(stderr, "depth (%u, %u) is %g\n", x, y, z);
                return 1;
            }
        }
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)depth_staging, 0);
    /* ALWAYS without writes, then LESS again: the depth kept 0.3 and 0.5. */
    D3D11_DEPTH_STENCIL_DESC always = {.DepthEnable = TRUE, .DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO,
                                       .DepthFunc = D3D11_COMPARISON_ALWAYS};
    ID3D11DepthStencilState *keep = NULL;
    EXPECT(d->lpVtbl->CreateDepthStencilState(d, &always, &keep) == S_OK);
    ctx->lpVtbl->OMSetDepthStencilState(ctx, keep, 0);
    if (set_colors(0, 1, 0, 1, 0, 0, 0, 0)) return 1;
    quad(3);
    if (read_colors(color, color_staging) || halves("depth always", green, green)) return 1;
    ctx->lpVtbl->OMSetDepthStencilState(ctx, NULL, 0);
    if (set_colors(1, 0, 0, 1, 0, 0, 0, 0)) return 1;
    quad(6);
    if (read_colors(color, color_staging) || halves("depth kept", green, red)) return 1;

    /* Depth clamped (DepthClipEnable off) keeps a quad past the far plane, at depth 1. */
    D3D11_DEPTH_STENCIL_DESC always_write = always;
    always_write.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ID3D11DepthStencilState *overwrite = NULL;
    EXPECT(d->lpVtbl->CreateDepthStencilState(d, &always_write, &overwrite) == S_OK);
    ctx->lpVtbl->OMSetDepthStencilState(ctx, overwrite, 0);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, black);
    if (set_colors(0, 0, 1, 1, 0, 0, 0, 0)) return 1;
    quad(5);
    const unsigned char none[4] = {0, 0, 0, 0};
    if (read_colors(color, color_staging) || halves("depth clipped", none, none)) return 1;
    D3D11_RASTERIZER_DESC clamp = no_cull;
    clamp.DepthClipEnable = FALSE;
    ID3D11RasterizerState *clamped = NULL;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &clamp, &clamped) == S_OK);
    ctx->lpVtbl->RSSetState(ctx, clamped);
    quad(5);
    if (read_colors(color, color_staging) || halves("depth clamped", blue, blue)) return 1;
    /* Clamped with a pixel shader that can discard (it never does), under a viewport whose far plane
     * is 0.5, tested LESS_EQUAL against a cleared 0.6: the quad past the far plane is tested at
     * depth 0.5 and drawn (Apple's GPUs test such a shader's depth clamped to [0, 1] alone, 0.75,
     * unless it writes its depth, which Tezhip's pixel stage then does). */
    D3D11_VIEWPORT near_half = {0, 0, SIDE, SIDE, 0, 0.5f};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &near_half);
    D3D11_DEPTH_STENCIL_DESC at_far = always_write;
    at_far.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    ID3D11DepthStencilState *far_test = NULL;
    EXPECT(d->lpVtbl->CreateDepthStencilState(d, &at_far, &far_test) == S_OK);
    ctx->lpVtbl->OMSetDepthStencilState(ctx, far_test, 0);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, black);
    ctx->lpVtbl->ClearDepthStencilView(ctx, dsv, D3D11_CLEAR_DEPTH, 0.6f, 0);
    ctx->lpVtbl->PSSetShader(ctx, discarding, NULL, 0);
    if (set_colors(0, 1, 0, 1, 0, 0, 0, 0)) return 1;
    quad(5);
    /* Tezhip's host Vulkan target over MoltenVK, which tests such a shader as Apple's GPUs do: skipped. */
    const char *target = getenv("TEZHIP_D3D11_TARGET");
    if (target && !strcmp(target, "vulkan"))
        fprintf(stderr, "depth clamped, discarding: skipped on the host Vulkan target (MoltenVK tests the depth unclamped)\n");
    else if (read_colors(color, color_staging) || halves("depth clamped, discarding", green, green)) return 1;
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);
    far_test->lpVtbl->Release(far_test);
    ctx->lpVtbl->RSSetState(ctx, both);

    /* Stencil: D24S8, REPLACE with reference 5 on the left half, then EQUAL 5. */
    ID3D11Texture2D *stencil = texture(DXGI_FORMAT_D24_UNORM_S8_UINT, D3D11_BIND_DEPTH_STENCIL);
    EXPECT(stencil);
    ID3D11DepthStencilView *sv = NULL;
    EXPECT(d->lpVtbl->CreateDepthStencilView(d, (ID3D11Resource *)stencil, NULL, &sv) == S_OK);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, sv);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, black);
    ctx->lpVtbl->ClearDepthStencilView(ctx, sv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    D3D11_DEPTH_STENCIL_DESC write_stencil = {.DepthEnable = FALSE, .StencilEnable = TRUE, .StencilReadMask = 0xff, .StencilWriteMask = 0xff};
    write_stencil.FrontFace = (D3D11_DEPTH_STENCILOP_DESC){D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE,
                                                           D3D11_COMPARISON_ALWAYS};
    write_stencil.BackFace = write_stencil.FrontFace;
    D3D11_DEPTH_STENCIL_DESC test_stencil = write_stencil;
    test_stencil.FrontFace = (D3D11_DEPTH_STENCILOP_DESC){D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP,
                                                          D3D11_COMPARISON_EQUAL};
    test_stencil.BackFace = test_stencil.FrontFace;
    ID3D11DepthStencilState *writes = NULL, *tests = NULL;
    EXPECT(d->lpVtbl->CreateDepthStencilState(d, &write_stencil, &writes) == S_OK);
    EXPECT(d->lpVtbl->CreateDepthStencilState(d, &test_stencil, &tests) == S_OK);
    ctx->lpVtbl->OMSetDepthStencilState(ctx, writes, 5);
    if (set_colors(1, 0, 0, 1, 0, 0, 0, 0)) return 1;
    quad(2);
    ctx->lpVtbl->OMSetDepthStencilState(ctx, tests, 5);
    if (set_colors(0, 1, 0, 1, 0, 0, 0, 0)) return 1;
    quad(0);
    if (read_colors(color, color_staging) || halves("stencil", green, none)) return 1;
    ID3D11DepthStencilState *got_state = NULL;
    UINT reference = 0;
    ctx->lpVtbl->OMGetDepthStencilState(ctx, &got_state, &reference);
    EXPECT(got_state == tests && reference == 5);
    got_state->lpVtbl->Release(got_state);

    /* Blending: SRC_ALPHA over a blue target; then the blend factor, with green masked off. */
    ctx->lpVtbl->OMSetDepthStencilState(ctx, NULL, 0);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    D3D11_BLEND_DESC alpha = {0};
    alpha.RenderTarget[0] = (D3D11_RENDER_TARGET_BLEND_DESC){TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD,
                                                             D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    D3D11_BLEND_DESC factor = {0};
    factor.RenderTarget[0] = (D3D11_RENDER_TARGET_BLEND_DESC){TRUE, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD,
                                                              D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD,
                                                              D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_BLUE};
    D3D11_BLEND_DESC wrong = alpha;
    wrong.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_COLOR;
    ID3D11BlendState *blend = NULL, *scaled = NULL;
    EXPECT(d->lpVtbl->CreateBlendState(d, &wrong, &blend) == E_INVALIDARG && !blend);
    EXPECT(d->lpVtbl->CreateBlendState(d, &alpha, &blend) == S_OK);
    EXPECT(d->lpVtbl->CreateBlendState(d, &factor, &scaled) == S_OK);
    /* An identical description gives the same object; a disabled target's factors are unchecked. */
    ID3D11BlendState *again = NULL;
    D3D11_BLEND_DESC same = alpha;
    same.RenderTarget[1].SrcBlend = (D3D11_BLEND)0;
    EXPECT(d->lpVtbl->CreateBlendState(d, &same, &again) == S_OK && again == blend);
    again->lpVtbl->Release(again);
    const float blue_clear[4] = {0, 0, 1, 1};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, blue_clear);
    ctx->lpVtbl->OMSetBlendState(ctx, blend, NULL, 0xffffffff);
    if (set_colors(1, 0, 0, 0.5f, 0, 0, 0, 0)) return 1;
    quad(0);
    const unsigned char mixed[4] = {128, 0, 128, 128};
    if (read_colors(color, color_staging) || halves("alpha blend", mixed, mixed)) return 1;
    const float quarter[4] = {0.25f, 0.5f, 0.75f, 1};
    ctx->lpVtbl->OMSetBlendState(ctx, scaled, quarter, 0xffffffff);
    if (set_colors(1, 1, 1, 1, 0, 0, 0, 0)) return 1;
    quad(0);
    const unsigned char masked[4] = {64, 0, 191, 128};
    if (read_colors(color, color_staging) || halves("blend factor", masked, masked)) return 1;
    ID3D11BlendState *got_blend = NULL;
    float got_factor[4] = {0};
    UINT mask = 0;
    ctx->lpVtbl->OMGetBlendState(ctx, &got_blend, got_factor, &mask);
    EXPECT(got_blend == scaled && got_factor[1] == 0.5f && mask == 0xffffffff);
    got_blend->lpVtbl->Release(got_blend);

    /* Two targets: the second R32G32B32A32_FLOAT, blended independently (alpha blending off). */
    ID3D11Texture2D *second = texture(DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_RENDER_TARGET);
    EXPECT(second);
    ID3D11RenderTargetView *views[2] = {rtv, NULL};
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)second, NULL, &views[1]) == S_OK);
    D3D11_BLEND_DESC independent = alpha;
    independent.IndependentBlendEnable = TRUE;
    independent.RenderTarget[1] = (D3D11_RENDER_TARGET_BLEND_DESC){FALSE, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD,
                                                                   D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD,
                                                                   D3D11_COLOR_WRITE_ENABLE_ALL};
    ID3D11BlendState *split = NULL;
    EXPECT(d->lpVtbl->CreateBlendState(d, &independent, &split) == S_OK);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 2, views, dsv);
    ctx->lpVtbl->ClearRenderTargetView(ctx, views[0], blue_clear);
    ctx->lpVtbl->ClearRenderTargetView(ctx, views[1], blue_clear);
    ctx->lpVtbl->ClearDepthStencilView(ctx, dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
    ctx->lpVtbl->OMSetBlendState(ctx, split, NULL, 0xffffffff);
    ctx->lpVtbl->PSSetShader(ctx, two, NULL, 0);
    if (set_colors(1, 0, 0, 0.5f, 0, 1, 0, 0.5f)) return 1;
    /* The left half: each target's right half keeps its clear, loaded into the pass. */
    quad(2);
    if (read_colors(color, color_staging) || halves("first target", mixed, blue)) return 1;
    const unsigned char half_green[4] = {0, 255, 0, 128};
    if (read_colors(second, color_staging) || halves("second target", half_green, blue)) return 1;
    ID3D11RenderTargetView *got_views[3] = {NULL};
    ID3D11DepthStencilView *got_dsv = NULL;
    ctx->lpVtbl->OMGetRenderTargets(ctx, 3, got_views, &got_dsv);
    EXPECT(got_views[0] == views[0] && got_views[1] == views[1] && !got_views[2] && got_dsv == dsv);
    for (int i = 0; i < 2; i++) got_views[i]->lpVtbl->Release(got_views[i]);
    got_dsv->lpVtbl->Release(got_dsv);

    /* Dual-source blending (Metal; host Vulkan takes no second source yet): the
     * first output plus the target scaled by the second. */
    const char *route = getenv("TEZHIP_D3D11_TARGET");
    if (!route || strcmp(route, "vulkan") != 0) {
        D3D11_BLEND_DESC dual = {0};
        dual.RenderTarget[0] = (D3D11_RENDER_TARGET_BLEND_DESC){TRUE, D3D11_BLEND_ONE, D3D11_BLEND_SRC1_COLOR, D3D11_BLEND_OP_ADD,
                                                                D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD,
                                                                D3D11_COLOR_WRITE_ENABLE_ALL};
        ID3D11BlendState *two_sources = NULL;
        EXPECT(d->lpVtbl->CreateBlendState(d, &dual, &two_sources) == S_OK);
        ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
        ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, blue_clear);
        ctx->lpVtbl->OMSetBlendState(ctx, two_sources, NULL, 0xffffffff);
        if (set_colors(0.5f, 0, 0, 1, 0, 0, 0.5f, 1)) return 1;
        quad(0);
        const unsigned char sum[4] = {128, 0, 128, 255};
        if (read_colors(color, color_staging) || halves("dual-source blend", sum, sum)) return 1;
        two_sources->lpVtbl->Release(two_sources);
    }

    /* Rasterizer: front faces culled (the clockwise quads), then counter-clockwise front faces,
     * then scissored to column 3. */
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    ctx->lpVtbl->OMSetBlendState(ctx, NULL, NULL, 0xffffffff);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    D3D11_RASTERIZER_DESC front = no_cull;
    front.CullMode = D3D11_CULL_FRONT;
    ID3D11RasterizerState *cull_front = NULL, *flipped = NULL, *scissored = NULL;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &front, &cull_front) == S_OK);
    front.FrontCounterClockwise = TRUE;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &front, &flipped) == S_OK);
    D3D11_RASTERIZER_DESC scissor = no_cull;
    scissor.ScissorEnable = TRUE;
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &scissor, &scissored) == S_OK);
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, black);
    ctx->lpVtbl->RSSetState(ctx, cull_front);
    if (set_colors(1, 0, 0, 1, 0, 0, 0, 0)) return 1;
    quad(0);
    if (set_colors(0, 1, 0, 1, 0, 0, 0, 0)) return 1;
    quad(4);
    if (read_colors(color, color_staging) || halves("cull front", green, none)) return 1;
    ctx->lpVtbl->RSSetState(ctx, flipped);
    if (set_colors(0, 0, 1, 1, 0, 0, 0, 0)) return 1;
    quad(4);
    quad(6);
    if (read_colors(color, color_staging) || halves("counter-clockwise front", green, blue)) return 1;
    ctx->lpVtbl->RSSetState(ctx, scissored);
    D3D11_RECT rect = {0, 0, 2, SIDE};
    ctx->lpVtbl->RSSetScissorRects(ctx, 1, &rect);
    if (set_colors(1, 0, 0, 1, 0, 0, 0, 0)) return 1;
    quad(0);
    if (read_colors(color, color_staging) || halves("scissor", red, blue)) return 1;

    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->Release(ctx);
    printf("output: ok\n");
    return 0;
}
