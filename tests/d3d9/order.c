// Direct3D 9's state calls keep their order and their answers, however many come before a call that asks something (in 32-bit programs they
// wait): more of them than any queue holds; what their pointers showed when they were made; refusals and
// what those leave as it was; objects let go right after they were set; state blocks; a device handed to another thread, and two devices
// on two threads.
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)
#define D(method, ...) device->lpVtbl->method(device, __VA_ARGS__)

static DWORD render(IDirect3DDevice9 *device, D3DRENDERSTATETYPE state) {
    DWORD value = 0xdeadbeef;
    D(GetRenderState, state, &value);
    return value;
}
static ULONG refs(void *object) { IUnknown *o = object; o->lpVtbl->AddRef(o); return o->lpVtbl->Release(o); }

// `rounds` of every constant row and a render state, each round's read back.
static int rounds_of(IDirect3DDevice9 *device, unsigned rounds, unsigned seed) {
    for (unsigned r = 0; r < rounds; ++r) {
        float rows[4][4], seen[256][4];
        for (unsigned at = 0; at < 256; at += 4) {
            for (int k = 0; k < 16; ++k) rows[k / 4][k % 4] = (float)(seed + r * 1000 + at * 4 + (unsigned)k);
            EXPECT(D(SetVertexShaderConstantF, at, rows[0], 4) == D3D_OK);
            memset(rows, 0xff, sizeof rows);                      // the program's again
            EXPECT(D(SetRenderState, D3DRS_BLENDFACTOR, seed + at) == D3D_OK);
        }
        EXPECT(render(device, D3DRS_BLENDFACTOR) == seed + 252);
        EXPECT(D(GetVertexShaderConstantF, 0, seen[0], 256) == D3D_OK);
        for (unsigned k = 0; k < 1024; ++k) EXPECT(seen[k / 4][k % 4] == (float)(seed + r * 1000 + k));
    }
    return 0;
}

struct work { IDirect3DDevice9 *device; unsigned rounds, seed; int failed; };
static void *on_thread(void *given) {
    struct work *w = given;
    w->failed = rounds_of(w->device, w->rounds, w->seed);
    return NULL;
}
static void *read_state(void *given) {
    struct work *w = given;
    w->failed = render(w->device, D3DRS_ALPHAREF) != w->seed;
    w->device->lpVtbl->SetRenderState(w->device, D3DRS_ALPHAREF, w->seed + 1);
    return NULL;
}

static int check(IDirect3DDevice9 *device, IDirect3DDevice9 *other) {
    EXPECT(rounds_of(device, 8, 1) == 0);

    // Refused, with the state as it was.
    float rows[256][4] = {{0}};
    rows[0][0] = 5;
    EXPECT(D(SetVertexShaderConstantF, 250, rows[0], 6) == D3D_OK && D(SetVertexShaderConstantF, 250, rows[0], 7) == D3DERR_INVALIDCALL);
    EXPECT(D(SetVertexShaderConstantF, 0, NULL, 1) == D3DERR_INVALIDCALL && D(SetPixelShaderConstantF, 224, rows[0], 1) == D3DERR_INVALIDCALL);
    EXPECT(D(SetPixelShaderConstantI, 15, (const int *)rows, 2) == D3DERR_INVALIDCALL && D(SetVertexShaderConstantB, 17, (const BOOL *)rows, 0) == D3DERR_INVALIDCALL);
    D3DVIEWPORT9 view = {1, 2, 3, 4, 0, 1}, seen;
    EXPECT(D(SetViewport, &view) == D3D_OK);
    view.Width = 0;
    EXPECT(D(SetViewport, &view) == D3DERR_INVALIDCALL && D(SetViewport, NULL) == D3DERR_INVALIDCALL);
    EXPECT(D(GetViewport, &seen) == D3D_OK && seen.X == 1 && seen.Width == 3 && seen.Height == 4);
    EXPECT(D(SetSamplerState, 16, D3DSAMP_ADDRESSU, 1) == D3DERR_INVALIDCALL && D(SetSamplerState, 0, (D3DSAMPLERSTATETYPE)14, 1) == D3DERR_INVALIDCALL);
    EXPECT(D(SetSamplerState, D3DVERTEXTEXTURESAMPLER3, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP) == D3D_OK);
    EXPECT(D(SetRenderState, (D3DRENDERSTATETYPE)256, 1) == D3DERR_INVALIDCALL);
    EXPECT(D(SetStreamSourceFreq, 0, D3DSTREAMSOURCE_INSTANCEDATA | 1) == D3DERR_INVALIDCALL && D(SetStreamSourceFreq, 1, 0) == D3DERR_INVALIDCALL);
    EXPECT(D(SetTransform, D3DTS_VIEW, NULL) == D3DERR_INVALIDCALL && D(SetMaterial, NULL) == D3DERR_INVALIDCALL);

    // Objects: another kind, and another device's.
    IDirect3DVertexBuffer9 *vertices, *others;
    IDirect3DIndexBuffer9 *indices;
    IDirect3DTexture9 *texture, *strange;
    EXPECT(D(CreateVertexBuffer, 64, 0, 0, D3DPOOL_DEFAULT, &vertices, NULL) == D3D_OK && D(CreateIndexBuffer, 64, 0, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &indices, NULL) == D3D_OK);
    EXPECT(D(CreateTexture, 4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &texture, NULL) == D3D_OK);
    EXPECT(other->lpVtbl->CreateTexture(other, 4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &strange, NULL) == D3D_OK);
    EXPECT(other->lpVtbl->CreateVertexBuffer(other, 64, 0, 0, D3DPOOL_DEFAULT, &others, NULL) == D3D_OK);
    EXPECT(D(SetTexture, 0, (IDirect3DBaseTexture9 *)texture) == D3D_OK && D(SetTexture, 0, (IDirect3DBaseTexture9 *)strange) == D3DERR_INVALIDCALL);
    EXPECT(D(SetTexture, 0, (IDirect3DBaseTexture9 *)vertices) == D3DERR_INVALIDCALL && D(SetTexture, 17, NULL) == D3DERR_INVALIDCALL);
    IDirect3DBaseTexture9 *bound = NULL;
    EXPECT(D(GetTexture, 0, &bound) == D3D_OK && bound == (IDirect3DBaseTexture9 *)texture);
    bound->lpVtbl->Release(bound);
    EXPECT(D(SetStreamSource, 0, vertices, 4, 16) == D3D_OK && D(SetStreamSource, 0, vertices, 2, 16) == D3DERR_INVALIDCALL);
    EXPECT(D(SetStreamSource, 16, vertices, 0, 16) == D3DERR_INVALIDCALL && D(SetStreamSource, 0, others, 0, 16) == D3DERR_INVALIDCALL);
    EXPECT(D(SetStreamSource, 0, (IDirect3DVertexBuffer9 *)indices, 0, 16) == D3DERR_INVALIDCALL && D(SetIndices, (IDirect3DIndexBuffer9 *)vertices) == D3DERR_INVALIDCALL);
    EXPECT(D(SetIndices, indices) == D3D_OK && D(SetVertexShader, (IDirect3DVertexShader9 *)texture) == D3DERR_INVALIDCALL);

    // Let go right after they were set: the device's own hold keeps them, until it lets go too.
    for (int k = 0; k < 200; ++k) {
        IDirect3DTexture9 *brief;
        EXPECT(D(CreateTexture, 4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &brief, NULL) == D3D_OK);
        EXPECT(D(SetTexture, k % 8, (IDirect3DBaseTexture9 *)brief) == D3D_OK && brief->lpVtbl->Release(brief) == 0);
    }
    EXPECT(D(SetTexture, 0, (IDirect3DBaseTexture9 *)texture) == D3D_OK && refs(texture) == 1);
    for (DWORD k = 0; k < 8; ++k) EXPECT(D(SetTexture, k, NULL) == D3D_OK);
    EXPECT(D(SetStreamSource, 0, NULL, 0, 0) == D3D_OK && D(SetIndices, NULL) == D3D_OK);
    EXPECT(texture->lpVtbl->Release(texture) == 0 && vertices->lpVtbl->Release(vertices) == 0 && indices->lpVtbl->Release(indices) == 0);
    EXPECT(strange->lpVtbl->Release(strange) == 0 && others->lpVtbl->Release(others) == 0);

    // Vertex formats: taken the first and the second time.
    for (int k = 0; k < 3; ++k) {
        DWORD format = 0;
        EXPECT(D(SetFVF, D3DFVF_XYZ | D3DFVF_DIFFUSE) == D3D_OK && D(GetFVF, &format) == D3D_OK && format == (D3DFVF_XYZ | D3DFVF_DIFFUSE));
        EXPECT(D(SetFVF, D3DFVF_XYZRHW | D3DFVF_TEX1) == D3D_OK && D(GetFVF, &format) == D3D_OK && format == (D3DFVF_XYZRHW | D3DFVF_TEX1));
    }

    // A state block records what comes between its two calls.
    IDirect3DStateBlock9 *block;
    EXPECT(D(SetRenderState, D3DRS_ALPHAREF, 7) == D3D_OK && device->lpVtbl->BeginStateBlock(device) == D3D_OK);
    EXPECT(D(SetRenderState, D3DRS_ALPHAREF, 9) == D3D_OK && D(EndStateBlock, &block) == D3D_OK && render(device, D3DRS_ALPHAREF) == 7);
    EXPECT(D(SetRenderState, D3DRS_ALPHAREF, 8) == D3D_OK && block->lpVtbl->Apply(block) == D3D_OK && render(device, D3DRS_ALPHAREF) == 9);
    EXPECT(D(SetRenderState, D3DRS_ALPHAREF, 6) == D3D_OK && block->lpVtbl->Capture(block) == D3D_OK && D(SetRenderState, D3DRS_ALPHAREF, 5) == D3D_OK);
    EXPECT(block->lpVtbl->Apply(block) == D3D_OK && render(device, D3DRS_ALPHAREF) == 6 && block->lpVtbl->Release(block) == 0);

    // MultiplyTransform follows SetTransform.
    D3DMATRIX two = {{{2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 1}}}, got;
    EXPECT(D(SetTransform, D3DTS_VIEW, &two) == D3D_OK && D(MultiplyTransform, D3DTS_VIEW, &two) == D3D_OK && D(GetTransform, D3DTS_VIEW, &got) == D3D_OK && got.m[0][0] == 4);

    // Another thread takes the device over, one at a time.
    for (unsigned k = 0; k < 50; ++k) {
        struct work w = {device, 0, 2 * k, 1};
        pthread_t thread;
        EXPECT(D(SetRenderState, D3DRS_ALPHAREF, 2 * k) == D3D_OK);
        EXPECT(pthread_create(&thread, NULL, read_state, &w) == 0 && pthread_join(thread, NULL) == 0 && !w.failed);
        EXPECT(render(device, D3DRS_ALPHAREF) == 2 * k + 1);
    }

    // Two devices, a thread each, at once.
    struct work w = {other, 200, 70000, 1};
    pthread_t thread;
    EXPECT(pthread_create(&thread, NULL, on_thread, &w) == 0);
    int failed = rounds_of(device, 200, 3);
    EXPECT(pthread_join(thread, NULL) == 0 && !failed && !w.failed);
    return 0;
}

int main(void) {
    void *layer = layer_metal(8, 8);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    EXPECT(d3d != NULL);
    IDirect3DDevice9 *devices[2];
    for (int k = 0; k < 2; ++k) {
        D3DPRESENT_PARAMETERS parameters = {0};
        parameters.Windowed = TRUE;
        parameters.hDeviceWindow = window;
        parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
        EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &devices[k]) == D3D_OK);
    }
    EXPECT(check(devices[0], devices[1]) == 0);
    EXPECT(devices[0]->lpVtbl->Release(devices[0]) == 0 && devices[1]->lpVtbl->Release(devices[1]) == 0 && d3d->lpVtbl->Release(d3d) == 0);
    EXPECT(tezhip_d3d9_window_release(window) == S_OK);
    layer_release(layer);
    return 0;
}
