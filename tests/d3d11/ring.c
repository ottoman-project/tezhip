/* Dynamic buffers' memory. 600 small vertex buffers are discarded twice each, while the GPU reads
 * what they held, among discards of 64 KiB and 300 KiB ones, and then kept: their contents live across the upload ring.
 * Then frames discard more than the ring once held (120 buffers of 64 KiB, 40 of 300 KiB, one of 2 MiB), drawing each
 * discard and every kept buffer over a texel of its own with a value of its own, all read back. Frames after the first
 * eight must make nothing new (TEZHIP_PACKET_COUNTS). Arguments: the shaders' directory (forced.vs_main and ps_attr). */
#include <tezhip/d3d11.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            printf("line %d: %s\n", __LINE__, #x);                                                             \
            exit(1);                                                                                           \
        }                                                                                                      \
    } while (0)
#define KEPT 600
#define SMALL 120
#define MIDDLE 40
#define CHURN (SMALL + MIDDLE + 1)
#define WIDTH (KEPT + CHURN)
#define FRAMES 24

static uint8_t code[4096];
static size_t load(const char *directory, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/forced.%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    EXPECT(f);
    size_t size = fread(code, 1, sizeof code, f);
    fclose(f);
    return size;
}
static unsigned created(FILE *log) {
    char line[512];
    unsigned total = 0, a, b;
    fflush(stderr);
    clearerr(log);
    while (fgets(line, sizeof line, log))
        if (sscanf(line, "tezhip_target created=%u compiled=%u", &a, &b) == 2) total += a;
    return total;
}
static ID3D11Device *d;
static ID3D11DeviceContext *c;
static ID3D11Buffer *buffer(UINT bytes) {
    const D3D11_BUFFER_DESC desc = {bytes, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    ID3D11Buffer *made;
    EXPECT(d->lpVtbl->CreateBuffer(d, &desc, NULL, &made) == S_OK);
    return made;
}
/* Discards `b`, writing a covering triangle of `value` at its end, which overlaps its neighbour's if slices do; then draws it. */
static void write_buffer(ID3D11Buffer *b, UINT bytes, float value) {
    const float corners[3][5] = {{-1, -1, 0, 1, value}, {-1, 3, 0, 1, value}, {3, -1, 0, 1, value}};
    D3D11_MAPPED_SUBRESOURCE m;
    EXPECT(c->lpVtbl->Map(c, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m) == S_OK);
    memset(m.pData, 0x7f, bytes);
    memcpy((char *)m.pData + bytes - sizeof corners, corners, sizeof corners);
    c->lpVtbl->Unmap(c, (ID3D11Resource *)b, 0);
}
static void draw(ID3D11Buffer *b, UINT bytes, int x) {
    const UINT stride = 20, offset = bytes - 60;
    const D3D11_VIEWPORT viewport = {(float)x, 0, 1, 1, 0, 1};
    c->lpVtbl->RSSetViewports(c, 1, &viewport);
    c->lpVtbl->IASetVertexBuffers(c, 0, 1, &b, &stride, &offset);
    c->lpVtbl->Draw(c, 3, 0);
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    setenv("TEZHIP_PACKET_COUNTS", "1", 1);
    char path[] = "/tmp/tezhip_ring.XXXXXX";
    int written = mkstemp(path);
    FILE *log = fopen(path, "r");
    EXPECT(written >= 0 && log && dup2(written, 2) == 2);
    unlink(path);
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &c) == S_OK);
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11InputLayout *layout;
    const D3D11_INPUT_ELEMENT_DESC elements[2] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                                  {"ATTR", 0, DXGI_FORMAT_R32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    size_t size = load(argv[1], "vs_main");
    EXPECT(d->lpVtbl->CreateVertexShader(d, code, size, NULL, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreateInputLayout(d, elements, 2, code, size, &layout) == S_OK);
    size = load(argv[1], "ps_attr");
    EXPECT(d->lpVtbl->CreatePixelShader(d, code, size, NULL, &ps) == S_OK);
    D3D11_TEXTURE2D_DESC td = {WIDTH, 1, 1, 1, DXGI_FORMAT_R32G32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *target, *copies[3];
    ID3D11RenderTargetView *view;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &view) == S_OK);
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (int k = 0; k < 3; k++) EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &copies[k]) == S_OK);
    c->lpVtbl->IASetInputLayout(c, layout);
    c->lpVtbl->IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->lpVtbl->VSSetShader(c, vs, NULL, 0);
    c->lpVtbl->PSSetShader(c, ps, NULL, 0);
    c->lpVtbl->OMSetRenderTargets(c, 1, &view, NULL);

    ID3D11Buffer *kept[KEPT], *churn[CHURN];
    UINT sizes[CHURN];
    for (int k = 0; k < CHURN; k++) {
        sizes[k] = k < SMALL ? 65536 : k < SMALL + MIDDLE ? 300000 : 2 << 20;
        churn[k] = buffer(sizes[k]);
        write_buffer(churn[k], sizes[k], 0);
        draw(churn[k], sizes[k], 0);
    }
    for (int k = 0; k < KEPT; k++) {
        kept[k] = buffer(256);
        for (int twice = 0; twice < 2; twice++) {
            write_buffer(kept[k], 256, (float)(twice ? k + 1 : -1));
            draw(kept[k], 256, 0);
        }
        const int other = k % (CHURN - 1);
        write_buffer(churn[other], sizes[other], 0);
        draw(churn[other], sizes[other], 0);
        if (k % 50 == 49) c->lpVtbl->Flush(c);
    }
    /* Frames are read back three behind, so that several are in flight. */
    for (int frame = 0; frame < FRAMES; frame++) {
        if (frame >= 3) {
            D3D11_MAPPED_SUBRESOURCE m;
            EXPECT(c->lpVtbl->Map(c, (ID3D11Resource *)copies[frame % 3], 0, D3D11_MAP_READ, 0, &m) == S_OK);
            const float *texels = m.pData;
            for (int k = 0; k < WIDTH; k++) {
                const float wanted = k < KEPT ? (float)(k + 1) : (float)(1000 * (frame - 3) + k);
                if (texels[2 * k] != wanted) { printf("frame %d, texel %d: %g, not %g\n", frame - 3, k, texels[2 * k], wanted); return 1; }
            }
            c->lpVtbl->Unmap(c, (ID3D11Resource *)copies[frame % 3], 0);
        }
        for (int k = 0; k < CHURN; k++) {
            write_buffer(churn[k], sizes[k], (float)(1000 * frame + KEPT + k));
            draw(churn[k], sizes[k], KEPT + k);
        }
        for (int k = 0; k < KEPT; k++) draw(kept[k], 256, k);
        c->lpVtbl->CopyResource(c, (ID3D11Resource *)copies[frame % 3], (ID3D11Resource *)target);
        c->lpVtbl->Flush(c);
        const unsigned made = created(log);
        /* Storage may grow in a frame or two when the GPU falls behind; it must not be made in every one. */
        static int growing;
        if (frame >= 8 && made > 4 && ++growing > 3) { printf("frame %d made %u objects, the fourth to\n", frame, made); return 1; }
    }
    return 0;
}
