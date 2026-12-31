/* Tezhip's external test suites, X1 (tests/suites/README.md): the shader runner's backends on this build.
 * vkd3d's shader_runner.c (unmodified) runs, on Unix, its Metal, Vulkan and D3D12 backends; here
 * the Vulkan one's entry point runs the D3D11 backend over Tezhip (runner_d3d11.c), and the Metal and
 * D3D12 ones run nothing. dxcompiler.h's interface IDs, which shader_runner.c names and a backend
 * built for Unix would define, are defined here, weak, as dxcompiler.h gives them, so the ones
 * vkd3d's libraries define too (IID_IUnknown) are theirs (dxc is not used: the suites compile HLSL
 * with vkd3d-shader alone). */
#include "vkd3d_windows.h"
#undef DEFINE_GUID
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
    const GUID name __attribute__((weak)) = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }
#include "dxcompiler.h"

void run_shader_tests_d3d11(void);
void run_shader_tests_vulkan(void *dxc_compiler) { (void)dxc_compiler; run_shader_tests_d3d11(); }
void run_shader_tests_metal(void *dxc_compiler) { (void)dxc_compiler; }
void run_shader_tests_d3d12(void *dxc_compiler) { (void)dxc_compiler; }
