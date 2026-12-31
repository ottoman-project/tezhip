/* Pipelines switched among draws, whose shaders read different sets: 0, 1, 2 or 9 constant buffers and 0, 1 or 2 textures a
 * stage (tests/d3d11/switches.hlsl). Bindings change one at a time in a fixed random order, or not at all, and stay across
 * shaders that do not read them. Each draw covers one cell of a 16 x 16 grid; a set lost, stale or bound for another layout
 * misses the cell or its color. Frames alternate between the immediate context and a deferred one's list.
 * Arguments: the shaders' directory. */
#include <tezhip/d3d11.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define EXPECT(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
enum { CELLS = 16, SIDE = 64, DRAWS = 1024, FRAMES = 6, REGISTERS = 9, VALUES = 8, SHIFTS = 4 };
static const char *vertex_names[] = {"vs_plain", "vs_moved", "vs_twice", "vs_fetch"};
static const char *pixel_names[] = {"ps_texture", "ps_constant", "ps_tinted", "ps_twice", "ps_pair", "ps_many"};
static unsigned state = 2027;
static unsigned pick(unsigned n) { state = state * 1103515245u + 12345u; return (state >> 16) % n; }

static uint8_t code[16384];
static size_t load(const char *directory, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/switches.%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    EXPECT(f);
    size_t size = fread(code, 1, sizeof code, f);
    fclose(f);
    return size;
}

int main(int argc, char **argv) {
    EXPECT(argc == 2);
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    ID3D11DeviceContext *immediate = NULL, *deferred = NULL;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &immediate) == S_OK);
    EXPECT(d->lpVtbl->CreateDeferredContext(d, 0, &deferred) == S_OK);
    ID3D11VertexShader *vs[4];
    ID3D11PixelShader *ps[6];
    ID3D11InputLayout *layout = NULL;
    for (int k = 0; k < 4; k++) {
        const size_t size = load(argv[1], vertex_names[k]);
        EXPECT(d->lpVtbl->CreateVertexShader(d, code, size, NULL, &vs[k]) == S_OK);
        const D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
        if (!k) EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, code, size, &layout) == S_OK);
    }
    for (int k = 0; k < 6; k++) {
        const size_t size = load(argv[1], pixel_names[k]);
        EXPECT(d->lpVtbl->CreatePixelShader(d, code, size, NULL, &ps[k]) == S_OK);
    }
    /* Shifts of 0 to 3 cells right and up, in a constant buffer or a texel, and colors whose sums stay below 255. */
    static float corners[CELLS * CELLS * 6][2];
    for (int cell = 0; cell < CELLS * CELLS; cell++)
        for (int v = 0; v < 6; v++) {
            const int corner = (int[]){0, 2, 1, 1, 2, 3}[v];
            corners[6 * cell + v][0] = (float)(cell % CELLS + corner % 2) * 2 / CELLS - 1;
            corners[6 * cell + v][1] = (float)(cell / CELLS + corner / 2) * 2 / CELLS - 1;
        }
    ID3D11Buffer *vertices = NULL, *shifts[SHIFTS], *colors[VALUES];
    ID3D11ShaderResourceView *moves[SHIFTS], *textures[VALUES];
    const D3D11_BUFFER_DESC vertex_desc = {sizeof corners, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    const D3D11_SUBRESOURCE_DATA vertex_data = {corners, 0, 0};
    EXPECT(d->lpVtbl->CreateBuffer(d, &vertex_desc, &vertex_data, &vertices) == S_OK);
    int color[VALUES][3], texel[VALUES][3];
    for (int k = 0; k < VALUES + SHIFTS; k++) {
        const int shift = k - VALUES;
        float value[4] = {(float)(shift % 2) * 2 / CELLS, (float)(shift / 2) * 2 / CELLS, 0, 0}, image[4];
        memcpy(image, value, sizeof image);
        if (shift < 0)
            for (int c = 0; c < 3; c++) {
                value[c] = (float)(color[k][c] = (int)pick(24)) / 255;
                image[c] = (float)(texel[k][c] = (int)pick(80)) / 255;
            }
        const D3D11_BUFFER_DESC desc = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        const D3D11_SUBRESOURCE_DATA data = {value, 0, 0};
        EXPECT(d->lpVtbl->CreateBuffer(d, &desc, &data, shift < 0 ? &colors[k] : &shifts[shift]) == S_OK);
        const D3D11_TEXTURE2D_DESC texture_desc = {1, 1, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT,
                                                   D3D11_BIND_SHADER_RESOURCE, 0, 0};
        const D3D11_SUBRESOURCE_DATA texture_data = {image, 16, 0};
        ID3D11Texture2D *texture = NULL;
        EXPECT(d->lpVtbl->CreateTexture2D(d, &texture_desc, &texture_data, &texture) == S_OK);
        EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)texture, NULL, shift < 0 ? &textures[k] : &moves[shift]) == S_OK);
        texture->lpVtbl->Release(texture);
    }
    D3D11_TEXTURE2D_DESC target_desc = {SIDE, SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *target = NULL, *staging = NULL;
    ID3D11RenderTargetView *view = NULL;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &target_desc, NULL, &target) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &view) == S_OK);
    target_desc.Usage = D3D11_USAGE_STAGING, target_desc.BindFlags = 0, target_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &target_desc, NULL, &staging) == S_OK);

    int wrong = 0;
    for (int frame = 0; frame < FRAMES; frame++) {
        ID3D11DeviceContext *c = frame % 2 ? deferred : immediate;
        const float black[4] = {0};
        const D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
        const UINT stride = 8, zero = 0;
        static int expected[CELLS * CELLS][3];
        memset(expected, 0, sizeof expected);
        c->lpVtbl->ClearState(c);
        c->lpVtbl->ClearRenderTargetView(c, view, black);
        c->lpVtbl->OMSetRenderTargets(c, 1, &view, NULL);
        c->lpVtbl->RSSetViewports(c, 1, &viewport);
        c->lpVtbl->IASetInputLayout(c, layout);
        c->lpVtbl->IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->lpVtbl->IASetVertexBuffers(c, 0, 1, &vertices, &stride, &zero);
        int vertex_shift[2] = {0}, vertex_texel = 0, pixel_color[REGISTERS] = {0}, pixel_texel[2] = {0};
        for (UINT k = 0; k < REGISTERS; k++) {
            if (k < 2) c->lpVtbl->VSSetConstantBuffers(c, k, 1, &shifts[0]), c->lpVtbl->PSSetShaderResources(c, k, 1, &textures[0]);
            c->lpVtbl->PSSetConstantBuffers(c, k, 1, &colors[0]);
        }
        c->lpVtbl->VSSetShaderResources(c, 0, 1, &moves[0]);
        int vertex = -1, pixel = -1;
        for (int n = 0; n < DRAWS; n++) {
            /* Up to three changes, most often a pixel shader's alone. */
            for (unsigned change = pick(3) + (n == 0); change; change--) {
                const UINT at = pick(REGISTERS), of = at % 2, value = pick(VALUES);
                switch (pick(5)) {
                case 0: vertex_shift[of] = (int)(value % SHIFTS), c->lpVtbl->VSSetConstantBuffers(c, of, 1, &shifts[value % SHIFTS]); break;
                case 1: vertex_texel = (int)(value % SHIFTS), c->lpVtbl->VSSetShaderResources(c, 0, 1, &moves[value % SHIFTS]); break;
                case 2: pixel_texel[of] = (int)value, c->lpVtbl->PSSetShaderResources(c, of, 1, &textures[value]); break;
                default: {
                    const UINT r = pick(2) ? of : at;
                    pixel_color[r] = (int)value, c->lpVtbl->PSSetConstantBuffers(c, r, 1, &colors[value]);
                }
                }
            }
            if (vertex < 0 || !pick(4)) c->lpVtbl->VSSetShader(c, vs[vertex = (int)pick(4)], NULL, 0);
            if (pixel < 0 || pick(2)) c->lpVtbl->PSSetShader(c, ps[pixel = (int)pick(6)], NULL, 0);
            const int x = (int)pick(CELLS - 6), y = (int)pick(CELLS - 6);
            c->lpVtbl->Draw(c, 6, (UINT)(6 * (y * CELLS + x)));
            int right = 0, up = 0;
            const int moved[3] = {vertex == 1 || vertex == 2 ? vertex_shift[0] : 0, vertex == 2 ? vertex_shift[1] : 0, vertex == 3 ? vertex_texel : 0};
            for (int k = 0; k < 3; k++) right += moved[k] % 2, up += moved[k] / 2;
            int *out = expected[(y + up) * CELLS + x + right];
            for (int k = 0; k < 3; k++) {
                out[k] = 0;
                if (pixel == 0 || pixel == 2 || pixel == 3 || pixel == 4) out[k] += texel[pixel_texel[0]][k];
                if (pixel == 4) out[k] += texel[pixel_texel[1]][k];
                if (pixel == 1 || pixel == 2 || pixel == 3) out[k] += color[pixel_color[0]][k];
                if (pixel == 3 || pixel == 4) out[k] += color[pixel_color[1]][k];
                if (pixel == 5) for (int r = 0; r < REGISTERS; r++) out[k] += color[pixel_color[r]][k];
            }
        }
        if (c == deferred) {
            ID3D11CommandList *list = NULL;
            EXPECT(c->lpVtbl->FinishCommandList(c, 0, &list) == S_OK);
            immediate->lpVtbl->ExecuteCommandList(immediate, list, 0);
            list->lpVtbl->Release(list);
        }
        D3D11_MAPPED_SUBRESOURCE m;
        immediate->lpVtbl->CopyResource(immediate, (ID3D11Resource *)staging, (ID3D11Resource *)target);
        EXPECT(immediate->lpVtbl->Map(immediate, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &m) == S_OK);
        for (int y = 0; y < SIDE; y++)
            for (int x = 0; x < SIDE; x++) {
                const uint8_t *got = (const uint8_t *)m.pData + (size_t)y * m.RowPitch + 4 * x;
                const int *want = expected[(CELLS - 1 - y / (SIDE / CELLS)) * CELLS + x / (SIDE / CELLS)];
                int off = 0;
                for (int k = 0; k < 3; k++) off |= abs(got[k] - want[k]) > 1;
                if (off && wrong++ < 8)
                    printf("frame %d, pixel %d, %d: %d %d %d, not %d %d %d\n", frame, x, y, got[0], got[1], got[2], want[0], want[1], want[2]);
            }
        immediate->lpVtbl->Unmap(immediate, (ID3D11Resource *)staging, 0);
    }
    printf("switches: %d pixels wrong\n", wrong);
    return wrong != 0;
}
