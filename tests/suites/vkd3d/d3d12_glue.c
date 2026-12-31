/* Tezhip's external test suites, X4 and X5 (tests/suites/README.md): vkd3d's D3D12 tests over Tezhip.
 *
 * vkd3d's tests are built in its cross-test mode, which creates devices with D3D12CreateDevice;
 * they are compiled with that name changed to tezhip_suites_D3D12CreateDevice, defined here, which
 * calls Tezhip's (libtezhip_d3d12, opened by path: the vkd3d-utils archive the tests link for
 * D3DCompile and root signature serialization defines a D3D12CreateDevice of its own). Feature
 * level 11_0, which the tests ask for, maps to Tezhip's private level, as
 * the D3D11 suites' does. Fence events are vkd3d-utils' (vkd3d_create_event), which Tezhip signals
 * through vkd3d_signal_event (tezhip_d3d12_set_event_signal). Root signatures are serialized and
 * deserialized by Tezhip's exports too (tezhip_suites_D3D12SerializeRootSignature and the rest),
 * which the tests' names are changed to, as D3D12CreateDevice's is. */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vkd3d_windows.h"
#include "vkd3d_d3d12.h"
#include "vkd3d_utils.h"

#ifndef TEZHIP_SUITES_D3D12_LIBRARY
#error "TEZHIP_SUITES_D3D12_LIBRARY names libtezhip_d3d12.dylib"
#endif
#define TEZHIP_D3D12_FEATURE_LEVEL ((D3D_FEATURE_LEVEL)0x4b32)

typedef HRESULT (*create_device_fn)(IUnknown *, D3D_FEATURE_LEVEL, REFIID, void **);
typedef void (*set_event_signal_fn)(HRESULT (*)(HANDLE));

static void *tezhip(const char *name) {
    static void *library;
    if (!library && !(library = dlopen(TEZHIP_SUITES_D3D12_LIBRARY, RTLD_NOW | RTLD_LOCAL))) {
        fprintf(stderr, "tezhip-suites: %s\n", dlerror());
        exit(1);
    }
    void *symbol = dlsym(library, name);
    if (!symbol) {
        fprintf(stderr, "tezhip-suites: %s is missing from %s\n", name, TEZHIP_SUITES_D3D12_LIBRARY);
        exit(1);
    }
    return symbol;
}

HRESULT WINAPI tezhip_suites_D3D12CreateDevice(IUnknown *adapter, D3D_FEATURE_LEVEL level, REFIID iid, void **device) {
    static set_event_signal_fn set_event_signal;
    if (!set_event_signal) {
        set_event_signal = (set_event_signal_fn)tezhip("tezhip_d3d12_set_event_signal");
        set_event_signal(vkd3d_signal_event);
    }
    create_device_fn create = (create_device_fn)tezhip("D3D12CreateDevice");
    /* 11_0 for real on Metal and on host Vulkans that have it, else Tezhip's private level. */
    const char *target = getenv("TEZHIP_D3D12_TARGET");
    if (level == D3D_FEATURE_LEVEL_11_0 && target && strcmp(target, "metal") && FAILED(create(adapter, level, iid, NULL)))
        level = TEZHIP_D3D12_FEATURE_LEVEL;
    return create(adapter, level, iid, device);
}

typedef HRESULT (*serialize_fn)(const D3D12_ROOT_SIGNATURE_DESC *, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob **, ID3DBlob **);
typedef HRESULT (*serialize_versioned_fn)(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *, ID3DBlob **, ID3DBlob **);
typedef HRESULT (*deserializer_fn)(const void *, SIZE_T, REFIID, void **);

HRESULT WINAPI tezhip_suites_D3D12SerializeRootSignature(const D3D12_ROOT_SIGNATURE_DESC *desc, D3D_ROOT_SIGNATURE_VERSION version,
        ID3DBlob **blob, ID3DBlob **error) {
    return ((serialize_fn)tezhip("D3D12SerializeRootSignature"))(desc, version, blob, error);
}

HRESULT WINAPI tezhip_suites_D3D12SerializeVersionedRootSignature(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *desc, ID3DBlob **blob,
        ID3DBlob **error) {
    return ((serialize_versioned_fn)tezhip("D3D12SerializeVersionedRootSignature"))(desc, blob, error);
}

HRESULT WINAPI tezhip_suites_D3D12CreateRootSignatureDeserializer(const void *data, SIZE_T size, REFIID iid, void **deserializer) {
    return ((deserializer_fn)tezhip("D3D12CreateRootSignatureDeserializer"))(data, size, iid, deserializer);
}

HRESULT WINAPI tezhip_suites_D3D12CreateVersionedRootSignatureDeserializer(const void *data, SIZE_T size, REFIID iid, void **deserializer) {
    return ((deserializer_fn)tezhip("D3D12CreateVersionedRootSignatureDeserializer"))(data, size, iid, deserializer);
}
