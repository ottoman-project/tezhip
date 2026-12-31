// Tezhip's sample gate: the D3DX10 functions the Direct3D 10 tutorials call (compat/d3dx10.h), on macOS and as Windows
// programs (tests/wine/samples.py), whose d3d10.dll compiles effects. Test tooling alone.
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <d3d10.h>
#include <d3dx10.h>

#ifndef _WIN32
// vkd3d-utils' compiler, at a given d3dcompiler version's behaviour (vkd3d_utils.h); its blobs answer ID3D10Blob's
// slots, which ID3DBlob shares.
extern "C" HRESULT D3DCompile2VKD3D(const void *data, SIZE_T size, const char *filename, const void *defines, void *include,
    const char *entry, const char *target, UINT flags, UINT effect_flags, UINT secondary_flags, const void *secondary,
    SIZE_T secondary_size, ID3D10Blob **shader, ID3D10Blob **errors, unsigned int compiler_version);
#endif

namespace {
// A file named by a wide (16-bit) name, read whole.
bool read_file(const WCHAR *name, std::vector<unsigned char> &bytes) {
    std::string path;
    for (const WCHAR *c = name; c && *c; ++c) path += (char)*c;
    FILE *file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    std::fseek(file, 0, SEEK_END);
    long size = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);
    bytes.resize(size > 0 ? (size_t)size : 0);
    bool whole = size > 0 && std::fread(bytes.data(), 1, bytes.size(), file) == bytes.size();
    std::fclose(file);
    return whole;
}
uint32_t word(const std::vector<unsigned char> &b, size_t at) {
    return at + 4 <= b.size() ? (uint32_t)b[at] | ((uint32_t)b[at + 1] << 8) | ((uint32_t)b[at + 2] << 16) | ((uint32_t)b[at + 3] << 24) : 0;
}
int shift_of(uint32_t mask) {
    int shift = 0;
    while (mask && !(mask & 1)) { mask >>= 1; ++shift; }
    return shift;
}
}

HRESULT D3DX10CreateEffectFromFile(const WCHAR *file, const D3D10_SHADER_MACRO *defines, ID3D10Include *include, const char *profile,
    UINT hlsl_flags, UINT fx_flags, ID3D10Device *device, ID3D10EffectPool *pool, ID3DX10ThreadPump *, ID3D10Effect **effect,
    ID3D10Blob **errors, HRESULT *result) {
    if (errors) *errors = nullptr;
    if (effect) *effect = nullptr;
    std::vector<unsigned char> source;
    HRESULT status = E_FAIL;
    if (read_file(file, source)) {
        ID3D10Blob *compiled = nullptr, *messages = nullptr;
#ifdef _WIN32
        status = D3D10CompileEffectFromMemory(source.data(), source.size(), nullptr, defines, include, hlsl_flags, fx_flags, &compiled, &messages);
#else
        status = D3DCompile2VKD3D(source.data(), source.size(), nullptr, defines, include, nullptr, profile, hlsl_flags, fx_flags, 0,
            nullptr, 0, &compiled, &messages, 39);
#endif
        if (messages) {
            std::fprintf(stderr, "tezhip-samples: %.*s\n", (int)messages->GetBufferSize(), (const char *)messages->GetBufferPointer());
            if (errors) *errors = messages; else messages->Release();
        }
        if (SUCCEEDED(status)) {
            status = D3D10CreateEffectFromMemory(compiled->GetBufferPointer(), compiled->GetBufferSize(), fx_flags, device, pool, effect);
            compiled->Release();
        }
    }
    if (result) *result = status;
    return status;
}

// A DDS of 32-bit RGB(A) pixels as an R8G8B8A8_UNORM texture (alpha 1 where the file has none), its first level
// alone, as the D3D11 gate's Tutorial07 loads it (compat/d3dx10.h).
HRESULT D3DX10CreateShaderResourceViewFromFile(ID3D10Device *device, const WCHAR *file, D3DX10_IMAGE_LOAD_INFO *, ID3DX10ThreadPump *,
    ID3D10ShaderResourceView **view, HRESULT *result) {
    if (view) *view = nullptr;
    std::vector<unsigned char> b;
    HRESULT status = E_FAIL;
    if (read_file(file, b) && b.size() >= 128 && !std::memcmp(b.data(), "DDS ", 4) && (word(b, 80) & 0x40) && word(b, 88) == 32) {
        uint32_t height = word(b, 12), width = word(b, 16);
        uint32_t masks[4] = { word(b, 92), word(b, 96), word(b, 100), (word(b, 80) & 0x1) ? word(b, 104) : 0 };
        std::vector<std::vector<uint32_t>> levels;
        size_t at = 128;
        uint32_t w = width, h = height;
        for (uint32_t level = 0; level < 1 && w && h; ++level) {
            if (at + (size_t)w * h * 4 > b.size()) break;
            std::vector<uint32_t> pixels(w * h);
            for (size_t p = 0; p < pixels.size(); ++p, at += 4) {
                uint32_t v = word(b, at), out = 0;
                for (int c = 0; c < 3; ++c) out |= ((v & masks[c]) >> shift_of(masks[c]) & 0xff) << (8 * c);
                out |= (masks[3] ? ((v & masks[3]) >> shift_of(masks[3]) & 0xff) : 0xff) << 24;
                pixels[p] = out;
            }
            levels.push_back(std::move(pixels));
            break;
        }
        std::vector<D3D10_SUBRESOURCE_DATA> data(levels.size());
        w = width;
        for (size_t level = 0; level < levels.size(); ++level) {
            data[level] = { levels[level].data(), w * 4, 0 };
            w = w > 1 ? w / 2 : 1;
        }
        D3D10_TEXTURE2D_DESC desc = { width, height, (UINT)levels.size(), 1, DXGI_FORMAT_R8G8B8A8_UNORM, { 1, 0 }, D3D10_USAGE_DEFAULT,
            D3D10_BIND_SHADER_RESOURCE, 0, 0 };
        ID3D10Texture2D *texture = nullptr;
        status = device->CreateTexture2D(&desc, data.data(), &texture);
        if (SUCCEEDED(status)) {
            status = device->CreateShaderResourceView(texture, nullptr, view);
            texture->Release();
        }
    }
    if (result) *result = status;
    return status;
}
