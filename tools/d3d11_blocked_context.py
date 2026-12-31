#!/usr/bin/env python3
"""Writes src/d3d11/context_blocked.yugo: the immediate context's vtable while a device context state emulating
ID3D10Device is active. Windows drops the D3D11 context's calls then: its setters, draws and
copies do nothing, and its getters answer an empty pipeline (Wine's d3d11 tests, test_device_context_state). The
Direct3D 10 face reaches the same state through the context's functions, not this vtable, and works.

- Slots that keep working (IUnknown, GetDevice, private data, GetType, GetContextFlags, Map and Unmap, queries,
  Flush, FinishCommandList, GetResourceMinLOD, SwapDeviceContextState; D3D11.3 and 11.4's Flush1, Signal and Wait,
  IsAnnotationEnabled and GetHardwareProtectionState, and the tile mappings and pools, which are resources' rather than
  the pipeline's) take context_methods' functions
  (src/d3d11/context_com.yugo).
- Getters answer what a cleared context answers: nil objects, zero values, no viewports or scissors, a blend factor
  of ones with a full sample mask; but PSGetSamplers leaves its output as it was, as Windows' does.
- The rest do nothing.

Slot signatures come from the D3D11 bindings yugoc generated from include/tezhip/d3d11.h (abi/d3d11.api), so the
functions match what Yugo expects; run a build first.

Usage: d3d11_blocked_context.py [--check]   (--check: fail if the file is not up to date)"""
import glob, os, re, sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
output = root / 'src/d3d11/context_blocked.yugo'
INTERFACE = 'ID3D11DeviceContext4'

bindings = sorted(glob.glob(str(root / 'build/.yugo/*/*/*/actions/d3d11_api/out/bindings/d3d11_api.yugo')), key=os.path.getmtime)
if not bindings:
    sys.exit('no D3D11 bindings under build/.yugo: build first (yugoc build)')
text = open(bindings[-1]).read()
m = re.search(rf'public struct {INTERFACE}Vtbl \{{(.*?)\n\}}', text, re.S)
if not m:
    sys.exit(f'{INTERFACE}Vtbl not found in {bindings[-1]}')
slots = re.findall(r'public var (\w+): unsafe \((.*)\) -> (\S+)', m.group(1))

KEEP = {'QueryInterface', 'AddRef', 'Release', 'GetDevice', 'GetPrivateData', 'SetPrivateData', 'SetPrivateDataInterface',
        'Map', 'Unmap', 'Begin', 'End', 'GetData', 'Flush', 'GetType', 'GetContextFlags', 'FinishCommandList',
        'GetResourceMinLOD', 'SwapDeviceContextState', 'Flush1', 'Signal', 'Wait', 'IsAnnotationEnabled', 'GetHardwareProtectionState',
        'UpdateTileMappings', 'CopyTileMappings', 'ResizeTilePool'}
methods = (root / 'src/d3d11/context_com.yugo').read_text()
table = re.search(r'static let context_methods: dx\.ID3D11DeviceContext4Vtbl = dx\.ID3D11DeviceContext4Vtbl\((.*?)\)\n', methods, re.S)
kept = dict(re.findall(r'(\w+): ([^,\n]+(?:<[^>]*>)?)(?:,|$)', table.group(1)))


def split_types(params):
    """Splits a parameter list at top-level commas."""
    out, depth, start = [], 0, 0
    for i, c in enumerate(params):
        if c == '<': depth += 1
        elif c == '>': depth -= 1
        elif c == ',' and depth == 0:
            out.append(params[start:i].strip()); start = i + 1
    out.append(params[start:].strip())
    return out


def yugo_type(t):
    t = t.strip()
    for wrapper, prefix in (('UnsafeMutablePointer<', '*mut '), ('UnsafePointer<', '*')):
        if t.startswith(wrapper):
            return prefix + yugo_type(t[len(wrapper):-1])
    if t in ('Void', 'u8', 'u16', 'u32', 'u64', 'i8', 'i16', 'i32', 'i64', 'f32', 'f64', 'UInt', 'Int', 'Bool'):
        return t
    return 'dx.' + t


def snake(name):
    return re.sub(r'(?<=[a-z0-9])(?=[A-Z])|(?<=[A-Z])(?=[A-Z][a-z])', '_', name).lower()


def nil_array(array, count):
    return f'if {array} != nil {{ for k in 0..<Int({count}) {{ raw.offset({array}, by: k).pointee = nil }} }}'


def zero_array(array, count):
    return f'if {array} != nil {{ for k in 0..<Int({count}) {{ raw.offset({array}, by: k).pointee = 0 }} }}'


def nil_one(x): return f'if {x} != nil {{ {x}.pointee = nil }}'
def zero_one(x): return f'if {x} != nil {{ {x}.pointee = 0 }}'


def getter(slot):
    """The statements of a getter's empty answer, by its slot, or None for a slot that is no getter."""
    # Windows' PSGetSamplers leaves its output as it was (test_device_context_state); the other stages' answer nil.
    if slot == 'PSGetSamplers':
        return []
    if re.fullmatch(r'(VS|PS|GS|HS|DS|CS)Get(ConstantBuffers|ShaderResources|Samplers|UnorderedAccessViews)', slot):
        return [nil_array('a3', 'a2')]
    if re.fullmatch(r'(VS|PS|GS|HS|DS|CS)GetConstantBuffers1', slot):
        return [nil_array('a3', 'a2'), zero_array('a4', 'a2'), zero_array('a5', 'a2')]
    if re.fullmatch(r'(VS|PS|GS|HS|DS|CS)GetShader', slot):
        return [nil_one('a1'), zero_one('a3')]
    return {
        'IAGetInputLayout': [nil_one('a1')],
        'IAGetVertexBuffers': [nil_array('a3', 'a2'), zero_array('a4', 'a2'), zero_array('a5', 'a2')],
        'IAGetIndexBuffer': [nil_one('a1'), zero_one('a2'), zero_one('a3')],
        'IAGetPrimitiveTopology': [zero_one('a1')],
        'GetPredication': [nil_one('a1'), zero_one('a2')],
        'OMGetRenderTargets': [nil_array('a2', 'a1'), nil_one('a3')],
        'OMGetRenderTargetsAndUnorderedAccessViews': [nil_array('a2', 'a1'), nil_one('a3'), nil_array('a6', 'a5')],
        'OMGetBlendState': [nil_one('a1'), 'if a2 != nil { for k in 0..<4 { raw.offset(a2, by: k).pointee = 1 } }',
                            'if a3 != nil { a3.pointee = 0xffff_ffff }'],
        'OMGetDepthStencilState': [nil_one('a1'), zero_one('a2')],
        'SOGetTargets': [nil_array('a2', 'a1')],
        'RSGetState': [nil_one('a1')],
        'RSGetViewports': [zero_one('a1')],
        'RSGetScissorRects': [zero_one('a1')],
    }.get(slot)


out = ['// Generated by tools/d3d11_blocked_context.py from the D3D11 bindings: the immediate context\'s vtable while a',
       '// device context state emulating ID3D10Device is active. Do not edit.',
       'import d3d11_api as dx', 'import raw', '']
entries = []
for slot, params, result in slots:
    if slot in KEEP:
        if slot not in kept:
            sys.exit(f'{slot}: not in context_methods')
        entries.append(f'{slot}: {kept[slot].strip()}')
        continue
    types = [yugo_type(t) for t in split_types(params)]
    args = ', '.join([f'_ object: {types[0]}'] + [f'_ a{i}: {t}' for i, t in enumerate(types[1:], 1)])
    body = getter(slot)
    if body is None or (body == [] and result != 'Void'):
        if result != 'Void':
            sys.exit(f'{slot}: returns {result}; give it a kept function or a getter body')
        body = []
    name = f'blocked_{snake(slot)}'
    if body:
        out.append(f'unsafe func {name}({args}) {{')
        out += [f'    {line}' for line in body]
        out.append('}')
    else:
        out.append(f'unsafe func {name}({args}) {{}}')
    entries.append(f'{slot}: {name}')
lines, line = [], f'static let blocked_context_methods: dx.{INTERFACE}Vtbl = dx.{INTERFACE}Vtbl('
for k, entry in enumerate(entries):
    piece = entry + (')' if k == len(entries) - 1 else ', ')
    if len(line) + len(piece) > 120:
        lines.append(line.rstrip()); line = '    '
    line += piece
lines.append(line)
out += [''] + lines + ['']
content = '\n'.join(out)
if sys.argv[1:] == ['--check']:
    if not output.exists() or output.read_text() != content:
        sys.exit(f'{output.relative_to(root)} is not up to date: run tools/d3d11_blocked_context.py')
    print('blocked context vtable up to date')
else:
    output.write_text(content)
    print(f'{len(entries)} slots written to {output.relative_to(root)}')
