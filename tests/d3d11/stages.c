/* D3D11 draws through both stages' registers (stages.hlsl):
 * - Draw and DrawInstanced from a first vertex and instance, with SV_VertexID and SV_InstanceID
 *   counting from 0, per-instance data stepping every 2 instances and not at all (step rate 0),
 *   and R32G32B32_FLOAT, R8G8B8A8_UNORM and R16G16_SINT vertex formats;
 * - a vertex constant buffer at b1 and three pixel constant buffers at b0, b2 and b5, each renamed
 *   by WRITE_DISCARD maps between draws;
 * - views at t0 and t3 with a sampler at s1 and D3D11's default sampler at the unbound s0, and on
 *   Metal an unbound view, which reads 0;
 * - triangle and line strips.
 * Every pixel of the 8x8 RGBA32F target is checked. */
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
static ID3D11Texture2D *target, *staging;
static ID3D11RenderTargetView *rtv;
static float pixels[SIDE][SIDE][4];

static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/stages.%s.dxbc", directory, name);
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

static ID3D11VertexShader *vertex_shader(const char *name, void **code, size_t *size) {
    *code = load(name, size);
    ID3D11VertexShader *s = NULL;
    return *code && d->lpVtbl->CreateVertexShader(d, *code, *size, NULL, &s) == S_OK ? s : NULL;
}

static ID3D11PixelShader *pixel_shader(const char *name) {
    size_t size;
    void *code = load(name, &size);
    ID3D11PixelShader *s = NULL;
    HRESULT hr = code ? d->lpVtbl->CreatePixelShader(d, code, size, NULL, &s) : E_FAIL;
    free(code);
    return hr == S_OK ? s : NULL;
}

static ID3D11Buffer *buffer(UINT bind, D3D11_USAGE usage, const void *data, UINT size) {
    D3D11_BUFFER_DESC desc = {.ByteWidth = size, .Usage = usage, .BindFlags = bind,
                              .CPUAccessFlags = usage == D3D11_USAGE_DYNAMIC ? D3D11_CPU_ACCESS_WRITE : 0};
    D3D11_SUBRESOURCE_DATA init = {data, 0, 0};
    ID3D11Buffer *b = NULL;
    return d->lpVtbl->CreateBuffer(d, &desc, data ? &init : NULL, &b) == S_OK ? b : NULL;
}

static int write_constants(ID3D11Buffer *b, float x, float y) {
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
    float values[4] = {x, y, 0, 0};
    memcpy(mapped.pData, values, sizeof(values));
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)b, 0);
    return 0;
}

static void clear(void) {
    const float zero[4] = {0, 0, 0, 0};
    ctx->lpVtbl->ClearRenderTargetView(ctx, rtv, zero);
}

static int read_back(void) {
    ctx->lpVtbl->CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    EXPECT(ctx->lpVtbl->Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
    for (unsigned y = 0; y < SIDE; y++) memcpy(pixels[y], (const char *)mapped.pData + y * mapped.RowPitch, sizeof(pixels[y]));
    ctx->lpVtbl->Unmap(ctx, (ID3D11Resource *)staging, 0);
    return 0;
}

/* Compares pixel (x, y) with `expected`, naming the check. */
static int pixel(const char *check, unsigned x, unsigned y, float r, float g, float b, float a) {
    const float *p = pixels[y][x];
    if (p[0] != r || p[1] != g || p[2] != b || p[3] != a) {
        fprintf(stderr, "%s: pixel (%u, %u) is (%g, %g, %g, %g), expected (%g, %g, %g, %g)\n", check, x, y, p[0], p[1], p[2], p[3],
                r, g, b, a);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    directory = argc > 1 ? argv[1] : "tests/d3d11";
    const char *route = getenv("TEZHIP_D3D11_TARGET");
    int metal = !route || strcmp(route, "vulkan") != 0;
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &ctx) == S_OK);

    D3D11_TEXTURE2D_DESC desc = {.Width = SIDE, .Height = SIDE, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32G32B32A32_FLOAT,
                                 .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_DEFAULT, .BindFlags = D3D11_BIND_RENDER_TARGET};
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &target) == S_OK);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &desc, NULL, &staging) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    ctx->lpVtbl->OMSetRenderTargets(ctx, 1, &rtv, NULL);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    ctx->lpVtbl->RSSetViewports(ctx, 1, &viewport);

    void *points_code, *plain_code;
    size_t points_size, plain_size;
    ID3D11VertexShader *points = vertex_shader("vs_points", &points_code, &points_size);
    ID3D11VertexShader *plain = vertex_shader("vs_plain", &plain_code, &plain_size);
    ID3D11PixelShader *data = pixel_shader("ps_data"), *color = pixel_shader("ps_color"), *constants = pixel_shader("ps_constants"),
                      *textures = pixel_shader("ps_textures"), *nulls = pixel_shader("ps_nulls");
    EXPECT(points && plain && data && color && constants && textures && nulls);

    /* Slot 0: positions, element k's z k. Slot 1: per-instance colours every 2 instances.
     * Slot 2: per-instance offsets at step rate 0, element k (10k + 1, -k). */
    float positions[8][3];
    for (int k = 0; k < 8; k++) positions[k][0] = 0, positions[k][1] = 0, positions[k][2] = (float)k;
    const unsigned char colors[4][4] = {{0, 0, 0, 0}, {255, 0, 51, 255}, {0, 255, 102, 0}, {255, 255, 255, 255}};
    const short offsets[4][2] = {{1, 0}, {11, -1}, {21, -2}, {31, -3}};
    ID3D11Buffer *vertices[3] = {buffer(D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, positions, sizeof(positions)),
                                 buffer(D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, colors, sizeof(colors)),
                                 buffer(D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, offsets, sizeof(offsets))};
    EXPECT(vertices[0] && vertices[1] && vertices[2]);
    const D3D11_INPUT_ELEMENT_DESC elements[3] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"color", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 2},
        {"OFFSET", 0, DXGI_FORMAT_R16G16_SINT, 2, D3D11_APPEND_ALIGNED_ELEMENT, D3D11_INPUT_PER_INSTANCE_DATA, 0},
    };
    ID3D11InputLayout *layout = NULL, *plain_layout = NULL;
    /* Per-vertex elements step at rate 0 alone; the shader's inputs all need elements. */
    D3D11_INPUT_ELEMENT_DESC wrong[3];
    memcpy(wrong, elements, sizeof(wrong));
    wrong[0].InstanceDataStepRate = 1;
    EXPECT(d->lpVtbl->CreateInputLayout(d, wrong, 3, points_code, points_size, &layout) == E_INVALIDARG && !layout);
    EXPECT(d->lpVtbl->CreateInputLayout(d, elements, 2, points_code, points_size, &layout) == E_INVALIDARG && !layout);
    EXPECT(d->lpVtbl->CreateInputLayout(d, elements, 3, points_code, points_size, &layout) == S_OK);
    EXPECT(d->lpVtbl->CreateInputLayout(d, elements, 1, plain_code, plain_size, &plain_layout) == S_OK);
    UINT strides[3] = {12, 4, 4}, starts[3] = {0, 0, 0};
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 3, vertices, strides, starts);
    ctx->lpVtbl->IASetInputLayout(ctx, layout);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    ID3D11Buffer *vertex_constants = buffer(D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, NULL, 16);
    EXPECT(vertex_constants && !write_constants(vertex_constants, 1, 0));
    ctx->lpVtbl->VSSetConstantBuffers(ctx, 1, 1, &vertex_constants);
    ctx->lpVtbl->VSSetShader(ctx, points, NULL, 0);

    /* Ids from 0, vertex data from the first vertex, instance data from the first instance. */
    clear();
    ctx->lpVtbl->PSSetShader(ctx, data, NULL, 0);
    ctx->lpVtbl->DrawInstanced(ctx, 4, 3, 2, 1);
    if (read_back()) return 1;
    for (unsigned y = 0; y < SIDE; y++)
        for (unsigned x = 0; x < SIDE; x++) {
            int drawn = x < 4 && y < 3;
            /* Step rate 0: every instance reads the first instance's element, 1: (11, -1). */
            if (pixel("ids", x, y, drawn ? (float)x : 0, drawn ? (float)y : 0, drawn ? 2.0f + x : 0, drawn ? 1099.0f : 0)) return 1;
        }
    /* A pixel shader reading two of DATA's four components (Metal; host Vulkan takes the narrower
     * input only with VK_KHR_maintenance4, which Tezhip's host devices do not enable). */
    if (metal) {
        ID3D11PixelShader *narrow = pixel_shader("ps_narrow");
        EXPECT(narrow);
        clear();
        ctx->lpVtbl->PSSetShader(ctx, narrow, NULL, 0);
        ctx->lpVtbl->DrawInstanced(ctx, 4, 3, 2, 1);
        if (read_back()) return 1;
        for (unsigned y = 0; y < SIDE; y++)
            for (unsigned x = 0; x < SIDE; x++) {
                int drawn = x < 4 && y < 3;
                if (pixel("narrow inputs", x, y, drawn ? (float)x : 0, drawn ? (float)y : 0, 0, drawn ? 1.0f : 0)) return 1;
            }
        narrow->lpVtbl->Release(narrow);
    }
    clear();
    ctx->lpVtbl->PSSetShader(ctx, color, NULL, 0);
    ctx->lpVtbl->DrawInstanced(ctx, 1, 4, 0, 1);
    if (read_back()) return 1;
    /* Instance i reads colour element 1 + i / 2. */
    for (unsigned y = 0; y < 4; y++) {
        const unsigned char *c = colors[1 + y / 2 < 4 ? 1 + y / 2 : 3];
        if (pixel("instance steps", 0, y, c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, c[3] / 255.0f)) return 1;
    }
    /* Draw: one point. */
    clear();
    ctx->lpVtbl->PSSetShader(ctx, data, NULL, 0);
    ctx->lpVtbl->Draw(ctx, 1, 5);
    if (read_back() || pixel("draw", 0, 0, 0, 0, 5, 100) || pixel("draw", 1, 0, 0, 0, 0, 0)) return 1;

    /* Three pixel constant buffers and the vertex one, each renamed between draws. */
    ID3D11Buffer *pixel_constants[3];
    for (int i = 0; i < 3; i++) {
        pixel_constants[i] = buffer(D3D11_BIND_CONSTANT_BUFFER, D3D11_USAGE_DYNAMIC, NULL, 16);
        EXPECT(pixel_constants[i] && !write_constants(pixel_constants[i], 10.0f * (i + 1), 0));
    }
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 0, 1, &pixel_constants[0]);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 2, 1, &pixel_constants[1]);
    ctx->lpVtbl->PSSetConstantBuffers(ctx, 5, 1, &pixel_constants[2]);
    ID3D11Buffer *got[6] = {NULL};
    ctx->lpVtbl->PSGetConstantBuffers(ctx, 0, 6, got);
    EXPECT(got[0] == pixel_constants[0] && !got[1] && got[2] == pixel_constants[1] && !got[3] && !got[4] && got[5] == pixel_constants[2]);
    for (int i = 0; i < 6; i++) if (got[i]) got[i]->lpVtbl->Release(got[i]);
    ctx->lpVtbl->VSGetConstantBuffers(ctx, 1, 1, got);
    EXPECT(got[0] == vertex_constants);
    got[0]->lpVtbl->Release(got[0]);
    clear();
    ctx->lpVtbl->PSSetShader(ctx, constants, NULL, 0);
    for (int row = 0; row < 4; row++) {
        if (write_constants(vertex_constants, 1, (float)row) || write_constants(pixel_constants[1], 20.0f + row, 0)) return 1;
        if (row == 2 && write_constants(pixel_constants[2], 77, 0)) return 1;
        ctx->lpVtbl->DrawInstanced(ctx, 2, 1, 0, 0);
    }
    if (read_back()) return 1;
    for (unsigned y = 0; y < 4; y++)
        for (unsigned x = 0; x < 2; x++)
            if (pixel("constants", x, y, 10, 20.0f + y, y >= 2 ? 77 : 30, (float)x)) return 1;
    if (write_constants(vertex_constants, 1, 0)) return 1;

    /* Views at t0 and t3, s1 point and wrapping, s0 unbound: linear and clamped. */
    const float row0[2] = {0.25f, 0.75f}, row3[2] = {5, 9};
    D3D11_TEXTURE2D_DESC small = {.Width = 2, .Height = 1, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32_FLOAT,
                                  .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
    D3D11_SUBRESOURCE_DATA init0 = {row0, 8, 0}, init3 = {row3, 8, 0};
    ID3D11Texture2D *texture0 = NULL, *texture3 = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &small, &init0, &texture0) == S_OK);
    EXPECT(d->lpVtbl->CreateTexture2D(d, &small, &init3, &texture3) == S_OK);
    ID3D11ShaderResourceView *views[4] = {NULL};
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)texture0, NULL, &views[0]) == S_OK);
    EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)texture3, NULL, &views[3]) == S_OK);
    D3D11_SAMPLER_DESC point = {.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT, .AddressU = D3D11_TEXTURE_ADDRESS_WRAP,
                                .AddressV = D3D11_TEXTURE_ADDRESS_WRAP, .AddressW = D3D11_TEXTURE_ADDRESS_WRAP, .MaxLOD = 1000};
    ID3D11SamplerState *sampler = NULL;
    EXPECT(d->lpVtbl->CreateSamplerState(d, &point, &sampler) == S_OK);
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 4, views);
    ctx->lpVtbl->PSSetSamplers(ctx, 1, 1, &sampler);
    clear();
    ctx->lpVtbl->PSSetShader(ctx, textures, NULL, 0);
    ctx->lpVtbl->DrawInstanced(ctx, 1, 1, 0, 0);
    if (read_back() || pixel("textures", 0, 0, 0.75f, 5, 0.25f, 1)) return 1;
    /* s1 addressing the border instead: t3's read at u = 1.25 is the border colour's x (opaque white 1,
     * opaque black 0). */
    D3D11_SAMPLER_DESC bordered = point;
    bordered.AddressU = bordered.AddressV = bordered.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
    ID3D11SamplerState *white = NULL, *black = NULL;
    for (int k = 0; k < 4; k++) bordered.BorderColor[k] = 1;
    EXPECT(d->lpVtbl->CreateSamplerState(d, &bordered, &white) == S_OK);
    for (int k = 0; k < 3; k++) bordered.BorderColor[k] = 0;
    EXPECT(d->lpVtbl->CreateSamplerState(d, &bordered, &black) == S_OK);
    ctx->lpVtbl->PSSetSamplers(ctx, 1, 1, &white);
    clear();
    ctx->lpVtbl->DrawInstanced(ctx, 1, 1, 0, 0);
    if (read_back() || pixel("white border", 0, 0, 0.75f, 1, 0.25f, 1)) return 1;
    ctx->lpVtbl->PSSetSamplers(ctx, 1, 1, &black);
    clear();
    ctx->lpVtbl->DrawInstanced(ctx, 1, 1, 0, 0);
    if (read_back() || pixel("black border", 0, 0, 0.75f, 0, 0.25f, 1)) return 1;
    ctx->lpVtbl->PSSetSamplers(ctx, 1, 1, &sampler);
    white->lpVtbl->Release(white);
    black->lpVtbl->Release(black);
    /* Views bound to the vertex stage are not the pixel stage's. */
    ID3D11ShaderResourceView *none[4] = {NULL};
    ctx->lpVtbl->VSSetShaderResources(ctx, 0, 4, views);
    ctx->lpVtbl->PSSetShaderResources(ctx, 0, 4, none);
    ID3D11ShaderResourceView *bound = NULL;
    ctx->lpVtbl->VSGetShaderResources(ctx, 3, 1, &bound);
    EXPECT(bound == views[3]);
    bound->lpVtbl->Release(bound);
    if (metal) {
        clear();
        ctx->lpVtbl->PSSetShader(ctx, nulls, NULL, 0);
        ctx->lpVtbl->DrawInstanced(ctx, 1, 1, 0, 0);
        if (read_back() || pixel("unbound view", 0, 0, 0, 0, 0, 2)) return 1;
        ID3D11PixelShader *samples = pixel_shader("ps_null_samples");
        EXPECT(samples);
        D3D11_SAMPLER_DESC always = point;
        always.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        always.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
        ID3D11SamplerState *comparison = NULL;
        EXPECT(d->lpVtbl->CreateSamplerState(d, &always, &comparison) == S_OK);
        ctx->lpVtbl->PSSetSamplers(ctx, 2, 1, &comparison);
        clear();
        ctx->lpVtbl->PSSetShader(ctx, samples, NULL, 0);
        ctx->lpVtbl->DrawInstanced(ctx, 1, 1, 0, 0);
        if (read_back() || pixel("unbound views sampled", 0, 0, 0, 0, 0, 2)) return 1;
        comparison->lpVtbl->Release(comparison);
        samples->lpVtbl->Release(samples);
    }

    /* 40 views at t20 to t59, past a narrow table's 16 descriptors: k + 1 at t(20 + k). A changed
     * view past the 16th changes the table, and its first view again finds the first table. */
    {
        ID3D11PixelShader *wide = pixel_shader("ps_wide");
        EXPECT(wide);
        ID3D11Texture2D *cells[41] = {NULL};
        ID3D11ShaderResourceView *cell_views[41] = {NULL};
        D3D11_TEXTURE2D_DESC cell = {.Width = 1, .Height = 1, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R32_FLOAT,
                                     .SampleDesc = {1, 0}, .Usage = D3D11_USAGE_IMMUTABLE, .BindFlags = D3D11_BIND_SHADER_RESOURCE};
        for (int k = 0; k < 41; k++) {
            const float value = k < 40 ? (float)(k + 1) : 100.0f;
            D3D11_SUBRESOURCE_DATA init = {&value, 4, 0};
            EXPECT(d->lpVtbl->CreateTexture2D(d, &cell, &init, &cells[k]) == S_OK);
            EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)cells[k], NULL, &cell_views[k]) == S_OK);
        }
        ctx->lpVtbl->PSSetShaderResources(ctx, 20, 40, cell_views);
        ctx->lpVtbl->PSSetShader(ctx, wide, NULL, 0);
        /* Each draw a point on its own row (the vertex constants' y). */
        clear();
        if (write_constants(vertex_constants, 1, 0)) return 1;
        ctx->lpVtbl->DrawInstanced(ctx, 1, 1, 0, 0);
        ctx->lpVtbl->PSSetShaderResources(ctx, 20 + 30, 1, &cell_views[40]);
        if (write_constants(vertex_constants, 1, 1)) return 1;
        ctx->lpVtbl->DrawInstanced(ctx, 1, 1, 0, 0);
        ctx->lpVtbl->PSSetShaderResources(ctx, 20 + 39, 1, &cell_views[40]);
        if (write_constants(vertex_constants, 1, 2)) return 1;
        ctx->lpVtbl->DrawInstanced(ctx, 1, 1, 0, 0);
        ctx->lpVtbl->PSSetShaderResources(ctx, 20, 40, cell_views);
        if (write_constants(vertex_constants, 1, 3)) return 1;
        ctx->lpVtbl->DrawInstanced(ctx, 1, 1, 0, 0);
        if (write_constants(vertex_constants, 1, 0)) return 1;
        if (read_back() || pixel("wide table", 0, 0, 820, 40, 1, 1) || pixel("wide table changed", 0, 1, 889, 40, 1, 1) ||
            pixel("wide table changed twice", 0, 2, 949, 100, 1, 1) || pixel("wide table again", 0, 3, 820, 40, 1, 1)) return 1;
        ID3D11ShaderResourceView *empty[40] = {NULL};
        ctx->lpVtbl->PSSetShaderResources(ctx, 20, 40, empty);
        for (int k = 0; k < 41; k++) {
            cell_views[k]->lpVtbl->Release(cell_views[k]);
            cells[k]->lpVtbl->Release(cells[k]);
        }
        wide->lpVtbl->Release(wide);
    }

    /* A triangle strip over the whole target, then a line strip along row 3. */
    const float strip[4][3] = {{-1, -1, 4}, {-1, 1, 4}, {1, -1, 4}, {1, 1, 4}};
    const float line[2][3] = {{-1, 0.125f, 7}, {1, 0.125f, 7}};
    ID3D11Buffer *strip_buffer = buffer(D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, strip, sizeof(strip));
    ID3D11Buffer *line_buffer = buffer(D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_IMMUTABLE, line, sizeof(line));
    EXPECT(strip_buffer && line_buffer);
    ctx->lpVtbl->VSSetShader(ctx, plain, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, data, NULL, 0);
    ctx->lpVtbl->IASetInputLayout(ctx, plain_layout);
    clear();
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &strip_buffer, strides, starts);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ctx->lpVtbl->Draw(ctx, 4, 0);
    if (read_back()) return 1;
    for (unsigned y = 0; y < SIDE; y++)
        for (unsigned x = 0; x < SIDE; x++)
            if (pixel("triangle strip", x, y, 4, 4, 4, 4)) return 1;
    clear();
    ctx->lpVtbl->IASetVertexBuffers(ctx, 0, 1, &line_buffer, strides, starts);
    ctx->lpVtbl->IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
    ctx->lpVtbl->Draw(ctx, 2, 0);
    if (read_back()) return 1;
    for (unsigned y = 0; y < SIDE; y++)
        for (unsigned x = 1; x < SIDE - 1; x++)
            if (pixel("line strip", x, y, y == 3 ? 7 : 0, y == 3 ? 7 : 0, y == 3 ? 7 : 0, y == 3 ? 7 : 0)) return 1;

    ctx->lpVtbl->ClearState(ctx);
    ctx->lpVtbl->Release(ctx);
    printf("stages: ok\n");
    return 0;
}
