/* Direct3D 10's effects (src/d3d10/effect_*.yugo), through libtezhip_d3d10, on tests/d3d10/effects.fx:
 * - the effect's description, its constant buffers ("frame" and $Globals) and their Direct3D buffers, and one set by
 *   the application in their place;
 * - numeric values: defaults spread into the buffers' layout (a column-major matrix by columns, a row-major one by
 *   rows, arrays a register an element), read back as each base type (booleans as -1 where converted), written and
 *   read raw;
 * - a string and an annotation's string;
 * - views: a shader resource and an array of them set with an offset, counted while the effect holds them;
 * - shaders: a variable's and an inline one's descriptions, objects and signatures, through the effect-wide index;
 * - states: descriptions from defaults and assignments, the state objects, the kind-wide index;
 * - a pass: its description, shader descriptions and state block mask, then drawn through Apply into a render
 *   target and read back, twice, the second after a variable changed (its buffer written again); its blend factor is
 *   an expression (tests/d3d10/fx_expression.py writes it as fxc would), evaluated at each Apply;
 * - then 20,000 corrupted copies of the effect through D3D10CreateEffectFromMemory, every variable, buffer, type,
 *   technique, pass and annotation of each effect that reads walked, read, written and applied, none of which may
 *   crash (Wine's effect.c, in X14, checks what effects answer). */
#include <tezhip/d3d10.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>

/* D3DERR_INVALIDCALL, which d3d10.h does not define. */
#define D3DERR_INVALIDCALL ((HRESULT)0x8876086c)
#define EXPECT(x)                                                                                              \
    do {                                                                                                       \
        if (!(x)) {                                                                                            \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                    \
            return 1;                                                                                          \
        }                                                                                                      \
    } while (0)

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

static ID3D10EffectVariable *named(ID3D10Effect *effect, const char *name) {
    ID3D10EffectVariable *v = effect->lpVtbl->GetVariableByName(effect, name);
    return v->lpVtbl->IsValid(v) ? v : NULL;
}

/* Walks a variable (members, elements, annotations; at most `depth` deep), reading and writing what each kind holds. */
static unsigned walk(ID3D10EffectVariable *v, int depth) {
    D3D10_EFFECT_VARIABLE_DESC desc;
    D3D10_EFFECT_TYPE_DESC type;
    if (!v || depth > 8 || !v->lpVtbl->IsValid(v) || FAILED(v->lpVtbl->GetDesc(v, &desc))) return 0;
    ID3D10EffectType *t = v->lpVtbl->GetType(v);
    if (FAILED(t->lpVtbl->GetDesc(t, &type))) return 0;
    unsigned seen = 1;
    float values[64] = {0};
    int ints[64] = {0};
    unsigned char raw[64];
    (void)v->lpVtbl->GetRawValue(v, raw, 0, 4);
    (void)v->lpVtbl->SetRawValue(v, raw, 0, 4);
    if (type.Class <= D3D10_SVC_VECTOR) {
        ID3D10EffectScalarVariable *s = v->lpVtbl->AsScalar(v);
        (void)s->lpVtbl->SetFloat(s, 1.5f);
        (void)s->lpVtbl->GetIntArray(s, ints, 0, 4);
        ID3D10EffectVectorVariable *vec = v->lpVtbl->AsVector(v);
        (void)vec->lpVtbl->SetFloatVector(vec, values);
        (void)vec->lpVtbl->GetBoolVectorArray(vec, ints, 0, 4);
    } else if (type.Class <= D3D10_SVC_MATRIX_COLUMNS) {
        ID3D10EffectMatrixVariable *m = v->lpVtbl->AsMatrix(v);
        (void)m->lpVtbl->GetMatrixTranspose(m, values);
        (void)m->lpVtbl->SetMatrix(m, values);
    } else if (type.Type == D3D10_SVT_STRING) {
        ID3D10EffectStringVariable *s = v->lpVtbl->AsString(v);
        const char *text = NULL;
        if (SUCCEEDED(s->lpVtbl->GetString(s, &text)) && text) seen += strlen(text) > 0;
    } else if (type.Type == D3D10_SVT_VERTEXSHADER || type.Type == D3D10_SVT_PIXELSHADER || type.Type == D3D10_SVT_GEOMETRYSHADER) {
        ID3D10EffectShaderVariable *s = v->lpVtbl->AsShader(v);
        D3D10_EFFECT_SHADER_DESC shader;
        D3D10_SIGNATURE_PARAMETER_DESC parameter;
        for (UINT k = 0; k < 4; ++k) {
            if (SUCCEEDED(s->lpVtbl->GetShaderDesc(s, k, &shader)) && shader.SODecl) seen += strlen(shader.SODecl) > 0;
            (void)s->lpVtbl->GetInputSignatureElementDesc(s, k, 0, &parameter);
            ID3D10PixelShader *ps = NULL;
            if (SUCCEEDED(s->lpVtbl->GetPixelShader(s, k, &ps)) && ps) ps->lpVtbl->Release(ps);
        }
    } else if (type.Type == D3D10_SVT_BLEND || type.Type == D3D10_SVT_RASTERIZER || type.Type == D3D10_SVT_DEPTHSTENCIL ||
               type.Type == D3D10_SVT_SAMPLER) {
        D3D10_SAMPLER_DESC sampler;
        D3D10_BLEND_DESC blend;
        ID3D10SamplerState *state = NULL;
        if (type.Type == D3D10_SVT_SAMPLER) {
            ID3D10EffectSamplerVariable *s = v->lpVtbl->AsSampler(v);
            (void)s->lpVtbl->GetBackingStore(s, 1, &sampler);
            if (SUCCEEDED(s->lpVtbl->GetSampler(s, 0, &state)) && state) state->lpVtbl->Release(state);
        } else if (type.Type == D3D10_SVT_BLEND) {
            ID3D10EffectBlendVariable *b = v->lpVtbl->AsBlend(v);
            (void)b->lpVtbl->GetBackingStore(b, 0, &blend);
        }
    } else if (type.Type == D3D10_SVT_TEXTURE2D) {
        ID3D10EffectShaderResourceVariable *r = v->lpVtbl->AsShaderResource(v);
        ID3D10ShaderResourceView *views[4] = {0};
        (void)r->lpVtbl->SetResourceArray(r, views, 0, 2);
        (void)r->lpVtbl->GetResourceArray(r, views, 1, 2);
    }
    for (UINT k = 0; k < type.Members && k < 32; ++k) {
        seen += walk(v->lpVtbl->GetMemberByIndex(v, k), depth + 1);
        ID3D10EffectType *member = t->lpVtbl->GetMemberTypeByIndex(t, k);
        D3D10_EFFECT_TYPE_DESC member_desc;
        if (SUCCEEDED(member->lpVtbl->GetDesc(member, &member_desc))) {
            const char *name = t->lpVtbl->GetMemberName(t, k);
            seen += name && strlen(name) > 0;
        }
    }
    for (UINT k = 0; k < type.Elements && k < 32; ++k) seen += walk(v->lpVtbl->GetElement(v, k), depth + 1);
    for (UINT k = 0; k < desc.Annotations && k < 32; ++k) seen += walk(v->lpVtbl->GetAnnotationByIndex(v, k), depth + 1);
    return seen;
}

static unsigned walk_effect(ID3D10Effect *effect) {
    D3D10_EFFECT_DESC desc;
    if (FAILED(effect->lpVtbl->GetDesc(effect, &desc))) return 0;
    unsigned seen = 1;
    for (UINT k = 0; k < desc.ConstantBuffers + desc.SharedConstantBuffers && k < 64; ++k) {
        ID3D10EffectConstantBuffer *cb = effect->lpVtbl->GetConstantBufferByIndex(effect, k);
        ID3D10Buffer *buffer = NULL;
        if (SUCCEEDED(cb->lpVtbl->GetConstantBuffer(cb, &buffer))) buffer->lpVtbl->Release(buffer);
        seen += walk((ID3D10EffectVariable *)cb, 0);
    }
    for (UINT k = 0; k < desc.GlobalVariables + desc.SharedGlobalVariables && k < 256; ++k)
        seen += walk(effect->lpVtbl->GetVariableByIndex(effect, k), 0);
    for (UINT k = 0; k < desc.Techniques && k < 16; ++k) {
        ID3D10EffectTechnique *t = effect->lpVtbl->GetTechniqueByIndex(effect, k);
        D3D10_TECHNIQUE_DESC technique;
        if (FAILED(t->lpVtbl->GetDesc(t, &technique))) continue;
        for (UINT a = 0; a < technique.Annotations && a < 16; ++a) seen += walk(t->lpVtbl->GetAnnotationByIndex(t, a), 0);
        for (UINT p = 0; p < technique.Passes && p < 16; ++p) {
            ID3D10EffectPass *pass = t->lpVtbl->GetPassByIndex(t, p);
            D3D10_PASS_DESC pass_desc;
            D3D10_PASS_SHADER_DESC shader_desc;
            D3D10_STATE_BLOCK_MASK mask;
            seen += pass->lpVtbl->IsValid(pass) ? 1 : 0;
            if (SUCCEEDED(pass->lpVtbl->GetDesc(pass, &pass_desc))) seen += pass_desc.IAInputSignatureSize > 0;
            if (SUCCEEDED(pass->lpVtbl->GetVertexShaderDesc(pass, &shader_desc))) seen += walk((ID3D10EffectVariable *)shader_desc.pShaderVariable, 0);
            memset(&mask, 0, sizeof(mask));
            (void)pass->lpVtbl->ComputeStateBlockMask(pass, &mask);
            (void)pass->lpVtbl->Apply(pass, 0);
        }
    }
    return seen;
}

static ID3D10Device *make_device(void) {
    ID3D10Device1 *device = NULL;
    if (FAILED(D3D10CreateDevice1(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, TEZHIP_D3D10_CREATE_DEVICE_PRIVATE, D3D10_FEATURE_LEVEL_10_1,
            D3D10_1_SDK_VERSION, &device))) return NULL;
    return (ID3D10Device *)device;
}

static ID3D10ShaderResourceView *make_view(ID3D10Device *device) {
    D3D10_TEXTURE2D_DESC desc = {4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D10_USAGE_DEFAULT, D3D10_BIND_SHADER_RESOURCE, 0, 0};
    ID3D10Texture2D *texture = NULL;
    ID3D10ShaderResourceView *view = NULL;
    if (FAILED(device->lpVtbl->CreateTexture2D(device, &desc, NULL, &texture))) return NULL;
    (void)device->lpVtbl->CreateShaderResourceView(device, (ID3D10Resource *)texture, NULL, &view);
    texture->lpVtbl->Release(texture);
    return view;
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : "tests/d3d10";
    char path[1024];
    snprintf(path, sizeof(path), "%s/effects.fx.dxbc", directory);
    size_t size = 0;
    unsigned char *bytes = load_file(path, &size);
    EXPECT(bytes && size > 64);
    ID3D10Device *device = make_device();
    EXPECT(device);
    ULONG device_refs = refs((IUnknown *)device);

    ID3D10Effect *effect = NULL;
    EXPECT(D3D10CreateEffectFromMemory(bytes, size, 0, device, NULL, &effect) == S_OK && effect);
    EXPECT(refs((IUnknown *)device) > device_refs);
    D3D10_EFFECT_DESC desc;
    EXPECT(effect->lpVtbl->GetDesc(effect, &desc) == S_OK && desc.ConstantBuffers == 2 && desc.GlobalVariables == 15 &&
           desc.Techniques == 2 && !desc.IsChildEffect);

    ID3D10EffectConstantBuffer *frame = effect->lpVtbl->GetConstantBufferByName(effect, "frame");
    D3D10_EFFECT_TYPE_DESC frame_type;
    EXPECT(frame->lpVtbl->IsValid(frame) && frame->lpVtbl->GetType(frame)->lpVtbl->GetDesc(frame->lpVtbl->GetType(frame), &frame_type) == S_OK);
    ID3D10Buffer *frame_buffer = NULL, *again = NULL;
    EXPECT(frame->lpVtbl->GetConstantBuffer(frame, &frame_buffer) == S_OK && frame_buffer);
    D3D10_BUFFER_DESC buffer_desc;
    frame_buffer->lpVtbl->GetDesc(frame_buffer, &buffer_desc);
    EXPECT(buffer_desc.ByteWidth == frame_type.UnpackedSize && buffer_desc.BindFlags == D3D10_BIND_CONSTANT_BUFFER);
    ID3D10ShaderResourceView *no_view = (ID3D10ShaderResourceView *)1;
    EXPECT(frame->lpVtbl->GetTextureBuffer(frame, &no_view) == D3DERR_INVALIDCALL);
    D3D10_BUFFER_DESC user_desc = {256, D3D10_USAGE_DEFAULT, D3D10_BIND_CONSTANT_BUFFER, 0, 0};
    ID3D10Buffer *user = NULL;
    EXPECT(device->lpVtbl->CreateBuffer(device, &user_desc, NULL, &user) == S_OK);
    EXPECT(frame->lpVtbl->SetConstantBuffer(frame, user) == S_OK && refs((IUnknown *)user) == 2);
    EXPECT(frame->lpVtbl->GetConstantBuffer(frame, &again) == S_OK && again == user);
    again->lpVtbl->Release(again);
    EXPECT(frame->lpVtbl->SetConstantBuffer(frame, NULL) == S_OK && refs((IUnknown *)user) == 1);
    EXPECT(frame->lpVtbl->GetConstantBuffer(frame, &again) == S_OK && again == frame_buffer);
    again->lpVtbl->Release(again);
    frame_buffer->lpVtbl->Release(frame_buffer);

    /* Numeric values: defaults in the buffer's layout. */
    D3D10_EFFECT_VARIABLE_DESC variable_desc;
    float f[16], raw_values[12];
    int ints[4];
    ID3D10EffectVariable *spread = named(effect, "spread");
    EXPECT(spread && spread->lpVtbl->GetDesc(spread, &variable_desc) == S_OK);
    EXPECT(frame->lpVtbl->GetRawValue(frame, raw_values, variable_desc.BufferOffset, 40) == S_OK);
    EXPECT(raw_values[0] == 1 && raw_values[1] == 4 && raw_values[4] == 2 && raw_values[5] == 5 && raw_values[8] == 3 && raw_values[9] == 6);
    ID3D10EffectMatrixVariable *matrix = spread->lpVtbl->AsMatrix(spread);
    memset(f, 0, sizeof(f));
    EXPECT(matrix->lpVtbl->GetMatrix(matrix, f) == S_OK && f[0] == 1 && f[1] == 2 && f[2] == 3 && f[4] == 4 && f[5] == 5 && f[6] == 6 && f[3] == 0);
    memset(f, 0, sizeof(f));
    EXPECT(matrix->lpVtbl->GetMatrixTranspose(matrix, f) == S_OK && f[0] == 1 && f[1] == 4 && f[4] == 2 && f[5] == 5 && f[8] == 3 && f[9] == 6);
    ID3D10EffectVariable *turn = named(effect, "turn");
    EXPECT(turn && turn->lpVtbl->GetDesc(turn, &variable_desc) == S_OK);
    EXPECT(turn->lpVtbl->GetRawValue(turn, raw_values, 0, 24) == S_OK && raw_values[0] == 1 && raw_values[1] == 2 && raw_values[4] == 3 &&
           raw_values[5] == 4);
    ID3D10EffectVariable *count = named(effect, "count");
    ID3D10EffectScalarVariable *scalar = count->lpVtbl->AsScalar(count);
    float one_float = 0;
    int one_int = 0;
    EXPECT(scalar->lpVtbl->GetFloat(scalar, &one_float) == S_OK && one_float == 3.0f);
    EXPECT(scalar->lpVtbl->GetBool(scalar, &one_int) == S_OK && one_int == -1);
    EXPECT(scalar->lpVtbl->SetFloat(scalar, 7.75f) == S_OK && scalar->lpVtbl->GetInt(scalar, &one_int) == S_OK && one_int == 7);
    ID3D10EffectVariable *flags = named(effect, "flags");
    scalar = flags->lpVtbl->AsScalar(flags);
    EXPECT(scalar->lpVtbl->GetBoolArray(scalar, ints, 0, 2) == S_OK && ints[0] == 1 && ints[1] == 0);
    float set_flags[2] = {0.0f, 7.0f};
    EXPECT(scalar->lpVtbl->SetFloatArray(scalar, set_flags, 0, 2) == S_OK);
    EXPECT(scalar->lpVtbl->GetBoolArray(scalar, ints, 0, 2) == S_OK && ints[0] == 0 && ints[1] == -1);
    EXPECT(scalar->lpVtbl->GetFloatArray(scalar, f, 0, 2) == S_OK && f[0] == 0.0f && f[1] == -1.0f);
    ID3D10EffectVariable *element = flags->lpVtbl->GetElement(flags, 1);
    EXPECT(element->lpVtbl->IsValid(element) && element->lpVtbl->AsScalar(element)->lpVtbl->GetInt(element->lpVtbl->AsScalar(element), &one_int) == S_OK &&
           one_int == -1);
    ID3D10EffectVariable *tint = named(effect, "tint");
    ID3D10EffectVectorVariable *vector = tint->lpVtbl->AsVector(tint);
    EXPECT(vector->lpVtbl->GetFloatVector(vector, f) == S_OK && f[0] == 0.5f && f[1] == 0.25f && f[2] == 1.0f && f[3] == 1.0f);
    float set_tint[4] = {1, 2, 3, 4};
    EXPECT(vector->lpVtbl->SetFloatVector(vector, set_tint) == S_OK);
    EXPECT(tint->lpVtbl->GetDesc(tint, &variable_desc) == S_OK &&
           frame->lpVtbl->GetRawValue(frame, raw_values, variable_desc.BufferOffset, 16) == S_OK && !memcmp(raw_values, set_tint, 16));
    EXPECT(vector->lpVtbl->GetIntVector(vector, ints) == S_OK && ints[0] == 1 && ints[3] == 4);
    EXPECT(frame->lpVtbl->GetRawValue(frame, raw_values, frame_type.UnpackedSize, 4) == E_INVALIDARG);
    ID3D10EffectVariable *scale = named(effect, "scale");
    ID3D10EffectConstantBuffer *globals = scale->lpVtbl->GetParentConstantBuffer(scale);
    D3D10_EFFECT_VARIABLE_DESC globals_desc;
    EXPECT(globals->lpVtbl->GetDesc(globals, &globals_desc) == S_OK && !strcmp(globals_desc.Name, "$Globals"));
    EXPECT(scale->lpVtbl->AsScalar(scale)->lpVtbl->GetFloat(scale->lpVtbl->AsScalar(scale), &one_float) == S_OK && one_float == 2.0f);

    /* Strings. */
    const char *text = NULL;
    ID3D10EffectVariable *label = named(effect, "label");
    EXPECT(label && label->lpVtbl->AsString(label)->lpVtbl->GetString(label->lpVtbl->AsString(label), &text) == S_OK && !strcmp(text, "tile"));
    ID3D10EffectTechnique *technique = effect->lpVtbl->GetTechniqueByName(effect, "draw");
    ID3D10EffectVariable *purpose = technique->lpVtbl->GetAnnotationByName(technique, "purpose");
    EXPECT(purpose->lpVtbl->IsValid(purpose) &&
           purpose->lpVtbl->AsString(purpose)->lpVtbl->GetString(purpose->lpVtbl->AsString(purpose), &text) == S_OK && !strcmp(text, "tests"));

    ID3D10ShaderResourceView *views[3] = {make_view(device), make_view(device), make_view(device)}, *got[3];
    EXPECT(views[0] && views[1] && views[2]);
    ID3D10EffectVariable *image = named(effect, "image");
    ID3D10EffectShaderResourceVariable *resource = image->lpVtbl->AsShaderResource(image);
    EXPECT(resource->lpVtbl->IsValid(resource) && resource->lpVtbl->SetResource(resource, views[0]) == S_OK && refs((IUnknown *)views[0]) == 2);
    EXPECT(resource->lpVtbl->GetResource(resource, &got[0]) == S_OK && got[0] == views[0]);
    got[0]->lpVtbl->Release(got[0]);
    ID3D10EffectVariable *layers = named(effect, "layers");
    resource = layers->lpVtbl->AsShaderResource(layers);
    EXPECT(resource->lpVtbl->SetResourceArray(resource, views + 1, 1, 2) == S_OK);
    EXPECT(resource->lpVtbl->GetResourceArray(resource, got, 0, 3) == S_OK && !got[0] && got[1] == views[1] && got[2] == views[2]);
    got[1]->lpVtbl->Release(got[1]);
    got[2]->lpVtbl->Release(got[2]);
    EXPECT(resource->lpVtbl->SetResourceArray(resource, views, 2, 2) == E_INVALIDARG);
    ID3D10EffectVariable *last = layers->lpVtbl->GetElement(layers, 2);
    resource = last->lpVtbl->AsShaderResource(last);
    EXPECT(resource->lpVtbl->GetResource(resource, &got[0]) == S_OK && got[0] == views[2]);
    got[0]->lpVtbl->Release(got[0]);
    ID3D10EffectVariable *missing = effect->lpVtbl->GetVariableByName(effect, "no such variable");
    EXPECT(missing->lpVtbl->AsShaderResource(missing)->lpVtbl->SetResource(missing->lpVtbl->AsShaderResource(missing), views[0]) == E_FAIL);

    /* Shaders: the variable, then the pass's inline pixel shader, by the effect-wide index. */
    ID3D10EffectVariable *drawing = named(effect, "drawing");
    ID3D10EffectShaderVariable *shader = drawing->lpVtbl->AsShader(drawing);
    D3D10_EFFECT_SHADER_DESC shader_desc;
    EXPECT(shader->lpVtbl->GetShaderDesc(shader, 0, &shader_desc) == S_OK && shader_desc.BytecodeLength > 0 && !shader_desc.IsInline &&
           shader_desc.pInputSignature && shader_desc.NumInputSignatureEntries == 1 && shader_desc.NumOutputSignatureEntries == 1);
    EXPECT(shader->lpVtbl->GetShaderDesc(shader, 1, &shader_desc) == S_OK && shader_desc.IsInline && shader_desc.BytecodeLength > 0);
    EXPECT(shader->lpVtbl->GetShaderDesc(shader, 4, &shader_desc) == E_FAIL);
    ID3D10VertexShader *vs = NULL;
    ID3D10PixelShader *ps = (ID3D10PixelShader *)1;
    EXPECT(shader->lpVtbl->GetVertexShader(shader, 0, &vs) == S_OK && vs);
    vs->lpVtbl->Release(vs);
    EXPECT(shader->lpVtbl->GetVertexShader(shader, 1, &vs) == D3DERR_INVALIDCALL && !vs);
    EXPECT(shader->lpVtbl->GetVertexShader(shader, 2, &vs) == S_OK && vs); /* technique solid's inline one */
    vs->lpVtbl->Release(vs);
    EXPECT(shader->lpVtbl->GetPixelShader(shader, 0, &ps) == D3DERR_INVALIDCALL && !ps);
    EXPECT(shader->lpVtbl->GetPixelShader(shader, 1, &ps) == S_OK && ps);
    ps->lpVtbl->Release(ps);
    D3D10_SIGNATURE_PARAMETER_DESC parameter;
    EXPECT(shader->lpVtbl->GetInputSignatureElementDesc(shader, 0, 0, &parameter) == S_OK && !strcasecmp(parameter.SemanticName, "POSITION"));
    EXPECT(shader->lpVtbl->GetOutputSignatureElementDesc(shader, 1, 0, &parameter) == S_OK && !strcasecmp(parameter.SemanticName, "SV_TARGET"));

    /* States: defaults and assignments; one rasterizer in the effect. */
    ID3D10EffectVariable *no_cull = named(effect, "no_cull");
    ID3D10EffectRasterizerVariable *raster = no_cull->lpVtbl->AsRasterizer(no_cull);
    D3D10_RASTERIZER_DESC raster_desc;
    EXPECT(raster->lpVtbl->GetBackingStore(raster, 0, &raster_desc) == S_OK && raster_desc.CullMode == D3D10_CULL_NONE &&
           raster_desc.FillMode == D3D10_FILL_SOLID && raster_desc.DepthClipEnable);
    ID3D10RasterizerState *raster_state = NULL;
    EXPECT(raster->lpVtbl->GetRasterizerState(raster, 0, &raster_state) == S_OK && raster_state);
    ID3D10RasterizerState *past = (ID3D10RasterizerState *)1;
    EXPECT(raster->lpVtbl->GetRasterizerState(raster, 1, &past) == E_FAIL && !past);
    ID3D10EffectVariable *add_blend = named(effect, "add_blend");
    ID3D10EffectBlendVariable *blend = add_blend->lpVtbl->AsBlend(add_blend);
    D3D10_BLEND_DESC blend_desc;
    EXPECT(blend->lpVtbl->GetBackingStore(blend, 0, &blend_desc) == S_OK && blend_desc.BlendEnable[0] && !blend_desc.BlendEnable[1] &&
           blend_desc.SrcBlend == D3D10_BLEND_ONE && blend_desc.DestBlend == D3D10_BLEND_ONE && blend_desc.SrcBlendAlpha == D3D10_BLEND_SRC_ALPHA &&
           blend_desc.RenderTargetWriteMask[0] == 0xf);

    /* A pass: its description and mask, then drawn. */
    ID3D10EffectTechnique *solid = effect->lpVtbl->GetTechniqueByName(effect, "solid");
    ID3D10EffectPass *pass = solid->lpVtbl->GetPassByIndex(solid, 0);
    D3D10_PASS_DESC pass_desc;
    /* The blend factor: float4(ceil(3 * x), floor(-y), log2(|z|), w ? 0.75 : 0.25) of tint, now (1, 2, 3, 4). */
    EXPECT(pass->lpVtbl->GetDesc(pass, &pass_desc) == S_OK && !strcmp(pass_desc.Name, "p0") && pass_desc.pIAInputSignature &&
           pass_desc.IAInputSignatureSize > 0 && pass_desc.StencilRef == 3 && pass_desc.SampleMask == 0xffffffff);
    EXPECT(pass_desc.BlendFactor[0] == 3.0f && pass_desc.BlendFactor[1] == -2.0f && fabsf(pass_desc.BlendFactor[2] - log2f(3.0f)) < 1e-6f &&
           pass_desc.BlendFactor[3] == 0.75f);
    D3D10_PASS_SHADER_DESC pass_shader;
    EXPECT(pass->lpVtbl->GetVertexShaderDesc(pass, &pass_shader) == S_OK && pass_shader.ShaderIndex == 0);
    EXPECT(pass_shader.pShaderVariable->lpVtbl->GetDesc(pass_shader.pShaderVariable, &variable_desc) == S_OK &&
           !strcmp(variable_desc.Name, "$Anonymous"));
    EXPECT(pass_shader.pShaderVariable->lpVtbl->GetShaderDesc(pass_shader.pShaderVariable, 0, &shader_desc) == S_OK && shader_desc.IsInline);
    EXPECT(pass->lpVtbl->GetGeometryShaderDesc(pass, &pass_shader) == S_OK &&
           pass_shader.pShaderVariable->lpVtbl->GetDesc(pass_shader.pShaderVariable, &variable_desc) == S_OK &&
           !strcmp(variable_desc.Name, "$Anonymous"));
    D3D10_STATE_BLOCK_MASK mask;
    EXPECT(D3D10StateBlockMaskDisableAll(&mask) == S_OK && pass->lpVtbl->ComputeStateBlockMask(pass, &mask) == S_OK);
    EXPECT(D3D10StateBlockMaskGetSetting(&mask, D3D10_DST_VS, 0) && D3D10StateBlockMaskGetSetting(&mask, D3D10_DST_GS, 0));
    EXPECT(D3D10StateBlockMaskGetSetting(&mask, D3D10_DST_PS, 0) && D3D10StateBlockMaskGetSetting(&mask, D3D10_DST_PS_CONSTANT_BUFFERS, 0));
    EXPECT(D3D10StateBlockMaskGetSetting(&mask, D3D10_DST_RS_RASTERIZER_STATE, 0) &&
           D3D10StateBlockMaskGetSetting(&mask, D3D10_DST_OM_DEPTH_STENCIL_STATE, 0) && D3D10StateBlockMaskGetSetting(&mask, D3D10_DST_OM_BLEND_STATE, 0));
    /* Not assigned: views, and the NULL geometry shader's bindings. (vkd3d's effect shaders list and declare every global
     * resource, used or not, so the vertex shader's slots are set too; fxc's list and declare what each uses.) */
    EXPECT(!D3D10StateBlockMaskGetSetting(&mask, D3D10_DST_GS_SAMPLERS, 0) && !D3D10StateBlockMaskGetSetting(&mask, D3D10_DST_GS_CONSTANT_BUFFERS, 0) &&
           !D3D10StateBlockMaskGetSetting(&mask, D3D10_DST_OM_RENDER_TARGETS, 0));

    D3D10_TEXTURE2D_DESC td = {4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D10_USAGE_DEFAULT, D3D10_BIND_RENDER_TARGET, 0, 0};
    ID3D10Texture2D *target = NULL, *staging = NULL;
    EXPECT(device->lpVtbl->CreateTexture2D(device, &td, NULL, &target) == S_OK);
    td.Usage = D3D10_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
    EXPECT(device->lpVtbl->CreateTexture2D(device, &td, NULL, &staging) == S_OK);
    ID3D10RenderTargetView *rtv = NULL;
    EXPECT(device->lpVtbl->CreateRenderTargetView(device, (ID3D10Resource *)target, NULL, &rtv) == S_OK);
    D3D10_INPUT_ELEMENT_DESC input = {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D10_INPUT_PER_VERTEX_DATA, 0};
    ID3D10InputLayout *layout = NULL;
    EXPECT(device->lpVtbl->CreateInputLayout(device, &input, 1, pass_desc.pIAInputSignature, pass_desc.IAInputSignatureSize, &layout) == S_OK);
    static const float corners[6] = {-1.0f, -1.0f, -1.0f, 3.0f, 3.0f, -1.0f};
    D3D10_BUFFER_DESC vd = {sizeof(corners), D3D10_USAGE_IMMUTABLE, D3D10_BIND_VERTEX_BUFFER, 0, 0};
    D3D10_SUBRESOURCE_DATA vdata = {corners, 0, 0};
    ID3D10Buffer *vb = NULL;
    EXPECT(device->lpVtbl->CreateBuffer(device, &vd, &vdata, &vb) == S_OK);
    device->lpVtbl->OMSetRenderTargets(device, 1, &rtv, NULL);
    D3D10_VIEWPORT viewport = {0, 0, 4, 4, 0.0f, 1.0f};
    device->lpVtbl->RSSetViewports(device, 1, &viewport);
    UINT stride = 8, offset = 0;
    device->lpVtbl->IASetVertexBuffers(device, 0, 1, &vb, &stride, &offset);
    device->lpVtbl->IASetInputLayout(device, layout);
    device->lpVtbl->IASetPrimitiveTopology(device, D3D10_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    static const float colors[2][4] = {{0.25f, 0.5f, 0.75f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}};
    static const unsigned char expected[2][4] = {{64, 128, 191, 255}, {255, 0, 0, 255}};
    for (int draw = 0; draw < 2; ++draw) {
        EXPECT(vector->lpVtbl->SetFloatVector(vector, (float *)colors[draw]) == S_OK);
        EXPECT(pass->lpVtbl->Apply(pass, 0) == S_OK);
        if (draw == 0) {
            ID3D10BlendState *none = NULL;
            float now[4] = {0};
            UINT now_mask = 0;
            device->lpVtbl->OMGetBlendState(device, &none, now, &now_mask);
            EXPECT(!none && now[0] == 1.0f && now[1] == -1.0f && fabsf(now[2] - log2f(0.75f)) < 1e-6f && now[3] == 0.75f);
        }
        device->lpVtbl->Draw(device, 3, 0);
        device->lpVtbl->CopyResource(device, (ID3D10Resource *)staging, (ID3D10Resource *)target);
        D3D10_MAPPED_TEXTURE2D mapped;
        EXPECT(staging->lpVtbl->Map(staging, 0, D3D10_MAP_READ, 0, &mapped) == S_OK && mapped.pData);
        for (int y = 0; y < 4; ++y) {
            const unsigned char *row = (const unsigned char *)mapped.pData + y * mapped.RowPitch;
            for (int x = 0; x < 4; ++x) {
                const unsigned char *p = row + 4 * x;
                for (int c = 0; c < 4; ++c) {
                    if (abs((int)p[c] - (int)expected[draw][c]) > 1) {
                        fprintf(stderr, "draw %d pixel (%d, %d): (%u, %u, %u, %u)\n", draw, x, y, p[0], p[1], p[2], p[3]);
                        return 1;
                    }
                }
            }
        }
        staging->lpVtbl->Unmap(staging, 0);
    }
    /* What Apply set. */
    ID3D10RasterizerState *bound_raster = NULL;
    device->lpVtbl->RSGetState(device, &bound_raster);
    EXPECT(bound_raster == raster_state);
    bound_raster->lpVtbl->Release(bound_raster);
    raster_state->lpVtbl->Release(raster_state);
    ID3D10DepthStencilState *bound_depth = NULL;
    UINT stencil_ref = 0;
    device->lpVtbl->OMGetDepthStencilState(device, &bound_depth, &stencil_ref);
    EXPECT(bound_depth && stencil_ref == 3);
    bound_depth->lpVtbl->Release(bound_depth);
    ID3D10BlendState *bound_blend = (ID3D10BlendState *)1;
    float factor[4] = {0};
    UINT sample_mask = 0;
    device->lpVtbl->OMGetBlendState(device, &bound_blend, factor, &sample_mask);
    /* tint is (1, 0, 0, 1): log2(0) is 0, as Windows has it. */
    EXPECT(!bound_blend && factor[0] == 3.0f && factor[1] == 0.0f && factor[2] == 0.0f && factor[3] == 0.75f && sample_mask == 0xffffffff);
    /* The pixel shader's buffers, at the slots its reflection gives (vkd3d's shaders declare $Globals and frame both). */
    ID3D10Buffer *bound_buffers[2] = {NULL, NULL}, *globals_buffer = NULL;
    device->lpVtbl->PSGetConstantBuffers(device, 0, 2, bound_buffers);
    EXPECT(frame->lpVtbl->GetConstantBuffer(frame, &again) == S_OK && globals->lpVtbl->GetConstantBuffer(globals, &globals_buffer) == S_OK);
    EXPECT((bound_buffers[0] == again && bound_buffers[1] == globals_buffer) || (bound_buffers[0] == globals_buffer && bound_buffers[1] == again));
    again->lpVtbl->Release(again);
    globals_buffer->lpVtbl->Release(globals_buffer);
    for (int k = 0; k < 2; ++k) if (bound_buffers[k]) bound_buffers[k]->lpVtbl->Release(bound_buffers[k]);
    device->lpVtbl->ClearState(device);
    vb->lpVtbl->Release(vb);
    layout->lpVtbl->Release(layout);
    rtv->lpVtbl->Release(rtv);
    staging->lpVtbl->Release(staging);
    target->lpVtbl->Release(target);

    /* Releasing the effect releases what it holds. */
    EXPECT(effect->lpVtbl->Release(effect) == 0);
    for (int k = 0; k < 3; ++k) {
        EXPECT(refs((IUnknown *)views[k]) == 1);
        views[k]->lpVtbl->Release(views[k]);
    }
    user->lpVtbl->Release(user);
    EXPECT(refs((IUnknown *)device) == device_refs);

    /* Corrupted copies. */
    EXPECT(D3D10CreateEffectFromMemory(bytes, size, 0, device, NULL, &effect) == S_OK);
    unsigned whole = walk_effect(effect);
    EXPECT(whole > 20);
    effect->lpVtbl->Release(effect);
    unsigned char *corrupt = malloc(size);
    unsigned int seed = 4242, read = 0;
    for (int round = 0; round < 20000; ++round) {
        memcpy(corrupt, bytes, size);
        int changes = 1 + round % 8;
        for (int k = 0; k < changes; ++k) {
            seed = seed * 1103515245u + 12345u;
            /* Past the container's header and table, where the effect lies. */
            size_t at = 40 + (seed >> 8) % (size - 40);
            seed = seed * 1103515245u + 12345u;
            unsigned int kind = (seed >> 16) % 3;
            corrupt[at] = kind == 0 ? (unsigned char)(seed >> 24) : kind == 1 ? 0xff : (unsigned char)(corrupt[at] ^ (1u << ((seed >> 20) & 7)));
        }
        size_t used = round % 5 == 0 ? (seed >> 4) % (size + 1) : size;
        ID3D10Effect *copy = NULL;
        HRESULT hr = D3D10CreateEffectFromMemory(corrupt, used, 0, device, NULL, &copy);
        EXPECT(SUCCEEDED(hr) == (copy != NULL));
        if (copy) {
            read += walk_effect(copy) > 0;
            EXPECT(copy->lpVtbl->Release(copy) == 0);
        }
    }
    free(corrupt);
    /* Some copies still read (a change in a default value or a name, say). */
    EXPECT(read > 0);
    EXPECT(refs((IUnknown *)device) == device_refs);
    device->lpVtbl->Release(device);
    free(bytes);
    printf("d3d10 effects: passed (%u of 20000 corrupted copies read)\n", read);
    return 0;
}
