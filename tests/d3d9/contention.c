// A reader competes with Present on a multithreaded device. No delays or hooks in Tezhip.
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include "tezhip/d3d9.h"

void *layer_metal(double width, double height);
void layer_release(void *layer);

#define EXPECT(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: expected %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

static atomic_bool ready, finished;

static void *reader(void *arg) {
    IDirect3DDevice9 *device = arg;
    while (!atomic_load(&finished)) {
        D3DVIEWPORT9 viewport;
        if (device->lpVtbl->GetViewport(device, &viewport) != D3D_OK || viewport.Width != 8) {
            atomic_store(&ready, true);
            return arg;
        }
        atomic_store(&ready, true);
    }
    return NULL;
}

int main(void) {
    void *layer = layer_metal(8, 8);
    HWND window = NULL;
    EXPECT(tezhip_d3d9_window_from_layer(layer, &window) == S_OK);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    EXPECT(d3d != NULL);
    D3DPRESENT_PARAMETERS parameters = {0};
    parameters.Windowed = TRUE;
    parameters.hDeviceWindow = window;
    parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    IDirect3DDevice9 *device = NULL;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_MULTITHREADED | D3DCREATE_HARDWARE_VERTEXPROCESSING,
        &parameters, &device) == D3D_OK);
    pthread_t thread;
    EXPECT(pthread_create(&thread, NULL, reader, device) == 0);
    while (!atomic_load(&ready)) {}
    for (int i = 0; i < 8; ++i) {
        EXPECT(device->lpVtbl->Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff123456, 1, 0) == D3D_OK);
        EXPECT(device->lpVtbl->Present(device, NULL, NULL, NULL, NULL) == D3D_OK);
    }
    atomic_store(&finished, true);
    void *result;
    EXPECT(pthread_join(thread, &result) == 0 && result == NULL);
    EXPECT(device->lpVtbl->Release(device) == 0);
    EXPECT(d3d->lpVtbl->Release(d3d) == 0);
    EXPECT(tezhip_d3d9_window_release(window) == S_OK);
    layer_release(layer);
    return 0;
}
