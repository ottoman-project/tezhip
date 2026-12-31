/* Tezhip's D3D12 sample gate: the little of WRL the samples use. ComPtr: `&pointer` releases what it
 * holds and gives the address to fill (WRL's ComPtrRef, simplified), so IID_PPV_ARGS(&pointer) and
 * out parameters take it; As(&other) queries into another. Wrappers::FileHandle closes its file. */
#ifndef TEZHIP_SAMPLES_WRL_H
#define TEZHIP_SAMPLES_WRL_H
#include <windows.h>
namespace Microsoft {
namespace WRL {
template <typename T> class ComPtr {
public:
    ComPtr() = default;
    ComPtr(T *p) : pointer(p) { if (pointer) pointer->AddRef(); }
    ComPtr(const ComPtr &other) : pointer(other.pointer) { if (pointer) pointer->AddRef(); }
    ComPtr(ComPtr &&other) noexcept : pointer(other.pointer) { other.pointer = nullptr; }
    template <typename U> ComPtr(const ComPtr<U> &other) : pointer(other.Get()) { if (pointer) pointer->AddRef(); }
    ~ComPtr() { Reset(); }
    ComPtr &operator=(const ComPtr &other) { ComPtr(other).Swap(*this); return *this; }
    ComPtr &operator=(ComPtr &&other) noexcept { ComPtr(static_cast<ComPtr &&>(other)).Swap(*this); return *this; }
    ComPtr &operator=(T *p) { ComPtr(p).Swap(*this); return *this; }
    ComPtr &operator=(decltype(nullptr)) { Reset(); return *this; }
    T *Get() const { return pointer; }
    T *operator->() const { return pointer; }
    explicit operator bool() const { return pointer != nullptr; }
    T **operator&() { Reset(); return &pointer; }
    T **GetAddressOf() { return &pointer; }
    T *const *GetAddressOf() const { return &pointer; }
    T **ReleaseAndGetAddressOf() { Reset(); return &pointer; }
    unsigned long Reset() { unsigned long count = 0; if (pointer) { count = pointer->Release(); pointer = nullptr; } return count; }
    void Attach(T *p) { Reset(); pointer = p; }
    T *Detach() { T *p = pointer; pointer = nullptr; return p; }
    void Swap(ComPtr &other) { T *p = pointer; pointer = other.pointer; other.pointer = p; }
    template <typename U> HRESULT As(U **out) const { return pointer->QueryInterface(__uuidof(U), reinterpret_cast<void **>(out)); }
    template <typename U> HRESULT As(ComPtr<U> *out) const { return pointer->QueryInterface(__uuidof(U), reinterpret_cast<void **>(out->ReleaseAndGetAddressOf())); }
    HRESULT CopyTo(T **out) const { if (pointer) pointer->AddRef(); *out = pointer; return S_OK; }
private:
    T *pointer = nullptr;
};
template <typename T, typename U> bool operator==(const ComPtr<T> &a, const ComPtr<U> &b) { return a.Get() == b.Get(); }
template <typename T, typename U> bool operator!=(const ComPtr<T> &a, const ComPtr<U> &b) { return a.Get() != b.Get(); }
template <typename T> bool operator==(const ComPtr<T> &a, decltype(nullptr)) { return a.Get() == nullptr; }
template <typename T> bool operator!=(const ComPtr<T> &a, decltype(nullptr)) { return a.Get() != nullptr; }
template <typename T> bool operator==(decltype(nullptr), const ComPtr<T> &a) { return a.Get() == nullptr; }
template <typename T> bool operator!=(decltype(nullptr), const ComPtr<T> &a) { return a.Get() != nullptr; }
namespace Wrappers {
class FileHandle {
public:
    explicit FileHandle(HANDLE handle = INVALID_HANDLE_VALUE) : handle(handle) {}
    FileHandle(const FileHandle &) = delete;
    FileHandle &operator=(const FileHandle &) = delete;
    ~FileHandle() { Close(); }
    HANDLE Get() const { return handle; }
    bool IsValid() const { return handle != INVALID_HANDLE_VALUE; }
    void Attach(HANDLE other) { Close(); handle = other; }
    HANDLE Detach() { HANDLE held = handle; handle = INVALID_HANDLE_VALUE; return held; }
    void Close() {
        if (handle != INVALID_HANDLE_VALUE && handle) CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }
private:
    HANDLE handle;
};
}  // namespace Wrappers
}  // namespace WRL
}  // namespace Microsoft
#endif
