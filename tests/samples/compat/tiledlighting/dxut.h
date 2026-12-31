/* The sample gate's stand-in for DXUT and the AMD SDK (tests/samples/tiledlighting.py): what AMD's TiledLighting11 uses of
 * them. Its window, device and frames are the gate's; its GUI holds state and draws nothing, and its text helper keeps the
 * last frame's lines; its shader cache compiles with vkd3d's D3DCompile. DXUT's mesh loader, camera and DDS loader and the
 * AMD SDK's timers and surface helpers are their own sources, compiled over this header.
 *
 *   TEZHIP_SAMPLES_SET=ID=VALUE,...  the GUI's controls to set once the device is made, as a user would (TiledLighting11.cpp's IDC_ enumerators)
 *   TEZHIP_SAMPLES_MSAA=1            the back buffer's samples instead of the sample's own 4
 *   TEZHIP_SAMPLES_TEXT=1            print the last frame's text at the end: the GPU times of its passes */
#ifndef TEZHIP_SAMPLES_DXUT_H
#define TEZHIP_SAMPLES_DXUT_H
#include <windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <DirectXColors.h>
#include <algorithm>
#include <cassert>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include <strings.h>
#include <unistd.h>
#include <memory>
#include <new>
#include <vector>

#ifdef _WIN32  /* built for Windows (tests/wine/samples.py): the system's own */
#include <crtdbg.h>
#include <cstdlib>
#include <string>
#undef UNREFERENCED_PARAMETER  /* mingw's assigns, which a const parameter refuses */
#define UNREFERENCED_PARAMETER(x) (void)(x)
std::string tezhip_samples_utf8(const wchar_t *text);
#else
#define MAX_PATH 260
#endif
#define V(x) { hr = (x); if (FAILED(hr)) tezhip_dxut_failed(__FILE__, __LINE__, hr); }
#define V_RETURN(x) { hr = (x); if (FAILED(hr)) { tezhip_dxut_failed(__FILE__, __LINE__, hr); return hr; } }
#define SAFE_RELEASE(p) { if (p) { (p)->Release(); (p) = nullptr; } }
#define SAFE_DELETE(p) { if (p) { delete (p); (p) = nullptr; } }
#define SAFE_DELETE_ARRAY(p) { if (p) { delete[] (p); (p) = nullptr; } }
#define DXUTERR_MEDIANOTFOUND ((HRESULT)0x80040903)
void tezhip_dxut_failed(const char *file, int line, HRESULT hr);
using std::max;
using std::min;

typedef DWORD D3DCOLOR;
#ifndef _WIN32
typedef int INT;
#endif
#define D3D_OK S_OK
#ifndef _WIN32
#define FILE_BEGIN 0
#define _ASSERT(x) assert(x)
#define _stricmp strcasecmp
#define UNREFERENCED_PARAMETER(x) (void)(x)
inline BOOL SetFilePointerEx(HANDLE, LARGE_INTEGER, LARGE_INTEGER *, DWORD) { return FALSE; }  /* animations: not read */
#endif
/* The mesh format's vertex declaration. */
typedef struct _D3DVERTEXELEMENT9 { WORD Stream, Offset; BYTE Type, Method, Usage, UsageIndex; } D3DVERTEXELEMENT9;
#ifndef _WIN32
#define FILE_READ_DATA 1
#define CreateFile CreateFileW
inline BOOL GetFileSizeEx(HANDLE file, LARGE_INTEGER *size) { return tezhip_samples_size(file, size); }
inline BOOL SetRect(RECT *rect, LONG left, LONG top, LONG right, LONG bottom) { *rect = RECT{ left, top, right, bottom }; return TRUE; }
inline BOOL PtInRect(const RECT *rect, POINT p) { return p.x >= rect->left && p.x < rect->right && p.y >= rect->top && p.y < rect->bottom; }
#define WM_GETMINMAXINFO 0x0024
#define WM_CAPTURECHANGED 0x0215
typedef struct tagMINMAXINFO { POINT ptReserved, ptMaxSize, ptMaxPosition, ptMinTrackSize, ptMaxTrackSize; } MINMAXINFO;
typedef struct tagMONITORINFO { DWORD cbSize; RECT rcMonitor, rcWork; DWORD dwFlags; } MONITORINFO;
#endif

/* The C library's wide functions take another width of wchar_t than these sources (-fshort-wchar). */
size_t tezhip_wcslen(const wchar_t *text);
int tezhip_wcscmp(const wchar_t *a, const wchar_t *b);
size_t tezhip_wcscspn(const wchar_t *text, const wchar_t *any);
wchar_t *tezhip_wcsrchr(wchar_t *text, wchar_t c);
int tezhip_wcscpy(wchar_t *out, size_t size, const wchar_t *text);
int tezhip_wcscat(wchar_t *out, size_t size, const wchar_t *text);
int tezhip_swprintf(wchar_t *out, size_t size, const wchar_t *format, ...);
#undef wcscpy_s
#undef wcscat_s
#undef swprintf_s
#undef sprintf_s
#define wcslen tezhip_wcslen
#define wcscmp tezhip_wcscmp
#define wcscspn tezhip_wcscspn
#define wcsrchr tezhip_wcsrchr
#define wcscpy_s tezhip_wcscpy
#define wcscat_s tezhip_wcscat
#define swprintf_s tezhip_swprintf
#define sprintf_s snprintf
/* Windows' generator, which places the lights: its range is 15 bits. */
void tezhip_srand(unsigned seed);
int tezhip_rand();
#undef RAND_MAX
#define RAND_MAX 0x7fff
#define srand tezhip_srand
#define rand tezhip_rand

/* DXUT: the device and its callbacks. */
struct CD3D11EnumAdapterInfo;
struct CD3D11EnumDeviceInfo;
struct DXUTD3D11DeviceSettings { D3D_DRIVER_TYPE DriverType; DXGI_SWAP_CHAIN_DESC sd; UINT SyncInterval; bool AutoCreateDepthStencil; };
struct DXUTDeviceSettings { DXUTD3D11DeviceSettings d3d11; };
typedef LRESULT (CALLBACK *LPDXUTCALLBACKMSGPROC)(HWND, UINT, WPARAM, LPARAM, bool *, void *);
typedef void (CALLBACK *LPDXUTCALLBACKKEYBOARD)(UINT, bool, bool, void *);
typedef void (CALLBACK *LPDXUTCALLBACKFRAMEMOVE)(double, float, void *);
typedef bool (CALLBACK *LPDXUTCALLBACKMODIFYDEVICESETTINGS)(DXUTDeviceSettings *, void *);
typedef bool (CALLBACK *LPDXUTCALLBACKISD3D11DEVICEACCEPTABLE)(const CD3D11EnumAdapterInfo *, UINT, const CD3D11EnumDeviceInfo *, DXGI_FORMAT, bool, void *);
typedef HRESULT (CALLBACK *LPDXUTCALLBACKD3D11DEVICECREATED)(ID3D11Device *, const DXGI_SURFACE_DESC *, void *);
typedef HRESULT (CALLBACK *LPDXUTCALLBACKD3D11SWAPCHAINRESIZED)(ID3D11Device *, IDXGISwapChain *, const DXGI_SURFACE_DESC *, void *);
typedef void (CALLBACK *LPDXUTCALLBACKD3D11FRAMERENDER)(ID3D11Device *, ID3D11DeviceContext *, double, float, void *);
typedef void (CALLBACK *LPDXUTCALLBACKVOID)(void *);
void DXUTSetCallbackMsgProc(LPDXUTCALLBACKMSGPROC);
void DXUTSetCallbackKeyboard(LPDXUTCALLBACKKEYBOARD);
void DXUTSetCallbackFrameMove(LPDXUTCALLBACKFRAMEMOVE);
void DXUTSetCallbackDeviceChanging(LPDXUTCALLBACKMODIFYDEVICESETTINGS);
void DXUTSetCallbackD3D11DeviceAcceptable(LPDXUTCALLBACKISD3D11DEVICEACCEPTABLE);
void DXUTSetCallbackD3D11DeviceCreated(LPDXUTCALLBACKD3D11DEVICECREATED);
void DXUTSetCallbackD3D11SwapChainResized(LPDXUTCALLBACKD3D11SWAPCHAINRESIZED);
void DXUTSetCallbackD3D11SwapChainReleasing(LPDXUTCALLBACKVOID);
void DXUTSetCallbackD3D11DeviceDestroyed(LPDXUTCALLBACKVOID);
void DXUTSetCallbackD3D11FrameRender(LPDXUTCALLBACKD3D11FRAMERENDER);
HRESULT DXUTInit(bool, bool, wchar_t *);
void DXUTSetCursorSettings(bool, bool);
HRESULT DXUTCreateWindow(const wchar_t *title);
HRESULT DXUTCreateDevice(D3D_FEATURE_LEVEL level, bool windowed, int width, int height);
HRESULT DXUTMainLoop();
int DXUTGetExitCode();
ID3D11Device *DXUTGetD3D11Device();
D3D_FEATURE_LEVEL DXUTGetD3D11DeviceFeatureLevel();
ID3D11DeviceContext *DXUTGetD3D11DeviceContext();
ID3D11RenderTargetView *DXUTGetD3D11RenderTargetView();
const DXGI_SURFACE_DESC *DXUTGetDXGIBackBufferSurfaceDesc();
HWND DXUTGetHWND();
double DXUTGetTime();
inline float DXUTGetFPS() { return 60; }
inline bool DXUTIsActive() { return true; }
inline bool DXUTIsVsyncEnabled() { return false; }
inline const wchar_t *DXUTGetFrameStats(bool) { return L""; }
inline const wchar_t *DXUTGetDeviceStats() { return L""; }
inline HRESULT DXUTToggleFullScreen() { return S_OK; }
inline void DXUTDisplaySwitchingToREFWarning() {}
inline HMONITOR DXUTMonitorFromWindow(HWND, DWORD) { return nullptr; }
inline BOOL DXUTGetMonitorInfo(HMONITOR, MONITORINFO *info) { info->rcMonitor = RECT{ 0, 0, 1920, 1080 }; return TRUE; }
template <typename T> inline void DXUT_SetDebugName(T *, const char *) {}
#define DXUT_PERFEVENTCOLOR 0
#define DXUT_BeginPerfEvent(color, name)
#define DXUT_EndPerfEvent()
#define DXUT_MAX_CONTROLLERS 4
struct DXUT_GAMEPAD {
    WORD wButtons; BYTE bLeftTrigger, bRightTrigger; SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY;
    bool bConnected; float fThumbRX, fThumbRY, fThumbLX, fThumbLY;
};
inline HRESULT DXUTGetGamepadState(DWORD, DXUT_GAMEPAD *pad, bool = true, bool = true) { *pad = {}; return S_OK; }
struct CDXUTTimer { bool IsStopped() const { return false; } };
inline CDXUTTimer *DXUTGetGlobalTimer() { static CDXUTTimer timer; return &timer; }

/* SDKmisc. */
HRESULT DXUTFindDXSDKMediaFileCch(wchar_t *out, int size, const wchar_t *name);  /* under media, with Windows' separators */
struct CDXUTResourceCache {
    HRESULT CreateTextureFromFile(ID3D11Device *, ID3D11DeviceContext *, const char *path, ID3D11ShaderResourceView **view, bool srgb = false);
    void OnDestroyDevice();
};
CDXUTResourceCache &DXUTGetGlobalResourceCache();

/* DXUTgui: the controls' state. */
class CDXUTDialog;
class CDXUTDialogResourceManager {
public:
    HRESULT OnD3D11CreateDevice(ID3D11Device *, ID3D11DeviceContext *) { return S_OK; }
    HRESULT OnD3D11ResizedSwapChain(ID3D11Device *, const DXGI_SURFACE_DESC *) { return S_OK; }
    void OnD3D11ReleasingSwapChain() {}
    void OnD3D11DestroyDevice() {}
    bool MsgProc(HWND, UINT, WPARAM, LPARAM) { return false; }
};
class CD3DSettingsDlg {
public:
    void Init(CDXUTDialogResourceManager *) {}
    HRESULT OnD3D11CreateDevice(ID3D11Device *) { return S_OK; }
    HRESULT OnD3D11ResizedSwapChain(ID3D11Device *, const DXGI_SURFACE_DESC *) { return S_OK; }
    void OnD3D11DestroyDevice() {}
    void OnRender(float) {}
    LRESULT MsgProc(HWND, UINT, WPARAM, LPARAM) { return 0; }
    bool IsActive() const { return false; }
    void SetActive(bool) {}
};
/* One class for every kind of control; its value is a radio button's or check box's state, a combo box's index or a slider's place. */
class CDXUTControl {
public:
    int id = 0, group = -1, value = 0, low = 0, high = 1;
    bool enabled = true;
    CDXUTDialog *dialog = nullptr;
    virtual ~CDXUTControl() {}
    void SetEnabled(bool on) { enabled = on; }
    bool GetEnabled() const { return enabled; }
    void SetChecked(bool on);
    bool GetChecked() const { return value != 0; }
    void SetValue(int to) { value = to < low ? low : to > high ? high : to; }
    int GetValue() const { return value; }
    void SetRange(int from, int to) { low = from; high = to; SetValue(value); }
    void SetText(const wchar_t *) {}
    void SetDropHeight(UINT) {}
    HRESULT AddItem(const wchar_t *, void *) { high = items++; return S_OK; }
    HRESULT SetSelectedByIndex(UINT index) { value = (int)index; return S_OK; }
    int GetSelectedIndex() const { return value; }
private:
    int items = 0;
};
typedef CDXUTControl CDXUTButton, CDXUTStatic, CDXUTCheckBox, CDXUTRadioButton, CDXUTComboBox, CDXUTSlider;
typedef void (CALLBACK *PCALLBACKDXUTGUIEVENT)(UINT, int, CDXUTControl *, void *);
class CDXUTDialog {
public:
    std::vector<CDXUTControl *> controls;
    PCALLBACKDXUTGUIEVENT callback = nullptr;
    CDXUTDialog();
    CDXUTControl *Add(int id, int value = 0, int low = 0, int high = 1, int group = -1);
    CDXUTControl *Find(int id);
    void Init(CDXUTDialogResourceManager *) {}
    void SetBackgroundColors(D3DCOLOR) {}
    void SetCallback(PCALLBACKDXUTGUIEVENT to, void * = nullptr) { callback = to; }
    void SetLocation(int, int) {}
    void SetSize(int, int) {}
    bool MsgProc(HWND, UINT, WPARAM, LPARAM) { return false; }
    HRESULT AddButton(int id, const wchar_t *, int, int, int, int, UINT = 0) { Add(id); return S_OK; }
    HRESULT AddStatic(int id, const wchar_t *, int, int, int, int) { Add(id); return S_OK; }
    HRESULT AddCheckBox(int id, const wchar_t *, int, int, int, int, bool on = false) { Add(id, on); return S_OK; }
    HRESULT AddRadioButton(int id, UINT group, const wchar_t *, int, int, int, int, bool on = false) { Add(id, on, 0, 1, (int)group); return S_OK; }
    HRESULT AddComboBox(int id, int, int, int, int) { Add(id); return S_OK; }
    HRESULT AddSlider(int id, int, int, int, int, int low = 0, int high = 100, int value = 50) { Add(id, value, low, high); return S_OK; }
    CDXUTControl *GetButton(int id) { return Find(id); }
    CDXUTControl *GetStatic(int id) { return Find(id); }
    CDXUTControl *GetCheckBox(int id) { return Find(id); }
    CDXUTControl *GetRadioButton(int id) { return Find(id); }
    CDXUTControl *GetComboBox(int id) { return Find(id); }
    CDXUTControl *GetSlider(int id) { return Find(id); }
};
class CDXUTTextHelper {
public:
    CDXUTTextHelper(ID3D11Device *, ID3D11DeviceContext *, CDXUTDialogResourceManager *, int) {}
    void Begin() {}
    void End() {}
    void SetInsertionPos(int, int) {}
    void SetForegroundColor(DirectX::FXMVECTOR) {}
    void SetForegroundColor(const DirectX::XMFLOAT4 &) {}
    HRESULT DrawTextLine(const wchar_t *text);
};

/* The AMD SDK. */
#include "SDKmesh.h"
#include "Timer.h"
#define AMD_PROFILE_RED 0
#define AMD_PROFILE_GREEN 0
#define AMD_PROFILE_BLUE 0
#define AMDProfileBegin(color, name) TIMER_Begin(color, name)
#define AMDProfileEnd() TIMER_End()
struct AMDProfileEventClass {
    AMDProfileEventClass(unsigned color, const wchar_t *name) { AMDProfileBegin(color, name); }
    ~AMDProfileEventClass() { AMDProfileEnd() }
};
#define AMDProfileEvent(color, name) AMDProfileEventClass _amd_profile_event(color, name)
namespace AMD {
extern const int g_MaxApplicationControlID;
HRESULT CreateSurface(ID3D11Texture2D **, ID3D11ShaderResourceView **, ID3D11RenderTargetView **, ID3D11UnorderedAccessView **, DXGI_FORMAT, unsigned, unsigned,
    unsigned);
HRESULT CreateDepthStencilSurface(ID3D11Texture2D **, ID3D11ShaderResourceView **, ID3D11DepthStencilView **, DXGI_FORMAT, DXGI_FORMAT, unsigned, unsigned,
    unsigned);
void CreateCube(float size, ID3D11Buffer **vertices, ID3D11Buffer **indices);
unsigned short ConvertF32ToF16(float value);

class ShaderCache {
public:
    static const int m_uMACRO_MAX_LENGTH = 64;
    enum SHADER_TYPE { SHADER_TYPE_VERTEX, SHADER_TYPE_HULL, SHADER_TYPE_DOMAIN, SHADER_TYPE_GEOMETRY, SHADER_TYPE_PIXEL, SHADER_TYPE_COMPUTE };
    enum CREATE_TYPE { CREATE_TYPE_FORCE_COMPILE, CREATE_TYPE_COMPILE_CHANGES, CREATE_TYPE_USE_CACHED };
    enum SHADER_AUTO_RECOMPILE_TYPE { SHADER_AUTO_RECOMPILE_DISABLED, SHADER_AUTO_RECOMPILE_ENABLED };
    enum ERROR_DISPLAY_TYPE { ERROR_DISPLAY_IN_DEBUG_OUTPUT, ERROR_DISPLAY_ON_SCREEN };
    struct Macro { wchar_t m_wsName[m_uMACRO_MAX_LENGTH]; int m_iValue; };
    struct Shader;
    ShaderCache(SHADER_AUTO_RECOMPILE_TYPE = SHADER_AUTO_RECOMPILE_DISABLED, ERROR_DISPLAY_TYPE = ERROR_DISPLAY_IN_DEBUG_OUTPUT) {}
    bool AddShader(ID3D11DeviceChild **shader, SHADER_TYPE type, const wchar_t *target, const wchar_t *entry, const wchar_t *file, unsigned macro_count,
        Macro *macros, ID3D11InputLayout **layout, const D3D11_INPUT_ELEMENT_DESC *elements, unsigned element_count);
    HRESULT GenerateShaders(CREATE_TYPE type);
    bool ShadersReady() const { return ready; }
    void RenderProgress(CDXUTTextHelper *, int, DirectX::XMVECTOR) {}
    void Abort() {}
    void OnDestroyDevice();
private:
    std::vector<Shader *> shaders;
    bool ready = false;
};

class HUD {
public:
    static const int iElementDelta = 25, iGroupDelta = 50, iDialogWidth = 250, iElementHeight = 24, iElementWidth = 170, iElementOffset = 40;
    CDXUTDialog m_GUI;
    HRESULT OnCreateDevice(ID3D11Device *) { return S_OK; }
    void OnDestroyDevice() {}
    void OnResizedSwapChain(const DXGI_SURFACE_DESC *) {}
    void OnRender(float) {}
};
class Slider {
public:
    Slider(CDXUTDialog &dialog, int id, int &, const wchar_t *, int low, int high, int &value) : control(dialog.Add(id, value, low, high)), value(value) {}
    void OnGuiEvent() { value = control->GetValue(); }
    void SetEnabled(bool on) { control->SetEnabled(on); }
private:
    CDXUTControl *control;
    int &value;
};
inline void InitApp(ShaderCache &, HUD &, int &) {}
inline void ProcessUIChanges() {}
inline void RenderHUDUpdates(CDXUTTextHelper *) {}
inline void OnGUIEvent(UINT, int, CDXUTControl *, void *) {}
}  // namespace AMD
#endif
