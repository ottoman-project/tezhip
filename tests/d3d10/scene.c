/* The Direct3D 10 scene client: tests/d3d11/tile.h's single-threaded scenes (grid, tint, materials,
 * update, discard, copied, batched, scissor) drawn through a Direct3D 10 device, call for call as the D3D11 client draws
 * them, so tests/scene/benchmark.py's d3d10 routes time what the Direct3D 10 faces add over D3D11's own calls. The same
 * shaders (tests/scene/tile.vert.dxbc, tile.frag.dxbc or tint.frag.dxbc, a second pixel shader for materials).
 *
 * With TEZHIP_SCENE_EFFECT naming an effect (tests/d3d10/scene.fx.dxbc), the discard scene draws through the effects
 * framework instead (benchmark.py's d3d10fx routes): each draw sets the effect's tint (and its tile
 * where the plain client binds one) and applies its pass, where the plain client maps its constant buffer. */
#include <tezhip/d3d10.h>
#include <stdio.h>
#include <stdlib.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)
#include "../scene/tile.h"
#include "../scene/timing.h"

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
static ID3D10Texture2D *texture(ID3D10Device1 *d, UINT w, UINT h, UINT bind, D3D10_USAGE usage, const void *data) {
    D3D10_TEXTURE2D_DESC desc = {.Width = w, .Height = h, .MipLevels = 1, .ArraySize = 1, .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
        .SampleDesc = {1, 0}, .Usage = usage, .BindFlags = bind, .CPUAccessFlags = usage == D3D10_USAGE_STAGING ? D3D10_CPU_ACCESS_READ : 0};
    D3D10_SUBRESOURCE_DATA init = {data, w * 4, 0};
    ID3D10Texture2D *t = NULL;
    if (FAILED(d->lpVtbl->CreateTexture2D(d, &desc, data ? &init : NULL, &t)))
        return NULL;
    return t;
}
static ID3D10Buffer *geometry(ID3D10Device1 *d, UINT bind, const void *data, UINT size) {
    D3D10_BUFFER_DESC desc = {.ByteWidth = size, .Usage = D3D10_USAGE_IMMUTABLE, .BindFlags = bind};
    D3D10_SUBRESOURCE_DATA init = {data, 0, 0};
    ID3D10Buffer *b = NULL;
    if (FAILED(d->lpVtbl->CreateBuffer(d, &desc, &init, &b)))
        return NULL;
    return b;
}

int main(int argc, char **argv) {
    // A draw count requests timed frames; a second pixel shader follows it for the materials scene.
    EXPECT(argc >= 3 && argc <= 5);
    unsigned draws = argc >= 4 ? (unsigned)strtoul(argv[3], NULL, 10) : 256;
    int timing = argc >= 4;
    EXPECT(draws >= 1 && draws <= 65536);
    enum SceneMode mode = scene_mode();
    EXPECT(!scene_threaded(mode));
    ID3D10Device1 *d = NULL;
    // TEZHIP_SCENE_SINGLETHREADED: a device made single-threaded, which takes no lock.
    const UINT single = getenv("TEZHIP_SCENE_SINGLETHREADED") ? D3D10_CREATE_DEVICE_SINGLETHREADED : 0;
    EXPECT(D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, single, TEZHIP_D3D10_FEATURE_LEVEL_PRIVATE, D3D10_1_SDK_VERSION, &d) == S_OK);
    size_t vn = 0, pn = 0;
    void *vert = load(argv[1], &vn), *frag = load(argv[2], &pn);
    EXPECT(vert && frag);
    ID3D10VertexShader *vs = NULL;
    ID3D10PixelShader *ps = NULL, *alternate = NULL;
    EXPECT(d->lpVtbl->CreateVertexShader(d, vert, vn, &vs) == S_OK);
    EXPECT(d->lpVtbl->CreatePixelShader(d, frag, pn, &ps) == S_OK);
    if (argc == 5) {
        size_t an = 0;
        void *bytes = load(argv[4], &an);
        EXPECT(bytes && d->lpVtbl->CreatePixelShader(d, bytes, an, &alternate) == S_OK);
        free(bytes);
    }
    EXPECT((mode == Materials) == (alternate != NULL));
    const char *effect_path = getenv("TEZHIP_SCENE_EFFECT");
    ID3D10Effect *effect = NULL;
    ID3D10EffectPass *pass = NULL;
    ID3D10EffectVectorVariable *tint = NULL;
    ID3D10EffectShaderResourceVariable *tile = NULL;
    D3D10_PASS_DESC pass_desc = {0};
    if (effect_path) {
        EXPECT(mode == Discard);
        size_t en = 0;
        void *bytes = load(effect_path, &en);
        EXPECT(bytes && D3D10CreateEffectFromMemory(bytes, en, 0, (ID3D10Device *)d, NULL, &effect) == S_OK);
        free(bytes);
        ID3D10EffectTechnique *technique = effect->lpVtbl->GetTechniqueByName(effect, "tinted");
        pass = technique->lpVtbl->GetPassByIndex(technique, 0);
        ID3D10EffectVariable *v = effect->lpVtbl->GetVariableByName(effect, "tint");
        tint = v->lpVtbl->AsVector(v);
        v = effect->lpVtbl->GetVariableByName(effect, "tile");
        tile = v->lpVtbl->AsShaderResource(v);
        EXPECT(pass->lpVtbl->IsValid(pass) && tint->lpVtbl->IsValid(tint) && tile->lpVtbl->IsValid(tile));
        EXPECT(pass->lpVtbl->GetDesc(pass, &pass_desc) == S_OK && pass_desc.pIAInputSignature);
    }

    ID3D10Texture2D *color = texture(d, width, height, D3D10_BIND_RENDER_TARGET, D3D10_USAGE_DEFAULT, NULL);
    ID3D10Texture2D *staging = texture(d, width, height, 0, D3D10_USAGE_STAGING, NULL);
    EXPECT(color && staging);
    ID3D10RenderTargetView *rt = NULL;
    EXPECT(d->lpVtbl->CreateRenderTargetView(d, (ID3D10Resource *)color, NULL, &rt) == S_OK);
    ID3D10ShaderResourceView *resources[2];
    for (unsigned i = 0; i < 2; ++i) {
        ID3D10Texture2D *t = texture(d, 2, 2, D3D10_BIND_SHADER_RESOURCE, D3D10_USAGE_IMMUTABLE, tiles[i]);
        EXPECT(t && d->lpVtbl->CreateShaderResourceView(d, (ID3D10Resource *)t, NULL, &resources[i]) == S_OK);
        t->lpVtbl->Release(t);
    }
    ID3D10RasterizerState *raster = NULL;
    D3D10_RASTERIZER_DESC rs = {.FillMode = D3D10_FILL_SOLID, .CullMode = D3D10_CULL_NONE, .DepthClipEnable = 1, .ScissorEnable = 1};
    EXPECT(d->lpVtbl->CreateRasterizerState(d, &rs, &raster) == S_OK);
    ID3D10SamplerState *sampler = NULL;
    D3D10_SAMPLER_DESC ss = {.Filter = D3D10_FILTER_MIN_MAG_MIP_POINT, .AddressU = D3D10_TEXTURE_ADDRESS_CLAMP,
        .AddressV = D3D10_TEXTURE_ADDRESS_CLAMP, .AddressW = D3D10_TEXTURE_ADDRESS_CLAMP, .MaxLOD = 1};
    EXPECT(d->lpVtbl->CreateSamplerState(d, &ss, &sampler) == S_OK);
    ID3D10InputLayout *layout = NULL;
    D3D10_INPUT_ELEMENT_DESC element = {"position", 0, DXGI_FORMAT_R32G32_FLOAT, 0, D3D10_APPEND_ALIGNED_ELEMENT, D3D10_INPUT_PER_VERTEX_DATA, 0};
    if (effect)
        EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, pass_desc.pIAInputSignature, pass_desc.IAInputSignatureSize, &layout) == S_OK);
    else
        EXPECT(d->lpVtbl->CreateInputLayout(d, &element, 1, vert, vn, &layout) == S_OK);
    ID3D10Buffer *vb = geometry(d, D3D10_BIND_VERTEX_BUFFER, vertices, sizeof(vertices)),
                 *ib = geometry(d, D3D10_BIND_INDEX_BUFFER, indices, sizeof(indices));
    EXPECT(vb && ib);
    UINT stride = sizeof(vertices[0]), offset = 0;
    D3D10_QUERY_DESC eventDesc = {D3D10_QUERY_EVENT, 0};
    ID3D10Query *event = NULL;
    EXPECT(d->lpVtbl->CreateQuery(d, &eventDesc, &event) == S_OK);
    ID3D10Buffer *constant = NULL;
    ID3D10Buffer *materials[256] = {0};
    if ((mode == Tinted && timing) || mode == Materials || mode == Copied) {
        for (unsigned i = mode == Materials ? 1 : 0; i < 256; i += mode == Materials ? 2 : 1) {
            Material material;
            scene_tint(i, &material);
            materials[i] = geometry(d, D3D10_BIND_CONSTANT_BUFFER, &material, sizeof(material));
            EXPECT(materials[i]);
        }
    }
    if (mode == Update || mode == Copied) {
        D3D10_BUFFER_DESC desc = {.ByteWidth = sizeof(Material), .Usage = D3D10_USAGE_DEFAULT, .BindFlags = D3D10_BIND_CONSTANT_BUFFER};
        EXPECT(d->lpVtbl->CreateBuffer(d, &desc, NULL, &constant) == S_OK);
        d->lpVtbl->PSSetConstantBuffers(d, 0, 1, &constant);
    } else if (((mode == Tinted && !timing) || mode == Discard) && !effect) {
        D3D10_BUFFER_DESC desc = {.ByteWidth = sizeof(Material), .Usage = D3D10_USAGE_DYNAMIC, .BindFlags = D3D10_BIND_CONSTANT_BUFFER,
            .CPUAccessFlags = D3D10_CPU_ACCESS_WRITE};
        EXPECT(d->lpVtbl->CreateBuffer(d, &desc, NULL, &constant) == S_OK);
        d->lpVtbl->PSSetConstantBuffers(d, 0, 1, &constant);
    }

    /* Timed runs draw 12 frames, or TEZHIP_SCENE_FRAMES's count (for profiling). */
    const char *frames_wanted = getenv("TEZHIP_SCENE_FRAMES");
    const unsigned frames = timing ? (frames_wanted && atoi(frames_wanted) > 0 ? (unsigned)atoi(frames_wanted) : 12) : 1;
    for (unsigned frame = 0; frame < frames; ++frame) {
        uint64_t begin = sample_ticks();
        d->lpVtbl->IASetInputLayout(d, layout);
        d->lpVtbl->IASetVertexBuffers(d, 0, 1, &vb, &stride, &offset);
        d->lpVtbl->IASetIndexBuffer(d, ib, DXGI_FORMAT_R16_UINT, 0);
        d->lpVtbl->IASetPrimitiveTopology(d, D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        d->lpVtbl->VSSetShader(d, vs);
        d->lpVtbl->PSSetShader(d, ps);
        d->lpVtbl->PSSetSamplers(d, 0, 1, &sampler);
        d->lpVtbl->RSSetState(d, raster);
        d->lpVtbl->OMSetRenderTargets(d, 1, &rt, NULL);
        D3D10_VIEWPORT vp = {0, 0, width, height, 0, 1};
        d->lpVtbl->RSSetViewports(d, 1, &vp);
        FLOAT black[] = {0, 0, 0, 1};
        d->lpVtbl->ClearRenderTargetView(d, rt, black);
        for (unsigned i = 0; i < batch_count(mode, draws); ++i) {
            SceneBatch batch = scene_batch(mode, draws, i);
            if (effect) {
                Material material;
                scene_tint(i, &material);
                tint->lpVtbl->SetFloatVector(tint, material.rgba);
                if (i == 0 || mode != ScissorOnly)
                    tile->lpVtbl->SetResource(tile, resources[batch.texture]);
                pass->lpVtbl->Apply(pass, 0);
                D3D10_RECT sc = {(INT)batch.x, (INT)batch.y, (INT)(batch.x + batch.w), (INT)(batch.y + batch.h)};
                d->lpVtbl->RSSetScissorRects(d, 1, &sc);
                for (unsigned long draw = 0; draw < batch.repeats; ++draw)
                    d->lpVtbl->DrawIndexed(d, 6, 0, 0);
                continue;
            }
            if (mode == Materials)
                d->lpVtbl->PSSetShader(d, i % 2 ? alternate : ps);
            if (mode == Copied) {
                d->lpVtbl->CopyResource(d, (ID3D10Resource *)constant, (ID3D10Resource *)materials[i]);
            } else if (materials[i]) {
                d->lpVtbl->PSSetConstantBuffers(d, 0, 1, &materials[i]);
            } else if (constant && mode == Update) {
                Material material;
                scene_tint(i, &material);
                d->lpVtbl->UpdateSubresource(d, (ID3D10Resource *)constant, 0, NULL, &material, 0, 0);
            } else if (constant) {
                void *mapped = NULL;
                EXPECT(constant->lpVtbl->Map(constant, D3D10_MAP_WRITE_DISCARD, 0, &mapped) == S_OK);
                scene_tint(i, mapped);
                constant->lpVtbl->Unmap(constant);
            }
            if (i == 0 || mode != ScissorOnly)
                d->lpVtbl->PSSetShaderResources(d, 0, 1, &resources[batch.texture]);
            D3D10_RECT sc = {(INT)batch.x, (INT)batch.y, (INT)(batch.x + batch.w), (INT)(batch.y + batch.h)};
            d->lpVtbl->RSSetScissorRects(d, 1, &sc);
            for (unsigned long draw = 0; draw < batch.repeats; ++draw)
                d->lpVtbl->DrawIndexed(d, 6, 0, 0);
        }
        if (frame + 1 == frames) {
            d->lpVtbl->ClearState(d);
            d->lpVtbl->CopyResource(d, (ID3D10Resource *)staging, (ID3D10Resource *)color);
        }
        event->lpVtbl->End(event);
        uint64_t recorded = sample_ticks();
        d->lpVtbl->Flush(d);
        uint64_t submitted = sample_ticks();
        HRESULT hr;
        while ((hr = event->lpVtbl->GetData(event, NULL, 0, D3D10_ASYNC_GETDATA_DONOTFLUSH)) == S_FALSE) {
            struct timespec pause = {0, 100000};
            nanosleep(&pause, NULL);
        }
        EXPECT(hr == S_OK);
        if (timing)
            frame_sample("d3d10", draws, frame, begin, recorded, submitted);
    }
    D3D10_MAPPED_TEXTURE2D mapped;
    EXPECT(staging->lpVtbl->Map(staging, 0, D3D10_MAP_READ, 0, &mapped) == S_OK);
    EXPECT(check_pixels(mapped.pData, mapped.RowPitch, draws, mode) == 0);
    staging->lpVtbl->Unmap(staging, 0);

    for (unsigned i = 0; i < 2; ++i)
        resources[i]->lpVtbl->Release(resources[i]);
    for (unsigned i = 0; i < 256; ++i)
        if (materials[i])
            materials[i]->lpVtbl->Release(materials[i]);
    if (constant)
        constant->lpVtbl->Release(constant);
    if (alternate)
        alternate->lpVtbl->Release(alternate);
    if (effect)
        EXPECT(effect->lpVtbl->Release(effect) == 0);
    event->lpVtbl->Release(event);
    staging->lpVtbl->Release(staging);
    color->lpVtbl->Release(color);
    rt->lpVtbl->Release(rt);
    layout->lpVtbl->Release(layout);
    vb->lpVtbl->Release(vb);
    ib->lpVtbl->Release(ib);
    raster->lpVtbl->Release(raster);
    sampler->lpVtbl->Release(sampler);
    vs->lpVtbl->Release(vs);
    ps->lpVtbl->Release(ps);
    free(vert);
    free(frag);
    EXPECT(d->lpVtbl->Release(d) == 0);
    return 0;
}
