// Tezhip's Direct3D 9 scene client: the shared tile scenes (tests/scene/tile.h) drawn
// through libtezhip_d3d9 into a 32x32 A8R8G8B8 render target, with tests/d3d9/tile.hlsl's shaders. Batched
// draws two textured halves; grid draws 256 cells, each with SetTexture, SetScissorRect and
// DrawIndexedPrimitive; tint draws the grid with each cell's tint in pixel shader constant c0
// (SetPixelShaderConstantF). A frame ends with an event query's Issue(D3DISSUE_END) (recorded) and
// GetData(D3DGETDATA_FLUSH) (submitted); timed runs (a draw count given) print tests/scene/timing.h's
// records. The last frame's target is read back through GetRenderTargetData and checked.
//
// Direct3D 9's own scenes (tests/scene/tile.h) draw the grid's image: states9 adds eight Set* calls a draw
// (CULLMODE, ZENABLE, two sampler filters and both shaders as bound; ZWRITEENABLE and ALPHABLENDENABLE, ONE
// and ZERO, toggled); ff draws through the fixed-function pipeline, lit (ambient white, one directional
// light) and textured, its world transform (a move in z) set every draw; up draws each cell by
// DrawPrimitiveUP as a triangle fan; sprites appends each draw's quad to a dynamic vertex buffer, locked
// DISCARD for the frame's first and NOOVERWRITE after; stateblock applies one of two state blocks (holding
// the texture) a draw. present draws the grid, then presents the device's back buffer, timed with the
// submission.
//
// TEZHIP_SCENE_CELLS=1 draws grid, tint and batched as tests/d3d8/scene.c draws them (Direct3D 8 has no scissor
// rectangle): each cell its own quad of one vertex buffer, drawn at its indices, without SetScissorRect. Given that
// client's programs (tile_sm1.vs.d3dbc, tile_sm1.ps.d3dbc and tile_sm1.ps_tint.d3dbc: its vs_1_1 with dcl, its ps_1_1),
// the two clients time the same work and Direct3D 8's layer shows.
//
//   d9_scene VERTEX.d3dbc PIXEL.d3dbc [DRAWS]
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "tezhip/d3d9.h"
#include "../scene/tile.h"
#include "../scene/timing.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

static DWORD *load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    size_t size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    DWORD *bytes = malloc(size);
    if (fread(bytes, 1, size, f) != size) { free(bytes); bytes = NULL; }
    fclose(f);
    return bytes;
}

struct scene_vertex { float x, y, z, u, v; };

int main(int argc, char **argv) {
    EXPECT(argc == 3 || argc == 4);
    const int timing = argc == 4;
    unsigned draws = timing ? (unsigned)strtoul(argv[3], NULL, 10) : 256;
    EXPECT(draws >= 1 && draws <= 65536);
    enum SceneMode mode = scene_mode();
    EXPECT(mode == Batched || mode == Grid || mode == Tinted || mode == ScissorOnly || mode == Presented || mode >= States9);
    if (mode != Batched) EXPECT(draws == 256);
    const int tinted = scene_tinted(mode);
    const char *cells_wanted = getenv("TEZHIP_SCENE_CELLS");
    const int cells = cells_wanted && atoi(cells_wanted) != 0;
    if (cells) EXPECT(mode == Batched || mode == Grid || mode == Tinted);

    void *layer = layer_metal(width, height);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    EXPECT(d3d != NULL);
    D3DPRESENT_PARAMETERS parameters;
    memset(&parameters, 0, sizeof parameters);
    parameters.Windowed = TRUE;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow = window;
    parameters.BackBufferWidth = width;
    parameters.BackBufferHeight = height;
    parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    // present times Present without waiting for vertical sync (as D3D12's scene presents with interval 0).
    parameters.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device) == D3D_OK);

    DWORD *vs_code = load(argv[1]), *ps_code = load(argv[2]);
    EXPECT(vs_code && ps_code);
    IDirect3DVertexShader9 *vs = NULL;
    IDirect3DPixelShader9 *ps = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, vs_code, &vs) == D3D_OK);
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps_code, &ps) == D3D_OK);
    const D3DVERTEXELEMENT9 elements[] = {
        {0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 12, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
        D3DDECL_END()};
    IDirect3DVertexDeclaration9 *declaration = NULL;
    EXPECT(device->lpVtbl->CreateVertexDeclaration(device, elements, &declaration) == D3D_OK);

    // The quad (tile.h's corners), texture coordinates 0 at the left and top; its two triangles.
    struct scene_vertex quad[4];
    for (int i = 0; i < 4; i++)
        quad[i] = (struct scene_vertex){vertices[i][0], vertices[i][1], 0, (vertices[i][0] + 1) / 2, (1 - vertices[i][1]) / 2};
    IDirect3DVertexBuffer9 *vb = NULL;
    IDirect3DIndexBuffer9 *ib = NULL;
    void *data = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, sizeof quad, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &vb, NULL) == D3D_OK);
    EXPECT(vb->lpVtbl->Lock(vb, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, quad, sizeof quad);
    EXPECT(vb->lpVtbl->Unlock(vb) == D3D_OK);
    EXPECT(device->lpVtbl->CreateIndexBuffer(device, sizeof indices, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &ib, NULL) == D3D_OK);
    EXPECT(ib->lpVtbl->Lock(ib, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, indices, sizeof indices);
    EXPECT(ib->lpVtbl->Unlock(ib) == D3D_OK);

    // The two 2x2 tile textures (tile.h's RGBA texels, stored as A8R8G8B8's B, G, R, A).
    IDirect3DTexture9 *textures[2] = {NULL, NULL};
    for (int t = 0; t < 2; t++) {
        EXPECT(device->lpVtbl->CreateTexture(device, 2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &textures[t], NULL) == D3D_OK);
        D3DLOCKED_RECT locked;
        EXPECT(textures[t]->lpVtbl->LockRect(textures[t], 0, &locked, NULL, 0) == D3D_OK);
        for (int texel = 0; texel < 4; texel++) {
            uint8_t *out = (uint8_t *)locked.pBits + (texel / 2) * locked.Pitch + (texel % 2) * 4;
            const uint8_t *in = tiles[t][texel];
            out[0] = in[2]; out[1] = in[1]; out[2] = in[0]; out[3] = in[3];
        }
        EXPECT(textures[t]->lpVtbl->UnlockRect(textures[t], 0) == D3D_OK);
    }

    // cells' quads: each batch's rectangle of the target, with the texture coordinates the whole quad has there.
    IDirect3DVertexBuffer9 *cell_vb = NULL;
    IDirect3DIndexBuffer9 *cell_ib = NULL;
    const unsigned cell_count = batch_count(mode, draws);
    if (cells) {
        EXPECT(device->lpVtbl->CreateVertexBuffer(device, cell_count * sizeof quad, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &cell_vb, NULL) == D3D_OK);
        EXPECT(device->lpVtbl->CreateIndexBuffer(device, cell_count * sizeof indices, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &cell_ib,
            NULL) == D3D_OK);
        struct scene_vertex *v = NULL;
        uint16_t *x = NULL;
        EXPECT(cell_vb->lpVtbl->Lock(cell_vb, 0, 0, (void **)&v, 0) == D3D_OK);
        EXPECT(cell_ib->lpVtbl->Lock(cell_ib, 0, 0, (void **)&x, 0) == D3D_OK);
        for (unsigned q = 0; q < cell_count; q++) {
            SceneBatch batch = scene_batch(mode, draws, q);
            float left = 2.0f * batch.x / width - 1, right = 2.0f * (batch.x + batch.w) / width - 1;
            float top = 1 - 2.0f * batch.y / height, bottom = 1 - 2.0f * (batch.y + batch.h) / height;
            float u0 = (float)batch.x / width, u1 = (float)(batch.x + batch.w) / width;
            float v0 = (float)batch.y / height, v1 = (float)(batch.y + batch.h) / height;
            v[q * 4 + 0] = (struct scene_vertex){left, bottom, 0, u0, v1};
            v[q * 4 + 1] = (struct scene_vertex){right, bottom, 0, u1, v1};
            v[q * 4 + 2] = (struct scene_vertex){right, top, 0, u1, v0};
            v[q * 4 + 3] = (struct scene_vertex){left, top, 0, u0, v0};
            for (int k = 0; k < 6; k++) x[q * 6 + k] = (uint16_t)(q * 4 + indices[k]);
        }
        EXPECT(cell_ib->lpVtbl->Unlock(cell_ib) == D3D_OK);
        EXPECT(cell_vb->lpVtbl->Unlock(cell_vb) == D3D_OK);
    }

    // ff's vertices: the quad with normals toward the viewer. sprites' dynamic buffer: a quad a draw.
    struct lit_vertex { float x, y, z, nx, ny, nz, u, v; } lit[4];
    for (int i = 0; i < 4; i++) lit[i] = (struct lit_vertex){quad[i].x, quad[i].y, 0, 0, 0, -1, quad[i].u, quad[i].v};
    IDirect3DVertexBuffer9 *lit_vb = NULL, *appended = NULL;
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, sizeof lit, D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &lit_vb, NULL) == D3D_OK);
    EXPECT(lit_vb->lpVtbl->Lock(lit_vb, 0, 0, &data, 0) == D3D_OK);
    memcpy(data, lit, sizeof lit);
    EXPECT(lit_vb->lpVtbl->Unlock(lit_vb) == D3D_OK);
    EXPECT(device->lpVtbl->CreateVertexBuffer(device, 256 * sizeof quad, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &appended,
        NULL) == D3D_OK);
    // stateblock's two blocks, each holding a texture.
    IDirect3DStateBlock9 *blocks[2] = {NULL, NULL};

    IDirect3DSurface9 *target = NULL, *readback = NULL;
    EXPECT(device->lpVtbl->CreateRenderTarget(device, width, height, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &target, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->CreateOffscreenPlainSurface(device, width, height, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &readback, NULL) == D3D_OK);
    IDirect3DQuery9 *event = NULL;
    EXPECT(device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_EVENT, NULL) == D3D_OK);
    EXPECT(device->lpVtbl->CreateQuery(device, D3DQUERYTYPE_EVENT, &event) == D3D_OK);
    for (int t = 0; t < 2; t++) {
        EXPECT(device->lpVtbl->BeginStateBlock(device) == D3D_OK);
        EXPECT(device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)textures[t]) == D3D_OK);
        EXPECT(device->lpVtbl->EndStateBlock(device, &blocks[t]) == D3D_OK);
    }
    if (mode == FixedFunction) {
        // Ambient white saturates the lit colour, so MODULATE leaves the texture's texels as they are.
        D3DMATERIAL9 material;
        memset(&material, 0, sizeof material);
        material.Diffuse = (D3DCOLORVALUE){0.5f, 0.5f, 0.5f, 1};
        material.Ambient = (D3DCOLORVALUE){1, 1, 1, 1};
        D3DLIGHT9 light;
        memset(&light, 0, sizeof light);
        light.Type = D3DLIGHT_DIRECTIONAL;
        light.Diffuse = (D3DCOLORVALUE){0.25f, 0.25f, 0.25f, 1};
        light.Direction = (D3DVECTOR){0, 0, 1};
        EXPECT(device->lpVtbl->SetMaterial(device, &material) == D3D_OK);
        EXPECT(device->lpVtbl->SetLight(device, 0, &light) == D3D_OK);
        EXPECT(device->lpVtbl->LightEnable(device, 0, TRUE) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_LIGHTING, TRUE) == D3D_OK);
        EXPECT(device->lpVtbl->SetRenderState(device, D3DRS_AMBIENT, 0xffffffff) == D3D_OK);
    }
    // ff's world transforms: the quad moved in z alone, a different depth each draw.
    D3DMATRIX worlds[256];
    for (unsigned i = 0; i < 256; i++) {
        memset(&worlds[i], 0, sizeof worlds[i]);
        worlds[i].m[0][0] = worlds[i].m[1][1] = worlds[i].m[2][2] = worlds[i].m[3][3] = 1;
        worlds[i].m[3][2] = (float)i / 1024;
    }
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
        device->lpVtbl->SetRenderTarget(device, 0, target);
        device->lpVtbl->SetIndices(device, ib);
        if (mode == FixedFunction) {
            device->lpVtbl->SetFVF(device, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1);
            device->lpVtbl->SetStreamSource(device, 0, lit_vb, 0, sizeof lit[0]);
            device->lpVtbl->SetVertexShader(device, NULL);
            device->lpVtbl->SetPixelShader(device, NULL);
        } else {
            device->lpVtbl->SetVertexDeclaration(device, declaration);
            device->lpVtbl->SetStreamSource(device, 0, mode == Sprites ? appended : vb, 0, sizeof(struct scene_vertex));
            device->lpVtbl->SetVertexShader(device, vs);
            device->lpVtbl->SetPixelShader(device, ps);
        }
        if (mode == States9) {
            device->lpVtbl->SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_ONE);
            device->lpVtbl->SetRenderState(device, D3DRS_DESTBLEND, D3DBLEND_ZERO);
        }
        if (cells) {
            device->lpVtbl->SetIndices(device, cell_ib);
            device->lpVtbl->SetStreamSource(device, 0, cell_vb, 0, sizeof(struct scene_vertex));
        }
        device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE);
        device->lpVtbl->SetRenderState(device, D3DRS_SCISSORTESTENABLE, cells ? FALSE : TRUE);
        device->lpVtbl->BeginScene(device);
        device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 0, 0, 0), 1, 0);
        for (unsigned i = 0; i < batch_count(mode, draws); ++i) {
            SceneBatch batch = scene_batch(mode, draws, i);
            if (mode == StateBlocks) blocks[batch.texture]->lpVtbl->Apply(blocks[batch.texture]);
            else if (i == 0 || mode != ScissorOnly) device->lpVtbl->SetTexture(device, 0, (IDirect3DBaseTexture9 *)textures[batch.texture]);
            if (tinted) device->lpVtbl->SetPixelShaderConstantF(device, 0, tints[i], 1);
            if (cells) {
                for (unsigned long draw = 0; draw < batch.repeats; ++draw)
                    device->lpVtbl->DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST, 0, i * 4, 4, i * 6, 2);
                continue;
            }
            RECT scissor = {(LONG)batch.x, (LONG)batch.y, (LONG)(batch.x + batch.w), (LONG)(batch.y + batch.h)};
            device->lpVtbl->SetScissorRect(device, &scissor);
            if (mode == States9) {
                device->lpVtbl->SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE);
                device->lpVtbl->SetRenderState(device, D3DRS_ZENABLE, D3DZB_FALSE);
                device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
                device->lpVtbl->SetSamplerState(device, 0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
                device->lpVtbl->SetVertexShader(device, vs);
                device->lpVtbl->SetPixelShader(device, ps);
                device->lpVtbl->SetRenderState(device, D3DRS_ZWRITEENABLE, i & 1);
                device->lpVtbl->SetRenderState(device, D3DRS_ALPHABLENDENABLE, i & 1);
            }
            if (mode == FixedFunction) device->lpVtbl->SetTransform(device, D3DTS_WORLD, &worlds[i]);
            if (mode == UserPointer) {
                device->lpVtbl->DrawPrimitiveUP(device, D3DPT_TRIANGLEFAN, 2, quad, sizeof quad[0]);
                continue;
            }
            if (mode == Sprites) {
                void *written = NULL;
                if (appended->lpVtbl->Lock(appended, i * sizeof quad, sizeof quad, &written, i ? D3DLOCK_NOOVERWRITE : D3DLOCK_DISCARD) != D3D_OK) return 1;
                memcpy(written, quad, sizeof quad);
                appended->lpVtbl->Unlock(appended);
                device->lpVtbl->DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST, (INT)(i * 4), 0, 4, 0, 2);
                continue;
            }
            for (unsigned long draw = 0; draw < batch.repeats; ++draw)
                device->lpVtbl->DrawIndexedPrimitive(device, D3DPT_TRIANGLELIST, 0, 0, 4, 0, 2);
        }
        device->lpVtbl->EndScene(device);
        event->lpVtbl->Issue(event, D3DISSUE_END);
        uint64_t recorded = sample_ticks();
        // present's submission is its Present's.
        if (mode == Presented) EXPECT(device->lpVtbl->Present(device, NULL, NULL, NULL, NULL) == D3D_OK);
        HRESULT hr = event->lpVtbl->GetData(event, NULL, 0, D3DGETDATA_FLUSH);
        uint64_t submitted = sample_ticks();
        while (hr == S_FALSE) {
            struct timespec pause = {0, 100000};
            nanosleep(&pause, NULL);
            hr = event->lpVtbl->GetData(event, NULL, 0, 0);
        }
        EXPECT(hr == S_OK);
        if (timing) frame_sample("d3d9", draws, frame, begin, recorded, submitted);
    }

    // The last frame's pixels, as tile.h's RGBA.
    EXPECT(device->lpVtbl->GetRenderTargetData(device, target, readback) == D3D_OK);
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

    if (cells) {
        cell_ib->lpVtbl->Release(cell_ib);
        cell_vb->lpVtbl->Release(cell_vb);
    }
    for (int t = 0; t < 2; t++) blocks[t]->lpVtbl->Release(blocks[t]);
    appended->lpVtbl->Release(appended);
    lit_vb->lpVtbl->Release(lit_vb);
    event->lpVtbl->Release(event);
    readback->lpVtbl->Release(readback);
    target->lpVtbl->Release(target);
    for (int t = 0; t < 2; t++) textures[t]->lpVtbl->Release(textures[t]);
    ib->lpVtbl->Release(ib);
    vb->lpVtbl->Release(vb);
    declaration->lpVtbl->Release(declaration);
    vs->lpVtbl->Release(vs);
    ps->lpVtbl->Release(ps);
    EXPECT(device->lpVtbl->Release(device) == 0);
    d3d->lpVtbl->Release(d3d);
    tezhip_d3d9_window_release(window);
    layer_release(layer);
    free(vs_code);
    free(ps_code);
    if (!timing) printf("d3d9 scene: ok\n");
    return 0;
}
