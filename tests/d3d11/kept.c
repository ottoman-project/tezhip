/* A command list kept while its deferred context records others. The kept list draws 100 textures;
 * then each frame's list draws 100 that nothing drew before, read back two frames later. The sets those lists bound are used
 * again once they are gone, though the kept list, older, is alive: the last frames make nothing new (TEZHIP_PACKET_COUNTS).
 * The kept list then runs, its own sets as they were. Arguments: the shaders' directory (bias.vs_main and ps_level). */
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
#define EACH 100
#define FRAMES 60
#define SETTLED 40
#define TEXTURES (EACH * (FRAMES + 1))

static uint8_t code[8192];
static size_t load(const char *directory, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/bias.%s.dxbc", directory, name);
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
static ID3D11DeviceContext *c, *recorder;
static ID3D11VertexShader *vs;
static ID3D11PixelShader *ps;
static ID3D11RenderTargetView *view;
static ID3D11ShaderResourceView *textures[TEXTURES];

/* A list drawing textures `first` on, a texel each. */
static ID3D11CommandList *record(int first) {
    recorder->lpVtbl->IASetPrimitiveTopology(recorder, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    recorder->lpVtbl->VSSetShader(recorder, vs, NULL, 0);
    recorder->lpVtbl->PSSetShader(recorder, ps, NULL, 0);
    recorder->lpVtbl->OMSetRenderTargets(recorder, 1, &view, NULL);
    for (int k = 0; k < EACH; k++) {
        const D3D11_VIEWPORT viewport = {(float)k, 0, 1, 1, 0, 1};
        recorder->lpVtbl->RSSetViewports(recorder, 1, &viewport);
        recorder->lpVtbl->PSSetShaderResources(recorder, 0, 1, &textures[first + k]);
        recorder->lpVtbl->Draw(recorder, 3, 0);
    }
    ID3D11CommandList *list;
    EXPECT(recorder->lpVtbl->FinishCommandList(recorder, 0, &list) == S_OK);
    return list;
}
static void check(ID3D11Texture2D *copy, int first, const char *what, int frame) {
    D3D11_MAPPED_SUBRESOURCE m;
    EXPECT(c->lpVtbl->Map(c, (ID3D11Resource *)copy, 0, D3D11_MAP_READ, 0, &m) == S_OK);
    for (int k = 0; k < EACH; k++) {
        const float got = ((const float *)m.pData)[k], wanted = (float)(first + k + 1);
        if (got != wanted) { printf("%s %d, texel %d: %g, not %g\n", what, frame, k, got, wanted); exit(1); }
    }
    c->lpVtbl->Unmap(c, (ID3D11Resource *)copy, 0);
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    setenv("TEZHIP_PACKET_COUNTS", "1", 1);
    char path[] = "/tmp/tezhip_kept.XXXXXX";
    int written = mkstemp(path);
    FILE *log = fopen(path, "r");
    EXPECT(written >= 0 && log && dup2(written, 2) == 2);
    unlink(path);
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, &c) == S_OK);
    EXPECT(d->lpVtbl->CreateDeferredContext(d, 0, &recorder) == S_OK);
    size_t size = load(argv[1], "vs_main");
    EXPECT(d->lpVtbl->CreateVertexShader(d, code, size, NULL, &vs) == S_OK);
    size = load(argv[1], "ps_level");
    EXPECT(d->lpVtbl->CreatePixelShader(d, code, size, NULL, &ps) == S_OK);
    D3D11_TEXTURE2D_DESC td = {1, 1, 1, 1, DXGI_FORMAT_R32_FLOAT, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    for (int k = 0; k < TEXTURES; k++) {
        const float value = (float)(k + 1);
        const D3D11_SUBRESOURCE_DATA data = {&value, 4, 4};
        ID3D11Texture2D *t;
        EXPECT(d->lpVtbl->CreateTexture2D(d, &td, &data, &t) == S_OK);
        EXPECT(d->lpVtbl->CreateShaderResourceView(d, (ID3D11Resource *)t, NULL, &textures[k]) == S_OK);
        t->lpVtbl->Release(t);
    }
    ID3D11Texture2D *target, *copies[2];
    td.Width = EACH; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &target) == S_OK);
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D11Resource *)target, NULL, &view) == S_OK);
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (int k = 0; k < 2; k++) EXPECT(d->lpVtbl->CreateTexture2D(d, &td, NULL, &copies[k]) == S_OK);

    ID3D11CommandList *kept = record(0);
    unsigned last = 0;
    for (int frame = 0; frame < FRAMES; frame++) {
        if (frame >= 2) check(copies[frame % 2], EACH * (frame - 1), "frame", frame - 2);
        ID3D11CommandList *list = record(EACH * (frame + 1));
        c->lpVtbl->ExecuteCommandList(c, list, 0);
        list->lpVtbl->Release(list);
        c->lpVtbl->CopyResource(c, (ID3D11Resource *)copies[frame % 2], (ID3D11Resource *)target);
        c->lpVtbl->Flush(c);
        const unsigned made = created(log);
        if (frame >= SETTLED) last += made;
    }
    c->lpVtbl->ExecuteCommandList(c, kept, 0);
    kept->lpVtbl->Release(kept);
    c->lpVtbl->CopyResource(c, (ID3D11Resource *)copies[0], (ID3D11Resource *)target);
    check(copies[0], 0, "kept list", 0);
    printf("kept: %u objects made in the last %d frames\n", last, FRAMES - SETTLED);
    return last > 4;
}
