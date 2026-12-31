#!/usr/bin/env python3
# Generates src/rumi/glsl/glsl_desktop_builtins.yugo (`python3 tools/glsl_desktop_builtins.py src/rumi/glsl/glsl_desktop_builtins.yugo`): desktop GLSL 1.30 to 3.30's builtin function prototypes
# (GLSL 3.30, 8.7, and glslang's Initialize.cpp for the deprecated forms), gated by the version that brings each.
import sys
from pathlib import Path

# Sampler families: (type, coordinate size, has lod, version). Coordinates: P for texture(), its vector type.
def vec(n, base='vec'): return 'float' if (n == 1 and base == 'vec') else ('int' if (n == 1 and base == 'ivec') else f'{base}{n}')
def ivec(n): return vec(n, 'ivec')

common, fragment = {130: [], 140: [], 150: []}, {130: [], 140: []}
def add(v, line, frag=False): (fragment if frag else common)[v].append(line)

# Each family: name, sampler, result, dims (coordinate size without array/shadow), arrayed, shadow, version, cube, rect
fams = [
  ('1D', 'gsampler1D', 'gvec4', 1, False, False, 130), ('2D', 'gsampler2D', 'gvec4', 2, False, False, 130),
  ('3D', 'gsampler3D', 'gvec4', 3, False, False, 130), ('Cube', 'gsamplerCube', 'gvec4', 3, False, False, 130),
  ('1DShadow', 'sampler1DShadow', 'float', 1, False, True, 130), ('2DShadow', 'sampler2DShadow', 'float', 2, False, True, 130),
  ('CubeShadow', 'samplerCubeShadow', 'float', 3, False, True, 130),
  ('1DArray', 'gsampler1DArray', 'gvec4', 1, True, False, 130), ('2DArray', 'gsampler2DArray', 'gvec4', 2, True, False, 130),
  ('1DArrayShadow', 'sampler1DArrayShadow', 'float', 1, True, True, 130), ('2DArrayShadow', 'sampler2DArrayShadow', 'float', 2, True, True, 130),
  ('2DRect', 'gsampler2DRect', 'gvec4', 2, False, False, 140), ('2DRectShadow', 'sampler2DRectShadow', 'float', 2, False, True, 140),
]
def size_type(name, dims, arrayed):
    n = (2 if name.startswith('Cube') else dims) + (1 if arrayed else 0)
    return ivec(n)
for name, s, r, dims, arrayed, shadow, v in fams:
    cube = name.startswith('Cube'); rect = 'Rect' in name
    nP = dims + (1 if arrayed else 0) + (1 if shadow else 0)
    if name == 'CubeShadow': nP = 4
    if name == '1DShadow': nP = 3   # GLSL: sampler1DShadow's P is a vec3 (its second component unused)
    if name == '1DArrayShadow': nP = 3
    P = vec(nP)
    off = ivec(dims) if not cube else None
    grad = vec(3 if cube else dims)
    # textureSize: rectangles without a level
    if rect: add(v, f'{size_type(name, dims, arrayed)} textureSize({s} sampler);')
    else: add(v, f'{size_type(name, dims, arrayed)} textureSize({s} sampler, int lod);')
    # texture, its bias form (not rectangles, not 2D array shadows)
    add(v, f'{r} texture({s} sampler, {P} P);')
    if not rect and name != '2DArrayShadow': add(v, f'{r} texture({s} sampler, {P} P, float bias);', True)
    # textureProj: not cubes, arrays
    if not cube and not arrayed:
        projs = [vec(dims + 1), 'vec4'] if not shadow else ['vec4']
        if dims == 3: projs = ['vec4']
        for pp in dict.fromkeys(projs):
            add(v, f'{r} textureProj({s} sampler, {pp} P);')
            if not rect: add(v, f'{r} textureProj({s} sampler, {pp} P, float bias);', True)
            add(v, f'{r} textureProjLod({s} sampler, {pp} P, float lod);') if not rect else None
            add(v, f'{r} textureProjGrad({s} sampler, {pp} P, {grad} dPdx, {grad} dPdy);')
            add(v, f'{r} textureProjOffset({s} sampler, {pp} P, {off} offset);')
            if not rect: add(v, f'{r} textureProjOffset({s} sampler, {pp} P, {off} offset, float bias);', True)
            if not rect: add(v, f'{r} textureProjLodOffset({s} sampler, {pp} P, float lod, {off} offset);')
            add(v, f'{r} textureProjGradOffset({s} sampler, {pp} P, {grad} dPdx, {grad} dPdy, {off} offset);')
    # textureLod: not rectangles, cube shadows, 2D array shadows
    if not rect and name not in ('CubeShadow', '2DArrayShadow'):
        add(v, f'{r} textureLod({s} sampler, {P} P, float lod);')
        if not cube: add(v, f'{r} textureLodOffset({s} sampler, {P} P, float lod, {off} offset);')
    # textureOffset: not cubes, not 2D array shadows
    if not cube and name != '2DArrayShadow':
        add(v, f'{r} textureOffset({s} sampler, {P} P, {off} offset);')
        if not rect: add(v, f'{r} textureOffset({s} sampler, {P} P, {off} offset, float bias);', True)
    # texelFetch: not shadows, cubes
    if not shadow and not cube:
        fP = ivec(dims + (1 if arrayed else 0))
        if rect:
            add(v, f'gvec4 texelFetch({s} sampler, {fP} P);')
            add(v, f'gvec4 texelFetchOffset({s} sampler, {fP} P, {off} offset);')
        else:
            add(v, f'gvec4 texelFetch({s} sampler, {fP} P, int lod);')
            add(v, f'gvec4 texelFetchOffset({s} sampler, {fP} P, int lod, {off} offset);')
    # textureGrad: all; textureGradOffset: not cubes
    add(v, f'{r} textureGrad({s} sampler, {P} P, {grad} dPdx, {grad} dPdy);')
    if not cube: add(v, f'{r} textureGradOffset({s} sampler, {P} P, {grad} dPdx, {grad} dPdy, {off} offset);')
# Buffers (1.40) and multisample textures (1.50): sizes and fetches alone.
add(140, 'int textureSize(gsamplerBuffer sampler);')
add(140, 'gvec4 texelFetch(gsamplerBuffer sampler, int P);')
add(150, 'ivec2 textureSize(gsampler2DMS sampler);')
add(150, 'ivec3 textureSize(gsampler2DMSArray sampler);')
add(150, 'gvec4 texelFetch(gsampler2DMS sampler, ivec2 P, int sample_);')
add(150, 'gvec4 texelFetch(gsampler2DMSArray sampler, ivec3 P, int sample_);')

# The deprecated forms (glslang's), every desktop version Rumi compiles: both stages, then the fragment's bias forms.
legacy = [
  'vec4 texture1D(sampler1D sampler, float coord);', 'vec4 texture1DProj(sampler1D sampler, vec2 coord);', 'vec4 texture1DProj(sampler1D sampler, vec4 coord);',
  'vec4 texture1DLod(sampler1D sampler, float coord, float lod);', 'vec4 texture1DProjLod(sampler1D sampler, vec2 coord, float lod);',
  'vec4 texture1DProjLod(sampler1D sampler, vec4 coord, float lod);',
  'vec4 texture2D(sampler2D sampler, vec2 coord);', 'vec4 texture2DProj(sampler2D sampler, vec3 coord);', 'vec4 texture2DProj(sampler2D sampler, vec4 coord);',
  'vec4 texture2DLod(sampler2D sampler, vec2 coord, float lod);', 'vec4 texture2DProjLod(sampler2D sampler, vec3 coord, float lod);',
  'vec4 texture2DProjLod(sampler2D sampler, vec4 coord, float lod);',
  'vec4 texture3D(sampler3D sampler, vec3 coord);', 'vec4 texture3DProj(sampler3D sampler, vec4 coord);',
  'vec4 texture3DLod(sampler3D sampler, vec3 coord, float lod);', 'vec4 texture3DProjLod(sampler3D sampler, vec4 coord, float lod);',
  'vec4 textureCube(samplerCube sampler, vec3 coord);', 'vec4 textureCubeLod(samplerCube sampler, vec3 coord, float lod);',
  'vec4 shadow1D(sampler1DShadow sampler, vec3 coord);', 'vec4 shadow2D(sampler2DShadow sampler, vec3 coord);',
  'vec4 shadow1DProj(sampler1DShadow sampler, vec4 coord);', 'vec4 shadow2DProj(sampler2DShadow sampler, vec4 coord);',
  'vec4 shadow1DLod(sampler1DShadow sampler, vec3 coord, float lod);', 'vec4 shadow2DLod(sampler2DShadow sampler, vec3 coord, float lod);',
  'vec4 shadow1DProjLod(sampler1DShadow sampler, vec4 coord, float lod);', 'vec4 shadow2DProjLod(sampler2DShadow sampler, vec4 coord, float lod);',
  'vec4 texture2DRect(sampler2DRect sampler, vec2 coord);', 'vec4 texture2DRectProj(sampler2DRect sampler, vec3 coord);',
  'vec4 texture2DRectProj(sampler2DRect sampler, vec4 coord);', 'vec4 shadow2DRect(sampler2DRectShadow sampler, vec3 coord);',
  'vec4 shadow2DRectProj(sampler2DRectShadow sampler, vec4 coord);',
  'vec4 texture1DArray(sampler1DArray sampler, vec2 coord);', 'vec4 texture2DArray(sampler2DArray sampler, vec3 coord);',
  'vec4 shadow1DArray(sampler1DArrayShadow sampler, vec3 coord);', 'vec4 shadow2DArray(sampler2DArrayShadow sampler, vec4 coord);',
  'vec4 texture1DArray(sampler1DArray sampler, vec2 coord, float bias);', 'vec4 texture2DArray(sampler2DArray sampler, vec3 coord, float bias);',
  'vec4 shadow1DArray(sampler1DArrayShadow sampler, vec3 coord, float bias);',
  'vec4 texture1DArrayLod(sampler1DArray sampler, vec2 coord, float lod);', 'vec4 texture2DArrayLod(sampler2DArray sampler, vec3 coord, float lod);',
  'vec4 shadow1DArrayLod(sampler1DArrayShadow sampler, vec3 coord, float lod);']
legacy_fragment = [
  'vec4 texture1D(sampler1D sampler, float coord, float bias);', 'vec4 texture1DProj(sampler1D sampler, vec2 coord, float bias);',
  'vec4 texture1DProj(sampler1D sampler, vec4 coord, float bias);',
  'vec4 texture2D(sampler2D sampler, vec2 coord, float bias);', 'vec4 texture2DProj(sampler2D sampler, vec3 coord, float bias);',
  'vec4 texture2DProj(sampler2D sampler, vec4 coord, float bias);',
  'vec4 texture3D(sampler3D sampler, vec3 coord, float bias);', 'vec4 texture3DProj(sampler3D sampler, vec4 coord, float bias);',
  'vec4 textureCube(samplerCube sampler, vec3 coord, float bias);',
  'vec4 shadow1D(sampler1DShadow sampler, vec3 coord, float bias);', 'vec4 shadow2D(sampler2DShadow sampler, vec3 coord, float bias);',
  'vec4 shadow1DProj(sampler1DShadow sampler, vec4 coord, float bias);', 'vec4 shadow2DProj(sampler2DShadow sampler, vec4 coord, float bias);']
# glslang declares the array functions' bias forms in both stages; they are fragment-only in GL (EXT_texture_array).
others = ['float noise1(genType x);', 'vec2 noise2(genType x);', 'vec3 noise3(genType x);', 'vec4 noise4(genType x);']

def table(name, lines, doc):
    body = ',\n'.join(f'    "{l}"' for l in lines)
    return f'{doc}\nlet {name}: [StaticString; {len(lines)}] = [\n{body}]\n'
out = ['// Generated by tools/glsl_desktop_builtins.py: desktop GLSL 1.30 to 3.30\'s',
       '// builtin functions beyond the ES tables\' (glsl_builtins.yugo), gated by the version that brings each. Texture functions',
       '// follow GLSL 3.30\'s section 8.7 over every sampler type of its version (rectangles and buffers from 1.40, multisample',
       '// textures from 1.50); the deprecated forms are glslang\'s (every desktop version but forward-compatible contexts). gsampler',
       '// lines are written for float, int and uint (glsl_expand_builtins). Parameters are named as the lowering reads them.', '']
for v in (130, 140, 150):
    out.append(table(f'glsl_desktop_textures_{v}', common[v], f'// Both stages, from {v / 100:.2f}.'))
for v in (130, 140):
    out.append(table(f'glsl_desktop_bias_textures_{v}', fragment[v], f'// The fragment stage\'s bias forms, from {v / 100:.2f}.'))
out.append(table('glsl_desktop_legacy_textures', legacy, '// The deprecated texture functions, both stages.'))
out.append(table('glsl_desktop_legacy_bias_textures', legacy_fragment, '// ... and the fragment stage\'s bias forms.'))
out.append(table('glsl_desktop_noise', others, '// noise1 to noise4 (deprecated; Rumi\'s return zeros, as Mesa\'s do).'))
Path(sys.argv[1]).write_text('\n'.join(out))
print({v: len(common[v]) for v in common}, {v: len(fragment[v]) for v in fragment})
