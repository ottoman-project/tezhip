/* Shader cache sessions (ID3D12Device9::CreateShaderCacheSession): sessions of one
 * identifier share its cache while one is open, its description the first session's, and another
 * version of it is refused (DXGI_ERROR_ALREADY_EXISTS); the last session's release frees it. A cache
 * evicts its oldest entries first when a store passes its bytes (keys counted) or its entries, and
 * finding an entry keeps nothing; a key and value larger than the cache is DXGI_ERROR_CACHE_FULL.
 * FindValue gives the size alone without a buffer, DXGI_ERROR_MORE_DATA (nothing written) for one
 * too small, and DXGI_ERROR_NOT_FOUND (the size untouched) for a key it lacks. */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#include <tezhip/d3d12.h>
#include <stdio.h>
#include <string.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

#define CACHE_FULL ((HRESULT)0x887a0034)
#define ALREADY_EXISTS ((HRESULT)0x887a0036)

static const GUID identifier = {0x5b1cd9e2, 0x7e4f, 0x4a0b, {0x9c, 0x31, 0x6a, 0x2e, 0x44, 0x17, 0xd8, 0x03}};

static HRESULT store(ID3D12ShaderCacheSession *s, char key, unsigned bytes) {
    char value[64];
    memset(value, key, sizeof value);
    return ID3D12ShaderCacheSession_StoreValue(s, &key, 1, value, bytes);
}

static HRESULT find(ID3D12ShaderCacheSession *s, char key) {
    UINT size = 0;
    return ID3D12ShaderCacheSession_FindValue(s, &key, 1, NULL, &size);
}

int main(void) {
    ID3D12Device *d = NULL;
    EXPECT(D3D12CreateDevice(NULL, TEZHIP_D3D12_FEATURE_LEVEL, &IID_ID3D12Device, (void **)&d) == S_OK);
    ID3D12Device9 *device = NULL;
    EXPECT(ID3D12Device_QueryInterface(d, &IID_ID3D12Device9, (void **)&device) == S_OK);

    // 100 bytes: three 33-byte entries (1-byte key, 32-byte value) fit, a fourth evicts the oldest.
    D3D12_SHADER_CACHE_SESSION_DESC desc;
    memset(&desc, 0, sizeof desc);
    desc.Identifier = identifier;
    desc.Mode = D3D12_SHADER_CACHE_MODE_MEMORY;
    desc.MaximumInMemoryCacheSizeBytes = 100;
    desc.Version = 7;
    ID3D12ShaderCacheSession *a = NULL, *b = NULL, *c = NULL;
    EXPECT(ID3D12Device9_CreateShaderCacheSession(device, &desc, &IID_ID3D12ShaderCacheSession, (void **)&a) == S_OK);
    D3D12_SHADER_CACHE_SESSION_DESC got = ID3D12ShaderCacheSession_GetDesc(a);
    EXPECT(got.MaximumInMemoryCacheSizeBytes == 100 && got.MaximumInMemoryCacheEntries == 128 && got.Version == 7);

    // A second session of the identifier shares the cache and its description; another version is
    // refused while one is open.
    D3D12_SHADER_CACHE_SESSION_DESC other = desc;
    other.MaximumInMemoryCacheSizeBytes = 4096;
    EXPECT(ID3D12Device9_CreateShaderCacheSession(device, &other, &IID_ID3D12ShaderCacheSession, (void **)&b) == S_OK);
    EXPECT(b != a && ID3D12ShaderCacheSession_GetDesc(b).MaximumInMemoryCacheSizeBytes == 100);
    other.Version = 8;
    c = (ID3D12ShaderCacheSession *)0x1;
    EXPECT(ID3D12Device9_CreateShaderCacheSession(device, &other, &IID_ID3D12ShaderCacheSession, (void **)&c) == ALREADY_EXISTS && !c);

    EXPECT(store(a, 'x', 32) == S_OK);
    EXPECT(find(b, 'x') == S_OK);
    EXPECT(store(b, 'x', 16) == ALREADY_EXISTS);
    EXPECT(store(a, 'y', 32) == S_OK);
    EXPECT(store(a, 'z', 32) == S_OK);
    // Found just before, 'x' is still the oldest: 'w' evicts it.
    EXPECT(find(a, 'x') == S_OK);
    EXPECT(store(a, 'w', 32) == S_OK);
    EXPECT(find(a, 'x') == DXGI_ERROR_NOT_FOUND && find(b, 'y') == S_OK && find(a, 'z') == S_OK && find(a, 'w') == S_OK);
    // Keys count: a 40-byte key with a 26-byte value evicts two entries (66 bytes and 33 fit).
    char key[40];
    memset(key, 'k', sizeof key);
    char value[26] = {0};
    EXPECT(ID3D12ShaderCacheSession_StoreValue(a, key, sizeof key, value, sizeof value) == S_OK);
    EXPECT(find(a, 'y') == DXGI_ERROR_NOT_FOUND && find(a, 'z') == DXGI_ERROR_NOT_FOUND && find(a, 'w') == S_OK);
    // Larger than the cache: refused, nothing evicted.
    char big[128] = {0};
    EXPECT(ID3D12ShaderCacheSession_StoreValue(a, "b", 1, big, sizeof big) == CACHE_FULL);
    EXPECT(find(a, 'w') == S_OK);

    // FindValue's sizes.
    char out[64];
    memset(out, '!', sizeof out);
    char w = 'w';
    UINT size = 0;
    EXPECT(ID3D12ShaderCacheSession_FindValue(a, &w, 1, NULL, &size) == S_OK && size == 32);
    size = 31;
    EXPECT(ID3D12ShaderCacheSession_FindValue(a, &w, 1, out, &size) == DXGI_ERROR_MORE_DATA && size == 32 && out[0] == '!');
    size = sizeof out;
    EXPECT(ID3D12ShaderCacheSession_FindValue(a, &w, 1, out, &size) == S_OK && size == 32 && out[0] == 'w' && out[31] == 'w' &&
           out[32] == '!');
    size = 0x1234;
    char q = 'q';
    EXPECT(ID3D12ShaderCacheSession_FindValue(a, &q, 1, out, &size) == DXGI_ERROR_NOT_FOUND && size == 0x1234);
    EXPECT(ID3D12ShaderCacheSession_FindValue(a, &w, 1, out, NULL) == E_INVALIDARG);
    EXPECT(ID3D12ShaderCacheSession_StoreValue(a, &w, 0, out, 1) == E_INVALIDARG);

    // The last session's release frees the cache: the other version opens, empty.
    ID3D12ShaderCacheSession_Release(a);
    EXPECT(find(b, 'w') == S_OK);
    ID3D12ShaderCacheSession_Release(b);
    EXPECT(ID3D12Device9_CreateShaderCacheSession(device, &other, &IID_ID3D12ShaderCacheSession, (void **)&c) == S_OK);
    EXPECT(find(c, 'w') == DXGI_ERROR_NOT_FOUND && ID3D12ShaderCacheSession_GetDesc(c).Version == 8);
    ID3D12ShaderCacheSession_Release(c);

    // An entry limit evicts as bytes do.
    desc.MaximumInMemoryCacheSizeBytes = 0;
    desc.MaximumInMemoryCacheEntries = 2;
    desc.Version = 1;
    EXPECT(ID3D12Device9_CreateShaderCacheSession(device, &desc, &IID_ID3D12ShaderCacheSession, (void **)&a) == S_OK);
    EXPECT(store(a, '1', 8) == S_OK && store(a, '2', 8) == S_OK && store(a, '3', 8) == S_OK);
    EXPECT(find(a, '1') == DXGI_ERROR_NOT_FOUND && find(a, '2') == S_OK && find(a, '3') == S_OK);
    ID3D12ShaderCacheSession_Release(a);

    // Invalid descriptions leave the output alone; a valid one without an output is S_FALSE.
    desc.Mode = 2;
    a = (ID3D12ShaderCacheSession *)0x1;
    EXPECT(ID3D12Device9_CreateShaderCacheSession(device, &desc, &IID_ID3D12ShaderCacheSession, (void **)&a) == E_INVALIDARG &&
           a == (ID3D12ShaderCacheSession *)0x1);
    desc.Mode = D3D12_SHADER_CACHE_MODE_DISK;
    EXPECT(ID3D12Device9_CreateShaderCacheSession(device, &desc, &IID_ID3D12ShaderCacheSession, NULL) == S_FALSE);

    ID3D12Device9_Release(device);
    EXPECT(ID3D12Device_Release(d) == 0);
    return 0;
}
