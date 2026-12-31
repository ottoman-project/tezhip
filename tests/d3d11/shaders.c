#include <tezhip/d3d11.h>
#include <stdio.h>
#include <stdlib.h>
#include "../threads.h"
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)
static void *load(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f || fseek(f, 0, SEEK_END))
        return NULL;
    long n = ftell(f);
    if (n < 1 || n > 1048576 || fseek(f, 0, SEEK_SET)) {
        fclose(f);
        return NULL;
    }
    void *p = malloc((size_t)n);
    if (!p || fread(p, 1, (size_t)n, f) != (size_t)n) {
        free(p);
        fclose(f);
        return NULL;
    }
    *size = (size_t)n;
    fclose(f);
    return p;
}
#include "tile.h"

struct ShaderThreads {
    ID3D11Device *device;
    const void *vertex, *fragment;
    size_t vertex_size, fragment_size;
};

static int sharedShaders(void *context) {
    const struct ShaderThreads *work = context;
    ID3D11Device *d = work->device;
    for (unsigned i = 0; i < 128; ++i) {
        ID3D11VertexShader *vs = NULL;
        ID3D11PixelShader *ps = NULL;
        ID3D11Buffer *buffer = NULL;
        D3D11_BUFFER_DESC desc = {.ByteWidth = 64, .Usage = D3D11_USAGE_DEFAULT,
                                  .BindFlags = D3D11_BIND_VERTEX_BUFFER};
        EXPECT(d->lpVtbl->CreateVertexShader(d, work->vertex, work->vertex_size, NULL, &vs) == S_OK);
        EXPECT(d->lpVtbl->CreatePixelShader(d, work->fragment, work->fragment_size, NULL, &ps) == S_OK);
        EXPECT(d->lpVtbl->CreateBuffer(d, &desc, NULL, &buffer) == S_OK);
        EXPECT(vs->lpVtbl->Release(vs) == 0);
        EXPECT(buffer->lpVtbl->Release(buffer) == 0);
        EXPECT(ps->lpVtbl->Release(ps) == 0);
    }
    return 0;
}

int main(int argc, char **argv) {
    // A draw count requests timed frames; a second pixel shader follows it for the materials scene.
    EXPECT(argc >= 3 && argc <= 5);
    unsigned draws = argc >= 4 ? (unsigned)strtoul(argv[3], NULL, 10) : 256;
    EXPECT(draws >= 1 && draws <= 65536);
    D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    ID3D11DeviceContext *ctx = NULL;
    // TEZHIP_SCENE_SINGLETHREADED: a device made single-threaded, which takes no lock; the
    // single-threaded scenes alone.
    const UINT single = getenv("TEZHIP_SCENE_SINGLETHREADED") ? D3D11_CREATE_DEVICE_SINGLETHREADED : 0;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, single, &level, 1, D3D11_SDK_VERSION, &d, NULL,
                             &ctx) == S_OK);
    size_t vn = 0, pn = 0;
    void *vert = load(argv[1], &vn), *frag = load(argv[2], &pn);
    EXPECT(vert && frag);
    ID3D11VertexShader *vs = NULL, *wrong = (ID3D11VertexShader *)1;
    ID3D11PixelShader *ps = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, frag, pn, NULL, &wrong) == E_INVALIDARG && !wrong);
    EXPECT(d->lpVtbl->CreateVertexShader(d, vert, vn, NULL, NULL) == S_FALSE);
    EXPECT(d->lpVtbl->CreateVertexShader(d, vert, vn, NULL, &vs) == S_OK && vs);
    EXPECT(d->lpVtbl->CreatePixelShader(d, frag, pn, NULL, &ps) == S_OK && ps);
    if (getenv("TEZHIP_TEST_THREADS")) {
        struct ShaderThreads work = {d, vert, frag, vn, pn};
        EXPECT(checkThreads(sharedShaders, &work) == 0);
    }
    ID3D11PixelShader *alternate = NULL;
    if (argc == 5) {
        size_t an = 0;
        void *bytes = load(argv[4], &an);
        EXPECT(bytes && d->lpVtbl->CreatePixelShader(d, bytes, an, NULL, &alternate) == S_OK);
        free(bytes);
    }
    EXPECT(renderTile(d, ctx, vs, ps, alternate, vert, vn, draws, argc >= 4) == 0);
    if (alternate)
        alternate->lpVtbl->Release(alternate);
    free(vert);
    free(frag);
    ctx->lpVtbl->VSSetShader(ctx, vs, NULL, 0);
    ctx->lpVtbl->PSSetShader(ctx, ps, NULL, 0);
    vs->lpVtbl->Release(vs);
    ps->lpVtbl->Release(ps);
    UINT classes = 1;
    ID3D11VertexShader *bound = NULL;
    ctx->lpVtbl->VSGetShader(ctx, &bound, NULL, &classes);
    EXPECT(bound == vs && classes == 0);
    ctx->lpVtbl->ClearState(ctx);
    ID3D11PixelShader *empty = ps;
    ctx->lpVtbl->PSGetShader(ctx, &empty, NULL, NULL);
    EXPECT(!empty);
    ID3D11Device *owner;
    bound->lpVtbl->GetDevice(bound, &owner);
    EXPECT(owner == d);
    owner->lpVtbl->Release(owner);
    ctx->lpVtbl->VSSetShader(ctx, bound, NULL, 0);
    bound->lpVtbl->Release(bound);
    EXPECT(d->lpVtbl->GetDeviceRemovedReason(d) == S_OK);
    d->lpVtbl->Release(d);
    ctx->lpVtbl->Release(ctx);
    return 0;
}
