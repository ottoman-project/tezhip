/* Tezhip's external test suites (tests/suites/README.md): the compat layer's Windows functions. */
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <stdint.h>
#ifdef __linux__
#include <sys/syscall.h>
/* macOS's thread ids: the calling thread's the kernel's; another's its pthread_t's low bits, which no test compares. */
static int pthread_threadid_np(pthread_t thread, uint64_t *id) {
    *id = thread ? (uint64_t)thread >> 12 : (uint64_t)syscall(SYS_gettid);
    return 0;
}
#endif
#include "windows.h"
#include "wine/debug.h"
#include <stdarg.h>
#include <dlfcn.h>

/* Tezhip's entry points the suites use beyond D3D11CreateDevice, looked up at run time so the suites
 * build against a Tezhip that lacks them: a missing one fails as Windows fails without the feature. */
static void *tezhip_optional(const char *name) { return dlsym(RTLD_DEFAULT, name); }
typedef struct TEZHIP_SUITES_OUTPUT { DXGI_OUTPUT_DESC Desc; UINT ModeCount; const DXGI_MODE_DESC *pModes; } TEZHIP_SUITES_OUTPUT;
typedef HRESULT (*window_from_layer_fn)(void *layer, HWND *window);
typedef HRESULT (*window_release_fn)(HWND window);
typedef HRESULT (*set_outputs_fn)(const TEZHIP_SUITES_OUTPUT *outputs, UINT count);
typedef HRESULT (*removed_detail_fn)(ID3D11Device *device, char *text, UINT size);
typedef HRESULT (*dropped_fn)(ID3D11Device *device, UINT64 *count, char *text, UINT size);
typedef HRESULT (*create_factory_fn)(REFIID riid, void **factory);
typedef HRESULT (*create_factory2_fn)(UINT flags, REFIID riid, void **factory);
typedef HRESULT (*create_device_and_swapchain_fn)(IDXGIAdapter *adapter, D3D_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL *levels, UINT level_count, UINT sdk_version, const DXGI_SWAP_CHAIN_DESC *swapchain_desc,
    IDXGISwapChain **swapchain, ID3D11Device **device, D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context);

HRESULT tezhip_suites_CreateDXGIFactory(REFIID riid, void **factory) {
    create_factory_fn f = (create_factory_fn)tezhip_optional("CreateDXGIFactory");
    if (factory) *factory = NULL;
    return f ? f(riid, factory) : E_NOINTERFACE;
}
HRESULT tezhip_suites_CreateDXGIFactory1(REFIID riid, void **factory) {
    create_factory_fn f = (create_factory_fn)tezhip_optional("CreateDXGIFactory1");
    if (factory) *factory = NULL;
    return f ? f(riid, factory) : E_NOINTERFACE;
}
HRESULT tezhip_suites_CreateDXGIFactory2(UINT flags, REFIID riid, void **factory) {
    create_factory2_fn f = (create_factory2_fn)tezhip_optional("CreateDXGIFactory2");
    if (factory) *factory = NULL;
    return f ? f(flags, riid, factory) : E_NOINTERFACE;
}

void *tezhip_suites_layer_create(int width, int height);
void tezhip_suites_layer_release(void *layer);
void tezhip_suites_layer_size(void *layer, int *width, int *height);

BOOL SetRect(RECT *rect, int left, int top, int right, int bottom) {
    if (!rect) return 0;
    rect->left = left; rect->top = top; rect->right = right; rect->bottom = bottom;
    return 1;
}
BOOL EqualRect(const RECT *a, const RECT *b) {
    return a && b && a->left == b->left && a->top == b->top && a->right == b->right && a->bottom == b->bottom;
}
BOOL SetRectEmpty(RECT *rect) { return SetRect(rect, 0, 0, 0, 0); }
BOOL AdjustWindowRect(RECT *rect, DWORD style, BOOL menu) { (void)style; (void)menu; return rect != NULL; }
HANDLE GetStdHandle(DWORD handle) { (void)handle; return NULL; }
BOOL GetConsoleMode(HANDLE console, DWORD *mode) { (void)console; (void)mode; return 0; }
BOOL SetConsoleMode(HANDLE console, DWORD mode) { (void)console; (void)mode; return 0; }
void OutputDebugStringA(const char *text) { (void)text; }
int WideCharToMultiByte(UINT code_page, DWORD flags, const WCHAR *wide, int wide_count, char *out, int out_size, const char *default_char,
    BOOL *used_default) {
    (void)code_page; (void)flags; (void)default_char;
    if (used_default) *used_default = 0;
    int n = 0;
    if (wide_count < 0) { while (wide[n]) n++; n++; } else n = wide_count;
    if (!out || out_size == 0) return n;
    int k = 0;
    for (; k < n && k < out_size; k++) out[k] = wide[k] < 0x80 ? (char)wide[k] : '?';
    return k;
}

/* Modules: d3d11.dll and dxgi.dll are Tezhip's; d3d12.dll is Tezhip's libtezhip_d3d12 where the run
 * names it (TEZHIP_SUITES_D3D12, X3's D3D12 cases), opened by path; any other module is not there. */
static int d3d11_module, dxgi_module, d3d12_module;
typedef HRESULT (*create_d3d12_fn)(IUnknown *adapter, D3D_FEATURE_LEVEL level, REFIID iid, void **device);
typedef void (*set_event_signal_fn)(HRESULT (*signal)(HANDLE event));
static create_d3d12_fn d3d12_create;
static HRESULT signal_event(HANDLE event) { return SetEvent(event) ? S_OK : E_FAIL; }
/* D3D12CreateDevice as X4's glue makes it (tests/suites/README.md, "Policy"): on Metal at the level asked, 11_0 for any
 * below it; on host Vulkan at Tezhip's private D3D12 level for 11_0 or below, higher levels
 * unsupported. */
static HRESULT tezhip_suites_D3D12CreateDevice(IUnknown *adapter, D3D_FEATURE_LEVEL level, REFIID iid, void **device) {
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    const int metal = !target || !strcmp(target, "metal");
    if (metal) return d3d12_create(adapter, (UINT)level < 0xb000 ? D3D_FEATURE_LEVEL_11_0 : level, iid, device);
    if ((UINT)level > 0xb000) return 0x887a0004; /* DXGI_ERROR_UNSUPPORTED */
    return d3d12_create(adapter, (D3D_FEATURE_LEVEL)0x4b32, iid, device);
}
static int open_d3d12(void) {
    if (d3d12_create) return 1;
    const char *path = getenv("TEZHIP_SUITES_D3D12");
    void *library = path ? dlopen(path, RTLD_NOW | RTLD_GLOBAL) : NULL;
    if (!library) return 0;
    set_event_signal_fn set_signal = (set_event_signal_fn)dlsym(library, "tezhip_d3d12_set_event_signal");
    d3d12_create = (create_d3d12_fn)dlsym(library, "D3D12CreateDevice");
    if (!set_signal || !d3d12_create) { d3d12_create = NULL; return 0; }
    set_signal(signal_event);
    return 1;
}
/* GetModuleHandleA: d3d9.dll and d3d8.dll, loaded by the tests that link them (Wine's device.c finds its shader
 * validators there). */
static HMODULE d3d9_handle_of(void);
static HMODULE d3d8_handle_of(void);
HMODULE GetModuleHandleA(const char *name) {
    if (name && strcmp(name, "d3d9.dll") == 0) return d3d9_handle_of();
    if (name && strcmp(name, "d3d8.dll") == 0) return d3d8_handle_of();
    return NULL;
}
/* d3d9.dll is Tezhip's libtezhip_d3d9 where the run names it (TEZHIP_SUITES_D3D9, X7 and X8), opened by
 * path. version.dll answers d3d9.dll's version alone: 10.0.26100.1, Windows 11 24H2's, so vkd3d's
 * shader tests expect the Direct3D 9 of current Windows (tests/suites/README.md, "Policy"). */
static int d3d9_module, version_module;
static void *d3d9_library;
static int open_d3d9(void) {
    if (d3d9_library) return 1;
    const char *path = getenv("TEZHIP_SUITES_D3D9");
    d3d9_library = path ? dlopen(path, RTLD_NOW | RTLD_GLOBAL) : NULL;
    return d3d9_library != NULL;
}
static HMODULE d3d9_handle_of(void) { return open_d3d9() ? (HMODULE)&d3d9_module : NULL; }
/* d3d8.dll is Tezhip's libtezhip_d3d8 where the run names it (TEZHIP_SUITES_D3D8, X9). */
static int d3d8_module;
static void *d3d8_library;
static int open_d3d8(void) {
    if (d3d8_library) return 1;
    const char *path = getenv("TEZHIP_SUITES_D3D8");
    d3d8_library = path ? dlopen(path, RTLD_NOW | RTLD_GLOBAL) : NULL;
    return d3d8_library != NULL;
}
static HMODULE d3d8_handle_of(void) { return open_d3d8() ? (HMODULE)&d3d8_module : NULL; }
static VS_FIXEDFILEINFO d3d9_version = { 0xfeef04bd, 0x00010000, (10u << 16) | 0, (26100u << 16) | 1, (10u << 16) | 0, (26100u << 16) | 1,
    0x3f, 0, 0x40004, 2, 0, 0, 0 };
static BOOL is_d3d9(const char *file) { return file && strcmp(file, "d3d9.dll") == 0; }
static DWORD WINAPI version_info_size(const char *file, DWORD *handle) {
    if (handle) *handle = 0;
    return is_d3d9(file) ? sizeof(d3d9_version) : 0;
}
static BOOL WINAPI version_info(const char *file, DWORD handle, DWORD size, void *data) {
    (void)handle;
    if (!is_d3d9(file) || size < sizeof(d3d9_version) || !data) return 0;
    memcpy(data, &d3d9_version, sizeof(d3d9_version));
    return 1;
}
static BOOL WINAPI version_query(void *data, char *path, void **value, UINT *length) {
    if (!data || !path || strcmp(path, "\\") != 0) return 0;
    *value = data;
    *length = sizeof(d3d9_version);
    return 1;
}
HMODULE LoadLibraryA(const char *name) {
    if (name && strcmp(name, "d3d11.dll") == 0) return &d3d11_module;
    if (name && strcmp(name, "dxgi.dll") == 0) return &dxgi_module;
    if (name && strcmp(name, "d3d12.dll") == 0 && open_d3d12()) return &d3d12_module;
    if (name && strcmp(name, "d3d9.dll") == 0 && open_d3d9()) return &d3d9_module;
    if (name && strcmp(name, "d3d8.dll") == 0 && open_d3d8()) return &d3d8_module;
    if (name && strcmp(name, "version.dll") == 0) return &version_module;
    return NULL;
}
FARPROC GetProcAddress(HMODULE module, const char *name) {
    if (module == &d3d9_module) return (FARPROC)dlsym(d3d9_library, name);
    if (module == &d3d8_module) return (FARPROC)dlsym(d3d8_library, name);
    if (module == &version_module && strcmp(name, "GetFileVersionInfoSizeA") == 0) return (FARPROC)version_info_size;
    if (module == &version_module && strcmp(name, "GetFileVersionInfoA") == 0) return (FARPROC)version_info;
    if (module == &version_module && strcmp(name, "VerQueryValueA") == 0) return (FARPROC)version_query;
    if (module == &d3d12_module && strcmp(name, "D3D12CreateDevice") == 0) return (FARPROC)tezhip_suites_D3D12CreateDevice;
    if (module == &d3d11_module && strcmp(name, "D3D11CreateDevice") == 0) return (FARPROC)tezhip_suites_D3D11CreateDevice;
    if (module == &d3d11_module && strcmp(name, "D3D11CreateDeviceAndSwapChain") == 0) return (FARPROC)tezhip_suites_D3D11CreateDeviceAndSwapChain;
    if (module == &dxgi_module && strcmp(name, "CreateDXGIFactory") == 0) return (FARPROC)tezhip_suites_CreateDXGIFactory;
    if (module == &dxgi_module && strcmp(name, "CreateDXGIFactory1") == 0) return (FARPROC)tezhip_suites_CreateDXGIFactory1;
    if (module == &dxgi_module && strcmp(name, "CreateDXGIFactory2") == 0) return (FARPROC)tezhip_suites_CreateDXGIFactory2;
    return NULL;
}
BOOL FreeLibrary(HMODULE module) {
    return module == &d3d11_module || module == &dxgi_module || module == &d3d12_module || module == &d3d9_module || module == &d3d8_module ||
        module == &version_module;
}

/* The device the suites made last, for its removal detail (Tezhip checks the pointer against its
 * live objects, so a released one answers E_INVALIDARG and is never followed). */
static ID3D11Device *suites_device;
static int suites_device_reported;
static UINT64 suites_dropped_seen;
HRESULT tezhip_suites_hr(HRESULT result, const char *call) {
    /* Commands Tezhip dropped (tezhip_d3d11_device_dropped, where Tezhip has it) since the last report. */
    UINT64 dropped = 0;
    char last[256];
    static dropped_fn device_dropped;
    static removed_detail_fn removed_detail;
    if (!device_dropped) device_dropped = (dropped_fn)tezhip_optional("tezhip_d3d11_device_dropped");
    if (!removed_detail) removed_detail = (removed_detail_fn)tezhip_optional("tezhip_d3d11_device_removed_detail");
    if (suites_device && device_dropped && device_dropped(suites_device, &dropped, last, sizeof(last)) == S_OK && dropped > suites_dropped_seen) {
        printf("tezhip-suites: before %s, %llu command(s) dropped; the last: %s\n", call, (unsigned long long)(dropped - suites_dropped_seen), last);
        suites_dropped_seen = dropped;
    }
    if (SUCCEEDED(result)) return result;
    printf("tezhip-suites: %s returned 0x%08x", call, (unsigned)result);
    char detail[256];
    if (suites_device && !suites_device_reported && removed_detail && removed_detail(suites_device, detail, sizeof(detail)) == S_OK) {
        suites_device_reported = 1;
        printf("; the device was removed (reason 0x%08x): %s", (unsigned)suites_device->lpVtbl->GetDeviceRemovedReason(suites_device),
            detail[0] ? detail : "no execution error recorded");
    }
    printf("\n");
    return result;
}

/* The suites' feature-level policy (tests/suites/README.md, "Policy"). Tezhip makes devices at 11_1, 11_0, 10_1 and
 * 10_0 for real on Metal and on Linux's drivers, at 9_1 to 9_3 for real, and at its private
 * level, which keeps 11_0's rules on MoltenVK:
 * - on MoltenVK, a request whose levels include 11_0 (or the default list, which does) asks for the private level,
 *   and the level reported to the test is 11_0 (1);
 * - on Metal and Linux such a request, and anywhere a request whose first level is a 9_x one (or where they are made an 11_1 or 10_x one),
 *   goes to Tezhip as it is, which makes the first level it offers, as an 11_1 adapter would (2);
 * - any other request is refused with E_INVALIDARG, as D3D11 refuses levels it cannot make, so a test's run at that
 *   level skips by the test's own rule (0). */
static int suites_metal(void) {
    const char *target = getenv("TEZHIP_D3D11_TARGET");
    return !target || !strcmp(target, "metal");
}
static int suites_real(void) {
#ifdef __linux__
    return 1;
#else
    return suites_metal();
#endif
}
static int suites_levels_take(const D3D_FEATURE_LEVEL *levels, UINT count) {
    if (!levels || !count) return suites_real() ? 2 : 1;
    for (UINT k = 0; k < count; k++) if (levels[k] == D3D_FEATURE_LEVEL_11_0) return suites_real() ? 2 : 1;
    if (levels[0] == D3D_FEATURE_LEVEL_9_1 || levels[0] == D3D_FEATURE_LEVEL_9_2 || levels[0] == D3D_FEATURE_LEVEL_9_3) return 2;
    if ((levels[0] == D3D_FEATURE_LEVEL_10_0 || levels[0] == D3D_FEATURE_LEVEL_10_1) && suites_real()) return 2;
    if (levels[0] == D3D_FEATURE_LEVEL_11_1 && suites_real()) return 2;
    return 0;
}
D3D_FEATURE_LEVEL tezhip_suites_feature_level(D3D_FEATURE_LEVEL level) {
    return level == (D3D_FEATURE_LEVEL)TEZHIP_D3D_FEATURE_LEVEL_PRIVATE ? D3D_FEATURE_LEVEL_11_0 : level;
}
/* A Direct3D 10 device's D3D11 device answers the level the suites asked of it (X12 to X14 and X2's D3D10
 * build define it, wine/d3d10_device.c); 0 for another device. */
__attribute__((weak)) D3D_FEATURE_LEVEL tezhip_suites_d3d10_level(void *device) { (void)device; return 0; }
D3D_FEATURE_LEVEL tezhip_suites_device_feature_level(void *device, D3D_FEATURE_LEVEL level) {
    if (level != (D3D_FEATURE_LEVEL)TEZHIP_D3D_FEATURE_LEVEL_PRIVATE) return level;
    D3D_FEATURE_LEVEL d3d10 = tezhip_suites_d3d10_level(device);
    return d3d10 ? d3d10 : D3D_FEATURE_LEVEL_11_0;
}
HRESULT tezhip_suites_D3D11CreateDevice(IDXGIAdapter *adapter, D3D_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL *levels, UINT level_count, UINT sdk_version, ID3D11Device **device, D3D_FEATURE_LEVEL *level,
    ID3D11DeviceContext **context) {
    int take = suites_levels_take(levels, level_count);
    if (!take) {
        if (device) *device = NULL;
        if (level) *level = 0;
        if (context) *context = NULL;
        return E_INVALIDARG;
    }
    const D3D_FEATURE_LEVEL tezhip = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    HRESULT result = take == 2 ? D3D11CreateDevice(adapter, driver_type, software, flags, levels, level_count, sdk_version, device, level, context)
        : D3D11CreateDevice(adapter, driver_type, software, flags, &tezhip, 1, sdk_version, device, level, context);
    if (level) *level = tezhip_suites_feature_level(*level);
    if (SUCCEEDED(result) && device && *device) { suites_device = *device; suites_device_reported = 0; suites_dropped_seen = 0; }
    return result;
}

HRESULT tezhip_suites_D3D11CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL *levels, UINT level_count, UINT sdk_version, const DXGI_SWAP_CHAIN_DESC *swapchain_desc, IDXGISwapChain **swapchain,
    ID3D11Device **device, D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context) {
    int take = suites_levels_take(levels, level_count);
    if (!take) {
        if (swapchain) *swapchain = NULL;
        if (device) *device = NULL;
        if (level) *level = 0;
        if (context) *context = NULL;
        return E_INVALIDARG;
    }
    const D3D_FEATURE_LEVEL tezhip = TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
    create_device_and_swapchain_fn create = (create_device_and_swapchain_fn)tezhip_optional("D3D11CreateDeviceAndSwapChain");
    if (!create) {
        if (swapchain) *swapchain = NULL;
        if (device) *device = NULL;
        if (level) *level = 0;
        if (context) *context = NULL;
        return E_NOTIMPL;
    }
    HRESULT result = take == 2 ? create(adapter, driver_type, software, flags, levels, level_count, sdk_version, swapchain_desc, swapchain,
        device, level, context) : create(adapter, driver_type, software, flags, &tezhip, 1, sdk_version, swapchain_desc, swapchain, device,
        level, context);
    if (level) *level = tezhip_suites_feature_level(*level);
    if (SUCCEEDED(result) && device && *device) { suites_device = *device; suites_device_reported = 0; suites_dropped_seen = 0; }
    return result;
}

int tezhip_suites_selected(const char *test) {
    const char *selected = getenv("TEZHIP_SUITES_TEST");
    return !selected || !*selected || strcmp(selected, test) == 0;
}

/* Windows: a Tezhip window token over an offscreen layer, the layer released with the window. Without
 * Tezhip's window tokens no window is made. */
enum { WINDOWS = 64 };
static struct { HWND window; void *layer; DWORD thread; unsigned long long order; } windows[WINDOWS];
static unsigned long long windows_made;
HWND CreateWindowA(const char *class_name, const char *title, DWORD style, int x, int y, int width, int height, HWND parent, HMENU menu,
    HINSTANCE instance, void *parameter) {
    (void)class_name; (void)title; (void)style; (void)x; (void)y; (void)parent; (void)menu; (void)instance; (void)parameter;
    for (int k = 0; k < WINDOWS; k++) {
        if (windows[k].layer) continue;
        window_from_layer_fn from_layer = (window_from_layer_fn)tezhip_optional("tezhip_d3d11_window_from_layer");
        if (!from_layer) { SetLastError(50 /* ERROR_NOT_SUPPORTED */); return NULL; }
        void *layer = tezhip_suites_layer_create(width == CW_USEDEFAULT ? 640 : width, height == CW_USEDEFAULT ? 480 : height);
        HWND window = NULL;
        if (from_layer(layer, &window) != S_OK) { tezhip_suites_layer_release(layer); return NULL; }
        windows[k].window = window; windows[k].layer = layer;
        windows[k].thread = GetCurrentThreadId(); windows[k].order = ++windows_made;
        return window;
    }
    return NULL;
}
BOOL DestroyWindow(HWND window) {
    for (int k = 0; k < WINDOWS; k++) {
        if (!window || windows[k].window != window) continue;
        window_release_fn release = (window_release_fn)tezhip_optional("tezhip_d3d11_window_release");
        if (!release || release(window) != S_OK) return 0;
        tezhip_suites_layer_release(windows[k].layer);
        windows[k].window = NULL; windows[k].layer = NULL;
        return 1;
    }
    return 0;
}

/* Threads' last error and TLS. */
static _Thread_local DWORD last_error;
DWORD GetLastError(void) { return last_error; }
void SetLastError(DWORD error) { last_error = error; }
DWORD TlsAlloc(void) {
    pthread_key_t key;
    return pthread_key_create(&key, NULL) == 0 && key < TLS_OUT_OF_INDEXES ? (DWORD)key : TLS_OUT_OF_INDEXES;
}
void *TlsGetValue(DWORD index) { SetLastError(0); return pthread_getspecific((pthread_key_t)index); }
BOOL TlsSetValue(DWORD index, void *value) { return pthread_setspecific((pthread_key_t)index, value) == 0; }

/* Handles: mutexes (recursive, as Windows' are) and threads; waits on anything else fail. */
struct suites_handle {
    int kind; pthread_mutex_t mutex; pthread_t thread; int joined; LPTHREAD_START_ROUTINE start; void *parameter;
    pthread_cond_t changed; int signaled; int manual;
};
enum { HANDLE_MUTEX = 0x4d555458, HANDLE_THREAD = 0x54485244, HANDLE_EVENT = 0x45564e54 };
/* Events: what Tezhip signals for fences (tezhip_d3d12_set_event_signal) and tests set themselves. */
typedef void (*dxgi_event_signal_fn)(HRESULT (*signal)(HANDLE event));
HANDLE CreateEventA(void *attributes, BOOL manual_reset, BOOL initial, const char *name) {
    (void)attributes; (void)name;
    /* Tezhip's DXGI signals the program's events (IDXGIAdapter3's budget notification) through this. */
    static int dxgi_signals;
    if (!dxgi_signals) {
        dxgi_event_signal_fn set = (dxgi_event_signal_fn)tezhip_optional("tezhip_dxgi_set_event_signal");
        if (set) set(signal_event);
        dxgi_signals = 1;
    }
    struct suites_handle *h = calloc(1, sizeof(*h));
    if (!h) return NULL;
    pthread_mutex_init(&h->mutex, NULL);
    pthread_cond_init(&h->changed, NULL);
    h->kind = HANDLE_EVENT; h->signaled = initial != 0; h->manual = manual_reset != 0;
    return h;
}
HANDLE CreateEventW(void *attributes, BOOL manual_reset, BOOL initial, const WCHAR *name) {
    (void)name;
    return CreateEventA(attributes, manual_reset, initial, NULL);
}
BOOL SetEvent(HANDLE event) {
    struct suites_handle *h = event;
    if (!h || h->kind != HANDLE_EVENT) return 0;
    pthread_mutex_lock(&h->mutex);
    h->signaled = 1;
    pthread_cond_broadcast(&h->changed);
    pthread_mutex_unlock(&h->mutex);
    return 1;
}
BOOL ResetEvent(HANDLE event) {
    struct suites_handle *h = event;
    if (!h || h->kind != HANDLE_EVENT) return 0;
    pthread_mutex_lock(&h->mutex);
    h->signaled = 0;
    pthread_mutex_unlock(&h->mutex);
    return 1;
}
static DWORD wait_event(struct suites_handle *h, DWORD milliseconds) {
    pthread_mutex_lock(&h->mutex);
    if (milliseconds == INFINITE) {
        while (!h->signaled) pthread_cond_wait(&h->changed, &h->mutex);
    } else {
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec += milliseconds / 1000;
        until.tv_nsec += (long)(milliseconds % 1000) * 1000000;
        if (until.tv_nsec >= 1000000000) { until.tv_sec += 1; until.tv_nsec -= 1000000000; }
        while (!h->signaled && pthread_cond_timedwait(&h->changed, &h->mutex, &until) == 0) {}
    }
    DWORD result = h->signaled ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
    if (h->signaled && !h->manual) h->signaled = 0;
    pthread_mutex_unlock(&h->mutex);
    return result;
}
/* Tezhip's waitable objects (a swap chain's frame latency object) are tokens with this tag in their
 * top 16 bits, which no allocation of the suites' has; Tezhip's DXGI waits for and closes them. */
static int tezhip_handle(HANDLE handle) { return ((uintptr_t)handle >> 48) == 0x4b48; }
typedef DWORD (*wait_handle_fn)(HANDLE handle, DWORD milliseconds);
typedef BOOL (*close_handle_fn)(HANDLE handle);
HANDLE CreateMutexA(void *attributes, BOOL owned, const char *name) {
    (void)attributes; (void)name;
    struct suites_handle *h = calloc(1, sizeof(*h));
    if (!h) return NULL;
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&h->mutex, &a);
    pthread_mutexattr_destroy(&a);
    h->kind = HANDLE_MUTEX;
    if (owned) pthread_mutex_lock(&h->mutex);
    return h;
}
BOOL ReleaseMutex(HANDLE mutex) {
    struct suites_handle *h = mutex;
    return h && h->kind == HANDLE_MUTEX && pthread_mutex_unlock(&h->mutex) == 0;
}
static void *thread_main(void *context) {
    struct suites_handle *h = context;
    return (void *)(uintptr_t)h->start(h->parameter);
}
HANDLE CreateThread(void *attributes, SIZE_T stack, LPTHREAD_START_ROUTINE start, void *parameter, DWORD flags, DWORD *id) {
    (void)attributes; (void)stack; (void)flags;
    struct suites_handle *h = calloc(1, sizeof(*h));
    if (!h) return NULL;
    h->kind = HANDLE_THREAD; h->start = start; h->parameter = parameter;
    if (pthread_create(&h->thread, NULL, thread_main, h) != 0) { free(h); return NULL; }
    if (id) { uint64_t t = 0; pthread_threadid_np(h->thread, &t); *id = (DWORD)t; }
    return h;
}
static DWORD wait_one(struct suites_handle *h, DWORD milliseconds) {
    if (tezhip_handle(h)) {
        wait_handle_fn wait = (wait_handle_fn)tezhip_optional("tezhip_d3d11_wait_handle");
        return wait ? wait(h, milliseconds) : WAIT_FAILED;
    }
    if (h && h->kind == HANDLE_EVENT) return wait_event(h, milliseconds);
    if (h && h->kind == HANDLE_MUTEX) return pthread_mutex_lock(&h->mutex) == 0 ? WAIT_OBJECT_0 : WAIT_FAILED;
    if (h && h->kind == HANDLE_THREAD) {
        if (!h->joined && pthread_join(h->thread, NULL) != 0) return WAIT_FAILED;
        h->joined = 1;
        return WAIT_OBJECT_0;
    }
    SetLastError(6 /* ERROR_INVALID_HANDLE */);
    return WAIT_FAILED;
}
/* Waits on threads and mutexes are indefinite: the suites' only such waits are a test's own threads
 * and the print mutex. Events and Tezhip's objects time out. */
DWORD WaitForSingleObject(HANDLE handle, DWORD milliseconds) { return wait_one(handle, milliseconds); }
DWORD WaitForMultipleObjects(DWORD count, const HANDLE *handles, BOOL all, DWORD milliseconds) {
    if (!all && count) return wait_one(handles[0], milliseconds);
    for (DWORD k = 0; k < count; k++) if (wait_one(handles[k], milliseconds) == WAIT_FAILED) return WAIT_FAILED;
    return WAIT_OBJECT_0;
}
/* A legacy (KMT) shared-resource handle: a 32-bit value with bits 30 and 31 set, which no CloseHandle
 * takes (Windows: ERROR_INVALID_HANDLE). */
static int kmt_handle(HANDLE handle) { return (uintptr_t)handle >> 32 == 0 && ((uintptr_t)handle & 0xc0000000u) == 0xc0000000u; }
HANDLE GetCurrentProcess(void) { return (HANDLE)(intptr_t)-1; }
BOOL DuplicateHandle(HANDLE source_process, HANDLE source, HANDLE target_process, HANDLE *target, DWORD access, BOOL inherit,
    DWORD options) {
    (void)source_process; (void)source; (void)target_process; (void)access; (void)inherit; (void)options;
    if (target) *target = NULL;
    SetLastError(6 /* ERROR_INVALID_HANDLE */);
    return 0;
}
LONG NtQueryObject(HANDLE handle, OBJECT_INFORMATION_CLASS kind, void *buffer, ULONG length, ULONG *written) {
    (void)handle; (void)kind; (void)buffer; (void)length;
    if (written) *written = 0;
    return (LONG)0xc0000002 /* STATUS_NOT_IMPLEMENTED */;
}
BOOL CloseHandle(HANDLE handle) {
    struct suites_handle *h = handle;
    if (!h) return 0;
    if (kmt_handle(handle)) { SetLastError(6 /* ERROR_INVALID_HANDLE */); return 0; }
    if (tezhip_handle(h)) {
        close_handle_fn close = (close_handle_fn)tezhip_optional("tezhip_d3d11_close_handle");
        return close ? close(handle) : 0;
    }
    if (h->kind == HANDLE_EVENT) { pthread_mutex_destroy(&h->mutex); pthread_cond_destroy(&h->changed); }
    else if (h->kind == HANDLE_MUTEX) pthread_mutex_destroy(&h->mutex);
    else if (h->kind == HANDLE_THREAD) { if (!h->joined) pthread_detach(h->thread); }
    else return 0;
    h->kind = 0;
    free(h);
    return 1;
}
void GetSystemInfo(SYSTEM_INFO *info) {
    memset(info, 0, sizeof(*info));
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    info->dwNumberOfProcessors = n > 0 ? (DWORD)n : 1;
    info->dwPageSize = (DWORD)sysconf(_SC_PAGESIZE);
}
BOOL PtInRect(const RECT *rect, POINT point) {
    return rect && point.x >= rect->left && point.x < rect->right && point.y >= rect->top && point.y < rect->bottom;
}

DWORD GetCurrentProcessId(void) { return (DWORD)getpid(); }
DWORD GetCurrentThreadId(void) { uint64_t id = 0; pthread_threadid_np(0, &id); return (DWORD)id; }
DWORD GetTickCount(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (DWORD)((uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u);
}
void Sleep(DWORD milliseconds) { usleep((useconds_t)milliseconds * 1000u); }
BOOL QueryPerformanceCounter(LARGE_INTEGER *count) {
    struct timespec t;
    if (!count) return 0;
    clock_gettime(CLOCK_MONOTONIC, &t);
    count->QuadPart = (LONGLONG)t.tv_sec * 1000000000 + t.tv_nsec;
    return 1;
}
BOOL QueryPerformanceFrequency(LARGE_INTEGER *frequency) {
    if (!frequency) return 0;
    frequency->QuadPart = 1000000000;
    return 1;
}
DWORD GetEnvironmentVariableA(const char *name, char *buffer, DWORD size) {
    const char *value = getenv(name);
    if (!value) { SetLastError(203 /* ERROR_ENVVAR_NOT_FOUND */); return 0; }
    size_t n = strlen(value);
    if (!buffer || n + 1 > size) return (DWORD)(n + 1);
    memcpy(buffer, value, n + 1);
    return (DWORD)n;
}
UINT SetErrorMode(UINT mode) { (void)mode; return 0; }
LPTOP_LEVEL_EXCEPTION_FILTER SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER filter) { (void)filter; return NULL; }
void ExitProcess(UINT code) { fflush(stdout); exit((int)code); }
BOOL CreateProcessA(const char *application, char *command, void *process_attributes, void *thread_attributes, BOOL inherit, DWORD flags,
    void *environment, const char *directory, STARTUPINFOA *startup, PROCESS_INFORMATION *information) {
    (void)application; (void)command; (void)process_attributes; (void)thread_attributes; (void)inherit; (void)flags; (void)environment;
    (void)directory; (void)startup;
    if (information) memset(information, 0, sizeof *information);
    SetLastError(50 /* ERROR_NOT_SUPPORTED */);
    return 0;
}
BOOL GetExitCodeProcess(HANDLE process, DWORD *code) { (void)process; (void)code; return 0; }
static int process_heap;
HANDLE GetProcessHeap(void) { return &process_heap; }
void *HeapAlloc(HANDLE heap, DWORD flags, SIZE_T size) { (void)heap; return (flags & HEAP_ZERO_MEMORY) ? calloc(1, size ? size : 1) : malloc(size ? size : 1); }
void *HeapReAlloc(HANDLE heap, DWORD flags, void *memory, SIZE_T size) { (void)heap; (void)flags; return realloc(memory, size ? size : 1); }
BOOL HeapFree(HANDLE heap, DWORD flags, void *memory) { (void)heap; (void)flags; free(memory); return 1; }
intptr_t _get_osfhandle(int fd) { return (intptr_t)fd; }

/* wine/debug.h's debug strings: each in one of a ring of per-thread buffers, as Wine keeps them
 * valid for a few calls. */
static char *debug_buffer(void) {
    static _Thread_local char ring[16][512];
    static _Thread_local unsigned next;
    return ring[next++ % 16];
}
const char *wine_dbg_sprintf(const char *format, ...) {
    char *b = debug_buffer();
    va_list a;
    va_start(a, format);
    vsnprintf(b, 512, format, a);
    va_end(a);
    return b;
}
const char *wine_dbgstr_an(const char *text, int count) {
    if (!text) return "(null)";
    char *b = debug_buffer();
    size_t n = 0;
    b[n++] = '"';
    for (int k = 0; (count < 0 ? text[k] != 0 : k < count) && n < 500; k++) {
        unsigned char c = (unsigned char)text[k];
        n += (size_t)snprintf(b + n, 512 - n, c >= 0x20 && c < 0x7f && c != '"' && c != '\\' ? "%c" : "\\x%02x", c);
    }
    snprintf(b + n, 512 - n, "\"");
    return b;
}
const char *wine_dbgstr_wn(const WCHAR *text, int count) {
    if (!text) return "(null)";
    char *b = debug_buffer();
    size_t n = 0;
    b[n++] = 'L'; b[n++] = '"';
    for (int k = 0; (count < 0 ? text[k] != 0 : k < count) && n < 500; k++) {
        unsigned c = text[k];
        n += (size_t)snprintf(b + n, 512 - n, c >= 0x20 && c < 0x7f && c != '"' && c != '\\' ? "%c" : "\\x%04x", c);
    }
    snprintf(b + n, 512 - n, "\"");
    return b;
}
const char *wine_dbgstr_guid(const GUID *g) {
    if (!g) return "(null)";
    return wine_dbg_sprintf("{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", (unsigned)g->Data1, g->Data2, g->Data3, g->Data4[0],
        g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
}
const char *wine_dbgstr_point(const POINT *p) { return p ? wine_dbg_sprintf("(%d,%d)", (int)p->x, (int)p->y) : "(null)"; }
const char *wine_dbgstr_longlong(ULONGLONG value) {
    return wine_dbg_sprintf("%llx", (unsigned long long)value);
}
const char *wine_dbgstr_rect(const RECT *r) {
    return r ? wine_dbg_sprintf("(%d,%d)-(%d,%d)", (int)r->left, (int)r->top, (int)r->right, (int)r->bottom) : "(null)";
}

BOOL ShowWindow(HWND window, int command) { (void)command; return window != NULL; }

BOOL GetClientRect(HWND window, RECT *rect) {
    if (!rect) return 0;
    for (int k = 0; k < WINDOWS; k++) {
        if (!windows[k].layer || windows[k].window != window) continue;
        int width = 0, height = 0;
        tezhip_suites_layer_size(windows[k].layer, &width, &height);
        return SetRect(rect, 0, 0, width, height);
    }
    return 0;
}

/* Top-level windows from the most recently made (Windows' Z order for windows never moved), each
 * with the thread that made it. */
BOOL EnumWindows(WNDENUMPROC proc, LPARAM parameter) {
    unsigned long long below = ~0ull;
    for (;;) {
        int next = -1;
        for (int k = 0; k < WINDOWS; k++)
            if (windows[k].layer && windows[k].order < below && (next < 0 || windows[k].order > windows[next].order)) next = k;
        if (next < 0) return 1;
        below = windows[next].order;
        if (!proc(windows[next].window, parameter)) return 1;
    }
}
DWORD GetWindowThreadProcessId(HWND window, DWORD *process) {
    if (process) *process = (DWORD)getpid();
    for (int k = 0; k < WINDOWS; k++)
        if (windows[k].layer && windows[k].window == window) return windows[k].thread;
    return 0;
}
/* The desktop: a window of 1920 by 1080 pixels (the compat layer's stand-in, Tezhip having no
 * desktop), made at first use and kept for the process. */
HWND GetDesktopWindow(void) {
    static HWND desktop;
    if (!desktop) desktop = CreateWindowA(NULL, NULL, 0, 0, 0, 1920, 1080, NULL, NULL, NULL, NULL);
    return desktop;
}

/* The screen's sizes and modes (windows.h's note): the monitor's seven sizes at 32 bits and 60 Hz, the current and
 * registry modes its native 1920 by 1080. */
static const DWORD tezhip_suites_sizes[7][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 720 }, { 1280, 1024 }, { 1600, 900 },
    { 1920, 1080 } };
int GetSystemMetrics(int index) {
    switch (index) {
        case SM_CXSCREEN: case SM_CXVIRTUALSCREEN: return 1920;
        case SM_CYSCREEN: case SM_CYVIRTUALSCREEN: return 1080;
        default: return 0;
    }
}
BOOL EnumDisplaySettingsW(const WCHAR *device, DWORD mode, DEVMODEW *output) {
    (void)device;
    if (!output) return FALSE;
    DWORD k = mode == ENUM_CURRENT_SETTINGS || mode == ENUM_REGISTRY_SETTINGS ? 6 : mode;
    if (k >= 7) return FALSE;
    WORD size = output->dmSize;
    memset(output, 0, sizeof *output);
    output->dmSize = size ? size : sizeof *output;
    output->dmFields = DM_POSITION | DM_DISPLAYORIENTATION | DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFLAGS | DM_DISPLAYFREQUENCY;
    output->dmBitsPerPel = 32;
    output->dmPelsWidth = tezhip_suites_sizes[k][0];
    output->dmPelsHeight = tezhip_suites_sizes[k][1];
    output->dmDisplayFrequency = 60;
    return TRUE;
}
LONG ChangeDisplaySettingsExW(const WCHAR *device, DEVMODEW *mode, HWND window, DWORD flags, void *parameter) {
    (void)device; (void)window; (void)flags; (void)parameter;
    if (!mode) return DISP_CHANGE_SUCCESSFUL;
    if ((mode->dmFields & DM_PELSWIDTH) && mode->dmPelsWidth != 1920) return DISP_CHANGE_BADMODE;
    if ((mode->dmFields & DM_PELSHEIGHT) && mode->dmPelsHeight != 1080) return DISP_CHANGE_BADMODE;
    return DISP_CHANGE_SUCCESSFUL;
}

/* The suites' one monitor, described to Tezhip (tezhip_d3d11_set_outputs, where Tezhip has it) before
 * any test runs, as an embedder describes its own: \\.\DISPLAY1, a desktop of
 * 1920 by 1080 pixels at the origin (GetDesktopWindow's size), unrotated. Its modes, the compat
 * layer's choice of a common desktop monitor's: 640x480, 800x600, 1024x768, 1280x720, 1280x1024,
 * 1600x900 and 1920x1080, at 60 Hz, progressive, in R8G8B8A8_UNORM and B8G8R8A8_UNORM, their sRGB
 * forms and R10G10B10A2_UNORM; each resolution below the native one also centered and stretched
 * (listed with DXGI_ENUM_MODES_SCALING). */
HMONITOR const tezhip_suites_monitor = (HMONITOR)(uintptr_t)0x4b4d0001;
__attribute__((constructor)) static void tezhip_suites_describe_monitor(void) {
    static const UINT sizes[7][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1280, 720 }, { 1280, 1024 }, { 1600, 900 }, { 1920, 1080 } };
    static const DXGI_FORMAT formats[5] = { DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8A8_UNORM,
        DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_R10G10B10A2_UNORM };
    static DXGI_MODE_DESC modes[5 * (7 + 6 * 2)];
    UINT n = 0;
    for (int f = 0; f < 5; f++) {
        for (int k = 0; k < 7; k++) {
            int scalings = k < 6 ? 3 : 1;   /* unspecified, and below the native size centered and stretched */
            for (int c = 0; c < scalings; c++) {
                DXGI_MODE_DESC m = { sizes[k][0], sizes[k][1], { 60, 1 }, formats[f], DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE,
                    c == 0 ? DXGI_MODE_SCALING_UNSPECIFIED : c == 1 ? DXGI_MODE_SCALING_CENTERED : DXGI_MODE_SCALING_STRETCHED };
                modes[n++] = m;
            }
        }
    }
    set_outputs_fn set_outputs = (set_outputs_fn)tezhip_optional("tezhip_d3d11_set_outputs");
    if (!set_outputs) return;
    TEZHIP_SUITES_OUTPUT monitor;
    memset(&monitor, 0, sizeof monitor);
    const char *device_name = "\\\\.\\DISPLAY1";
    for (int i = 0; device_name[i]; i++) monitor.Desc.DeviceName[i] = (WCHAR)device_name[i];
    SetRect(&monitor.Desc.DesktopCoordinates, 0, 0, 1920, 1080);
    monitor.Desc.AttachedToDesktop = 1;
    monitor.Desc.Rotation = DXGI_MODE_ROTATION_IDENTITY;
    monitor.Desc.Monitor = tezhip_suites_monitor;
    monitor.ModeCount = n;
    monitor.pModes = modes;
    if (set_outputs(&monitor, 1) != S_OK) fprintf(stderr, "tezhip-suites: the monitor was refused\n");
}
