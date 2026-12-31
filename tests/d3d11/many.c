/* More materials than fit small caches: 300 pairs of shaders, forced.vs_main's marked and
 * forced.ps_attr's with a green of their own, each drawn over its own texel of a 300 x 1 target. The first frame draws them;
 * the second blends them, which makes a pipeline each from shaders already translated and must translate none; the third
 * repeats the second and must make nothing. TEZHIP_PACKET_COUNTS reports what each submission made. Arguments: the
 * shaders' directory. */
#include <tezhip/d3d11.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            printf("line %d: %s\n", __LINE__, #x);                                                             \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)
#define COUNT 300

static _Alignas(8) uint8_t code[4096];
static size_t load(const char *directory, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/forced.%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t size = fread(code, 1, sizeof code, f);
    fclose(f);
    return size;
}

/* A DXBC container's checksum: MD5 with its last block laid out its own way. */
static uint32_t left(uint32_t v, int by) { return v << by | v >> (32 - by); }
static void block(uint32_t s[4], const uint32_t w[16]) {
    static const int turns[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    uint32_t a = s[0], b = s[1], c = s[2], d = s[3];
    for (int i = 0; i < 64; i++) {
        uint32_t f = i < 16 ? (b & c) | (~b & d) : i < 32 ? (d & b) | (~d & c) : i < 48 ? b ^ c ^ d : c ^ (b | ~d);
        int g = i < 16 ? i : i < 32 ? (5 * i + 1) % 16 : i < 48 ? (3 * i + 5) % 16 : 7 * i % 16;
        uint32_t sum = a + f + w[g] + (uint32_t)floor(fabs(sin(i + 1)) * 4294967296.0);
        a = d; d = c; c = b;
        b += left(sum, turns[i / 16][i % 4]);
    }
    s[0] += a; s[1] += b; s[2] += c; s[3] += d;
}
static void sign(uint8_t *container, size_t size) {
    uint32_t s[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476}, w[16];
    const uint8_t *data = container + 20;
    size_t length = size - 20, tail = length % 64;
    for (size_t k = 0; k + 64 <= length; k += 64) { memcpy(w, data + k, 64); block(s, w); }
    const uint8_t end = 0x80;
    memset(w, 0, sizeof w);
    memcpy((uint8_t *)w + (tail >= 56 ? 0 : 4), data + length - tail, tail);
    memcpy((uint8_t *)w + (tail >= 56 ? 0 : 4) + tail, &end, 1);
    if (tail >= 56) { block(s, w); memset(w, 0, sizeof w); }
    w[0] = (uint32_t)length * 8;
    w[15] = (uint32_t)length * 2 | 1;
    block(s, w);
    memcpy(container + 4, s, 16);
}

/* Adds a part no one knows, holding `value`, to the container of `size` bytes in `code`: a shader that does the same with
 * bytecode of its own. Returns the new size. */
static size_t mark(size_t size, uint32_t value) {
    uint32_t words[3], *header = (uint32_t *)code;
    const uint32_t parts = header[7];
    memmove(code + 36 + 4 * parts, code + 32 + 4 * parts, size - 32 - 4 * parts);
    for (uint32_t k = 0; k < parts; k++) header[8 + k] += 4;
    header[8 + parts] = (uint32_t)size + 4;
    header[7] = parts + 1;
    header[6] = (uint32_t)size + 16;
    memcpy(words, "MANY", 4);
    words[1] = 4;
    words[2] = value;
    memcpy(code + size + 4, words, sizeof words);
    sign(code, size + 16);
    return size + 16;
}

/* What the submissions since the last call made and translated. */
static void counts(FILE *log, unsigned *created, unsigned *compiled) {
    char line[512];
    *created = *compiled = 0;
    fflush(stderr);
    clearerr(log);
    while (fgets(line, sizeof line, log)) {
        unsigned a, b;
        if (sscanf(line, "tezhip_target created=%u compiled=%u", &a, &b) == 2) { *created += a; *compiled += b; }
    }
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    setenv("TEZHIP_PACKET_COUNTS", "1", 1);
    char path[] = "/tmp/tezhip_many.XXXXXX";
    int written = mkstemp(path);
    FILE *log = fopen(path, "r");
    EXPECT(written >= 0 && log && dup2(written, 2) == 2);
    unlink(path);

    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d;
    ID3D11DeviceContext *c;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &c) == S_OK);
    size_t size = load(argv[1], "vs_main");
    ID3D11VertexShader *vs[COUNT];
    ID3D11InputLayout *layout;
    const D3D11_INPUT_ELEMENT_DESC elements[2] = {{"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                                                  {"ATTR", 0, DXGI_FORMAT_R32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    EXPECT(size && d->lpVtbl->CreateInputLayout(d, elements, 2, code, size, &layout) == S_OK);
    for (int k = 0; k < COUNT; k++) {
        size = mark(load(argv[1], "vs_main"), (uint32_t)k);
        EXPECT(d->lpVtbl->CreateVertexShader(d, code, size, NULL, &vs[k]) == S_OK);
    }
    /* The shader's literal is (0, 1, 0, 1); its green is the first 1 of its code. */
    size = load(argv[1], "ps_attr");
    EXPECT(size);
    const float one = 1;
    size_t green = 0;
    for (size_t k = size - 4; k >= 32; k -= 4)
        if (!memcmp(code + k, &one, 4)) green = k;
    EXPECT(green);
    ID3D11PixelShader *ps[COUNT];
    uint8_t signed_before[16];
    memcpy(signed_before, code + 4, 16);
    sign(code, size);
    EXPECT(!memcmp(signed_before, code + 4, 16));
    for (int k = 0; k < COUNT; k++) {
        const float value = (float)(k + 1) / 512;
        memcpy(code + green, &value, 4);
        sign(code, size);
        EXPECT(d->lpVtbl->CreatePixelShader(d, code, size, NULL, &ps[k]) == S_OK);
    }
    static const float corners[3][5] = {{-1, -1, 0, 1, 0}, {-1, 3, 0, 1, 0}, {3, -1, 0, 1, 0}};
    const D3D11_BUFFER_DESC bd = {sizeof corners, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    const D3D11_SUBRESOURCE_DATA data = {corners, 0, 0};
    ID3D11Buffer *vertices;
    EXPECT(d->lpVtbl->CreateBuffer(d, &bd, &data, &vertices) == S_OK);
    D3D11_TEXTURE2D_DESC td = {COUNT, 1, 1, 1, DXGI_FORMAT_R32G32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *target, *copy;
    ID3D11RenderTargetView *view;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &view) == S_OK);
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &copy) == S_OK);
    D3D11_BLEND_DESC blend = {.RenderTarget = {{1, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ONE,
                                                D3D11_BLEND_OP_ADD, 15}}};
    ID3D11BlendState *added;
    EXPECT(d->lpVtbl->CreateBlendState(d, &blend, &added) == S_OK);
    const UINT stride = 20, offset = 0;
    c->lpVtbl->IASetInputLayout(c, layout);
    c->lpVtbl->IASetVertexBuffers(c, 0, 1, &vertices, &stride, &offset);
    c->lpVtbl->IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->lpVtbl->OMSetRenderTargets(c, 1, &view, NULL);

    for (int frame = 0; frame < 3; frame++) {
        static const float clear[2][4] = {{0}, {0, 0.25f, 0, 0}}, factor[4] = {0};
        c->lpVtbl->ClearRenderTargetView(c, view, clear[frame != 0]);
        c->lpVtbl->OMSetBlendState(c, frame ? added : NULL, factor, ~0u);
        for (int k = 0; k < COUNT; k++) {
            const D3D11_VIEWPORT viewport = {(float)k, 0, 1, 1, 0, 1};
            c->lpVtbl->RSSetViewports(c, 1, &viewport);
            c->lpVtbl->VSSetShader(c, vs[k], NULL, 0);
            c->lpVtbl->PSSetShader(c, ps[k], NULL, 0);
            c->lpVtbl->Draw(c, 3, 0);
        }
        c->lpVtbl->CopyResource(c, (ID3D11Resource *)copy, (ID3D11Resource *)target);
        D3D11_MAPPED_SUBRESOURCE mapped;
        EXPECT(c->lpVtbl->Map(c, (ID3D11Resource *)copy, 0, D3D11_MAP_READ, 0, &mapped) == S_OK);
        for (int k = 0; k < COUNT; k++)
            EXPECT(((const float *)mapped.pData)[2 * k + 1] == (float)(k + 1) / 512 + (frame ? 0.25f : 0));
        c->lpVtbl->Unmap(c, (ID3D11Resource *)copy, 0);
        unsigned created, compiled;
        counts(log, &created, &compiled);
        printf("frame %d: created %u, translated %u\n", frame, created, compiled);
        if (frame == 0) EXPECT(compiled >= COUNT && created >= COUNT);
        if (frame == 1) EXPECT(compiled == 0 && created >= COUNT);
        if (frame == 2) EXPECT(compiled == 0 && created < 16);
    }
    return 0;
}
