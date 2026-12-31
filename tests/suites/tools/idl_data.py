#!/usr/bin/env python3
"""Tezhip's external test suites (tests/suites/README.md): the SDK data declarations third-party D3D11
tests name that Tezhip's header leaves out, generated from Wine's IDL files (pinned with X2's tests).

Only data is generated, never an interface's methods: constants (`const` and cpp_quote'd
#defines), enumerations and their enumerators, plain structures and type aliases, and the IID of
every interface. An interface Tezhip's header does not declare is opaque, with IUnknown's three
methods alone, so a test can ask Tezhip's QueryInterface for it and release it; a test that calls
its other methods does not compile and is recorded as such (tests/suites/wine/adapt.py). A name the known headers already declare is never declared again:
an enumeration Tezhip's header has gains its missing enumerators as macros of its type.

From --codes headers (winerror.h), each numeric #define not known: an error code (HRESULT through
_HRESULT_TYPEDEF_) or a Win32 error number.

Usage: idl_data.py --known <header>... --idl <file.idl>... [--codes <header.h>...] --output <header.h>"""
import argparse, re

parser = argparse.ArgumentParser()
parser.add_argument('--known', nargs='+', required=True)
parser.add_argument('--idl', nargs='+', required=True)
parser.add_argument('--codes', nargs='*', default=[], help="C headers of numeric #defines (winerror.h's codes)")
parser.add_argument('--output', required=True)
args = parser.parse_args()

def strip_comments(text):
    text = re.sub(r'/\*.*?\*/', ' ', text, flags=re.S)
    return re.sub(r'//[^\n]*', '', text)

known = set()
for path in args.known:
    known |= set(re.findall(r'\b[A-Za-z_]\w*\b', strip_comments(open(path).read())))
    # TEZHIP_D11_IID(Name, ...), TEZHIP_D10_IID and TEZHIP_SUITES_IID(Name, ...) declare IID_Name.
    known |= {'IID_' + n for n in re.findall(r'TEZHIP(?:_D11|_D10|_SUITES)_IID\(\s*(\w+)', open(path).read())}
base = {'void', 'char', 'short', 'int', 'long', 'float', 'double', 'signed', 'unsigned', 'const', 'struct', 'union', 'enum', 'volatile'}

out, values, skipped = [], {}, []

def evaluate(expr):
    """An enumerator's value from the IDL's own enumerators and constants, or None."""
    text = re.sub(r'\b(0x[0-9a-fA-F]+|\d+)[uUlL]*\b', r'\1', expr)
    try:
        return int(eval(re.sub(r'\b([A-Za-z_]\w*)\b', lambda m: str(values[m.group(1)]) if m.group(1) in values else m.group(1), text), {}))
    except Exception:
        return None

def types_known(body):
    """Whether every type a structure's fields name is declared (fields: `type words name[n];`)."""
    for field in [f.strip() for f in body.split(';') if f.strip()]:
        for size in re.findall(r'\[([^\]]*)\]', field):     # array sizes: numbers or declared constants
            if any(w not in known for w in re.findall(r'[A-Za-z_]\w*', size)):
                return False
        field = re.sub(r'\[[^\]]*\]', ' ', field)
        words = re.findall(r'[A-Za-z_]\w*', field)
        if len(words) < 2:
            return False
        for w in words[:-1]:
            if w not in base and w not in known:
                return False
    return True

def emit_enum(tag, body, name):
    """An enumeration `typedef enum tag { body } name;`: declared whole when Tezhip's header lacks `name`, else its
    enumerators the header lacks, as constants of the header's type."""
    entries, previous = [], -1
    for item in [i.strip() for i in body.split(',') if i.strip()]:
        m = re.match(r'([A-Za-z_]\w*)\s*(?:=\s*(.+))?$', item, re.S)
        if not m:
            return skipped.append(f'enum {name}: unreadable {item!r}')
        expr = m.group(2).strip() if m.group(2) else None
        value = evaluate(expr) if expr is not None else previous + 1
        if value is None:
            return skipped.append(f'enum {name}: {m.group(1)} = {expr!r} not evaluated')
        values[m.group(1)] = value
        previous = value
        entries.append((m.group(1), value))
    missing = [(n, v) for n, v in entries if n not in known]
    if name not in known:
        if tag in known:
            out.append(f'typedef enum {tag} {name};')
            out.extend(f'#define {n} (({name}){v:#x})' if v >= 0 else f'#define {n} (({name})({v}))' for n, v in missing)
        elif missing:
            out.append(f'typedef enum {tag} {{ ' + ', '.join(f'{n} = {v:#x}' if v >= 0 else f'{n} = {v}' for n, v in missing) + f' }} {name};')
        else:
            out.append(f'typedef int {name};')
        known.update({tag, name})
    elif missing:
        out.extend(f'#define {n} (({name}){v:#x})' if v >= 0 else f'#define {n} (({name})({v}))' for n, v in missing)
    known.update(n for n, _ in missing)

for path in args.idl:
    text = strip_comments(open(path).read())
    # A macro continued over several cpp_quote lines (each ending in a backslash) is one.
    while True:
        joined = re.sub(r'\\\\"\s*\)\s*cpp_quote\("', ' ', text)
        if joined == text: break
        text = joined
    # Attributes of declarations ([size_is(n)] and the like), not of interfaces, which carry uuids.
    position = 0
    pattern = re.compile(
        r'cpp_quote\("((?:[^"\\]|\\.)*)"\)'                                     # 1 cpp_quote
        r'|\bconst\s+(?:unsigned\s+|signed\s+)?\w+\s+(\w+)\s*=\s*([^;]+);'       # 2,3 constant
        r'|\btypedef\s+enum\s+(\w+)\s*\{([^}]*)\}\s*(\w+)\s*;'                  # 4,5,6 enumeration (tag, body, name)
        r'|\btypedef\s+struct\s+(\w+)\s*\{((?:[^{}]|\{[^{}]*\})*)\}\s*(\w+)\s*;'  # 7,8,9 structure
        r'|\btypedef\s+(?!struct|enum|union|interface)([\w\s\*]+?)\s+(\w+)\s*;'  # 10,11 alias
        r'|\[([^\[\]]*\buuid\(([0-9a-fA-F-]{36})\)[^\[\]]*)\]\s*interface\s+(\w+)'  # 12,13,14 interface
    )
    for m in pattern.finditer(text):
        if m.group(1) is not None:
            line = m.group(1).encode().decode('unicode_escape')
            d = re.match(r'\s*#\s*define\s+(\w+)(\([^)]*\))?(\s.*)?$', line, re.S)
            if d and d.group(1) not in known and not d.group(1).startswith('__') and d.group(3):
                out.append(f'#define {d.group(1)}{d.group(2) or ""}{" ".join(d.group(3).split()) if d.group(2) else d.group(3)}')
                known.add(d.group(1))
        elif m.group(2):
            name, expr = m.group(2), m.group(3).strip()
            v = evaluate(expr)
            if v is not None:
                values[name] = v
            if name not in known:
                out.append(f'#define {name} ({expr})')
                known.add(name)
        elif m.group(4):
            emit_enum(m.group(4), m.group(5), m.group(6))
        elif m.group(7):
            name, body, alias = m.group(7), re.sub(r'\[[^\]]*\]\s*(?=[A-Za-z_])', '', m.group(8)), m.group(9)
            if alias in known:
                continue
            if '{' in body or not types_known(body):
                skipped.append(f'struct {alias}: a field type not declared')
                continue
            out.append(f'typedef struct {name} {{' + ' '.join(body.split()) + f'}} {alias};')
            known.update({name, alias})
        elif m.group(11):
            source, name = ' '.join(m.group(10).split()), m.group(11)
            if name in known:
                continue
            if all(w in base or w in known for w in re.findall(r'[A-Za-z_]\w*', source)):
                out.append(f'typedef {source} {name};')
                known.add(name)
        elif m.group(14):
            name, guid = m.group(14), m.group(13)
            if name not in known:
                # Tezhip's header lacks the interface: opaque, with IUnknown's three methods alone
                # (every interface's first), so a test can ask for it and release it.
                out.append(f'typedef struct {name} {name};')
                out.extend(f'#define {name}_{method}(This{args}) (((IUnknown *)(This))->lpVtbl->{method}((IUnknown *)(This){args}))'
                           for method, args in (('QueryInterface', ', riid, object'), ('AddRef', ''), ('Release', '')))
                known.add(name)
            if 'IID_' + name in known:
                continue
            g = guid.split('-')
            b = g[3] + g[4]
            out.append(f'TEZHIP_SUITES_IID({name}, 0x{g[0]}, 0x{g[1]}, 0x{g[2]}, ' + ', '.join('0x' + b[k:k + 2] for k in range(0, 16, 2)) + ')')
            known.add('IID_' + name)

for path in args.codes:
    for m in re.finditer(r'^#define\s+([A-Za-z_]\w*)\s+(_HRESULT_TYPEDEF_\(\s*)?(-?(?:0x[0-9A-Fa-f]+|\d+))[uUlL]*\s*\)?\s*$',
                         strip_comments(open(path).read()), re.M):
        name, hresult, value = m.group(1), m.group(2), m.group(3)
        if name in known or name.startswith('_'):
            continue
        out.append(f'#define {name} ((HRESULT){value})' if hresult else f'#define {name} ({value})')
        known.add(name)

with open(args.output, 'w') as f:
    f.write("/* Generated by tests/suites/tools/idl_data.py from Wine's IDL files (suites/suites.lock.json): the SDK data\n"
            " * declarations Tezhip's header leaves out. */\n#ifndef TEZHIP_SUITES_SDK_H\n#define TEZHIP_SUITES_SDK_H\n")
    f.write('\n'.join(out) + '\n')
    if skipped:
        f.write('/* Not generated:\n' + '\n'.join(' * ' + s for s in skipped) + '\n */\n')
    f.write('#endif\n')
print(f'{len(out)} declarations, {len(skipped)} not generated')
