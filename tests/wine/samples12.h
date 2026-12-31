/* What DirectX-Graphics-Samples' Direct3D 12 programs use of the Windows SDK beyond llvm-mingw's headers (tests/wine/samples.py). */
#pragma once
#include <windows.h>
/* State objects' helpers, which no sample here uses and the build does not publish. */
#define D3DX12_NO_STATE_OBJECT_HELPERS
#define D3DX12_NO_STATE_OBJECT_DATABASE_HELPERS
#define _uuidof(type) __uuidof(type)
#define _declspec(what) __declspec(what)
extern "C" HRESULT WINAPI DXGIDeclareAdapterRemovalSupport(void);
#include <wrl.h>
#include <d3d12.h>
#include <algorithm>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>
#include <DirectXMath.h>
#ifndef _Use_decl_annotations_
#define _Use_decl_annotations_
#endif
#ifndef _Out_writes_
#define _Out_writes_(n)
#endif
#ifndef _In_reads_
#define _In_reads_(n)
#endif

namespace Microsoft::WRL::Wrappers {
class FileHandle {
    HANDLE file;
public:
    explicit FileHandle(HANDLE h = INVALID_HANDLE_VALUE) : file(h) {}
    FileHandle(const FileHandle &) = delete;
    FileHandle &operator=(const FileHandle &) = delete;
    ~FileHandle() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }
    HANDLE Get() const { return file; }
};
}  // namespace Microsoft::WRL::Wrappers

/* Visual C++'s std::exception takes a message. */
namespace std { struct tezhip_exception : exception { const char *said; tezhip_exception(const char *text = "exception") : said(text) {} const char *what() const noexcept override { return said; } }; }
#define exception(...) tezhip_exception(__VA_ARGS__)

/* windows.h's min and max, which the C++ library sets aside. */
#undef min
#undef max
#define min(a, b) (((a) < (b)) ? (a) : (b))
#define max(a, b) (((a) > (b)) ? (a) : (b))
/* NAME_D3D12_OBJECT(x) names objects with L#x, which only Visual C++ makes one wide literal: here it is L, which names nothing, and
 * then a narrow one. Release builds name nothing (SetName is empty). */
#define L
inline void SetName(ID3D12Object *, const char *) {}
inline void SetNameIndexed(ID3D12Object *, const char *, UINT) {}
