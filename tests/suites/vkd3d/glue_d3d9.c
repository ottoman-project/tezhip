/* Tezhip's external test suites, X7 (tests/suites/README.md): the shader runner's backends for X7's
 * build. vkd3d's shader_runner.c (unmodified) runs, on Unix, its Metal, Vulkan and D3D12 backends; here the
 * Vulkan one's entry point runs the Direct3D 9 backend over Tezhip (runner_d3d9.c), and the others run
 * nothing. dxcompiler.h's interface IDs are defined weak, as glue.c does for X1. */
#include "vkd3d_windows.h"
#undef DEFINE_GUID
#define DEFINE_GUID(name, l, w1, w2, b1, b2, b3, b4, b5, b6, b7, b8) \
    const GUID name __attribute__((weak)) = { l, w1, w2, { b1, b2, b3, b4, b5, b6, b7, b8 } }
#include "dxcompiler.h"

void run_shader_tests_d3d9(void);
void run_shader_tests_vulkan(void *dxc_compiler) { (void)dxc_compiler; run_shader_tests_d3d9(); }
void run_shader_tests_metal(void *dxc_compiler) { (void)dxc_compiler; }
void run_shader_tests_d3d12(void *dxc_compiler) { (void)dxc_compiler; }
