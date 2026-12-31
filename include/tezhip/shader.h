#ifndef TEZHIP_SHADER_H
#define TEZHIP_SHADER_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum tezhip_shader_input { TEZHIP_SPIRV = 1, TEZHIP_DXBC = 2, TEZHIP_DXIL = 3 };
enum tezhip_shader_target { TEZHIP_MSL = 1, TEZHIP_VULKAN_SPIRV = 2 };
enum tezhip_shader_status { TEZHIP_OK, TEZHIP_INVALID_ARGUMENT, TEZHIP_DECODE_ERROR,
    TEZHIP_UNSUPPORTED_SHADER, TEZHIP_OUTPUT_TOO_SMALL, TEZHIP_TARGET_ERROR };
/* Input and output are borrowed for this call. The required output size is
 * returned on success and OUTPUT_TOO_SMALL. MSL is UTF-8 without a terminator.
 * This entry point accepts up to 2 MiB of DXIL or 1 MiB of DXBC or SPIR-V. */
int32_t tezhip_compile_shader_v1(uint32_t input_format, uint32_t target,
    const uint8_t *bytes, intptr_t count, uint8_t *output, intptr_t capacity, intptr_t *size);
enum tezhip_shader_stage { TEZHIP_VERTEX = 1, TEZHIP_FRAGMENT = 2 };
/* Checks the requested stage and calls receive once on success. The callback
 * borrows the output for its duration and its return value is propagated. */
int32_t tezhip_emit_stage_v1(uint32_t input_format, uint32_t target, uint32_t stage,
    const uint8_t *bytes, intptr_t count, void *owner, int32_t (*receive)(void *, const uint8_t *, intptr_t));
struct tezhip_stage_binding { uint32_t set, binding; };
/* D3D input format 0 detects DXBC or DXIL. Each user vertex input is
 * reported by semantic name and shader register. The final callback borrows
 * the translated code and resource bindings for the duration of the call. */
int32_t tezhip_emit_d3d_stage_v1(uint32_t input_format, uint32_t target, uint32_t stage,
    const uint8_t *bytes, intptr_t count, void *owner,
    int32_t (*input)(void *, const uint8_t *name, intptr_t length, uint32_t index, uint32_t location, uint32_t component_type),
    int32_t (*receive)(void *, const uint8_t *, intptr_t, const struct tezhip_stage_binding *, intptr_t));
/* Reads an ISGN or ISG1 signature, including standalone signature blobs. */
int32_t tezhip_visit_vertex_inputs_v1(const uint8_t *,intptr_t,void *,
    int32_t (*)(void *,const uint8_t *,intptr_t,uint32_t,uint32_t,uint32_t));
#ifdef __cplusplus
}
#endif
#endif
