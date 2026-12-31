/* Tezhip's D3D12 sample gate: the rest of Windows and MSVC that MiniEngine (DirectX-Graphics-Samples' engine) uses,
 * included ahead of each of its files, after the gate's <windows.h>. The headers beside this one (<ppltasks.h>,
 * <intrin.h>, ...) lead here; <dinput.h> and <Xinput.h> are its keyboard, mouse and (absent) gamepad. */
#ifndef TEZHIP_SAMPLES_MINIENGINE_H
#define TEZHIP_SAMPLES_MINIENGINE_H
#include <windows.h>
#include <wrl/client.h>
#include <shellapi.h>
#include <DirectXMath.h>
#include <sys/stat.h>
#include <unistd.h>
#include <arm_neon.h>
#include <algorithm>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#define _M_ARM64 1 /* its NEON copies (after DirectXMath, which finds the processor itself) */

/* NOMINMAX, and its JSON reader defines classes derived from std::exception. */
#undef min
#undef max
#undef exception
#undef ifstream

/* L#name (CREATE_APPLICATION's): one wide literal in MSVC, here L then a narrow one. */
struct tezhip_samples_widen {
    template <size_t N> const wchar_t *operator%(const char (&text)[N]) const {
        static wchar_t wide[N];
        for (size_t k = 0; k < N; k++) wide[k] = (wchar_t)text[k];
        return wide;
    }
};
#undef L
#define L tezhip_samples_widen() %

/* Object names: the interfaces' WCHAR is 16 bits, these files' wchar_t is not. */
inline std::u16string tezhip_samples_utf16(const wchar_t *text) {
    std::u16string out;
    for (; *text; text++) out.push_back((char16_t)*text);
    return out;
}
#define SetName(name) SetName(reinterpret_cast<const unsigned short *>(tezhip_samples_utf16(name).c_str()))

template <> struct tezhip_uuid<ID3D12Debug> { static const IID &value() { return IID_ID3D12Debug; } };
template <> struct tezhip_uuid<ID3D12Debug1> { static const IID &value() { return IID_ID3D12Debug1; } };

#define WINAPI_PARTITION_DESKTOP 1
#define WINAPI_PARTITION_TV_TITLE 2
#define WINAPI_FAMILY_PARTITION(partitions) ((partitions) & WINAPI_PARTITION_DESKTOP)
#define MAX_PATH 260
#define ERROR_SUCCESS 0L
#ifndef __forceinline
#define __forceinline inline __attribute__((always_inline))
#endif
#define _alignof alignof
#define __debugbreak() __builtin_debugtrap()
#ifndef _countof
template <typename T, size_t N> constexpr size_t tezhip_samples_count(const T (&)[N]) { return N; }
#define _countof(array) tezhip_samples_count(array)
#endif
#ifndef ARRAYSIZE
#define ARRAYSIZE(array) _countof(array)
#endif
#define _malloca(size) malloc(size)
#define _freea(memory) free(memory)

/* The CRT: MSVC's %s in a wide format is a wide string, the C library's %ls. */
inline std::wstring tezhip_samples_format(const wchar_t *format) {
    std::wstring out;
    for (; *format; format++) {
        out.push_back(*format);
        if (*format != L'%') continue;
        for (format++; *format && wcschr(L"-+ #0123456789.*", *format); format++) out.push_back(*format);
        if (*format == L's') out.push_back(L'l');
        if (!*format) break;
        out.push_back(*format);
    }
    return out;
}
inline int tezhip_samples_vswprintf(wchar_t *out, size_t size, const wchar_t *format, va_list arguments) {
    int written = std::vswprintf(out, size, tezhip_samples_format(format).c_str(), arguments);
    if (written < 0 && size) out[0] = 0;
    return written;
}
#define vswprintf tezhip_samples_vswprintf
inline int vsprintf_s(char *out, size_t size, const char *format, va_list arguments) { return std::vsnprintf(out, size, format, arguments); }
inline int fopen_s(FILE **file, const char *path, const char *mode) { *file = std::fopen(path, mode); return *file ? 0 : 1; }
template <size_t N> inline void strcpy_s(char (&out)[N], const char *text) { std::snprintf(out, N, "%s", text); }
inline double _wtof(const wchar_t *text) { return std::wcstod(text, nullptr); }
/* The buffer sizes follow the last string it reads, which the C library ignores. */
#define fscanf_s std::fscanf
#define _getcwd getcwd
#define _stat64 stat
inline int _wstat64(const wchar_t *path, struct stat *out) { return ::stat(tezhip_samples_path(path).c_str(), out); }
/* std::ifstream and std::ofstream of a wide path, as the adapted sources (miniengine.py) name them. */
struct tezhip_samples_wide_ifstream : std::ifstream {
    using std::ifstream::basic_ifstream;
    tezhip_samples_wide_ifstream(const std::wstring &path, std::ios_base::openmode mode = std::ios_base::in)
        : std::ifstream(tezhip_samples_path(path.c_str()), mode) {}
};
struct tezhip_samples_wide_ofstream : std::ofstream {
    using std::ofstream::basic_ofstream;
    tezhip_samples_wide_ofstream(const std::wstring &path, std::ios_base::openmode mode = std::ios_base::out)
        : std::ofstream(tezhip_samples_path(path.c_str()), mode) {}
};

/* Win32: a directory's files. */
#define _stricmp strcasecmp
#define SWP_NOMOVE 0x0002
#define SWP_NOZORDER 0x0004
#define SWP_NOACTIVATE 0x0010
inline BOOL SetWindowPos(HWND, HWND, int, int, int, int, UINT) { return TRUE; }
inline BOOL IsWindowVisible(HWND window) { return window != nullptr; }
#include <glob.h>
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010
struct WIN32_FIND_DATA { DWORD dwFileAttributes; wchar_t cFileName[MAX_PATH]; };
struct tezhip_samples_find { glob_t found; size_t next; };
inline BOOL FindNextFile(HANDLE handle, WIN32_FIND_DATA *out) {
    auto *find = static_cast<tezhip_samples_find *>(handle);
    if (find->next >= find->found.gl_pathc) return FALSE;
    const char *path = find->found.gl_pathv[find->next++];
    const char *slash = std::strrchr(path, '/');
    struct stat about = {};
    ::stat(path, &about);
    out->dwFileAttributes = S_ISDIR(about.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    std::mbstowcs(out->cFileName, slash ? slash + 1 : path, MAX_PATH);
    return TRUE;
}
inline HANDLE FindFirstFile(const wchar_t *pattern, WIN32_FIND_DATA *out) {
    auto *find = new tezhip_samples_find();
    if (::glob(tezhip_samples_path(pattern).c_str(), 0, nullptr, &find->found) == 0 && FindNextFile(find, out)) return find;
    ::globfree(&find->found);
    delete find;
    return INVALID_HANDLE_VALUE;
}
inline BOOL FindClose(HANDLE handle) {
    if (handle == INVALID_HANDLE_VALUE) return FALSE;
    auto *find = static_cast<tezhip_samples_find *>(handle);
    ::globfree(&find->found);
    delete find;
    return TRUE;
}

/* WRL's Windows Runtime initializer, and the Concurrency Runtime's task, run where it is made. */
enum RO_INIT_TYPE { RO_INIT_SINGLETHREADED = 0, RO_INIT_MULTITHREADED = 1 };
namespace Microsoft { namespace WRL { namespace Wrappers {
struct RoInitializeWrapper { RoInitializeWrapper(RO_INIT_TYPE) {} operator HRESULT() const { return S_OK; } };
} } }
namespace concurrency {
template <typename T> struct task {
    T value;
    T get() const { return value; }
    void wait() const {}
};
template <typename F> auto create_task(F function) -> task<decltype(function())> { return {function()}; }
}
class ComputeContext;
#endif
