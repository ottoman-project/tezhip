/* d3d10.dll's own functions (src/d3d10), through libtezhip_d3d10:
 * - D3D10CreateBlob: a zeroed buffer of the size asked, an empty one too; D3DERR_INVALIDCALL without an output;
 * - the signature blobs: DXBC containers of a vertex shader's ISGN, OSGN or both, the chunks byte for byte, which
 *   CreateInputLayout takes as the shader (so their checksum holds); E_FAIL for bytes that are no container;
 * - shader profiles: Shader Model 4.0's for no device and a device at 10_0, 4.1's for one at 10_1;
 * - state blocks: the mask functions, and a block that captures and applies the state its mask names, holding the
 *   objects it captured, leaving the rest alone, and releasing them on ReleaseAllDeviceObjects;
 * - Shader Model 5 refused by a Direct3D 10 device and by reflection, which take Shader Model 4 alone;
 * - reflection: tests/d3d10/reflect.hlsl's
 *   description, constant buffer, variables, structure type and default value; then 20,000 corrupted copies of
 *   it through D3D10ReflectShader (every buffer, variable, type and parameter of each reflection walked) and the
 *   signature functions, none of which may crash (Wine's reflection.c, in X13, checks what reflection answers). */
#include <tezhip/d3d10.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

static const char *directory = "tests/d3d11";
static void *load(const char *name, size_t *size) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/geometry.%s.dxbc", directory, name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *bytes = malloc(*size);
    if (fread(bytes, 1, *size, f) != *size) { free(bytes); bytes = NULL; }
    fclose(f);
    return bytes;
}

static ULONG refs(IUnknown *u) { u->lpVtbl->AddRef(u); return u->lpVtbl->Release(u); }

static void *load_file(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *bytes = malloc(*size);
    if (fread(bytes, 1, *size, f) != *size) { free(bytes); bytes = NULL; }
    fclose(f);
    return bytes;
}

/* Walks a type and its members (at most `depth` deep), reading every description and name. */
static unsigned walk_type(ID3D10ShaderReflectionType *type, int depth) {
    D3D10_SHADER_TYPE_DESC desc;
    if (!type || depth > 70 || FAILED(type->lpVtbl->GetDesc(type, &desc))) return 0;
    unsigned seen = 1;
    for (UINT m = 0; m < desc.Members && m < 64; ++m) {
        const char *name = type->lpVtbl->GetMemberTypeName(type, m);
        if (name) seen += (unsigned)strlen(name) & 1;
        seen += walk_type(type->lpVtbl->GetMemberTypeByIndex(type, m), depth + 1);
    }
    return seen;
}

/* Reflects `size` bytes and walks what comes back; the count of what it read. */
static unsigned reflect_all(const void *bytes, size_t size) {
    ID3D10ShaderReflection *reflection = NULL;
    if (FAILED(D3D10ReflectShader(bytes, size, &reflection))) return 0;
    D3D10_SHADER_DESC desc;
    unsigned seen = 1;
    reflection->lpVtbl->GetDesc(reflection, &desc);
    if (desc.Creator) seen += (unsigned)strlen(desc.Creator) & 1;
    for (UINT c = 0; c < desc.ConstantBuffers; ++c) {
        ID3D10ShaderReflectionConstantBuffer *buffer = reflection->lpVtbl->GetConstantBufferByIndex(reflection, c);
        D3D10_SHADER_BUFFER_DESC buffer_desc;
        if (FAILED(buffer->lpVtbl->GetDesc(buffer, &buffer_desc))) continue;
        seen += (unsigned)strlen(buffer_desc.Name) & 1;
        for (UINT v = 0; v < buffer_desc.Variables; ++v) {
            ID3D10ShaderReflectionVariable *variable = buffer->lpVtbl->GetVariableByIndex(buffer, v);
            D3D10_SHADER_VARIABLE_DESC variable_desc;
            if (SUCCEEDED(variable->lpVtbl->GetDesc(variable, &variable_desc))) {
                seen += (unsigned)strlen(variable_desc.Name) & 1;
                if (variable_desc.DefaultValue && variable_desc.Size) seen += ((const unsigned char *)variable_desc.DefaultValue)[variable_desc.Size - 1] & 1;
            }
            seen += walk_type(variable->lpVtbl->GetType(variable), 0);
        }
    }
    for (UINT b = 0; b < desc.BoundResources; ++b) {
        D3D10_SHADER_INPUT_BIND_DESC bind;
        if (SUCCEEDED(reflection->lpVtbl->GetResourceBindingDesc(reflection, b, &bind))) seen += (unsigned)strlen(bind.Name) & 1;
    }
    for (UINT p = 0; p < desc.InputParameters + desc.OutputParameters; ++p) {
        D3D10_SIGNATURE_PARAMETER_DESC parameter;
        HRESULT hr = p < desc.InputParameters ? reflection->lpVtbl->GetInputParameterDesc(reflection, p, &parameter)
                                              : reflection->lpVtbl->GetOutputParameterDesc(reflection, p - desc.InputParameters, &parameter);
        if (SUCCEEDED(hr)) seen += (unsigned)strlen(parameter.SemanticName) & 1;
    }
    reflection->lpVtbl->Release(reflection);
    return seen;
}
static unsigned int word(const void *bytes, size_t at) { unsigned int w; memcpy(&w, (const char *)bytes + at, 4); return w; }

/* A chunk's data and size in a DXBC container, or NULL. */
static const char *chunk(const void *container, unsigned int tag, unsigned int *size) {
    unsigned int count = word(container, 28);
    for (unsigned int k = 0; k < count; ++k) {
        unsigned int at = word(container, 32 + 4 * k);
        if (word(container, at) == tag) {
            *size = word(container, at + 4);
            return (const char *)container + at + 8;
        }
    }
    return NULL;
}

static ID3D10Device *make_device(int level10_1) {
    if (level10_1) {
        ID3D10Device1 *device = NULL;
        if (FAILED(D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, TEZHIP_D3D10_CREATE_DEVICE_PRIVATE, D3D10_FEATURE_LEVEL_10_1,
                D3D10_1_SDK_VERSION, &device))) return NULL;
        return (ID3D10Device *)device;
    }
    ID3D10Device *device = NULL;
    if (FAILED(D3D10CreateDevice(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, TEZHIP_D3D10_CREATE_DEVICE_PRIVATE, D3D10_SDK_VERSION, &device)))
        return NULL;
    return device;
}

int main(int argc, char **argv) {
    if (argc > 1) directory = argv[1];

    /* Blobs. */
    ID3D10Blob *blob = NULL, *again = NULL;
    EXPECT(D3D10CreateBlob(16, &blob) == S_OK && blob);
    EXPECT(blob->lpVtbl->GetBufferSize(blob) == 16);
    const unsigned char *data = blob->lpVtbl->GetBufferPointer(blob);
    EXPECT(data && !data[0] && !data[15]);
    EXPECT(blob->lpVtbl->QueryInterface(blob, &IID_ID3D10Blob, (void **)&again) == S_OK && again == blob);
    again->lpVtbl->Release(again);
    EXPECT(blob->lpVtbl->Release(blob) == 0);
    EXPECT(D3D10CreateBlob(0, &blob) == S_OK && blob->lpVtbl->GetBufferSize(blob) == 0);
    blob->lpVtbl->Release(blob);
    EXPECT(D3D10CreateBlob(4, NULL) == (HRESULT)0x8876086c);

    /* Signatures. */
    size_t vs_size = 0;
    void *vs = load("vs_main", &vs_size);
    EXPECT(vs);
    unsigned int isgn_size = 0, osgn_size = 0, size = 0;
    const char *isgn = chunk(vs, 0x4e475349, &isgn_size), *osgn = chunk(vs, 0x4e47534f, &osgn_size);
    EXPECT(isgn && osgn);
    ID3D10Blob *inputs = NULL, *outputs = NULL, *both = NULL;
    EXPECT(D3D10GetInputSignatureBlob(vs, vs_size, &inputs) == S_OK);
    const void *bytes = inputs->lpVtbl->GetBufferPointer(inputs);
    EXPECT(word(bytes, 0) == 0x43425844 && word(bytes, 20) == 1 && word(bytes, 24) == inputs->lpVtbl->GetBufferSize(inputs) &&
           word(bytes, 28) == 1);
    const char *got = chunk(bytes, 0x4e475349, &size);
    EXPECT(got && size == isgn_size && !memcmp(got, isgn, size));
    EXPECT(D3D10GetOutputSignatureBlob(vs, vs_size, &outputs) == S_OK);
    bytes = outputs->lpVtbl->GetBufferPointer(outputs);
    EXPECT(word(bytes, 28) == 1 && !chunk(bytes, 0x4e475349, &size));
    got = chunk(bytes, 0x4e47534f, &size);
    EXPECT(got && size == osgn_size && !memcmp(got, osgn, size));
    EXPECT(D3D10GetInputAndOutputSignatureBlob(vs, vs_size, &both) == S_OK);
    bytes = both->lpVtbl->GetBufferPointer(both);
    EXPECT(word(bytes, 28) == 2 && chunk(bytes, 0x4e475349, &size) && chunk(bytes, 0x4e47534f, &size));
    static const unsigned char junk[64] = {'D', 'X', 'B', 'C'};
    ID3D10Blob *none = (ID3D10Blob *)1;
    EXPECT(D3D10GetInputSignatureBlob(junk, sizeof(junk), &none) == E_FAIL && !none);
    EXPECT(D3D10GetInputSignatureBlob(NULL, 0, &none) == (HRESULT)0x8876086c);

    ID3D10Device *device = make_device(0);
    EXPECT(device);
    D3D10_INPUT_ELEMENT_DESC element = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D10_INPUT_PER_VERTEX_DATA, 0};
    ID3D10InputLayout *layout = NULL;
    EXPECT(device->lpVtbl->CreateInputLayout(device, &element, 1, inputs->lpVtbl->GetBufferPointer(inputs),
        inputs->lpVtbl->GetBufferSize(inputs), &layout) == S_OK && layout);
    layout->lpVtbl->Release(layout);
    both->lpVtbl->Release(both);
    outputs->lpVtbl->Release(outputs);
    inputs->lpVtbl->Release(inputs);

    /* Profiles. */
    ID3D10Device *device1 = make_device(1);
    EXPECT(device1);
    EXPECT(!strcmp(D3D10GetVertexShaderProfile(NULL), "vs_4_0") && !strcmp(D3D10GetPixelShaderProfile(NULL), "ps_4_0"));
    EXPECT(!strcmp(D3D10GetVertexShaderProfile(device), "vs_4_0") && !strcmp(D3D10GetGeometryShaderProfile(device), "gs_4_0"));
    EXPECT(!strcmp(D3D10GetVertexShaderProfile(device1), "vs_4_1") && !strcmp(D3D10GetGeometryShaderProfile(device1), "gs_4_1") &&
           !strcmp(D3D10GetPixelShaderProfile(device1), "ps_4_1"));
    device1->lpVtbl->Release(device1);

    /* Masks. */
    D3D10_STATE_BLOCK_MASK mask, other, result;
    EXPECT(D3D10StateBlockMaskDisableAll(&mask) == S_OK);
    EXPECT(D3D10StateBlockMaskEnableCapture(&mask, D3D10_DST_PS_SAMPLERS, 2, 2) == S_OK && mask.PSSamplers[0] == 0x0c);
    EXPECT(D3D10StateBlockMaskEnableCapture(&mask, D3D10_DST_PS_SAMPLERS, 15, 2) == E_INVALIDARG);
    EXPECT(D3D10StateBlockMaskEnableCapture(&mask, (D3D10_DEVICE_STATE_TYPES)25, 0, 1) == E_INVALIDARG);
    EXPECT(D3D10StateBlockMaskEnableCapture(&mask, D3D10_DST_VS, 0, 1) == S_OK && mask.VS == 1);
    EXPECT(D3D10StateBlockMaskEnableCapture(&mask, D3D10_DST_OM_BLEND_STATE, 0, 1) == S_OK && mask.OMBlendState == 1);
    EXPECT(D3D10StateBlockMaskEnableCapture(&mask, D3D10_DST_RS_VIEWPORTS, 0, 1) == S_OK && mask.RSViewports == 1);
    EXPECT(D3D10StateBlockMaskEnableCapture(&mask, D3D10_DST_IA_VERTEX_BUFFERS, 9, 1) == S_OK && mask.IAVertexBuffers[1] == 2);
    EXPECT(D3D10StateBlockMaskGetSetting(&mask, D3D10_DST_PS_SAMPLERS, 3) == 8 && !D3D10StateBlockMaskGetSetting(&mask, D3D10_DST_PS_SAMPLERS, 4));
    EXPECT(D3D10StateBlockMaskGetSetting(&mask, D3D10_DST_PREDICATION, 0) == 0);
    EXPECT(D3D10StateBlockMaskEnableAll(&other) == S_OK && other.Predication == 0xff && other.PSShaderResources[15] == 0xff);
    EXPECT(D3D10StateBlockMaskIntersect(&mask, &other, &result) == S_OK && !memcmp(&result, &mask, sizeof(mask)));
    EXPECT(D3D10StateBlockMaskDifference(&mask, &other, &result) == S_OK && result.PSSamplers[0] == 0xf3 && result.Predication == 0xff);
    EXPECT(D3D10StateBlockMaskUnion(&mask, NULL, &result) == E_INVALIDARG);

    /* A block of the vertex shader, pixel samplers 2 and 3, the blend state, viewports and vertex buffer 9. */
    ID3D10StateBlock *block = NULL;
    EXPECT(D3D10CreateStateBlock(NULL, &mask, &block) == E_INVALIDARG && !block);
    ULONG device_refs = refs((IUnknown *)device);
    EXPECT(D3D10CreateStateBlock(device, &mask, &block) == S_OK && block);
    EXPECT(refs((IUnknown *)device) == device_refs + 1);
    ID3D10Device *owner = NULL;
    EXPECT(block->lpVtbl->GetDevice(block, &owner) == S_OK && owner == device);
    owner->lpVtbl->Release(owner);

    ID3D10VertexShader *shader = NULL;
    EXPECT(device->lpVtbl->CreateVertexShader(device, vs, vs_size, &shader) == S_OK);
    D3D10_SAMPLER_DESC sampler_desc;
    memset(&sampler_desc, 0, sizeof(sampler_desc));
    sampler_desc.Filter = D3D10_FILTER_MIN_MAG_MIP_POINT;
    sampler_desc.AddressU = sampler_desc.AddressV = sampler_desc.AddressW = D3D10_TEXTURE_ADDRESS_CLAMP;
    sampler_desc.MaxLOD = 1000.0f;
    ID3D10SamplerState *sampler = NULL, *sampler2 = NULL;
    EXPECT(device->lpVtbl->CreateSamplerState(device, &sampler_desc, &sampler) == S_OK);
    sampler_desc.AddressU = D3D10_TEXTURE_ADDRESS_WRAP;
    EXPECT(device->lpVtbl->CreateSamplerState(device, &sampler_desc, &sampler2) == S_OK);
    D3D10_BUFFER_DESC buffer_desc = {64, D3D10_USAGE_DEFAULT, D3D10_BIND_VERTEX_BUFFER, 0, 0};
    ID3D10Buffer *buffer = NULL;
    EXPECT(device->lpVtbl->CreateBuffer(device, &buffer_desc, NULL, &buffer) == S_OK);

    ID3D10SamplerState *samplers[4] = {sampler, sampler, sampler, sampler};
    const float factor[4] = {0.25f, 0.5f, 0.75f, 1.0f};
    D3D10_VIEWPORT viewports[2] = {{1, 2, 30, 40, 0.0f, 1.0f}, {5, 6, 70, 80, 0.5f, 1.0f}};
    UINT stride = 12, offset = 4;
    device->lpVtbl->VSSetShader(device, shader);
    device->lpVtbl->PSSetSamplers(device, 1, 4, samplers);
    device->lpVtbl->OMSetBlendState(device, NULL, factor, 0x0f);
    device->lpVtbl->RSSetViewports(device, 2, viewports);
    device->lpVtbl->IASetVertexBuffers(device, 9, 1, &buffer, &stride, &offset);
    device->lpVtbl->IASetPrimitiveTopology(device, D3D10_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ULONG shader_refs = refs((IUnknown *)shader), buffer_refs = refs((IUnknown *)buffer);
    EXPECT(block->lpVtbl->Capture(block) == S_OK);
    EXPECT(refs((IUnknown *)shader) == shader_refs + 1 && refs((IUnknown *)buffer) == buffer_refs + 1);

    /* Changed after the capture, then applied: what the mask names comes back; samplers 1 and 4 and the topology
     * (not in the mask) keep their new values. */
    ID3D10SamplerState *samplers2[4] = {sampler2, sampler2, sampler2, sampler2};
    const float factor2[4] = {0, 0, 0, 0};
    D3D10_VIEWPORT viewport2 = {0, 0, 8, 8, 0.0f, 1.0f};
    device->lpVtbl->VSSetShader(device, NULL);
    device->lpVtbl->PSSetSamplers(device, 1, 4, samplers2);
    device->lpVtbl->OMSetBlendState(device, NULL, factor2, 0xff);
    device->lpVtbl->RSSetViewports(device, 1, &viewport2);
    device->lpVtbl->IASetVertexBuffers(device, 9, 1, (ID3D10Buffer *const[]){NULL}, &stride, &offset);
    device->lpVtbl->IASetPrimitiveTopology(device, D3D10_PRIMITIVE_TOPOLOGY_LINELIST);
    EXPECT(block->lpVtbl->Apply(block) == S_OK);

    ID3D10VertexShader *got_shader = NULL;
    device->lpVtbl->VSGetShader(device, &got_shader);
    EXPECT(got_shader == shader);
    got_shader->lpVtbl->Release(got_shader);
    ID3D10SamplerState *got_samplers[4] = {NULL};
    device->lpVtbl->PSGetSamplers(device, 1, 4, got_samplers);
    EXPECT(got_samplers[0] == sampler2 && got_samplers[1] == sampler && got_samplers[2] == sampler && got_samplers[3] == sampler2);
    for (int i = 0; i < 4; ++i) got_samplers[i]->lpVtbl->Release(got_samplers[i]);
    float got_factor[4] = {0};
    UINT got_mask = 0;
    device->lpVtbl->OMGetBlendState(device, NULL, got_factor, &got_mask);
    EXPECT(got_factor[0] == 0.25f && got_factor[3] == 1.0f && got_mask == 0x0f);
    D3D10_VIEWPORT got_viewports[16];
    UINT viewport_count = 16;
    device->lpVtbl->RSGetViewports(device, &viewport_count, got_viewports);
    EXPECT(viewport_count == 2 && got_viewports[1].TopLeftX == 5 && got_viewports[1].Height == 80 && got_viewports[1].MinDepth == 0.5f);
    ID3D10Buffer *got_buffer = NULL;
    UINT got_stride = 0, got_offset = 0;
    device->lpVtbl->IAGetVertexBuffers(device, 9, 1, &got_buffer, &got_stride, &got_offset);
    EXPECT(got_buffer == buffer && got_stride == 12 && got_offset == 4);
    got_buffer->lpVtbl->Release(got_buffer);
    D3D10_PRIMITIVE_TOPOLOGY topology = D3D10_PRIMITIVE_TOPOLOGY_UNDEFINED;
    device->lpVtbl->IAGetPrimitiveTopology(device, &topology);
    EXPECT(topology == D3D10_PRIMITIVE_TOPOLOGY_LINELIST);

    /* Released objects: applied as unbound. */
    EXPECT(block->lpVtbl->ReleaseAllDeviceObjects(block) == S_OK);
    EXPECT(refs((IUnknown *)shader) == shader_refs && refs((IUnknown *)buffer) == buffer_refs);
    EXPECT(block->lpVtbl->Apply(block) == S_OK);
    device->lpVtbl->VSGetShader(device, &got_shader);
    EXPECT(!got_shader);

    EXPECT(block->lpVtbl->Capture(block) == S_OK);
    EXPECT(block->lpVtbl->Release(block) == 0);
    buffer->lpVtbl->Release(buffer);
    sampler2->lpVtbl->Release(sampler2);
    sampler->lpVtbl->Release(sampler);
    shader->lpVtbl->Release(shader);
    device->lpVtbl->ClearState(device);
    /* The block's reference on the device went with it (its children's references, with them). */
    EXPECT(refs((IUnknown *)device) == device_refs);
    EXPECT(device->lpVtbl->Release(device) == 0);
    /* Reflection: Shader Model 4 alone; tests/d3d10/reflect.hlsl's vertex shader, then corrupted copies of it. */
    ID3D10ShaderReflection *reflection = (ID3D10ShaderReflection *)1;
    void *none_reflection = NULL;
    size_t sm5_size = 0;
    void *sm5 = load_file("tests/d3d11/geometry.vs_main.dxbc", &sm5_size);
    EXPECT(sm5);
    EXPECT(D3D10ReflectShader(sm5, sm5_size, &reflection) == E_INVALIDARG && !reflection);
    /* A Direct3D 10 device takes Shader Model 4 alone. */
    ID3D10VertexShader *refused = (ID3D10VertexShader *)1;
    ID3D10Device *device10 = make_device(1);
    EXPECT(device10);
    EXPECT(device10->lpVtbl->CreateVertexShader(device10, sm5, sm5_size, &refused) == E_INVALIDARG && !refused);
    EXPECT(device10->lpVtbl->Release(device10) == 0);
    free(sm5);
    EXPECT(D3D10ReflectShader(junk, sizeof(junk), &reflection) == E_INVALIDARG && !reflection);
    free(vs);
    vs = load_file("tests/d3d10/reflect.vs_main.dxbc", &vs_size);
    EXPECT(vs);
    EXPECT(D3D10ReflectShader(vs, vs_size, &reflection) == S_OK && reflection);
    D3D10_SHADER_DESC shader_desc;
    EXPECT(reflection->lpVtbl->GetDesc(reflection, NULL) == E_FAIL);
    EXPECT(reflection->lpVtbl->GetDesc(reflection, &shader_desc) == S_OK);
    EXPECT(shader_desc.Version == 0x10040 && shader_desc.Creator && shader_desc.ConstantBuffers == 1 && shader_desc.BoundResources == 1);
    EXPECT(shader_desc.InputParameters == 2 && shader_desc.OutputParameters == 2 && shader_desc.InstructionCount > 0);
    D3D10_SIGNATURE_PARAMETER_DESC parameter;
    EXPECT(reflection->lpVtbl->GetInputParameterDesc(reflection, 1, &parameter) == S_OK && !strcmp(parameter.SemanticName, "TEXCOORD") &&
           parameter.Register == 1 && parameter.Mask == 0x3);
    EXPECT(reflection->lpVtbl->GetOutputParameterDesc(reflection, 0, &parameter) == S_OK && parameter.SystemValueType == D3D10_NAME_POSITION);
    EXPECT(reflection->lpVtbl->GetInputParameterDesc(reflection, 2, &parameter) == E_INVALIDARG);
    D3D10_SHADER_INPUT_BIND_DESC bind;
    EXPECT(reflection->lpVtbl->GetResourceBindingDesc(reflection, 0, &bind) == S_OK && !strcmp(bind.Name, "frame") &&
           bind.Type == D3D10_SIT_CBUFFER && bind.BindPoint == 0 && bind.BindCount == 1);
    EXPECT(reflection->lpVtbl->QueryInterface(reflection, &IID_ID3D10ShaderReflection1, &none_reflection) == E_NOINTERFACE && !none_reflection);
    ID3D10ShaderReflectionConstantBuffer *frame = reflection->lpVtbl->GetConstantBufferByName(reflection, "frame");
    D3D10_SHADER_BUFFER_DESC frame_desc;
    EXPECT(frame == reflection->lpVtbl->GetConstantBufferByIndex(reflection, 0));
    EXPECT(frame->lpVtbl->GetDesc(frame, &frame_desc) == S_OK && frame_desc.Variables == 3 && frame_desc.Size >= 112);
    ID3D10ShaderReflectionVariable *lights = frame->lpVtbl->GetVariableByName(frame, "lights");
    D3D10_SHADER_VARIABLE_DESC variable_desc;
    EXPECT(lights->lpVtbl->GetDesc(lights, &variable_desc) == S_OK && variable_desc.StartOffset == 64 && !variable_desc.DefaultValue);
    ID3D10ShaderReflectionType *light = lights->lpVtbl->GetType(lights);
    D3D10_SHADER_TYPE_DESC type_desc;
    EXPECT(light->lpVtbl->GetDesc(light, &type_desc) == S_OK && type_desc.Class == D3D10_SVC_STRUCT && type_desc.Elements == 2 &&
           type_desc.Members == 2);
    EXPECT(!strcmp(light->lpVtbl->GetMemberTypeName(light, 1), "strength") && !light->lpVtbl->GetMemberTypeName(light, 2));
    ID3D10ShaderReflectionType *strength = light->lpVtbl->GetMemberTypeByName(light, "strength");
    EXPECT(strength == light->lpVtbl->GetMemberTypeByIndex(light, 1));
    EXPECT(strength->lpVtbl->GetDesc(strength, &type_desc) == S_OK && type_desc.Offset == 12 && type_desc.Class == D3D10_SVC_SCALAR &&
           type_desc.Type == D3D10_SVT_FLOAT);
    ID3D10ShaderReflectionType *nothing = light->lpVtbl->GetMemberTypeByName(light, "colour");
    EXPECT(nothing != strength && nothing->lpVtbl->GetDesc(nothing, &type_desc) == E_FAIL &&
           !strcmp(nothing->lpVtbl->GetMemberTypeName(nothing, 0), "$Invalid"));
    ID3D10ShaderReflectionVariable *scale = frame->lpVtbl->GetVariableByIndex(frame, 2);
    EXPECT(scale->lpVtbl->GetDesc(scale, &variable_desc) == S_OK && !strcmp(variable_desc.Name, "scale"));
    EXPECT(variable_desc.DefaultValue && *(const float *)variable_desc.DefaultValue == 2.0f);
    ID3D10ShaderReflectionConstantBuffer *missing = reflection->lpVtbl->GetConstantBufferByName(reflection, "no such buffer");
    D3D10_SHADER_BUFFER_DESC missing_desc;
    EXPECT(missing && missing != frame && missing->lpVtbl->GetDesc(missing, &missing_desc) == E_FAIL);
    EXPECT(reflection->lpVtbl->Release(reflection) == 0);
    EXPECT(reflect_all(vs, vs_size) > 0);

    unsigned char *corrupt = malloc(vs_size);
    unsigned int seed = 12345, reflected = 0;
    for (int round = 0; round < 20000; ++round) {
        memcpy(corrupt, vs, vs_size);
        int changes = 1 + round % 8;
        for (int k = 0; k < changes; ++k) {
            seed = seed * 1103515245u + 12345u;
            size_t at = (seed >> 8) % vs_size;
            seed = seed * 1103515245u + 12345u;
            /* Small values, large values, and single bits, where offsets and counts lie. */
            unsigned int kind = (seed >> 16) % 3;
            corrupt[at] = kind == 0 ? (unsigned char)(seed >> 24) : kind == 1 ? 0xff : (unsigned char)(corrupt[at] ^ (1u << ((seed >> 20) & 7)));
        }
        size_t size = round % 5 == 0 ? (seed >> 4) % (vs_size + 1) : vs_size;
        reflected += reflect_all(corrupt, size) ? 1 : 0;
        ID3D10Blob *signature = NULL;
        if (SUCCEEDED(D3D10GetInputAndOutputSignatureBlob(corrupt, size, &signature))) signature->lpVtbl->Release(signature);
    }
    free(corrupt);
    /* Some copies keep a readable container (a change in an instruction, say). */
    EXPECT(reflected > 0);

    free(vs);
    printf("d3d10 functions: passed (%u of 20000 corrupted copies reflected)\n", reflected);
    return 0;
}
