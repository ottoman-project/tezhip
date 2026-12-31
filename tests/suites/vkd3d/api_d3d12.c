/* Tezhip's external test suites, X4 (tests/suites/README.md): vkd3d 2.1's D3D12 API tests
 * (tests/d3d12.c, unmodified) over Tezhip's D3D12 library.
 *
 * They are built in vkd3d's cross-test mode, which leaves vkd3d's own device for the system's
 * D3D12CreateDevice (here tezhip_suites_D3D12CreateDevice, d3d12_glue.c), but outside Windows, so
 * fence events are vkd3d-utils' (vkd3d_utils.h, which the cross-test header includes only outside
 * that mode, included here first with the definitions that header makes before its own), and the
 * DLL versions the tests print at the end are Windows' alone. The
 * runner selects one function a process (VKD3D_TEST_FILTER) by its exact name: vkd3d's filter takes
 * every function whose name contains it. Struct-returning methods are declared by value
 * (tests/suites/vkd3d/by_value.py), as Tezhip implements them. */
#define VK_NO_PROTOTYPES
#define COBJMACROS
#define CONST_VTABLE
#define INITGUID
#define WIDL_C_INLINE_WRAPPERS
#define VKD3D_UTILS_API_VERSION VKD3D_API_VERSION_1_2
#include "vkd3d_test.h"
#include "vkd3d_windows.h"
/* vkd3d-utils defines the interface IDs it names (blob.o); the tests' own definitions, which
 * INITGUID makes, are weak, so the library's are kept and the rest (DXGI's) come from here. */
#undef DEFINE_GUID
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
    const GUID name __attribute__((weak)) = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }
#include "vkd3d_utils.h"
/* vkd3d_utils.h makes D3D12CreateDevice vkd3d's own (D3D12CreateDeviceVKD3D). */
#undef D3D12CreateDevice
#define D3D12CreateDevice tezhip_suites_D3D12CreateDevice
HRESULT WINAPI tezhip_suites_D3D12CreateDevice(IUnknown *adapter, D3D_FEATURE_LEVEL level, REFIID iid, void **device);
/* Root signatures go to Tezhip's serializer and deserializers (d3d12_glue.c). */
#define D3D12SerializeRootSignature tezhip_suites_D3D12SerializeRootSignature
#define D3D12SerializeVersionedRootSignature tezhip_suites_D3D12SerializeVersionedRootSignature
#define D3D12CreateRootSignatureDeserializer tezhip_suites_D3D12CreateRootSignatureDeserializer
#define D3D12CreateVersionedRootSignatureDeserializer tezhip_suites_D3D12CreateVersionedRootSignatureDeserializer
HRESULT WINAPI tezhip_suites_D3D12SerializeRootSignature(const D3D12_ROOT_SIGNATURE_DESC *desc, D3D_ROOT_SIGNATURE_VERSION version,
        ID3DBlob **blob, ID3DBlob **error);
HRESULT WINAPI tezhip_suites_D3D12SerializeVersionedRootSignature(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *desc, ID3DBlob **blob,
        ID3DBlob **error);
HRESULT WINAPI tezhip_suites_D3D12CreateRootSignatureDeserializer(const void *data, SIZE_T size, REFIID iid, void **deserializer);
HRESULT WINAPI tezhip_suites_D3D12CreateVersionedRootSignatureDeserializer(const void *data, SIZE_T size, REFIID iid,
        void **deserializer);
#include "d3d12_crosstest.h"
#include <string.h>

static inline void tezhip_suites_run_test(const char *name, vkd3d_test_pfn test_pfn)
{
    const char *filter = vkd3d_test_state.test_name_filter;

    if (filter && strcmp(name, filter))
        return;
    vkd3d_test_debug("%s", name);
    test_pfn();
}
#undef run_test
#define run_test(test_pfn) tezhip_suites_run_test(#test_pfn, test_pfn)

static inline void print_dll_version(const char *file_name)
{
    (void)file_name;
}

#include "d3d12.c"
