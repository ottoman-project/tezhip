/* DXGI outputs the embedder describes (src/dxgi/outputs.yugo, through libtezhip_d3d11's forwarder): tezhip_d3d11_set_outputs' checks;
 * adapters enumerating them with their descriptions and modes (sorted, filtered by format and by
 * DXGI_ENUM_MODES_*, DXGI_ERROR_MORE_DATA for too small an array); FindClosestMatchingMode; the
 * windowed answers; IDXGIOutput1 to 6; an output keeping its monitor as enumerated; a swap chain's
 * containing output. */
#include <tezhip/d3d11.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

void *layer_metal(double width, double height);
void layer_release(void *layer);

static DXGI_MODE_DESC mode(UINT width, UINT height, UINT hertz, DXGI_FORMAT format, DXGI_MODE_SCANLINE_ORDER scanline) {
    DXGI_MODE_DESC m = {width, height, {hertz, 1}, format, scanline, DXGI_MODE_SCALING_UNSPECIFIED};
    return m;
}

static void name(WCHAR out[32], const char *text) {
    memset(out, 0, 32 * sizeof(WCHAR));
    for (int i = 0; text[i] && i < 31; i++) out[i] = (WCHAR)text[i];
}

int main(void) {
    const D3D_FEATURE_LEVEL level = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    ID3D11Device *d = NULL;
    EXPECT(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &d, NULL, NULL) == S_OK);
    IDXGIDevice *dxgi = NULL;
    IDXGIAdapter *adapter = NULL;
    EXPECT(d->lpVtbl->QueryInterface(d, &IID_IDXGIDevice, (void **)&dxgi) == S_OK);
    EXPECT(dxgi->lpVtbl->GetAdapter(dxgi, &adapter) == S_OK);
    IDXGIOutput *output = NULL, *second = NULL;
    EXPECT(adapter->lpVtbl->EnumOutputs(adapter, 0, &output) == DXGI_ERROR_NOT_FOUND && !output);

    /* Checks: too many outputs; an unterminated name; an empty desktop; a format no swap chain shows. */
    TEZHIP_D3D11_OUTPUT outputs[2];
    memset(outputs, 0, sizeof(outputs));
    DXGI_MODE_DESC modes[6] = {
        mode(1920, 1080, 120, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE),
        mode(1280, 720, 60, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE),
        mode(1920, 1080, 60, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE),
        mode(1920, 1080, 60, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_MODE_SCANLINE_ORDER_UPPER_FIELD_FIRST),
        mode(2560, 1440, 60, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE),
        mode(800, 600, 60, DXGI_FORMAT_R32_FLOAT, DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE)};
    name(outputs[0].Desc.DeviceName, "\\\\.\\DISPLAY1");
    outputs[0].Desc.DesktopCoordinates = (RECT){0, 0, 1920, 1080};
    outputs[0].Desc.AttachedToDesktop = TRUE;
    outputs[0].Desc.Rotation = DXGI_MODE_ROTATION_IDENTITY;
    outputs[0].Desc.Monitor = (HMONITOR)(uintptr_t)0x10;
    outputs[0].ModeCount = 5;
    outputs[0].pModes = modes;
    name(outputs[1].Desc.DeviceName, "\\\\.\\DISPLAY2");
    outputs[1].Desc.DesktopCoordinates = (RECT){1920, 0, 3200, 1024};
    outputs[1].Desc.Rotation = DXGI_MODE_ROTATION_ROTATE90;
    EXPECT(tezhip_d3d11_set_outputs(outputs, 17) == E_INVALIDARG);
    outputs[1].ModeCount = 1;
    outputs[1].pModes = &modes[5];
    EXPECT(tezhip_d3d11_set_outputs(outputs, 2) == E_INVALIDARG);
    outputs[1].ModeCount = 0;
    outputs[1].pModes = NULL;
    for (int i = 0; i < 32; i++) outputs[1].Desc.DeviceName[i] = 'x';
    EXPECT(tezhip_d3d11_set_outputs(outputs, 2) == E_INVALIDARG);
    name(outputs[1].Desc.DeviceName, "\\\\.\\DISPLAY2");
    outputs[1].Desc.DesktopCoordinates.right = 1920;
    EXPECT(tezhip_d3d11_set_outputs(outputs, 2) == E_INVALIDARG);
    outputs[1].Desc.DesktopCoordinates.right = 3200;
    EXPECT(adapter->lpVtbl->EnumOutputs(adapter, 0, &output) == DXGI_ERROR_NOT_FOUND);
    EXPECT(tezhip_d3d11_set_outputs(outputs, 2) == S_OK);

    /* Enumeration and descriptions. */
    EXPECT(adapter->lpVtbl->EnumOutputs(adapter, 0, &output) == S_OK && output);
    EXPECT(adapter->lpVtbl->EnumOutputs(adapter, 1, &second) == S_OK && second);
    IDXGIOutput *none = NULL;
    EXPECT(adapter->lpVtbl->EnumOutputs(adapter, 2, &none) == DXGI_ERROR_NOT_FOUND && !none);
    DXGI_OUTPUT_DESC desc;
    EXPECT(output->lpVtbl->GetDesc(output, &desc) == S_OK && !memcmp(&desc, &outputs[0].Desc, sizeof(desc)));
    EXPECT(second->lpVtbl->GetDesc(second, &desc) == S_OK && desc.Rotation == DXGI_MODE_ROTATION_ROTATE90);
    IDXGIAdapter *parent = NULL;
    EXPECT(output->lpVtbl->GetParent(output, &IID_IDXGIAdapter, (void **)&parent) == S_OK && parent == adapter);
    parent->lpVtbl->Release(parent);

    /* Modes: B8G8R8A8's progressive ones, sorted; the interlaced one with its flag; too small an
     * array; another format; an output with none. */
    UINT count = 0;
    DXGI_MODE_DESC listed[8];
    EXPECT(output->lpVtbl->GetDisplayModeList(output, DXGI_FORMAT_B8G8R8A8_UNORM, 0, &count, NULL) == S_OK && count == 3);
    EXPECT(output->lpVtbl->GetDisplayModeList(output, DXGI_FORMAT_B8G8R8A8_UNORM, 0, &count, listed) == S_OK && count == 3);
    EXPECT(listed[0].Width == 1280 && listed[1].Width == 1920 && listed[1].RefreshRate.Numerator == 60 &&
           listed[2].RefreshRate.Numerator == 120);
    EXPECT(output->lpVtbl->GetDisplayModeList(output, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ENUM_MODES_INTERLACED, &count, NULL) == S_OK &&
           count == 4);
    count = 2;
    EXPECT(output->lpVtbl->GetDisplayModeList(output, DXGI_FORMAT_B8G8R8A8_UNORM, 0, &count, listed) == DXGI_ERROR_MORE_DATA);
    EXPECT(output->lpVtbl->GetDisplayModeList(output, DXGI_FORMAT_R8G8B8A8_UNORM, 0, &count, NULL) == S_OK && count == 1);
    EXPECT(second->lpVtbl->GetDisplayModeList(second, DXGI_FORMAT_B8G8R8A8_UNORM, 0, &count, NULL) == S_OK && count == 0);
    EXPECT(output->lpVtbl->GetDisplayModeList(output, DXGI_FORMAT_B8G8R8A8_UNORM, 0, NULL, NULL) == DXGI_ERROR_INVALID_CALL);

    /* The closest mode: by size, then refresh rate; an unknown format needs a device. */
    DXGI_MODE_DESC wanted = mode(1900, 1000, 0, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_MODE_SCANLINE_ORDER_UNSPECIFIED), closest;
    wanted.RefreshRate.Denominator = 0;
    EXPECT(output->lpVtbl->FindClosestMatchingMode(output, &wanted, &closest, NULL) == S_OK && closest.Width == 1920 &&
           closest.RefreshRate.Numerator == 60);
    wanted.RefreshRate = (DXGI_RATIONAL){100, 1};
    EXPECT(output->lpVtbl->FindClosestMatchingMode(output, &wanted, &closest, NULL) == S_OK && closest.RefreshRate.Numerator == 120);
    wanted.Format = DXGI_FORMAT_UNKNOWN;
    EXPECT(output->lpVtbl->FindClosestMatchingMode(output, &wanted, &closest, NULL) == DXGI_ERROR_INVALID_CALL);
    EXPECT(output->lpVtbl->FindClosestMatchingMode(output, &wanted, &closest, (IUnknown *)d) == S_OK);
    wanted.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
    EXPECT(output->lpVtbl->FindClosestMatchingMode(output, &wanted, &closest, NULL) == DXGI_ERROR_NOT_FOUND);

    /* Windowed: no display timing, gamma or ownership. */
    DXGI_GAMMA_CONTROL_CAPABILITIES caps;
    EXPECT(output->lpVtbl->WaitForVBlank(output) == DXGI_ERROR_UNSUPPORTED);
    EXPECT(output->lpVtbl->GetGammaControlCapabilities(output, &caps) == DXGI_ERROR_INVALID_CALL);
    EXPECT(output->lpVtbl->TakeOwnership(output, (IUnknown *)d, TRUE) == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE);
    output->lpVtbl->ReleaseOwnership(output);

    /* DXGI 1.2 to 1.6: each output answers IDXGIOutput1 to 6, of one object; DESC1 modes as the plain
     * ones, never stereo; an SDR sRGB description; no duplication, overlays or hardware composition. */
    const IID *later[] = {&IID_IDXGIOutput1, &IID_IDXGIOutput2, &IID_IDXGIOutput3, &IID_IDXGIOutput4, &IID_IDXGIOutput5, &IID_IDXGIOutput6};
    for (int k = 0; k < 6; k++) {
        IUnknown *face = NULL;
        EXPECT(output->lpVtbl->QueryInterface(output, later[k], (void **)&face) == S_OK && (void *)face == (void *)output);
        face->lpVtbl->Release(face);
    }
    IDXGIOutput6 *output6 = NULL;
    EXPECT(output->lpVtbl->QueryInterface(output, &IID_IDXGIOutput6, (void **)&output6) == S_OK);
    DXGI_MODE_DESC1 listed1[8];
    count = 8;
    EXPECT(output6->lpVtbl->GetDisplayModeList1(output6, DXGI_FORMAT_B8G8R8A8_UNORM, 0, &count, listed1) == S_OK && count == 3);
    for (UINT k = 0; k < count; k++) EXPECT(listed1[k].Width == listed[k].Width && listed1[k].RefreshRate.Numerator ==
                                            listed[k].RefreshRate.Numerator && !listed1[k].Stereo);
    count = 1;
    EXPECT(output6->lpVtbl->GetDisplayModeList1(output6, DXGI_FORMAT_B8G8R8A8_UNORM, 0, &count, listed1) == DXGI_ERROR_MORE_DATA);
    DXGI_MODE_DESC1 wanted1 = {1900, 1000, {100, 1}, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_MODE_SCANLINE_ORDER_UNSPECIFIED,
                               DXGI_MODE_SCALING_UNSPECIFIED, FALSE}, closest1;
    EXPECT(output6->lpVtbl->FindClosestMatchingMode1(output6, &wanted1, &closest1, NULL) == S_OK && closest1.Width == 1920 &&
           closest1.RefreshRate.Numerator == 120 && !closest1.Stereo);
    wanted1.Stereo = TRUE;
    EXPECT(output6->lpVtbl->FindClosestMatchingMode1(output6, &wanted1, &closest1, NULL) == DXGI_ERROR_NOT_FOUND);
    DXGI_OUTPUT_DESC1 desc1;
    EXPECT(output6->lpVtbl->GetDesc1(output6, &desc1) == S_OK && !memcmp(desc1.DeviceName, outputs[0].Desc.DeviceName, sizeof(desc1.DeviceName)) &&
           desc1.Monitor == outputs[0].Desc.Monitor && desc1.BitsPerColor == 8 && desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 &&
           desc1.RedPrimary[0] == 0.64f && desc1.WhitePoint[1] == 0.3290f && desc1.MaxLuminance == 80.0f);
    EXPECT(output6->lpVtbl->GetDesc1(output6, NULL) == E_INVALIDARG);
    IDXGIOutputDuplication *duplication = (IDXGIOutputDuplication *)output6;
    EXPECT(output6->lpVtbl->DuplicateOutput(output6, (IUnknown *)d, &duplication) == DXGI_ERROR_UNSUPPORTED && !duplication);
    UINT flags = 7;
    EXPECT(!output6->lpVtbl->SupportsOverlays(output6));
    EXPECT(output6->lpVtbl->CheckOverlaySupport(output6, DXGI_FORMAT_B8G8R8A8_UNORM, (IUnknown *)d, &flags) == S_OK && flags == 0);
    flags = 7;
    EXPECT(output6->lpVtbl->CheckHardwareCompositionSupport(output6, &flags) == S_OK && flags == 0);
    output6->lpVtbl->Release(output6);

    /* A swap chain's containing output is the adapter's first. */
    IDXGIFactory1 *factory = NULL;
    EXPECT(adapter->lpVtbl->GetParent(adapter, &IID_IDXGIFactory1, (void **)&factory) == S_OK);
    void *layer = layer_metal(8, 4);
    HWND window = NULL;
    EXPECT(tezhip_d3d11_window_from_layer(layer, &window) == S_OK);
    DXGI_SWAP_CHAIN_DESC sd = {.BufferDesc = {.Format = DXGI_FORMAT_B8G8R8A8_UNORM}, .SampleDesc = {1, 0},
                               .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2, .OutputWindow = window, .Windowed = TRUE,
                               .SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD};
    IDXGISwapChain *swapchain = NULL;
    IDXGIOutput *containing = NULL;
    EXPECT(factory->lpVtbl->CreateSwapChain(factory, (IUnknown *)d, &sd, &swapchain) == S_OK);
    EXPECT(swapchain->lpVtbl->GetContainingOutput(swapchain, &containing) == S_OK && containing);
    EXPECT(containing->lpVtbl->GetDesc(containing, &desc) == S_OK && desc.Monitor == (HMONITOR)(uintptr_t)0x10);
    containing->lpVtbl->Release(containing);

    /* A new set: outputs already enumerated keep their monitors; with none, nothing contains. */
    EXPECT(tezhip_d3d11_set_outputs(NULL, 0) == S_OK);
    EXPECT(output->lpVtbl->GetDisplayModeList(output, DXGI_FORMAT_B8G8R8A8_UNORM, 0, &count, NULL) == S_OK && count == 3);
    EXPECT(adapter->lpVtbl->EnumOutputs(adapter, 0, &none) == DXGI_ERROR_NOT_FOUND);
    EXPECT(swapchain->lpVtbl->GetContainingOutput(swapchain, &containing) == DXGI_ERROR_UNSUPPORTED && !containing);

    EXPECT(swapchain->lpVtbl->Release(swapchain) == 0);
    EXPECT(tezhip_d3d11_window_release(window) == S_OK);
    layer_release(layer);
    factory->lpVtbl->Release(factory);
    EXPECT(output->lpVtbl->Release(output) == 0);
    EXPECT(second->lpVtbl->Release(second) == 0);
    adapter->lpVtbl->Release(adapter);
    dxgi->lpVtbl->Release(dxgi);
    printf("outputs: ok\n");
    return 0;
}
