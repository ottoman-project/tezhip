// The sample gate's stand-in for DXUT and the AMD SDK (dxut.h).
#include "dxut.h"
#include "DDSTextureLoader.h"
#include <atomic>
#include <string>
#include <sys/stat.h>
#include <thread>

#ifdef _WIN32
#include <direct.h>
#define mkdir(path, mode) _mkdir(path)
std::string tezhip_samples_utf8(const wchar_t *text) {
    std::string out((size_t)WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, text, -1, &out[0], (int)out.size(), nullptr, nullptr);
    out.pop_back();
    return out;
}
#endif

namespace {
LPDXUTCALLBACKMSGPROC on_message;
LPDXUTCALLBACKKEYBOARD on_keyboard;
LPDXUTCALLBACKFRAMEMOVE on_move;
LPDXUTCALLBACKMODIFYDEVICESETTINGS on_settings;
LPDXUTCALLBACKD3D11DEVICECREATED on_created;
LPDXUTCALLBACKD3D11SWAPCHAINRESIZED on_resized;
LPDXUTCALLBACKVOID on_releasing, on_destroyed;
LPDXUTCALLBACKD3D11FRAMERENDER on_render;
const wchar_t *window_title;
HWND window;
ID3D11Device *device;
ID3D11DeviceContext *context;
IDXGISwapChain *chain;
ID3D11RenderTargetView *target;
DXGI_SURFACE_DESC surface;
UINT interval;
int exit_code = 1;  // until a frame loop ends
CDXUTDialog *dialog;  // the last made: the sample has one
std::vector<std::string> lines;

double seconds() {
    LARGE_INTEGER counter, frequency;
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);
    return (double)counter.QuadPart / (double)frequency.QuadPart;
}

bool asked(const char *name) {
    const char *value = std::getenv(name);
    return value && value[0] == '1';
}

LRESULT CALLBACK procedure(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    bool done = false;
    LRESULT result = on_message ? on_message(hwnd, message, wparam, lparam, &done, nullptr) : 0;
    if (done) return result;
    if ((message == WM_KEYDOWN || message == WM_KEYUP) && on_keyboard) on_keyboard((UINT)wparam, message == WM_KEYDOWN, false, nullptr);
    if (message == WM_DESTROY) PostQuitMessage(0);
#ifdef _WIN32
    return DefWindowProcW(hwnd, message, wparam, lparam);
#endif
    return 0;
}

// TEZHIP_SAMPLES_SET's controls, each with the event its change sends.
void set_controls() {
    const char *text = std::getenv("TEZHIP_SAMPLES_SET");
    while (text && *text) {
        char *end;
        int id = (int)std::strtol(text, &end, 10);
        CDXUTControl *control = dialog ? dialog->Find(id) : nullptr;
        if (!control || *end != '=') { std::fprintf(stderr, "tiledlighting: no control in \"%s\"\n", text); std::exit(1); }
        int value = (int)std::strtol(end + 1, &end, 10);
        if (control->group >= 0) control->SetChecked(value != 0); else control->SetValue(value);
        dialog->callback(0, id, control, nullptr);
        text = *end == ',' ? end + 1 : end;
        if (*end && *end != ',') { std::fprintf(stderr, "tiledlighting: \"%s\" is no list of controls\n", end); std::exit(1); }
    }
}
}  // namespace

void tezhip_dxut_failed(const char *file, int line, HRESULT hr) {
    std::fprintf(stderr, "%s:%d: 0x%08x\n", file, line, (unsigned)hr);
    std::exit(1);
}

size_t tezhip_wcslen(const wchar_t *text) { size_t n = 0; while (text[n]) n++; return n; }
int tezhip_wcscmp(const wchar_t *a, const wchar_t *b) { while (*a && *a == *b) a++, b++; return (int)*a - (int)*b; }
size_t tezhip_wcscspn(const wchar_t *text, const wchar_t *any) {
    size_t n = 0;
    for (; text[n]; n++) for (const wchar_t *c = any; *c; c++) if (*c == text[n]) return n;
    return n;
}
wchar_t *tezhip_wcsrchr(wchar_t *text, wchar_t c) {
    wchar_t *found = nullptr;
    for (; *text; text++) if (*text == c) found = text;
    return found;
}
int tezhip_wcscpy(wchar_t *out, size_t size, const wchar_t *text) {
    size_t n = tezhip_wcslen(text);
    if (n >= size) { std::fprintf(stderr, "tiledlighting: a string is too long\n"); std::abort(); }
    std::memcpy(out, text, (n + 1) * sizeof(wchar_t));
    return 0;
}
int tezhip_wcscat(wchar_t *out, size_t size, const wchar_t *text) {
    size_t n = tezhip_wcslen(out);
    return tezhip_wcscpy(out + n, size - n, text);
}
// %d, %f and %s (wide), with their flags and widths.
int tezhip_swprintf(wchar_t *out, size_t size, const wchar_t *format, ...) {
    std::string made;
    va_list list;
    va_start(list, format);
    for (const wchar_t *c = format; *c; c++) {
        if (*c != '%') { made += (char)*c; continue; }
        std::string one = "%";
        for (c++; *c && !std::strchr("dfs%", (char)*c); c++) one += (char)*c;
        char text[256] = "%";
        if (*c == 'd') std::snprintf(text, sizeof(text), (one + 'd').c_str(), va_arg(list, int));
        else if (*c == 'f') std::snprintf(text, sizeof(text), (one + 'f').c_str(), va_arg(list, double));
        else if (*c == 's') std::snprintf(text, sizeof(text), (one + 's').c_str(), tezhip_samples_utf8(va_arg(list, const wchar_t *)).c_str());
        else if (!*c) break;
        made += text;
    }
    va_end(list);
    if (made.size() >= size) return -1;
    for (size_t k = 0; k <= made.size(); k++) out[k] = (wchar_t)(unsigned char)made.c_str()[k];
    return (int)made.size();
}

static unsigned seeded = 1;
void tezhip_srand(unsigned seed) { seeded = seed; }
int tezhip_rand() { seeded = seeded * 214013u + 2531011u; return (int)((seeded >> 16) & 0x7fff); }

void DXUTSetCallbackMsgProc(LPDXUTCALLBACKMSGPROC to) { on_message = to; }
void DXUTSetCallbackKeyboard(LPDXUTCALLBACKKEYBOARD to) { on_keyboard = to; }
void DXUTSetCallbackFrameMove(LPDXUTCALLBACKFRAMEMOVE to) { on_move = to; }
void DXUTSetCallbackDeviceChanging(LPDXUTCALLBACKMODIFYDEVICESETTINGS to) { on_settings = to; }
void DXUTSetCallbackD3D11DeviceAcceptable(LPDXUTCALLBACKISD3D11DEVICEACCEPTABLE) {}
void DXUTSetCallbackD3D11DeviceCreated(LPDXUTCALLBACKD3D11DEVICECREATED to) { on_created = to; }
void DXUTSetCallbackD3D11SwapChainResized(LPDXUTCALLBACKD3D11SWAPCHAINRESIZED to) { on_resized = to; }
void DXUTSetCallbackD3D11SwapChainReleasing(LPDXUTCALLBACKVOID to) { on_releasing = to; }
void DXUTSetCallbackD3D11DeviceDestroyed(LPDXUTCALLBACKVOID to) { on_destroyed = to; }
void DXUTSetCallbackD3D11FrameRender(LPDXUTCALLBACKD3D11FRAMERENDER to) { on_render = to; }
HRESULT DXUTInit(bool, bool, wchar_t *) { return S_OK; }
void DXUTSetCursorSettings(bool, bool) {}
HRESULT DXUTCreateWindow(const wchar_t *title) { window_title = title; return S_OK; }  // made with the device, whose size it takes

HRESULT DXUTCreateDevice(D3D_FEATURE_LEVEL level, bool windowed, int width, int height) {
    WNDCLASSEXW description = { sizeof(description) };
    description.lpfnWndProc = procedure;
    description.lpszClassName = L"Direct3DWindowClass";
    RegisterClassExW(&description);
    window = CreateWindowW(L"Direct3DWindowClass", window_title, WS_OVERLAPPEDWINDOW, 0, 0, width, height, nullptr, nullptr, nullptr, nullptr);
    if (!window) return E_FAIL;
    // DXUT's own defaults, which the sample then changes.
    DXUTDeviceSettings settings = {};
    settings.d3d11.DriverType = D3D_DRIVER_TYPE_HARDWARE;
    DXGI_SWAP_CHAIN_DESC &desc = settings.d3d11.sd;
    desc.BufferDesc.Width = (UINT)width;
    desc.BufferDesc.Height = (UINT)height;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.OutputWindow = window;
    desc.Windowed = windowed;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    if (!on_settings(&settings, nullptr)) return E_FAIL;
    if (const char *samples = std::getenv("TEZHIP_SAMPLES_MSAA")) desc.SampleDesc.Count = (UINT)std::atoi(samples);
    interval = settings.d3d11.SyncInterval;
    HRESULT hr;
    V_RETURN(D3D11CreateDeviceAndSwapChain(nullptr, settings.d3d11.DriverType, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &desc, &chain, &device, nullptr, &context));
    surface = DXGI_SURFACE_DESC{ desc.BufferDesc.Width, desc.BufferDesc.Height, desc.BufferDesc.Format, desc.SampleDesc };
    V_RETURN(on_created(device, &surface, nullptr));
    ID3D11Texture2D *back = nullptr;
    V_RETURN(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&back));
    V_RETURN(device->CreateRenderTargetView(back, nullptr, &target));
    back->Release();
    V_RETURN(on_resized(device, chain, &surface, nullptr));
    set_controls();
    return S_OK;
}

HRESULT DXUTMainLoop() {
    double start = seconds(), last = start;
    MSG message = {};
    while (message.message != WM_QUIT) {
        if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); continue; }
        double now = seconds();
        on_move(now - start, (float)(now - last), nullptr);
        // As DXUT does for each frame: the back buffer, and a viewport of its size.
        D3D11_VIEWPORT viewport = { 0, 0, (float)surface.Width, (float)surface.Height, 0, 1 };
        context->RSSetViewports(1, &viewport);
        context->OMSetRenderTargets(1, &target, nullptr);
        lines.clear();
        on_render(device, context, now - start, (float)(now - last), nullptr);
        last = now;
        HRESULT hr;
        V_RETURN(chain->Present(interval, 0));
    }
    exit_code = (int)message.wParam;
    if (asked("TEZHIP_SAMPLES_TEXT")) for (const std::string &line : lines) if (!line.empty()) std::printf("%s\n", line.c_str());
    context->ClearState();
    on_releasing(nullptr);
    SAFE_RELEASE(target);
    on_destroyed(nullptr);
    SAFE_RELEASE(chain);
    SAFE_RELEASE(context);
    SAFE_RELEASE(device);
    return S_OK;
}
int DXUTGetExitCode() { return exit_code; }
ID3D11Device *DXUTGetD3D11Device() { return device; }
D3D_FEATURE_LEVEL DXUTGetD3D11DeviceFeatureLevel() { return device->GetFeatureLevel(); }
ID3D11DeviceContext *DXUTGetD3D11DeviceContext() { return context; }
ID3D11RenderTargetView *DXUTGetD3D11RenderTargetView() { return target; }
const DXGI_SURFACE_DESC *DXUTGetDXGIBackBufferSurfaceDesc() { return &surface; }
HWND DXUTGetHWND() { return window; }
double DXUTGetTime() { return seconds(); }

HRESULT DXUTFindDXSDKMediaFileCch(wchar_t *out, int size, const wchar_t *name) {
    tezhip_wcscpy(out, (size_t)size, L"media\\");
    tezhip_wcscat(out, (size_t)size, name);
    return S_OK;
}

// Each file once for each of its two readings, as DXUT's cache keeps them.
static std::vector<std::pair<std::string, ID3D11ShaderResourceView *>> textures;
CDXUTResourceCache &DXUTGetGlobalResourceCache() { static CDXUTResourceCache cache; return cache; }
HRESULT CDXUTResourceCache::CreateTextureFromFile(ID3D11Device *on, ID3D11DeviceContext *, const char *path, ID3D11ShaderResourceView **view, bool srgb) {
    std::string key = std::string(path) + (srgb ? "|srgb" : "");
    for (auto &known : textures) if (known.first == key) { known.second->AddRef(); *view = known.second; return S_OK; }
    std::vector<wchar_t> wide(path, path + std::strlen(path) + 1);
    HRESULT hr = DirectX::CreateDDSTextureFromFileEx(on, wide.data(), 0, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0, srgb, nullptr, view, nullptr);
    if (FAILED(hr)) tezhip_dxut_failed(path, 0, hr);
    (*view)->AddRef();
    textures.push_back({ key, *view });
    return hr;
}
void CDXUTResourceCache::OnDestroyDevice() { for (auto &known : textures) known.second->Release(); textures.clear(); }

CDXUTDialog::CDXUTDialog() { dialog = this; }
CDXUTControl *CDXUTDialog::Add(int id, int value, int low, int high, int group) {
    CDXUTControl *control = new CDXUTControl();
    control->id = id; control->low = low; control->high = high; control->value = value; control->group = group; control->dialog = this;
    controls.push_back(control);
    return control;
}
CDXUTControl *CDXUTDialog::Find(int id) {
    for (CDXUTControl *control : controls) if (control->id == id) return control;
    return nullptr;
}
void CDXUTControl::SetChecked(bool on) {
    if (on && group >= 0) for (CDXUTControl *other : dialog->controls) if (other->group == group) other->value = 0;
    value = on;
}
HRESULT CDXUTTextHelper::DrawTextLine(const wchar_t *text) { lines.push_back(tezhip_samples_utf8(text)); return S_OK; }

// The shaders: compiled by vkd3d, each kept in ShaderCache under its file, entry point and macros, and compiled again when a
// source is newer.
struct AMD::ShaderCache::Shader {
    ID3D11DeviceChild **shader;
    SHADER_TYPE type;
    std::string target, entry, file, name;
    std::vector<std::pair<std::string, std::string>> macros;
    ID3D11InputLayout **layout;
    std::vector<D3D11_INPUT_ELEMENT_DESC> elements;
    std::vector<char> code;
    std::string error;
};
namespace {
bool read_file(const std::string &path, std::vector<char> &out) {
    FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    std::fseek(file, 0, SEEK_END);
    out.resize((size_t)std::ftell(file));
    std::fseek(file, 0, SEEK_SET);
    bool ok = std::fread(out.data(), 1, out.size(), file) == out.size();
    std::fclose(file);
    return ok;
}
time_t changed(const std::string &path) { struct stat s; return stat(path.c_str(), &s) == 0 ? s.st_mtime : 0; }
struct Includes : public ID3DInclude {
    HRESULT STDMETHODCALLTYPE Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID *data, UINT *size) override {
        std::vector<char> bytes;
        if (!read_file(std::string("Shaders/") + name, bytes)) return E_FAIL;
        char *copy = new char[bytes.size() + 1];
        std::memcpy(copy, bytes.data(), bytes.size());
        *data = copy;
        *size = (UINT)bytes.size();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Close(LPCVOID data) override { delete[] (const char *)data; return S_OK; }
};
}  // namespace

bool AMD::ShaderCache::AddShader(ID3D11DeviceChild **shader, SHADER_TYPE type, const wchar_t *target, const wchar_t *entry, const wchar_t *file,
    unsigned macro_count, Macro *macros, ID3D11InputLayout **layout, const D3D11_INPUT_ELEMENT_DESC *elements, unsigned element_count) {
    Shader *made = new Shader{ shader, type, tezhip_samples_utf8(target), tezhip_samples_utf8(entry), tezhip_samples_utf8(file), "", {}, layout, {}, {}, "" };
    // The virtual point lights' shaders count in a UAV's hidden counter, which vkd3d's HLSL has no IncrementCounter for: the effect
    // is off unless asked for, and then draws nothing.
    if (made->file == "GenerateVPLs.hlsl") { delete made; return true; }
    if (elements) made->elements.assign(elements, elements + element_count);
    made->name = made->file + "." + made->entry;
    for (unsigned k = 0; k < macro_count; k++) {
        made->macros.push_back({ tezhip_samples_utf8(macros[k].m_wsName), std::to_string(macros[k].m_iValue) });
        made->name += "." + made->macros.back().second;
    }
    shaders.push_back(made);
    return true;
}

HRESULT AMD::ShaderCache::GenerateShaders(CREATE_TYPE) {
    time_t newest = 0;
    for (const char *source : { "CommonHeader.h", "LightingCommonHeader.h", "TilingCommonHeader.h" }) newest = std::max(newest, changed(std::string("Shaders/") + source));
    mkdir("ShaderCache", 0755);
    std::atomic<size_t> next{ 0 };
    auto work = [&] {
        for (size_t k; (k = next.fetch_add(1)) < shaders.size();) {
            Shader &shader = *shaders[k];
            std::string kept = "ShaderCache/" + shader.name + ".dxbc", source = "Shaders/" + shader.file;
            if (changed(kept) > std::max(newest, changed(source)) && read_file(kept, shader.code)) continue;
            std::vector<char> text;
            if (!read_file(source, text)) { shader.error = source + " is missing"; continue; }
            std::vector<D3D_SHADER_MACRO> macros;
            for (auto &macro : shader.macros) macros.push_back({ macro.first.c_str(), macro.second.c_str() });
            macros.push_back({ nullptr, nullptr });
            ID3DBlob *code = nullptr, *errors = nullptr;
            Includes includes;
            HRESULT hr = D3DCompile(text.data(), text.size(), source.c_str(), macros.data(), &includes, shader.entry.c_str(), shader.target.c_str(), 0, 0, &code, &errors);
            if (FAILED(hr)) shader.error = errors ? std::string((const char *)errors->GetBufferPointer(), errors->GetBufferSize()) : "D3DCompile failed";
            else {
                const char *bytes = (const char *)code->GetBufferPointer();
                shader.code.assign(bytes, bytes + code->GetBufferSize());
                std::string partial = kept + ".partial." + std::to_string(getpid());
                if (FILE *file = std::fopen(partial.c_str(), "wb")) {
                    bool ok = std::fwrite(bytes, 1, shader.code.size(), file) == shader.code.size();
                    std::fclose(file);
                    if (ok) std::rename(partial.c_str(), kept.c_str()); else std::remove(partial.c_str());
                }
            }
            if (code) code->Release();
            if (errors) errors->Release();
        }
    };
    std::vector<std::thread> threads;
    for (int k = 0; k < 6; k++) threads.emplace_back(work);
    for (std::thread &thread : threads) thread.join();
    for (Shader *shader : shaders) {
        if (!shader->error.empty()) { std::fprintf(stderr, "%s: %s\n", shader->name.c_str(), shader->error.c_str()); std::exit(1); }
        const void *code = shader->code.data();
        size_t size = shader->code.size();
        HRESULT hr = E_NOTIMPL;
        SAFE_RELEASE(*shader->shader);
        switch (shader->type) {
        case SHADER_TYPE_VERTEX: hr = device->CreateVertexShader(code, size, nullptr, (ID3D11VertexShader **)shader->shader); break;
        case SHADER_TYPE_PIXEL: hr = device->CreatePixelShader(code, size, nullptr, (ID3D11PixelShader **)shader->shader); break;
        case SHADER_TYPE_COMPUTE: hr = device->CreateComputeShader(code, size, nullptr, (ID3D11ComputeShader **)shader->shader); break;
        default: break;
        }
        if (FAILED(hr)) tezhip_dxut_failed(shader->name.c_str(), 0, hr);  // the sample itself would go on without them
        if (shader->layout) {
            SAFE_RELEASE(*shader->layout);
            V_RETURN(device->CreateInputLayout(shader->elements.data(), (UINT)shader->elements.size(), code, size, shader->layout));
        }
    }
    ready = true;
    return S_OK;
}
void AMD::ShaderCache::OnDestroyDevice() {
    for (Shader *shader : shaders) {
        SAFE_RELEASE(*shader->shader);
        if (shader->layout) SAFE_RELEASE(*shader->layout);
        delete shader;
    }
    shaders.clear();
    ready = false;
}
