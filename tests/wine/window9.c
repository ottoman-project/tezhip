/* Direct3D 9, or Direct3D 8 when built with D3D8, in a Win32 program's own windows under Wine, checked by
 * what the window server shows (window_host.m, argument 1):
 * - a device of size 0 takes the client area, which its frames fill to the corners;
 * - a window resized without Reset shows the back buffer scaled to it, and Reset with 0 takes the new client area;
 * - a child window's swap chain shows over the child alone, and presents go to a window named by Present;
 * - fullscreen in the display's own mode: the window loses its frame and covers the monitor, and has its styles back
 *   after Reset to windowed and after the device goes; sizes the adapter lists no mode of are refused;
 * - another display mode with argument "modes", which changes the display's own;
 * - the device's cursor, and a window destroyed before its device. */
#ifdef D3D8
#include <tezhip/d3d8.h>
#define D3D(name) name##8
#define CREATE() Direct3DCreate8(D3D_SDK_VERSION)
#define MODES(d3d) d3d->lpVtbl->GetAdapterModeCount(d3d, 0)
#define MODE(d3d, k, out) d3d->lpVtbl->EnumAdapterModes(d3d, 0, k, out)
#define DEVICE_MODE(device, out) device->lpVtbl->GetDisplayMode(device, out)
#else
#include <tezhip/d3d9.h>
#define D3D(name) name##9
#define CREATE() Direct3DCreate9(D3D_SDK_VERSION)
#define MODES(d3d) d3d->lpVtbl->GetAdapterModeCount(d3d, 0, D3DFMT_X8R8G8B8)
#define MODE(d3d, k, out) d3d->lpVtbl->EnumAdapterModes(d3d, 0, D3DFMT_X8R8G8B8, k, out)
#define DEVICE_MODE(device, out) device->lpVtbl->GetDisplayMode(device, 0, out)
#endif
#include "window.h"

int TEZHIP_WINAPI GetWindowRect(HWND, RECT *);
#ifdef __i386__
intptr_t TEZHIP_WINAPI GetWindowLongW(HWND, int);
#define GetWindowLongPtrW GetWindowLongW
#else
intptr_t GetWindowLongPtrW(HWND, int);
#endif
static int (TEZHIP_WINAPI *GetSystemMetrics)(int);
static void *(TEZHIP_WINAPI *GetCursor)(void);

typedef D3D(IDirect3DDevice) Device;

static int frames(Device *d, uint32_t color, int count, HWND other) {
    for (int k = 0; k < count; k++) {
        EXPECT(d->lpVtbl->Clear(d, 0, NULL, D3DCLEAR_TARGET, 0xff000000 | color, 1, 0) == D3D_OK);
        EXPECT(d->lpVtbl->Present(d, NULL, NULL, other, NULL) == D3D_OK);
    }
    return 0;
}

static int covers(HWND window, int width, int height) {
    RECT r;
    EXPECT(GetClientRect(window, &r) && r.right == width && r.bottom == height);
    EXPECT(GetWindowRect(window, &r) && r.left == 0 && r.top == 0 && r.right == width && r.bottom == height);
    EXPECT(!(GetWindowLongPtrW(window, -16) & 0x00c40000));
    return 0;
}

int main(int count, char **arguments) {
    static const uint16_t name[] = L"Tezhip Direct3D";
    EXPECT(count >= 2 && !open_eyes(arguments[1]));
    void *instance = GetModuleHandleW(NULL);
    WindowClass klass = {.size = sizeof(klass), .procedure = DefWindowProcW, .instance = instance, .name = name};
    EXPECT(RegisterClassExW(&klass));
    void *user = GetModuleHandleW(L"user32.dll");
    GetSystemMetrics = GetProcAddress(user, "GetSystemMetrics");
    GetCursor = GetProcAddress(user, "GetCursor");
    EXPECT(GetSystemMetrics && GetCursor);
    HWND window = CreateWindowExW(0, name, name, 0x00cf0000, 120, 140, 480, 360, NULL, NULL, instance, NULL);
    EXPECT(window);
    ShowWindow(window, 5);
    pump(50);
    const intptr_t style = GetWindowLongPtrW(window, -16);

    D3D(IDirect3D) *d3d = CREATE();
    EXPECT(d3d);
    D3DDISPLAYMODE desktop, mode;
    const int screen_width = GetSystemMetrics(0), screen_height = GetSystemMetrics(1);
    EXPECT(d3d->lpVtbl->GetAdapterDisplayMode(d3d, 0, &desktop) == D3D_OK);
    EXPECT((int)desktop.Width == screen_width && (int)desktop.Height == screen_height);
    int listed = 0;
    for (UINT k = 0; k < MODES(d3d); k++) {
        EXPECT(MODE(d3d, k, &mode) == D3D_OK);
        listed += mode.Width == desktop.Width && mode.Height == desktop.Height;
    }
    printf("display %ux%u, %u modes\n", desktop.Width, desktop.Height, MODES(d3d));
    EXPECT(listed);
#ifdef D3D8
    /* Every mode in 16 bits too, which old programs look for. */
    int deep = 0, shallow = 0;
    for (UINT k = 0; k < MODES(d3d); k++) {
        EXPECT(MODE(d3d, k, &mode) == D3D_OK);
        deep += mode.Format == D3DFMT_X8R8G8B8;
        shallow += mode.Format == D3DFMT_R5G6B5;
    }
    EXPECT(deep && deep == shallow && deep + shallow == (int)MODES(d3d));
    EXPECT(MODE(d3d, MODES(d3d), &mode) == D3DERR_INVALIDCALL);
    EXPECT(d3d->lpVtbl->CheckDeviceType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_R5G6B5, D3DFMT_R5G6B5, FALSE) == D3D_OK);
    EXPECT(d3d->lpVtbl->CheckDeviceType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_R5G6B5, D3DFMT_X8R8G8B8, FALSE) == D3DERR_NOTAVAILABLE);
#endif
    EXPECT(d3d->lpVtbl->CheckDeviceType(d3d, 0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_X8R8G8B8, FALSE) == D3D_OK);

    /* The client area. */
    Device *d = NULL;
    RECT r;
    D3DPRESENT_PARAMETERS p = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .BackBufferFormat = D3DFMT_X8R8G8B8, .hDeviceWindow = window};
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &p, &d) == D3D_OK);
    EXPECT(GetClientRect(window, &r));
    D3D(D3DVIEWPORT) viewport;
    EXPECT(d->lpVtbl->GetViewport(d, &viewport) == D3D_OK && viewport.Width == (DWORD)r.right && viewport.Height == (DWORD)r.bottom);
    EXPECT(!frames(d, 0x3399ff, 5, NULL));
    SHOWS(window, window, r.right / 2, r.bottom / 2, 0x3399ff);
    SHOWS(window, window, 1, 1, 0x3399ff);
    SHOWS(window, window, r.right - 2, 1, 0x3399ff);

    /* Resized: first scaled, then the new size. */
    EXPECT(SetWindowPos(window, NULL, 200, 180, 700, 500, 0x14));
    pump(100);
    EXPECT(GetClientRect(window, &r) && r.right > 600);
    EXPECT(!frames(d, 0x22cc44, 3, NULL));
    SHOWS(window, window, 1, 1, 0x22cc44);
    SHOWS(window, window, r.right - 2, 1, 0x22cc44);
    SHOWS(window, window, r.right / 2, r.bottom - 20, 0x22cc44);
    p.BackBufferWidth = p.BackBufferHeight = 0;
    EXPECT(d->lpVtbl->Reset(d, &p) == D3D_OK);
    EXPECT(d->lpVtbl->GetViewport(d, &viewport) == D3D_OK && viewport.Width == (DWORD)r.right && viewport.Height == (DWORD)r.bottom);
    EXPECT(!frames(d, 0xaa5511, 3, NULL));
    SHOWS(window, window, r.right - 2, 1, 0xaa5511);

    /* A child window's swap chain. */
    HWND child = CreateWindowExW(0, name, name, 0x50000000, 100, 60, 200, 120, window, NULL, instance, NULL);
    EXPECT(child);
    D3D(IDirect3DSwapChain) *inner = NULL;
    D3D(IDirect3DSurface) *back = NULL, *main_back = NULL;
    D3DPRESENT_PARAMETERS small = {.Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .BackBufferFormat = D3DFMT_X8R8G8B8, .hDeviceWindow = child};
    EXPECT(d->lpVtbl->CreateAdditionalSwapChain(d, &small, &inner) == D3D_OK);
    EXPECT(inner->lpVtbl->GetBackBuffer(inner, 0, D3DBACKBUFFER_TYPE_MONO, &back) == D3D_OK);
#ifdef D3D8
    EXPECT(d->lpVtbl->GetRenderTarget(d, &main_back) == D3D_OK);
    EXPECT(d->lpVtbl->SetRenderTarget(d, back, NULL) == D3D_OK);
#else
    EXPECT(d->lpVtbl->GetRenderTarget(d, 0, &main_back) == D3D_OK);
    EXPECT(d->lpVtbl->SetRenderTarget(d, 0, back) == D3D_OK);
#endif
    EXPECT(d->lpVtbl->Clear(d, 0, NULL, D3DCLEAR_TARGET, 0xffff6600, 1, 0) == D3D_OK);
#ifdef D3D8
    EXPECT(inner->lpVtbl->Present(inner, NULL, NULL, NULL, NULL) == D3D_OK);
    EXPECT(d->lpVtbl->SetRenderTarget(d, main_back, NULL) == D3D_OK);
#else
    EXPECT(inner->lpVtbl->Present(inner, NULL, NULL, NULL, NULL, 0) == D3D_OK);
    EXPECT(d->lpVtbl->SetRenderTarget(d, 0, main_back) == D3D_OK);
#endif
    SHOWS(window, child, 1, 1, 0xff6600);
    SHOWS(window, child, 198, 118, 0xff6600);
    SHOWS(window, window, 97, 57, 0xaa5511);
    main_back->lpVtbl->Release(main_back);
    back->lpVtbl->Release(back);
    inner->lpVtbl->Release(inner);
    /* The device's frame in the child, as Present names it. */
    EXPECT(!frames(d, 0x7711dd, 2, child));
    SHOWS(window, child, 100, 60, 0x7711dd);
    SHOWS(window, window, 97, 57, 0xaa5511);
    EXPECT(VIEWS(window, 2));
    DestroyWindow(child);
    EXPECT(!frames(d, 0xaa5511, 2, NULL));
    EXPECT(VIEWS(window, 1));
    SHOWS(window, window, 200, 120, 0xaa5511);

    /* The cursor. */
    D3D(IDirect3DSurface) *image = NULL;
#ifdef D3D8
    EXPECT(d->lpVtbl->CreateImageSurface(d, 32, 32, D3DFMT_A8R8G8B8, &image) == D3D_OK);
#else
    EXPECT(d->lpVtbl->CreateOffscreenPlainSurface(d, 32, 32, D3DFMT_A8R8G8B8, D3DPOOL_SCRATCH, &image, NULL) == D3D_OK);
#endif
    D3DLOCKED_RECT locked;
    EXPECT(image->lpVtbl->LockRect(image, &locked, NULL, 0) == D3D_OK);
    for (int y = 0; y < 32; y++) memset((uint8_t *)locked.pBits + y * locked.Pitch, 0xff, 128);
    image->lpVtbl->UnlockRect(image);
    void *before = GetCursor();
    EXPECT(d->lpVtbl->SetCursorProperties(d, 3, 4, image) == D3D_OK);
    EXPECT(d->lpVtbl->ShowCursor(d, TRUE) == FALSE && GetCursor() && GetCursor() != before && d->lpVtbl->ShowCursor(d, TRUE) == TRUE);
    EXPECT(d->lpVtbl->ShowCursor(d, FALSE) == TRUE && !GetCursor());
    image->lpVtbl->Release(image);

    /* Fullscreen in the display's own mode. */
    D3DPRESENT_PARAMETERS whole = p;
    whole.Windowed = FALSE;
    whole.BackBufferWidth = desktop.Width + 1;
    whole.BackBufferHeight = desktop.Height;
    EXPECT(d->lpVtbl->Reset(d, &whole) == D3DERR_INVALIDCALL);
    EXPECT(d->lpVtbl->TestCooperativeLevel(d) == D3DERR_DEVICENOTRESET);
    whole.BackBufferWidth = desktop.Width;
    EXPECT(d->lpVtbl->Reset(d, &whole) == D3D_OK && d->lpVtbl->TestCooperativeLevel(d) == D3D_OK);
    EXPECT(!covers(window, screen_width, screen_height));
    pump(100);    /* An X server resizes the window once its events are read. */
    EXPECT(!frames(d, 0x44aaee, 5, NULL));
    SHOWS(window, window, 2, screen_height - 2, 0x44aaee);
    SHOWS(window, window, screen_width - 2, screen_height / 2, 0x44aaee);
    EXPECT(DEVICE_MODE(d, &mode) == D3D_OK && mode.Width == desktop.Width && mode.Height == desktop.Height);

    if (count > 2 && !strcmp(arguments[2], "modes")) {
        /* The largest mode smaller than the desktop's. */
        D3DDISPLAYMODE next = {0};
        for (UINT k = 0; k < MODES(d3d); k++) {
            EXPECT(MODE(d3d, k, &mode) == D3D_OK);
            if (mode.Width < desktop.Width && mode.Height < desktop.Height && mode.Width * mode.Height > next.Width * next.Height) next = mode;
        }
        EXPECT(next.Width);
        printf("mode %ux%u\n", next.Width, next.Height);
        whole.BackBufferWidth = next.Width;
        whole.BackBufferHeight = next.Height;
        EXPECT(d->lpVtbl->Reset(d, &whole) == D3D_OK);
        pump(200);
        EXPECT(GetSystemMetrics(0) == (int)next.Width && GetSystemMetrics(1) == (int)next.Height);
        EXPECT(!covers(window, (int)next.Width, (int)next.Height));
        EXPECT(DEVICE_MODE(d, &mode) == D3D_OK && mode.Width == next.Width && mode.Height == next.Height);
        EXPECT(!frames(d, 0x118844, 5, NULL));
        SHOWS(window, window, (int)next.Width / 2, (int)next.Height / 2, 0x118844);
        if (count > 3) {
            /* A mode Wine emulates is scaled to the display, in its middle at its own proportions. */
            int width = screen_width, height = screen_width * (int)next.Height / (int)next.Width;
            if (height > screen_height) height = screen_height, width = screen_height * (int)next.Width / (int)next.Height;
            const int x = (screen_width - width) / 2, y = (screen_height - height) / 2;
            SHOWS(window, window, x + 3, y + 3, 0x118844);
            SHOWS(window, window, x + width - 4, y + height - 4, 0x118844);
        }
    }

    /* Windowed again: its frame back, at the size the program gives it. */
    p.BackBufferWidth = 640;
    p.BackBufferHeight = 480;
    EXPECT(d->lpVtbl->Reset(d, &p) == D3D_OK);
    EXPECT(GetSystemMetrics(0) == screen_width && GetSystemMetrics(1) == screen_height);
    EXPECT(GetWindowLongPtrW(window, -16) == style);
    EXPECT(SetWindowPos(window, NULL, 160, 160, 600, 450, 0x14));
    pump(50);
    EXPECT(GetClientRect(window, &r) && r.right < 600 && r.bottom < 450);
    EXPECT(!frames(d, 0xcc2288, 3, NULL));
    SHOWS(window, window, 1, 1, 0xcc2288);
    SHOWS(window, window, r.right - 2, r.bottom - 20, 0xcc2288);
    EXPECT(d->lpVtbl->Release(d) == 0);
    EXPECT(VIEWS(window, 0));

    /* A device made fullscreen, and gone while it is. */
    whole.BackBufferWidth = desktop.Width;
    whole.BackBufferHeight = desktop.Height;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &whole, &d) == D3D_OK);
    EXPECT(!covers(window, screen_width, screen_height));
    EXPECT(!frames(d, 0x999933, 3, NULL));
    SHOWS(window, window, screen_width / 2, screen_height / 2, 0x999933);
    EXPECT(d->lpVtbl->Release(d) == 0);
    EXPECT(GetWindowLongPtrW(window, -16) == style);

    /* The window goes first. */
    p.BackBufferWidth = p.BackBufferHeight = 0;
    EXPECT(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &p, &d) == D3D_OK);
    EXPECT(!frames(d, 0x123456, 1, NULL));
    DestroyWindow(window);
    pump(50);
    EXPECT(!frames(d, 0x123456, 1, NULL));
    EXPECT(d->lpVtbl->Release(d) == 0);
    EXPECT(d3d->lpVtbl->Release(d3d) == 0);
    puts("windows ok");
    return 0;
}
