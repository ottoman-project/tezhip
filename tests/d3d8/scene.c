// Tezhip's Direct3D 8 scene client: the shared tile scenes (tests/scene/tile.h) drawn through
// libtezhip_d3d8 into a 32x32 A8R8G8B8 render target, with vs_1_1 and ps_1_1 shaders given as tokens below. Direct3D 8
// has no scissor rectangle, so each cell is its own quad of one vertex buffer, drawn by DrawIndexedPrimitive at its
// indices: grid draws 256 cells, each with SetTexture and DrawIndexedPrimitive; tint adds the cell's tint in pixel
// shader constant c0 (SetPixelShaderConstant); batched draws two textured halves, each many times. The same work
// through Direct3D 9 is tests/d3d9/scene.c with TEZHIP_SCENE_CELLS=1, so the two time Direct3D 8's layer.
//
// Direct3D 8 has no queries: a frame's recording ends with EndScene, and CopyRects of the target into an image
// surface submits it and waits for it (so a timed run's second column is submission and the GPU's work together).
// The last frame's image is checked.
//
//   d8_scene [DRAWS]
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tezhip/d3d8.h"
#include "../scene/tile.h"
#include "../scene/timing.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

static const DWORD declaration[] = {D3DVSD_STREAM(0), D3DVSD_REG(D3DVSDE_POSITION, D3DVSDT_FLOAT3),
    D3DVSD_REG(D3DVSDE_TEXCOORD0, D3DVSDT_FLOAT2), D3DVSD_END()};
static const DWORD vs_tile[] = {
    0xfffe0101,                                     // vs_1_1
    0x00000001, 0xc00f0000, 0x90e40000,             // mov oPos, v0
    0x00000001, 0xe00f0000, 0x90e40007,             // mov oT0, v7
    0x0000ffff,
};
static const DWORD ps_tile[] = {
    0xffff0101,                                     // ps_1_1
    0x00000042, 0xb00f0000,                         // tex t0
    0x00000001, 0x800f0000, 0xb0e40000,             // mov r0, t0
    0x0000ffff,
};
static const DWORD ps_tint[] = {
    0xffff0101,
    0x00000042, 0xb00f0000,                         // tex t0
    0x00000005, 0x800f0000, 0xb0e40000, 0xa0e40000, // mul r0, t0, c0
    0x0000ffff,
};

struct scene_vertex { float x, y, z, u, v; };

int main(int argc, char **argv) {
    EXPECT(argc == 1 || argc == 2);
    const int timing = argc == 2;
    unsigned draws = timing ? (unsigned)strtoul(argv[1], NULL, 10) : 256;
    EXPECT(draws >= 1 && draws <= 65536);
    enum SceneMode mode = scene_mode();
    EXPECT(mode == Batched || mode == Grid || mode == Tinted);
    if (mode != Batched) EXPECT(draws == 256);
    const int tinted = scene_tinted(mode);

    void *layer = layer_metal(width, height);
    HWND window = NULL;
    EXPECT(tezhip_d3d8_window_from_layer(layer, &window) == S_OK);
    IDirect3D8 *d3d = Direct3DCreate8(D3D_SDK_VERSION);
    EXPECT(d3d != NULL);
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = width;
    parameters.BackBufferHeight = height;
    parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    IDirect3DDevice8 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) == D3D_OK);

    DWORD vs = 0, ps = 0;
    EXPECT(device->lpVtbl->CreateVertexShader(device, declaration, vs_tile, &vs, 0) == D3D_OK);
    EXPECT(device->lpVtbl->CreatePixelShader(device, tinted ? ps_tint : ps_tile, &ps) == D3D_OK);

    // Each batch's quad: its rectangle of the target, with the texture coordinates the whole target's quad has there.
    const unsigned quads = batch_count(mode, draws);
    struct scene_vertex *cells = calloc(quads * 4, sizeof *cells);
    uint16_t *cell_indices = calloc(quads * 6, sizeof *cell_indices);
    EXPECT(cells && cell_indices);
    for (unsigned q = 0; q < quads; q++) {
        SceneBatch batch = scene_batch(mode, draws, q);
        float left = 2.0f * batch.x / width - 1, right = 2.0f * (batch.x + batch.w) / width - 1;
        float top = 1 - 2.0f * batch.y / height, bottom = 1 - 2.0f * (batch.y + batch.h) / height;
        float u0 = (float)batch.x / width, u1 = (float)(batch.x + batch.w) / width;
        float v0 = (float)batch.y / height, v1 = (float)(batch.y + batch.h) / height;
        cells[q * 4 + 0] = (struct scene_vertex){left, bottom, 0, u0, v1};
        cells[q * 4 + 1] = (struct scene_vertex){right, bottom, 0, u1, v1};
        cells[q * 4 + 2] = (struct scene_vertex){right, top, 0, u1, v0};
        cells[q * 4 + 3] = (struct scene_vertex){left, top, 0, u0, v0};
        for (int k = 0; k < 6; k++) cell_indices[q * 6 + k] = (uint16_t)(q * 4 + indices[k]);
    }
    IDirect3DVertexBuffer8 *vb = NULL;
    IDirect3DIndexBuffer8 *ib = NULL;
    BYTE *data = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, quads * 4 * sizeof *cells, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &vb) == D3D_OK);
    EXPECT(vb->lpVtbl->Lock(vb, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, cells, quads * 4 * sizeof *cells);
    EXPECT(vb->lpVtbl->Unlock(vb) == D3D_OK);
    EXPECT(device->lpVtbl->CreateIndexBuffer(device, quads * 6 * sizeof *cell_indices, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &ib) == D3D_OK);
    EXPECT(ib->lpVtbl->Lock(ib, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, cell_indices, quads * 6 * sizeof *cell_indices);
    EXPECT(ib->lpVtbl->Unlock(ib) == D3D_OK);

    // The two 2x2 tile textures (tile.h's RGBA texels, stored as A8R8G8B8's B, G, R, A).
    IDirect3DTexture8 *textures[2] = {NULL, NULL};
    for (int t = 0; t < 2; t++) {
        EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &textures[t]) == D3D_OK);
        D3DLOCKED_RECT locked;
        EXPECT(textures[t]->lpVtbl->LockRect(textures[t], 0, &locked, NULL, 0) == D3D_OK);
        for (int texel = 0; texel < 4; texel++) {
            uint8_t *out = (uint8_t *)locked.pBits + (texel / 2) * locked.Pitch + (texel % 2) * 4;
            const uint8_t *in = tiles[t][texel];
            out[0] = in[2]; out[1] = in[1]; out[2] = in[0]; out[3] = in[3];
        }
        EXPECT(textures[t]->lpVtbl->UnlockRect(textures[t], 0) == D3D_OK);
    }

    IDirect3DSurface8 *target = NULL, *readback = NULL;
    EXPECT(device->lpVtbl->CreateRenderTarget(device, width, height, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, FALSE, &target) == D3D_OK);
    EXPECT(device->lpVtbl->CreateImageSurface(device, width, height, D3DFMT_A8R8G8B8, &readback) == D3D_OK);
    float tints[256][4];
    for (unsigned i = 0; i < 256; i++) {
        Material material;
        scene_tint(i, &material);
        memcpy(tints[i], material.rgba, sizeof tints[i]);
    }

    // Timed runs draw 12 frames, or TEZHIP_SCENE_FRAMES's count (for profiling).
    const char *frames_wanted = getenv("TEZHIP_SCENE_FRAMES");
    const unsigned frames = timing ? (frames_wanted && atoi(frames_wanted) > 0 ? (unsigned)atoi(frames_wanted) : 12) : 1;
    for (unsigned frame = 0; frame < frames; ++frame) {
        uint64_t begin = sample_ticks();
        device->lpVtbl->SetRenderTarget(device, target, NULL);
        device->lpVtbl->SetIndices(device, ib, 0);
        device->lpVtbl->SetStreamSource(device, 0, vb, sizeof(struct scene_vertex));
        device->lpVtbl->SetVertexShader(device, vs);
        device->lpVtbl->SetPixelShader(device, ps);
        device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE);
        device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE);
        device->lpVtbl->BeginScene(device);
        device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 0, 0, 0), 1, 0);
        for (unsigned i = 0; i < quads; ++i) {
            SceneBatch batch = scene_batch(mode, draws, i);
            device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture8 *)textures[batch.texture]);
            if (tinted) device->lpVtbl->SetPixelShaderConstant(device, 0, tints[i], 1);
            for (unsigned long draw = 0; draw < batch.repeats; ++draw)
                device->lpVtbl->DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST, i * 4, 4, i * 6, 2);
        }
        device->lpVtbl->EndScene(device);
        uint64_t recorded = sample_ticks();
        EXPECT(device->lpVtbl->CopyRects(device, target, NULL, 0, readback, NULL) == D3D_OK);
        uint64_t submitted = sample_ticks();
        if (timing) frame_sample("d3d8", draws, frame, begin, recorded, submitted);
    }

    // The last frame's pixels, as tile.h's RGBA.
    D3DLOCKED_RECT locked;
    EXPECT(readback->lpVtbl->LockRect(readback, &locked, NULL, D3DLOCK_READONLY) == D3D_OK);
    static uint8_t pixels[width * height * 4];
    for (unsigned y = 0; y < height; y++)
        for (unsigned x = 0; x < width; x++) {
            const uint8_t *in = (const uint8_t *)locked.pBits + y * locked.Pitch + x * 4;
            uint8_t *out = pixels + (y * width + x) * 4;
            out[0] = in[2]; out[1] = in[1]; out[2] = in[0]; out[3] = in[3];
        }
    EXPECT(readback->lpVtbl->UnlockRect(readback) == D3D_OK);
    EXPECT(check_pixels(pixels, width * 4, draws, mode) == 0);

    readback->lpVtbl->Release(readback);
    target->lpVtbl->Release(target);
    for (int t = 0; t < 2; t++) textures[t]->lpVtbl->Release(textures[t]);
    ib->lpVtbl->Release(ib);
    vb->lpVtbl->Release(vb);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d8_window_release(window);
    layer_release(layer);
    free(cells);
    free(cell_indices);
    if (!timing) printf("d3d8 scene: ok\n");
    return 0;
}
