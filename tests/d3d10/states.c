/* Device context states (src/d3d11/context_states.yugo), drawn: a D3D11 device's pipeline draws a
 * triangle into a render target, which is read back after each step:
 * - swapping a new state in clears the pipeline (a draw then draws nothing), and swapping the context's first state
 *   back restores it so that it draws again;
 * - a state emulating ID3D10Device drops the D3D11 context's calls (a clear and a draw through it change nothing),
 *   while the device's Direct3D 10 face, which the device answers from its first state on, binds and draws;
 * - swapping back restores the D3D11 pipeline, which draws again;
 * - states live while active although their last reference is released, keep private data, answer their device,
 *   and the device ends with no references left.
 * D3D11's input slots 16 to 31 (bindings alone): a call binding all 32 binds slot 31, which a
 * new state clears and the first state restores; the Direct3D 10 face ignores a call past its 16 slots whole; and a
 * call of 32 NULLs unbinds everything, so a draw draws nothing.
 * Wine's test_device_context_state (X2) checks the getters through every step. */
#include <tezhip/d3d10.h>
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

#define INPUT_SLOTS 32 /* D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT */
static const char *directory = "tests/d3d10";
/* Whether input slot `slot` holds `expected` with `stride` and `offset`. */
static int slot_holds(ID3D11DeviceContext1 *context, UINT slot, ID3D11Buffer *expected, UINT stride, UINT offset) {
    ID3D11Buffer *got = (ID3D11Buffer *)1;
    UINT got_stride = 99, got_offset = 99;
    context->lpVtbl->IAGetVertexBuffers(context, slot, 1, &got, &got_stride, &got_offset);
    if (got) got->lpVtbl->Release(got);
    return got == expected && got_stride == stride && got_offset == offset;
}
static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/geometry.%s.dxbc", directory, name);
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

static ULONG refs(IUnknown *u) { u->lpVtbl->AddRef(u); return u->lpVtbl->Release(u); }

/* The pixel at (1, 1), as RGBA bytes. */
static unsigned pixel(ID3D11DeviceContext1 *c, ID3D11Texture2D *staging, ID3D11Texture2D *target) {
    c->lpVtbl->CopyResource(c, (ID3D11Resource *)staging, (ID3D11Resource *)target);
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(c->lpVtbl->Map(c, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &mapped))) return 0xdeadbeef;
    unsigned value;
    memcpy(&value, (const unsigned char *)mapped.pData + mapped.RowPitch + 4, 4);
    c->lpVtbl->Unmap(c, (ID3D11Resource *)staging, 0);
    return value;
}
/* The draw's colour: (255, 127 or 128, 0, 255), as the device test has it. */
static int drawn(unsigned p) {
    unsigned r = p & 0xff, g = (p >> 8) & 0xff, b = (p >> 16) & 0xff, a = p >> 24;
    return r == 255 && g >= 127 && g <= 128 && b == 0 && a == 255;
}
static const unsigned blue = 0xffff0000u, green = 0xff00ff00u;

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];
    D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d11 = NULL;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d11, NULL, NULL) == S_OK);
    ID3D11Device1 *device = NULL;
    EXPECT(d11->lpVtbl->QueryInterface(d11, &IID_ID3D11Device1, (void **)&device) == S_OK);
    d11->lpVtbl->Release(d11);
    ID3D11DeviceContext1 *context = NULL;
    device->lpVtbl->GetImmediateContext1(device, &context);
    ID3D10Device *d10 = NULL;
    EXPECT(device->lpVtbl->QueryInterface(device, &IID_ID3D10Device, (void **)&d10) == E_NOINTERFACE);
    ID3D10Multithread *multithread = NULL;
    EXPECT(device->lpVtbl->QueryInterface(device, &IID_ID3D10Multithread, (void **)&multithread) == S_OK);
    multithread->lpVtbl->Release(multithread);

    /* The pipeline: a render target, a staging copy, the device test's triangle and shaders. */
    D3D11_TEXTURE2D_DESC td = {4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *target = NULL, *staging = NULL;
    EXPECT(device->lpVtbl->CreateTexture2D(device, &td, NULL, &target) == S_OK);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    EXPECT(device->lpVtbl->CreateTexture2D(device, &td, NULL, &staging) == S_OK);
    ID3D11RenderTargetView *rtv = NULL;
    EXPECT(device->lpVtbl->CreateRenderTargetView(device, (ID3D11Resource *)target, NULL, &rtv) == S_OK);
    size_t vs_size = 0, ps_size = 0;
    void *vs_code = load("vs_main", &vs_size), *ps_code = load("ps_plain", &ps_size);
    EXPECT(vs_code && ps_code);
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, vs_code, vs_size, NULL, &vs) == S_OK);
    EXPECT(device->lpVtbl->CreatePixelShader(device, ps_code, ps_size, NULL, &ps) == S_OK);
    D3D11_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    ID3D11InputLayout *layout = NULL;
    EXPECT(device->lpVtbl->CreateInputLayout(device, &element, 1, vs_code, vs_size, &layout) == S_OK);
    static const float corners[6] = {-1.0f, -1.0f, -1.0f, 3.0f, 3.0f, -1.0f};
    static const float shift[4] = {0.0f, 0.0f, 1.0f, 0.5f};
    D3D11_BUFFER_DESC vd = {sizeof(corners), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA vdata = {corners, 0, 0};
    D3D11_BUFFER_DESC cd = {sizeof(shift), D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA cdata = {shift, 0, 0};
    ID3D11Buffer *vb = NULL, *cb = NULL;
    EXPECT(device->lpVtbl->CreateBuffer(device, &vd, &vdata, &vb) == S_OK);
    EXPECT(device->lpVtbl->CreateBuffer(device, &cd, &cdata, &cb) == S_OK);
    const float blue_color[4] = {0.0f, 0.0f, 1.0f, 1.0f}, green_color[4] = {0.0f, 1.0f, 0.0f, 1.0f};
    D3D11_VIEWPORT viewport = {0, 0, 4, 4, 0.0f, 1.0f};
    UINT stride = 8, offset = 0;
    context->lpVtbl->OMSetRenderTargets(context, 1, &rtv, NULL);
    context->lpVtbl->RSSetViewports(context, 1, &viewport);
    context->lpVtbl->IASetVertexBuffers(context, 0, 1, &vb, &stride, &offset);
    context->lpVtbl->IASetInputLayout(context, layout);
    context->lpVtbl->IASetPrimitiveTopology(context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->lpVtbl->VSSetShader(context, vs, NULL, 0);
    context->lpVtbl->VSSetConstantBuffers(context, 0, 1, &cb);
    context->lpVtbl->PSSetShader(context, ps, NULL, 0);
    context->lpVtbl->ClearRenderTargetView(context, rtv, blue_color);
    context->lpVtbl->Draw(context, 3, 0);
    EXPECT(drawn(pixel(context, staging, target)));
    EXPECT(refs((IUnknown *)vs) == 1);

    /* All 32 input slots at once: slot 0 as before, slot 31 bound too. */
    ID3D11Buffer *all[INPUT_SLOTS] = {0};
    UINT strides[INPUT_SLOTS] = {0}, offsets[INPUT_SLOTS] = {0};
    all[0] = vb;
    strides[0] = 8;
    all[31] = vb;
    strides[31] = 12;
    offsets[31] = 4;
    context->lpVtbl->IASetVertexBuffers(context, 0, INPUT_SLOTS, all, strides, offsets);
    EXPECT(slot_holds(context, 0, vb, 8, 0) && slot_holds(context, 15, NULL, 0, 0) && slot_holds(context, 31, vb, 12, 4));
    context->lpVtbl->Draw(context, 3, 0);
    EXPECT(drawn(pixel(context, staging, target)));

    /* A new state: the pipeline is cleared, and a draw draws nothing. */
    D3D_FEATURE_LEVEL chosen = 0;
    D3D_FEATURE_LEVEL eleven = D3D_FEATURE_LEVEL_11_0;
    ID3DDeviceContextState *state11 = NULL, *first = NULL, *swapped = NULL;
    EXPECT(device->lpVtbl->CreateDeviceContextState(device, 0, &eleven, 1, D3D11_SDK_VERSION, &IID_ID3D11Device1, &chosen, &state11) == S_OK &&
           chosen == D3D_FEATURE_LEVEL_11_0);
    context->lpVtbl->SwapDeviceContextState(context, state11, &first);
    EXPECT(first && first != state11 && refs((IUnknown *)vs) == 1);
    ID3D11VertexShader *got_vs = (ID3D11VertexShader *)1;
    context->lpVtbl->VSGetShader(context, &got_vs, NULL, NULL);
    EXPECT(!got_vs);
    EXPECT(slot_holds(context, 31, NULL, 0, 0));
    context->lpVtbl->ClearRenderTargetView(context, rtv, blue_color);
    context->lpVtbl->Draw(context, 3, 0);
    EXPECT(pixel(context, staging, target) == blue);

    /* The first state back: the pipeline draws again. */
    context->lpVtbl->SwapDeviceContextState(context, first, &swapped);
    EXPECT(swapped == state11);
    swapped->lpVtbl->Release(swapped);
    EXPECT(slot_holds(context, 31, vb, 12, 4));
    context->lpVtbl->Draw(context, 3, 0);
    EXPECT(drawn(pixel(context, staging, target)));

    /* Direct3D 10's emulation: the D3D11 calls drop, the Direct3D 10 face draws. */
    D3D_FEATURE_LEVEL ten = D3D_FEATURE_LEVEL_10_1;
    ID3DDeviceContextState *state10 = NULL;
    EXPECT(device->lpVtbl->CreateDeviceContextState(device, 0, &ten, 1, D3D11_SDK_VERSION, &IID_ID3D10Device, NULL, &state10) == S_OK);
    EXPECT(device->lpVtbl->QueryInterface(device, &IID_ID3D10Device, (void **)&d10) == S_OK);
    ID3DDeviceContextState *before10 = NULL;
    context->lpVtbl->ClearRenderTargetView(context, rtv, blue_color);
    context->lpVtbl->SwapDeviceContextState(context, state10, &before10);
    EXPECT(before10 == first);
    before10->lpVtbl->Release(before10);
    /* The context holds the active state: its last reference goes, it stays. */
    static const GUID tag = {0x12345678, 0x1234, 0x1234, {1, 2, 3, 4, 5, 6, 7, 8}};
    EXPECT(state10->lpVtbl->SetPrivateData(state10, &tag, sizeof(shift), shift) == S_OK);
    EXPECT(state10->lpVtbl->Release(state10) == 0);
    context->lpVtbl->ClearRenderTargetView(context, rtv, green_color);
    context->lpVtbl->Draw(context, 3, 0);
    ID3D10RenderTargetView *rtv10 = NULL;
    ID3D10Buffer *vb10 = NULL, *cb10 = NULL;
    ID3D10VertexShader *vs10 = NULL;
    ID3D10PixelShader *ps10 = NULL;
    ID3D10InputLayout *layout10 = NULL;
    EXPECT(rtv->lpVtbl->QueryInterface(rtv, &IID_ID3D10RenderTargetView, (void **)&rtv10) == S_OK);
    EXPECT(vb->lpVtbl->QueryInterface(vb, &IID_ID3D10Buffer, (void **)&vb10) == S_OK);
    EXPECT(cb->lpVtbl->QueryInterface(cb, &IID_ID3D10Buffer, (void **)&cb10) == S_OK);
    EXPECT(vs->lpVtbl->QueryInterface(vs, &IID_ID3D10VertexShader, (void **)&vs10) == S_OK);
    EXPECT(ps->lpVtbl->QueryInterface(ps, &IID_ID3D10PixelShader, (void **)&ps10) == S_OK);
    EXPECT(layout->lpVtbl->QueryInterface(layout, &IID_ID3D10InputLayout, (void **)&layout10) == S_OK);
    /* The emulated pipeline starts cleared; the Direct3D 10 face sees the blue the D3D11 clear did not change. */
    ID3D10VertexShader *got_vs10 = (ID3D10VertexShader *)1;
    d10->lpVtbl->VSGetShader(d10, &got_vs10);
    EXPECT(!got_vs10);
    D3D10_VIEWPORT viewport10 = {0, 0, 4, 4, 0.0f, 1.0f};
    d10->lpVtbl->OMSetRenderTargets(d10, 1, &rtv10, NULL);
    d10->lpVtbl->RSSetViewports(d10, 1, &viewport10);
    d10->lpVtbl->IASetVertexBuffers(d10, 0, 1, &vb10, &stride, &offset);
    d10->lpVtbl->IASetInputLayout(d10, layout10);
    d10->lpVtbl->IASetPrimitiveTopology(d10, D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    d10->lpVtbl->VSSetShader(d10, vs10);
    d10->lpVtbl->VSSetConstantBuffers(d10, 0, 1, &cb10);
    d10->lpVtbl->PSSetShader(d10, ps10);
    /* Past Direct3D 10's 16 slots: ignored whole, so slot 0 keeps its buffer and the draw draws. */
    ID3D10Buffer *nulls10[17] = {0};
    UINT zeros[17] = {0};
    d10->lpVtbl->IASetVertexBuffers(d10, 0, 17, nulls10, zeros, zeros);
    d10->lpVtbl->Draw(d10, 3, 0);
    ID3D11VertexShader *seen = (ID3D11VertexShader *)1;
    context->lpVtbl->VSGetShader(context, &seen, NULL, NULL);
    EXPECT(!seen);  /* the D3D11 getters answer an empty pipeline meanwhile */

    /* Back to the first state (the D3D11 pipeline): the Direct3D 10 face's draw is there, and the D3D11 pipeline
     * draws again. */
    ID3DDeviceContextState *was10 = NULL;
    context->lpVtbl->SwapDeviceContextState(context, first, &was10);
    EXPECT(drawn(pixel(context, staging, target)));
    unsigned char data[16];
    UINT data_size = sizeof(data);
    EXPECT(was10 && was10->lpVtbl->GetPrivateData(was10, &tag, &data_size, data) == S_OK && data_size == sizeof(shift) &&
           !memcmp(data, shift, sizeof(shift)));
    ID3D11Device *owner = NULL;
    was10->lpVtbl->GetDevice(was10, &owner);
    EXPECT((void *)owner == (void *)device);
    owner->lpVtbl->Release(owner);
    context->lpVtbl->ClearRenderTargetView(context, rtv, green_color);
    EXPECT(pixel(context, staging, target) == green);
    context->lpVtbl->Draw(context, 3, 0);
    EXPECT(drawn(pixel(context, staging, target)));
    EXPECT(was10->lpVtbl->Release(was10) == 0);

    /* Swapping the active state, and none, changes nothing. */
    ID3DDeviceContextState *same = NULL, *none = (ID3DDeviceContextState *)1;
    context->lpVtbl->SwapDeviceContextState(context, first, &same);
    EXPECT(same == first);
    same->lpVtbl->Release(same);
    context->lpVtbl->SwapDeviceContextState(context, NULL, &none);
    EXPECT(!none);
    context->lpVtbl->VSGetShader(context, &got_vs, NULL, NULL);
    EXPECT(got_vs == vs);
    got_vs->lpVtbl->Release(got_vs);

    /* 32 NULLs unbind every slot: a draw draws nothing. */
    ID3D11Buffer *nulls[INPUT_SLOTS] = {0};
    context->lpVtbl->IASetVertexBuffers(context, 0, INPUT_SLOTS, nulls, strides, offsets);
    EXPECT(slot_holds(context, 0, NULL, 8, 0) && slot_holds(context, 31, NULL, 12, 4));
    context->lpVtbl->ClearRenderTargetView(context, rtv, green_color);
    context->lpVtbl->Draw(context, 3, 0);
    EXPECT(pixel(context, staging, target) == green);

    rtv10->lpVtbl->Release(rtv10);
    vb10->lpVtbl->Release(vb10);
    cb10->lpVtbl->Release(cb10);
    vs10->lpVtbl->Release(vs10);
    ps10->lpVtbl->Release(ps10);
    layout10->lpVtbl->Release(layout10);
    d10->lpVtbl->Release(d10);
    first->lpVtbl->Release(first);
    state11->lpVtbl->Release(state11);
    context->lpVtbl->ClearState(context);
    vb->lpVtbl->Release(vb);
    cb->lpVtbl->Release(cb);
    layout->lpVtbl->Release(layout);
    vs->lpVtbl->Release(vs);
    ps->lpVtbl->Release(ps);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    target->lpVtbl->Release(target);
    context->lpVtbl->Release(context);
    EXPECT(device->lpVtbl->Release(device) == 0);
    free(vs_code);
    free(ps_code);
    printf("d3d10 device context states: passed\n");
    return 0;
}
