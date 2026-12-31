/* Shared resources between two Tezhip devices of the process, on Metal:
 * - order: device A renders a shared texture with a slow pixel stage (sharing.hlsl) and only flushes; device B,
 *   through the texture it opened from A's legacy handle, copies it at once and reads it. Rounds alternate colours,
 *   so a copy that ran before A's draws finished reads the colour before. Then the other way round.
 * - keyed mutex: the same handoff, A releasing the mutex with key 1 after its draws, B acquiring it with key 1;
 * - NT handles: a named handle opened with OpenSharedResource1 and OpenSharedResourceByName; each open function
 *   refuses the other kind's handle; GetSharedHandle refuses an NTHANDLE resource; tezhip_d3d11_close_handle
 *   closes the handle once, after which it opens nothing;
 * - lifetime: B's texture keeps the contents after A's texture and device are gone, and an unshared texture's
 *   GetSharedHandle is NULL.
 * On host Vulkan the same on Linux, whose drivers export memory; MoltenVK does not, and sharing is refused (E_INVALIDARG). */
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

#define MISC_SHARED 0x2u
#define MISC_SHARED_KEYEDMUTEX 0x100u
#define MISC_SHARED_NTHANDLE 0x800u
#define SIDE 256

BOOL tezhip_d3d11_close_handle(HANDLE handle);

static void *load(const char *directory, const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/sharing.%s.dxbc", directory, name);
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

/* A device with what it draws and reads with. */
struct side {
    ID3D11Device *d;
    ID3D11Device1 *d1;
    ID3D11DeviceContext *c;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11Buffer *cb;
    ID3D11Texture2D *staging;
};

static const char *directory = "tests/d3d11";

static int make_side(struct side *s) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    memset(s, 0, sizeof(*s));
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &s->d, NULL, &s->c) == S_OK);
    EXPECT(s->d->lpVtbl->QueryInterface(s->d, &IID_ID3D11Device1, (void **)&s->d1) == S_OK);
    size_t n = 0;
    void *code = load(directory, "vs_main", &n);
    EXPECT(code && s->d->lpVtbl->CreateVertexShader(s->d, code, n, NULL, &s->vs) == S_OK);
    free(code);
    code = load(directory, "ps_slow", &n);
    EXPECT(code && s->d->lpVtbl->CreatePixelShader(s->d, code, n, NULL, &s->ps) == S_OK);
    free(code);
    D3D11_BUFFER_DESC bd = {32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    EXPECT(s->d->lpVtbl->CreateBuffer(s->d, &bd, NULL, &s->cb) == S_OK);
    D3D11_TEXTURE2D_DESC sd = {SIDE, SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    EXPECT(s->d->lpVtbl->CreateTexture2D(s->d, &sd, NULL, &s->staging) == S_OK);
    return 0;
}

static void drop_side(struct side *s) {
    s->c->lpVtbl->ClearState(s->c);
    s->staging->lpVtbl->Release(s->staging);
    s->cb->lpVtbl->Release(s->cb);
    s->ps->lpVtbl->Release(s->ps);
    s->vs->lpVtbl->Release(s->vs);
    s->c->lpVtbl->Release(s->c);
    s->d1->lpVtbl->Release(s->d1);
}

/* Draws `colour` over `texture` with the slow stage, several times, and submits the work without waiting. */
static int draw_slow(struct side *s, ID3D11Texture2D *texture, const float colour[4], unsigned spins) {
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(s->d->lpVtbl->CreateRenderTargetView(s->d, (ID3D11Resource *)texture, NULL, &rtv) == S_OK);
    struct { float colour[4]; unsigned spins, pad[3]; } constants = {{colour[0], colour[1], colour[2], colour[3]}, spins, {0, 0, 0}};
    s->c->lpVtbl->UpdateSubresource(s->c, (ID3D11Resource *)s->cb, 0, NULL, &constants, 0, 0);
    D3D11_VIEWPORT viewport = {0, 0, SIDE, SIDE, 0, 1};
    s->c->lpVtbl->OMSetRenderTargets(s->c, 1, &rtv, NULL);
    s->c->lpVtbl->RSSetViewports(s->c, 1, &viewport);
    s->c->lpVtbl->IASetPrimitiveTopology(s->c, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    s->c->lpVtbl->VSSetShader(s->c, s->vs, NULL, 0);
    s->c->lpVtbl->PSSetShader(s->c, s->ps, NULL, 0);
    s->c->lpVtbl->PSSetConstantBuffers(s->c, 0, 1, &s->cb);
    for (int k = 0; k < 8; ++k) s->c->lpVtbl->Draw(s->c, 3, 0);
    s->c->lpVtbl->OMSetRenderTargets(s->c, 0, NULL, NULL);
    s->c->lpVtbl->Flush(s->c);
    rtv->lpVtbl->Release(rtv);
    return 0;
}

/* Copies `texture` and answers its texel at the far corner, which a slow draw writes last if at all. */
static unsigned read_texel(struct side *s, ID3D11Texture2D *texture) {
    s->c->lpVtbl->CopyResource(s->c, (ID3D11Resource *)s->staging, (ID3D11Resource *)texture);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (s->c->lpVtbl->Map(s->c, (ID3D11Resource *)s->staging, 0, D3D11_MAP_READ, 0, &mapped) != S_OK) return 0xdeadbeef;
    unsigned texel = ((const unsigned *)((const unsigned char *)mapped.pData + (SIDE - 1) * mapped.RowPitch))[SIDE - 1];
    s->c->lpVtbl->Unmap(s->c, (ID3D11Resource *)s->staging, 0);
    return texel;
}

static unsigned packed(const float colour[4]) {
    unsigned v = 0;
    for (int k = 0; k < 4; ++k) v |= (unsigned)(colour[k] * 255.0f + 0.5f) << (8 * k);
    return v;
}

static ID3D11Texture2D *shared_texture(struct side *s, unsigned misc) {
    D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
                               D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, misc};
    ID3D11Texture2D *t = NULL;
    return s->d->lpVtbl->CreateTexture2D(s->d, &td, NULL, &t) == S_OK ? t : NULL;
}

static HANDLE legacy_handle(ID3D11Texture2D *texture) {
    IDXGIResource *resource = NULL;
    HANDLE handle = NULL;
    if (texture->lpVtbl->QueryInterface(texture, &IID_IDXGIResource, (void **)&resource) != S_OK) return NULL;
    if (resource->lpVtbl->GetSharedHandle(resource, &handle) != S_OK) handle = NULL;
    resource->lpVtbl->Release(resource);
    return handle;
}

static const float colours[4][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 0, 1}};
static const unsigned spins = 4000;

/* Rounds of `writer` drawing and `reader` reading at once through their own textures of one resource. */
static int handoff(struct side *writer, ID3D11Texture2D *written, struct side *reader, ID3D11Texture2D *read, const char *what) {
    for (int round = 0; round < 6; ++round) {
        const float *colour = colours[round % 4];
        if (draw_slow(writer, written, colour, spins)) return 1;
        unsigned got = read_texel(reader, read);
        if (got != packed(colour)) {
            fprintf(stderr, "%s round %d: read 0x%08x, expected 0x%08x\n", what, round, got, packed(colour));
            return 1;
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    const char *where = getenv("TEZHIP_D3D11_TARGET");
    struct side a, b;
    if (make_side(&a) || make_side(&b)) return 1;

#ifdef __APPLE__
    if (where && !strcmp(where, "vulkan")) {
        D3D11_TEXTURE2D_DESC td = {SIDE, SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0,
                                   MISC_SHARED};
        ID3D11Texture2D *t = NULL;
        EXPECT(a.d->lpVtbl->CreateTexture2D(a.d, &td, NULL, &t) == E_INVALIDARG && !t);
        drop_side(&a);
        drop_side(&b);
        EXPECT(a.d->lpVtbl->Release(a.d) == 0 && b.d->lpVtbl->Release(b.d) == 0);
        printf("sharing: refused on host Vulkan\n");
        return 0;
    }
#else
    (void)where;
#endif

    /* Order through a legacy handle, both ways. */
    ID3D11Texture2D *ta = shared_texture(&a, MISC_SHARED);
    EXPECT(ta);
    HANDLE handle = legacy_handle(ta);
    EXPECT(handle && ((uintptr_t)handle & 0xc0000000u) == 0xc0000000u);
    ID3D11Texture2D *tb = NULL;
    EXPECT(b.d->lpVtbl->OpenSharedResource(b.d, handle, &IID_ID3D11Texture2D, (void **)&tb) == S_OK && tb);
    D3D11_TEXTURE2D_DESC desc;
    tb->lpVtbl->GetDesc(tb, &desc);
    EXPECT(desc.Width == SIDE && desc.MiscFlags == MISC_SHARED);
    if (handoff(&a, ta, &b, tb, "A to B") || handoff(&b, tb, &a, ta, "B to A")) return 1;
    ID3D11Texture2D *wrong = NULL;
    EXPECT(b.d1->lpVtbl->OpenSharedResource1(b.d1, handle, &IID_ID3D11Texture2D, (void **)&wrong) == E_INVALIDARG && !wrong);

    /* The keyed mutex. */
    ID3D11Texture2D *ka = shared_texture(&a, MISC_SHARED_KEYEDMUTEX);
    EXPECT(ka);
    ID3D11Texture2D *kb = NULL;
    EXPECT(b.d->lpVtbl->OpenSharedResource(b.d, legacy_handle(ka), &IID_ID3D11Texture2D, (void **)&kb) == S_OK);
    IDXGIKeyedMutex *ma = NULL, *mb = NULL;
    EXPECT(ka->lpVtbl->QueryInterface(ka, &IID_IDXGIKeyedMutex, (void **)&ma) == S_OK);
    EXPECT(kb->lpVtbl->QueryInterface(kb, &IID_IDXGIKeyedMutex, (void **)&mb) == S_OK);
    for (int round = 0; round < 6; ++round) {
        const float *colour = colours[round % 4];
        EXPECT(ma->lpVtbl->AcquireSync(ma, 0, 1000) == S_OK);
        if (draw_slow(&a, ka, colour, spins)) return 1;
        EXPECT(ma->lpVtbl->ReleaseSync(ma, 1) == S_OK);
        EXPECT(mb->lpVtbl->AcquireSync(mb, 1, 1000) == S_OK);
        unsigned got = read_texel(&b, kb);
        if (got != packed(colour)) { fprintf(stderr, "keyed round %d: read 0x%08x\n", round, got); return 1; }
        EXPECT(mb->lpVtbl->ReleaseSync(mb, 0) == S_OK);
    }
    EXPECT(mb->lpVtbl->AcquireSync(mb, 1, 0) == 0x102 /* WAIT_TIMEOUT */);
    ma->lpVtbl->Release(ma);
    mb->lpVtbl->Release(mb);
    ka->lpVtbl->Release(ka);
    kb->lpVtbl->Release(kb);

    /* NT handles. */
    ID3D11Texture2D *na = shared_texture(&a, MISC_SHARED | MISC_SHARED_NTHANDLE);
    EXPECT(na);
    IDXGIResource1 *r1 = NULL;
    EXPECT(na->lpVtbl->QueryInterface(na, &IID_IDXGIResource1, (void **)&r1) == S_OK);
    HANDLE legacy = (HANDLE)1;
    EXPECT(r1->lpVtbl->GetSharedHandle(r1, &legacy) == E_INVALIDARG && legacy == (HANDLE)1);
    static const WCHAR name[] = {'t', 'e', 'z', 'h', 'i', 'p', '-', 's', 'h', 'a', 'r', 'i', 'n', 'g', 0};
    HANDLE nt = NULL;
    EXPECT(r1->lpVtbl->CreateSharedHandle(r1, NULL, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, name, &nt) == S_OK && nt);
    ID3D11Texture2D *nb = NULL, *nc = NULL;
    EXPECT(b.d->lpVtbl->OpenSharedResource(b.d, nt, &IID_ID3D11Texture2D, (void **)&nb) == E_INVALIDARG && !nb);
    EXPECT(b.d1->lpVtbl->OpenSharedResource1(b.d1, nt, &IID_ID3D11Texture2D, (void **)&nb) == S_OK && nb);
    EXPECT(b.d1->lpVtbl->OpenSharedResourceByName(b.d1, name, DXGI_SHARED_RESOURCE_READ, &IID_ID3D11Texture2D, (void **)&nc) == S_OK && nc);
    if (handoff(&a, na, &b, nb, "NT handle")) return 1;
    EXPECT(read_texel(&b, nc) == packed(colours[1]));
    EXPECT(tezhip_d3d11_close_handle(nt) && !tezhip_d3d11_close_handle(nt));
    ID3D11Texture2D *closed = NULL;
    EXPECT(b.d1->lpVtbl->OpenSharedResource1(b.d1, nt, &IID_ID3D11Texture2D, (void **)&closed) == E_INVALIDARG && !closed);
    r1->lpVtbl->Release(r1);
    na->lpVtbl->Release(na);
    nb->lpVtbl->Release(nb);
    nc->lpVtbl->Release(nc);

    /* Lifetime: B's texture outlives A's and A itself. */
    EXPECT(handoff(&a, ta, &b, tb, "before A goes") == 0);
    ta->lpVtbl->Release(ta);
    drop_side(&a);
    EXPECT(a.d->lpVtbl->Release(a.d) == 0);
    EXPECT(read_texel(&b, tb) == packed(colours[1]));
    tb->lpVtbl->Release(tb);
    ID3D11Texture2D *gone = NULL;
    EXPECT(b.d->lpVtbl->OpenSharedResource(b.d, handle, &IID_ID3D11Texture2D, (void **)&gone) == E_INVALIDARG && !gone);
    ID3D11Texture2D *plain = shared_texture(&b, 0);
    EXPECT(plain);
    HANDLE none = (HANDLE)1;
    IDXGIResource *resource = NULL;
    EXPECT(plain->lpVtbl->QueryInterface(plain, &IID_IDXGIResource, (void **)&resource) == S_OK);
    EXPECT(resource->lpVtbl->GetSharedHandle(resource, &none) == S_OK && !none);
    resource->lpVtbl->Release(resource);
    plain->lpVtbl->Release(plain);
    drop_side(&b);
    EXPECT(b.d->lpVtbl->Release(b.d) == 0);
    printf("sharing: ok\n");
    return 0;
}
