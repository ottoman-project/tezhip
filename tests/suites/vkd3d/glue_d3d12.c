/* Tezhip's external test suites, X5 (tests/suites/README.md): vkd3d's shader_runner.c (unmodified)
 * runs, on Unix, its Metal, Vulkan and D3D12 backends; here only the D3D12 one runs, over Tezhip
 * (runner_d3d12.c), and the others run nothing. dxcompiler.h's interface IDs are defined weak, as
 * the X1 glue (glue.c) does. */
#include "vkd3d_windows.h"
#undef DEFINE_GUID
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
    const GUID name __attribute__((weak)) = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }
#include "dxcompiler.h"

void run_shader_tests_vulkan(void *dxc_compiler) { (void)dxc_compiler; }
void run_shader_tests_metal(void *dxc_compiler) { (void)dxc_compiler; }
