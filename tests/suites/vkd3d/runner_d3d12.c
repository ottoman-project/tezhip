/* Tezhip's external test suites, X5 (tests/suites/README.md): vkd3d 2.1's D3D12 shader runner backend
 * (tests/shader_runner_d3d12.c, unmodified) over Tezhip's D3D12 library, as X4 builds vkd3d's API
 * tests (api_d3d12.c): cross-test mode outside Windows, vkd3d-utils' events, Tezhip's
 * D3D12CreateDevice (d3d12_glue.c), struct-returning methods by value, weak interface IDs. The
 * test framework's definitions are shader_runner.c's (VKD3D_TEST_NO_DEFS). */
#define VK_NO_PROTOTYPES
#define COBJMACROS
#define CONST_VTABLE
#define INITGUID
#define WIDL_C_INLINE_WRAPPERS
#define VKD3D_TEST_NO_DEFS
#define VKD3D_UTILS_API_VERSION VKD3D_API_VERSION_1_2
#include "config.h"
#include "vkd3d_test.h"
#include "vkd3d_windows.h"
#undef DEFINE_GUID
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
    const GUID name __attribute__((weak)) = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }
#include "vkd3d_utils.h"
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

#include "shader_runner_d3d12.c"
