// Tezhip's D3D11 sample gate (tests/samples/README.md): the Win32 runtime under the samples' compat
// headers. Narrow strings only (the headers convert wide ones), so it builds once for either
// wchar_t width.
//
// A window is a Tezhip window token (tezhip_d3d11_window_from_layer) over a recording CAMetalLayer
// (window.mm). The environment chooses the run:
//   TEZHIP_SAMPLES_WINDOW=1     on screen, in an NSWindow; otherwise offscreen.
//   TEZHIP_SAMPLES_FRAMES=N     quit after N frames (offscreen default 8; on screen, until closed).
//   TEZHIP_SAMPLES_CAPTURE=P    after the last frame, wait for the device and write the window's
//                              last presented drawable to P (binary PPM).
//   TEZHIP_SAMPLES_UNPACED=1    offscreen, presents never wait for the display, and the frames' time is printed
//                               (tests/perf/frame.py).
// Offscreen, time (GetTickCount64, QueryPerformanceCounter) counts frames, 16 ms each, from 1 s at
// the first frame, so captures do not depend on speed (Sleep returns at once). On screen, the window's mouse and keys
// arrive as messages (window.mm's input ring, tezhip_samples_input.h); offscreen there is no input.
//
// As an embedder does, it describes the display to Tezhip (tezhip_d3d11_set_outputs): one output,
// 1920x1080 at 60 Hz in the swap chain formats. Waits and closes of Tezhip's handles (a waitable
// swap chain's object) go to Tezhip (tezhip_d3d11_wait_handle, tezhip_d3d11_close_handle).
//
// D3D12 samples (tests/samples/compat/tezhip_samples_d3d12.h) draw in WM_PAINT, which their windows
// get whenever no other message waits, a frame each. They wait for their own fences after the
// last frame, before they return: their capture is taken then (tezhip_samples_finish). Events and
// threads are the runtime's own handles, which Tezhip signals fence events through (D3D12's and
// DXGI's event signals, set by runtime_d3d12.cpp).
#include <windows.h>
#include "tezhip_samples_input.h"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <mutex>
#include <pthread.h>
#include <vector>

extern "C" {
void *tezhip_samples_layer_make(int width, int height, int on_screen, const char *title, void **window);
int tezhip_samples_pump(void *window);
void tezhip_samples_title(void *window, const char *title);
int tezhip_samples_layer_read(void *layer, uint8_t *bgra, uint32_t width, uint32_t height);
}

// Direct3D 9 samples' wait (runtime_d3d9.cpp defines it; the rest have this empty one).
extern "C" __attribute__((weak)) void tezhip_samples_wait_d3d9(void) {}

namespace {
struct Class { char name[64]; WNDPROC procedure; };
struct Window { HWND token; void *layer; void *window; WNDPROC procedure; int width, height; bool closed, paints; LONG_PTR user_data; };
Class classes[8];
Window windows[4];
int class_count, window_count;
bool quit_posted;
int quit_code;
DWORD last_error;
// Frames: peeks that found no message, after which the sample renders one.
unsigned frames, frame_limit;
bool on_screen, configured, captured, painting;
// The frame limit has been reached (once: a sample may peek again after taking WM_QUIT).
bool limit_reached;
const char *capture_path;
ID3D11Device *last_device;
// On screen: an input message a PM_NOREMOVE peek saw, and the keys held (by virtual key).
MSG pending;
bool has_pending;
bool keys_down[256];

// The window's next input event as its message (on screen only).
bool next_input(Window &window, MSG *message) {
    TezhipSamplesInput input;
    if (!window.window || window.closed || !tezhip_samples_next_input(window.window, &input)) return false;
    unsigned buttons = tezhip_samples_mouse_buttons(), modifiers = tezhip_samples_modifiers();
    WPARAM held = ((buttons & 1) ? MK_LBUTTON : 0) | ((buttons & 2) ? MK_RBUTTON : 0) | ((buttons & 4) ? MK_MBUTTON : 0) |
                  ((modifiers & 1) ? MK_SHIFT : 0) | ((modifiers & 2) ? MK_CONTROL : 0);
    message->hwnd = window.token;
    message->lParam = MAKELPARAM(input.x, input.y);
    message->wParam = held;
    switch (input.kind) {
    case tezhip_samples_input_move: message->message = WM_MOUSEMOVE; break;
    case tezhip_samples_input_leave: message->message = WM_MOUSELEAVE; message->lParam = 0; break;
    case tezhip_samples_input_button: {
        static const UINT downs[3] = { WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN }, ups[3] = { WM_LBUTTONUP, WM_RBUTTONUP, WM_MBUTTONUP };
        message->message = input.down ? downs[input.button] : ups[input.button];
        keys_down[input.button == 0 ? VK_LBUTTON : input.button == 1 ? VK_RBUTTON : VK_MBUTTON] = input.down != 0;
        break;
    }
    case tezhip_samples_input_wheel: message->message = WM_MOUSEWHEEL; message->wParam = MAKEWPARAM(held, (WORD)(short)input.delta); break;
    case tezhip_samples_input_key:
        message->message = input.down ? WM_KEYDOWN : WM_KEYUP;
        message->wParam = (WPARAM)input.key;
        message->lParam = input.down ? 1 : (LPARAM)0xC0000001;
        keys_down[input.key & 0xff] = input.down != 0;
        break;
    default: message->message = WM_CHAR; message->wParam = (WPARAM)input.character; message->lParam = 1; break;
    }
    return true;
}

void configure() {
    if (configured) return;
    configured = true;
    const char *window = std::getenv("TEZHIP_SAMPLES_WINDOW");
    on_screen = window && window[0] == '1';
    const char *limit = std::getenv("TEZHIP_SAMPLES_FRAMES");
    frame_limit = limit ? (unsigned)std::strtoul(limit, nullptr, 10) : (on_screen ? 0 : 8);
    capture_path = std::getenv("TEZHIP_SAMPLES_CAPTURE");
}

Window *find(HWND token) {
    for (int k = 0; k < window_count; k++) if (windows[k].token == token) return &windows[k];
    return nullptr;
}

uint64_t monotonic_ns() {
    timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

// Waits for the device's work so far, presents included, through an event query (a Direct3D 9
// sample's through runtime_d3d9.cpp's tezhip_samples_wait_d3d9, which replaces the empty one below).
void wait_device() {
    tezhip_samples_wait_d3d9();
    if (!last_device) return;
    ID3D11DeviceContext *context = nullptr;
    last_device->GetImmediateContext(&context);
    D3D11_QUERY_DESC desc = { D3D11_QUERY_EVENT, 0 };
    ID3D11Query *query = nullptr;
    if (context && last_device->CreateQuery(&desc, &query) == S_OK) {
        context->End(query);
        context->Flush();
        BOOL done = FALSE;
        uint64_t start = monotonic_ns();
        while (context->GetData(query, &done, sizeof(done), 0) != S_OK && monotonic_ns() - start < 10000000000ull) {
            struct timespec pause = { 0, 200000 };
            nanosleep(&pause, nullptr);
        }
        query->Release();
    }
    if (context) context->Release();
}

// The first window's last presented drawable, as RGB, into the capture path.
bool capture() {
    if (!window_count) { std::fprintf(stderr, "tezhip-samples: no window to capture\n"); return false; }
    wait_device();
    Window &window = windows[0];
    std::vector<uint8_t> bgra((size_t)window.width * window.height * 4);
    if (tezhip_samples_layer_read(window.layer, bgra.data(), (uint32_t)window.width, (uint32_t)window.height) != 0) {
        std::fprintf(stderr, "tezhip-samples: no %dx%d drawable was presented\n", window.width, window.height);
        return false;
    }
    FILE *file = std::fopen(capture_path, "wb");
    if (!file) { std::fprintf(stderr, "tezhip-samples: cannot write %s\n", capture_path); return false; }
    std::fprintf(file, "P6\n%d %d\n255\n", window.width, window.height);
    std::vector<uint8_t> rgb((size_t)window.width * window.height * 3);
    for (size_t k = 0; k < (size_t)window.width * window.height; k++) {
        rgb[k * 3 + 0] = bgra[k * 4 + 2];
        rgb[k * 3 + 1] = bgra[k * 4 + 1];
        rgb[k * 3 + 2] = bgra[k * 4 + 0];
    }
    bool ok = std::fwrite(rgb.data(), 1, rgb.size(), file) == rgb.size();
    std::fclose(file);
    std::printf("tezhip-samples: captured frame %u into %s\n", frames, capture_path);
    return ok;
}

// Events and threads: a thread's handle is signaled when its routine returns.
struct Waitable {
    std::mutex lock;
    std::condition_variable changed;
    bool manual = false, signaled = false, thread = false, started = false;
    DWORD (*routine)(LPVOID) = nullptr;
    LPVOID parameter = nullptr;
    pthread_t id = {};

    DWORD wait(DWORD milliseconds) {
        std::unique_lock<std::mutex> hold(lock);
        auto ready = [this] { return signaled; };
        if (milliseconds == INFINITE) changed.wait(hold, ready);
        else if (!changed.wait_for(hold, std::chrono::milliseconds(milliseconds), ready)) return WAIT_TIMEOUT;
        if (!manual) signaled = false;
        return WAIT_OBJECT_0;
    }
};
std::mutex registry_lock;
std::vector<Waitable *> registry;

HANDLE enroll(Waitable *waitable) {
    std::lock_guard<std::mutex> hold(registry_lock);
    registry.push_back(waitable);
    return (HANDLE)waitable;
}

Waitable *waitable_of(HANDLE handle) {
    std::lock_guard<std::mutex> hold(registry_lock);
    for (Waitable *waitable : registry) if ((HANDLE)waitable == handle) return waitable;
    return nullptr;
}

void *thread_main(void *argument) {
    Waitable *thread = (Waitable *)argument;
    thread->routine(thread->parameter);
    std::lock_guard<std::mutex> hold(thread->lock);
    thread->signaled = true;
    thread->changed.notify_all();
    return nullptr;
}

// The display, described once the library is loaded.
struct Display {
    Display() {
        static const DXGI_FORMAT formats[] = { DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM };
        static DXGI_MODE_DESC modes[6];
        UINT count = 0;
        for (DXGI_FORMAT format : formats) {
            modes[count++] = DXGI_MODE_DESC{ 1280, 720, { 60, 1 }, format, DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE, DXGI_MODE_SCALING_UNSPECIFIED };
            modes[count++] = DXGI_MODE_DESC{ 1920, 1080, { 60, 1 }, format, DXGI_MODE_SCANLINE_ORDER_PROGRESSIVE, DXGI_MODE_SCALING_UNSPECIFIED };
        }
        TEZHIP_D3D11_OUTPUT output = {};
        const char *name = "\\\\.\\DISPLAY1";
        for (int k = 0; name[k] && k < 31; k++) output.Desc.DeviceName[k] = (WCHAR)name[k];
        output.Desc.DesktopCoordinates = RECT{ 0, 0, 1920, 1080 };
        output.Desc.AttachedToDesktop = TRUE;
        output.Desc.Rotation = DXGI_MODE_ROTATION_IDENTITY;
        output.Desc.Monitor = (HMONITOR)(uintptr_t)1;
        output.ModeCount = count;
        output.pModes = modes;
        if (tezhip_d3d11_set_outputs(&output, 1) != S_OK) std::fprintf(stderr, "tezhip-samples: the display was not described\n");
    }
} display;

// A request whose list holds 11_0 or 11_1 goes to Tezhip as it is on Metal, which makes the first level of it it offers
// (11_1 and 11_0 among them); on host Vulkan, one holding 11_0 takes Tezhip's private level.
// TEZHIP_SAMPLES_TAKE_11_1=1 (set for a sample asking for 11_1 alone while using none of it) takes 11_1 as the private
// level on host Vulkan too.
bool samples_metal() {
    const char *target = std::getenv("TEZHIP_D3D11_TARGET");
    return !target || std::strcmp(target, "metal") == 0;
}
bool levels_take(const D3D_FEATURE_LEVEL *levels, UINT count) {
    if (!levels || !count) return true;
    const char *take = std::getenv("TEZHIP_SAMPLES_TAKE_11_1");
    bool also = samples_metal() || (take && take[0] == '1');
    for (UINT k = 0; k < count; k++) {
        if (levels[k] == D3D_FEATURE_LEVEL_11_0 || (also && levels[k] == D3D_FEATURE_LEVEL_11_1)) return true;
    }
    return false;
}
// The list Tezhip is asked for: the request's on Metal (the default list without one), the private level on host Vulkan.
const D3D_FEATURE_LEVEL private_level = (D3D_FEATURE_LEVEL)TEZHIP_D3D_FEATURE_LEVEL_PRIVATE;
const D3D_FEATURE_LEVEL *asked_levels(const D3D_FEATURE_LEVEL *levels, UINT count, UINT *asked) {
    if (samples_metal()) {
        *asked = levels ? count : 0;
        return levels;
    }
    *asked = 1;
    return &private_level;
}
D3D_FEATURE_LEVEL reported(D3D_FEATURE_LEVEL level) {
    return level == (D3D_FEATURE_LEVEL)TEZHIP_D3D_FEATURE_LEVEL_PRIVATE ? D3D_FEATURE_LEVEL_11_0 : level;
}
}  // namespace

extern "C" {
ATOM tezhip_samples_register_class(WNDPROC procedure, const char *name) {
    if (class_count == 8 || !procedure) return 0;
    Class &entry = classes[class_count++];
    std::snprintf(entry.name, sizeof(entry.name), "%s", name);
    entry.procedure = procedure;
    return (ATOM)class_count;
}

HWND tezhip_samples_create_window(const char *class_name, const char *title, int width, int height, LPVOID parameter, int paints) {
    configure();
    WNDPROC procedure = nullptr;
    for (int k = 0; k < class_count; k++) if (!std::strcmp(classes[k].name, class_name)) procedure = classes[k].procedure;
    if (!procedure || window_count == 4) return nullptr;
    if (width <= 0 || width == CW_USEDEFAULT) width = 800;
    if (height <= 0 || height == CW_USEDEFAULT) height = 600;
    Window &window = windows[window_count];
    window = Window{ nullptr, nullptr, nullptr, procedure, width, height, false, paints == 1, 0 };
    window.layer = tezhip_samples_layer_make(width, height, on_screen, title, &window.window);
    if (!window.layer || tezhip_d3d11_window_from_layer(window.layer, &window.token) != S_OK) return nullptr;
    window_count++;
    painting = painting || paints;  // 2: no WM_PAINT, but captured as painting samples are, after their last wait
    CREATESTRUCTW create = {};
    create.lpCreateParams = parameter;
    create.cx = width;
    create.cy = height;
    procedure(window.token, WM_CREATE, 0, (LPARAM)&create);
    return window.token;
}

BOOL tezhip_samples_set_title(HWND token, const char *title) {
    Window *window = find(token);
    if (!window) return FALSE;
    if (window->window) tezhip_samples_title(window->window, title);
    return TRUE;
}

BOOL tezhip_samples_peek(MSG *message, UINT remove) {
    configure();
    std::memset(message, 0, sizeof(*message));
    // A closed window gets WM_CLOSE, then WM_DESTROY, as DefWindowProc's DestroyWindow sends it.
    for (int k = 0; k < window_count; k++) {
        Window &window = windows[k];
        if (window.window && !window.closed && tezhip_samples_pump(window.window)) {
            window.closed = true;
            window.procedure(window.token, WM_CLOSE, 0, 0);
            window.procedure(window.token, WM_DESTROY, 0, 0);
            if (!quit_posted) tezhip_samples_quit(0);
        }
    }
    // Unpaced, the frames after the first tenth are timed: by then the shaders are compiled (tests/perf/frame.py).
    static const bool timing = std::getenv("TEZHIP_SAMPLES_UNPACED") != nullptr;
    static uint64_t timed_from = 0;
    static unsigned timed_frame = 0;
    if (timing && !timed_from && frame_limit && frames >= frame_limit / 10) {
        timed_from = monotonic_ns();
        timed_frame = frames;
    }
    if (!quit_posted && !limit_reached && frame_limit && frames == frame_limit) {
        if (timing && frames > timed_frame)
            std::fprintf(stderr, "tezhip-samples: %.4f ms a frame\n", (double)(monotonic_ns() - timed_from) / 1e6 / (frames - timed_frame));
        limit_reached = true;
        // A painting sample is captured once it has waited for its frames (tezhip_samples_finish).
        if (capture_path && !painting) captured = capture();
        tezhip_samples_quit(captured || !capture_path || painting ? 0 : 1);
    }
    if (quit_posted) {
        message->message = WM_QUIT;
        message->wParam = (WPARAM)quit_code;
        if (remove & PM_REMOVE) quit_posted = false;
        return TRUE;
    }
    // On screen, input comes first (it is not a frame).
    if (has_pending || (on_screen && [&] { for (int k = 0; k < window_count; k++) if (next_input(windows[k], &pending)) return true; return false; }())) {
        *message = pending;
        has_pending = !(remove & PM_REMOVE);
        return TRUE;
    }
    frames++;
    for (int k = 0; k < window_count; k++) {
        if (windows[k].paints && !windows[k].closed) {
            message->hwnd = windows[k].token;
            message->message = WM_PAINT;
            return TRUE;
        }
    }
    return FALSE;
}

LONG_PTR tezhip_samples_window_long(HWND token, int index, LONG_PTR value, BOOL set) {
    Window *window = find(token);
    if (!window || index != GWLP_USERDATA) return 0;
    LONG_PTR previous = window->user_data;
    if (set) window->user_data = value;
    return previous;
}

LRESULT tezhip_samples_dispatch(const MSG *message) {
    Window *window = find(message->hwnd);
    return window && message->message != WM_QUIT ? window->procedure(window->token, message->message, message->wParam, message->lParam) : 0;
}

void tezhip_samples_quit(int code) {
    quit_posted = true;
    quit_code = code;
}

// The key window, on screen (capture runs have none: no window has the keyboard or the mouse).
HWND tezhip_samples_foreground(void) {
    configure();
    for (int k = 0; k < window_count; k++) {
        if (windows[k].window && !windows[k].closed && tezhip_samples_window_key(windows[k].window)) return windows[k].token;
    }
    return nullptr;
}

// The cursor in the foreground window's client pixels (screen coordinates are its client's).
BOOL tezhip_samples_cursor(POINT *point) {
    for (int k = 0; k < window_count; k++) {
        int x, y;
        if (windows[k].window && !windows[k].closed && tezhip_samples_window_cursor(windows[k].window, &x, &y)) {
            *point = POINT{ x, y };
            return TRUE;
        }
    }
    return FALSE;
}

// A key's state as GetKeyState answers (0x8000 when held): modifiers and buttons from the system,
// the rest from the key messages delivered. Nothing is held in capture runs.
SHORT tezhip_samples_key_state(int key) {
    if (!on_screen || key < 0 || key > 255) return 0;
    unsigned modifiers = tezhip_samples_modifiers(), buttons = tezhip_samples_mouse_buttons();
    bool held;
    switch (key) {
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: held = modifiers & 1; break;
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: held = modifiers & 2; break;
    case VK_MENU: case VK_LMENU: case VK_RMENU: held = modifiers & 4; break;
    case VK_LWIN: held = modifiers & 8; break;
    case VK_LBUTTON: held = buttons & 1; break;
    case VK_RBUTTON: held = buttons & 2; break;
    case VK_MBUTTON: held = buttons & 4; break;
    default: held = keys_down[key];
    }
    return held ? (SHORT)0x8000 : 0;
}

void tezhip_samples_sleep(DWORD milliseconds) {
    configure();
    if (!on_screen) return;  // capture runs: time counts frames
    timespec pause = { (time_t)(milliseconds / 1000), (long)(milliseconds % 1000) * 1000000L };
    nanosleep(&pause, nullptr);
}

BOOL tezhip_samples_client_rect(HWND token, RECT *rect) {
    Window *window = find(token);
    if (!window || !rect) return FALSE;
    *rect = RECT{ 0, 0, window->width, window->height };
    return TRUE;
}

int tezhip_samples_message_box(const char *text, const char *caption) {
    std::fprintf(stderr, "tezhip-samples: message box \"%s\": %s\n", caption, text);
    return 1;
}
void tezhip_samples_debug_string(const char *text) { std::fprintf(stderr, "%s", text); }

ULONGLONG tezhip_samples_ticks(void) {
    configure();
    // From 1 s, not 0: the tutorials take a start time of 0 for none yet.
    if (!on_screen) return 1000 + (ULONGLONG)(frames ? frames - 1 : 0) * 16;
    return monotonic_ns() / 1000000;
}
BOOL tezhip_samples_counter(LARGE_INTEGER *counter) {
    configure();
    counter->QuadPart = on_screen ? (LONGLONG)(monotonic_ns() / 1000) : 1000000 + (LONGLONG)(frames ? frames - 1 : 0) * 16000;
    return TRUE;
}
BOOL tezhip_samples_frequency(LARGE_INTEGER *frequency) {
    frequency->QuadPart = 1000000;
    return TRUE;
}

DWORD tezhip_samples_wait(HANDLE handle, DWORD milliseconds) {
    if (Waitable *waitable = waitable_of(handle)) return waitable->wait(milliseconds);
    return tezhip_d3d11_wait_handle(handle, milliseconds);
}

HANDLE tezhip_samples_create_event(BOOL manual, BOOL initial) {
    Waitable *event = new Waitable();
    event->manual = manual != 0;
    event->signaled = initial != 0;
    return enroll(event);
}

BOOL tezhip_samples_set_event(HANDLE handle, BOOL set) {
    Waitable *event = waitable_of(handle);
    if (!event || event->thread) return FALSE;
    std::lock_guard<std::mutex> hold(event->lock);
    event->signaled = set != 0;
    if (set) event->changed.notify_all();
    return TRUE;
}

HANDLE tezhip_samples_create_thread(DWORD (*routine)(LPVOID), LPVOID parameter, BOOL suspended) {
    Waitable *thread = new Waitable();
    thread->manual = true;
    thread->thread = true;
    thread->routine = routine;
    thread->parameter = parameter;
    HANDLE handle = enroll(thread);
    if (!suspended && tezhip_samples_resume_thread(handle) == (DWORD)-1) return nullptr;
    return handle;
}

DWORD tezhip_samples_resume_thread(HANDLE handle) {
    Waitable *thread = waitable_of(handle);
    if (!thread || !thread->thread) return (DWORD)-1;
    if (thread->started) return 0;
    thread->started = true;
    if (pthread_create(&thread->id, nullptr, thread_main, thread) != 0) return (DWORD)-1;
    return 1;
}

DWORD tezhip_samples_wait_many(DWORD count, const HANDLE *handles, BOOL all, DWORD milliseconds) {
    if (!count || !handles) return WAIT_FAILED;
    if (all) {
        for (DWORD k = 0; k < count; k++) {
            DWORD result = tezhip_samples_wait(handles[k], milliseconds);
            if (result != WAIT_OBJECT_0) return result;
        }
        return WAIT_OBJECT_0;
    }
    uint64_t start = monotonic_ns();
    for (;;) {
        for (DWORD k = 0; k < count; k++) if (tezhip_samples_wait(handles[k], 0) == WAIT_OBJECT_0) return WAIT_OBJECT_0 + k;
        if (milliseconds != INFINITE && monotonic_ns() - start >= (uint64_t)milliseconds * 1000000) return WAIT_TIMEOUT;
        struct timespec pause = { 0, 100000 };
        nanosleep(&pause, nullptr);
    }
}

// Tezhip's fence and frame events: SetEvent.
HRESULT tezhip_samples_signal_event(HANDLE handle) { return tezhip_samples_set_event(handle, TRUE) ? S_OK : E_INVALIDARG; }
DWORD tezhip_samples_last_error(void) { return last_error; }

HANDLE tezhip_samples_open(const char *path) {
    FILE *file = std::fopen(path, "rb");
    if (!file) {
        last_error = errno == ENOENT ? ERROR_FILE_NOT_FOUND : ERROR_INVALID_PARAMETER;
        return nullptr;
    }
    return (HANDLE)file;
}
BOOL tezhip_samples_size(HANDLE handle, LARGE_INTEGER *size) {
    FILE *file = (FILE *)handle;
    if (!file || handle == INVALID_HANDLE_VALUE) { last_error = ERROR_INVALID_HANDLE; return FALSE; }
    long at = std::ftell(file);
    std::fseek(file, 0, SEEK_END);
    size->QuadPart = std::ftell(file);
    std::fseek(file, at, SEEK_SET);
    return TRUE;
}
BOOL tezhip_samples_read(HANDLE handle, void *buffer, DWORD size, DWORD *read) {
    FILE *file = (FILE *)handle;
    if (!file || handle == INVALID_HANDLE_VALUE) { last_error = ERROR_INVALID_HANDLE; return FALSE; }
    *read = (DWORD)std::fread(buffer, 1, size, file);
    return TRUE;
}
BOOL tezhip_samples_close(HANDLE handle) {
    if (!handle || handle == INVALID_HANDLE_VALUE) return FALSE;
    if (Waitable *waitable = waitable_of(handle)) {
        {
            std::lock_guard<std::mutex> hold(registry_lock);
            registry.erase(std::find(registry.begin(), registry.end(), waitable));
        }
        // A thread's handle closes without the thread: it finishes on its own (and is detached).
        if (waitable->thread && waitable->started) pthread_detach(waitable->id);
        else delete waitable;
        return TRUE;
    }
    // Tezhip's handles are tokens it checks without using them; anything else is a file here.
    if (tezhip_d3d11_close_handle(handle)) return TRUE;
    std::fclose((FILE *)handle);
    return TRUE;
}

// Whether the run did what the environment asked: with a capture path, the frame was captured.
// A painting sample's frame is captured here, once it has waited for its work and returned.
int tezhip_samples_finish(int code) {
    configure();
    if (capture_path && !captured && painting && frame_limit && frames >= frame_limit && code == 0) captured = capture();
    if (capture_path && !captured) {
        std::fprintf(stderr, "tezhip-samples: the sample ended after %u frame(s), before its capture (exit code %d)\n", frames, code);
        return code ? code : 1;
    }
    return code;
}

// The device a capture waits for, noted by the Direct3D 10 part (runtime_d3d10.cpp) through the D3D11 device its
// Direct3D 10 device answers.
extern "C" void tezhip_samples_note_device(ID3D11Device *device) { last_device = device; }

HRESULT tezhip_samples_D3D11CreateDevice(IDXGIAdapter *adapter, D3D_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL *levels, UINT level_count, UINT sdk_version, ID3D11Device **device, D3D_FEATURE_LEVEL *level,
    ID3D11DeviceContext **context) {
    if (!levels_take(levels, level_count)) {
        if (device) *device = nullptr;
        if (level) *level = (D3D_FEATURE_LEVEL)0;
        if (context) *context = nullptr;
        return E_INVALIDARG;
    }
    UINT asked = 0;
    const D3D_FEATURE_LEVEL *tezhip = asked_levels(levels, level_count, &asked);
    HRESULT result = D3D11CreateDevice(adapter, driver_type, software, flags, tezhip, asked, sdk_version, device, level, context);
    if (level) *level = reported(*level);
    if (SUCCEEDED(result) && device && *device) last_device = *device;
    return result;
}

HRESULT tezhip_samples_D3D11CreateDeviceAndSwapChain(IDXGIAdapter *adapter, D3D_DRIVER_TYPE driver_type, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL *levels, UINT level_count, UINT sdk_version, const DXGI_SWAP_CHAIN_DESC *swapchain_desc,
    IDXGISwapChain **swapchain, ID3D11Device **device, D3D_FEATURE_LEVEL *level, ID3D11DeviceContext **context) {
    if (!levels_take(levels, level_count)) {
        if (swapchain) *swapchain = nullptr;
        if (device) *device = nullptr;
        if (level) *level = (D3D_FEATURE_LEVEL)0;
        if (context) *context = nullptr;
        return E_INVALIDARG;
    }
    UINT asked = 0;
    const D3D_FEATURE_LEVEL *tezhip = asked_levels(levels, level_count, &asked);
    HRESULT result = D3D11CreateDeviceAndSwapChain(adapter, driver_type, software, flags, tezhip, asked, sdk_version, swapchain_desc,
        swapchain, device, level, context);
    if (level) *level = reported(*level);
    if (SUCCEEDED(result) && device && *device) last_device = *device;
    return result;
}
}
