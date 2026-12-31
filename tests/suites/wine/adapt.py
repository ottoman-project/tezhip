#!/usr/bin/env python3
"""Tezhip's external test suites, X2 and X3 (tests/suites/README.md): one of Wine's test files
(dlls/d3d11/tests/d3d11.c, dlls/dxgi/tests/dxgi.c) adapted to Tezhip's D3D11 header, in the build tree.

The source is split into its top-level items (functions, data, declarations; preprocessor lines
stay as they are), compiled, and every item with an error is dropped, again until it compiles:
an item that uses an interface Tezhip's header does not declare (D3D10's, video, keyed mutexes,
later devices) is dropped, then the items that use it. No item is edited, with two exceptions:
- START_TEST's statements that name a dropped item are dropped one by one (each whole);
- each `queue_test(...)`, `queue_for_each_feature_level(...)`, `run_on_d3d10(...)` (DXGI's) and
  direct `test_...(...);` call in
  START_TEST runs only when tezhip_suites_selected (compat/win32.c) names its test, so one test can
  run in a process of its own.
Errors in a header (Tezhip's or the compat layer's) are the compat layer's to fix: they stop the
adaptation. The record (JSON) lists each dropped item with its first error.

Usage: adapt.py <source.c> <output.c> <record.json> <compiler> [compiler arguments...]
       adapt.py --list <source.c>   (START_TEST's queued tests, in order, separated by ';')"""
import json, re, subprocess, sys

list_only = sys.argv[1:2] == ['--list']
if list_only:
    source, output, record, compiler, flags = sys.argv[2], None, None, None, []
else:
    source, output, record, compiler, *flags = sys.argv[1:]
lines = open(source).read().split('\n')
module_file = source.replace('\\', '/').split('/')[-1]   # d3d11.c or dxgi.c: the name Wine's report lines carry

def items_of(lines):
    """Top-level items as [first line, last line] (0-based, inclusive), with their kinds."""
    items, depth, start, i = [], 0, None, 0
    in_comment = False
    skip_depth = 0          # inside #if 0 ... #endif (HLSL source in Wine's tests)
    while i < len(lines):
        line = lines[i]
        stripped = line.strip()
        if skip_depth:
            if re.match(r'#\s*(if|ifdef|ifndef)\b', stripped): skip_depth += 1
            elif re.match(r'#\s*endif\b', stripped): skip_depth -= 1
            i += 1; continue
        if not in_comment and re.match(r'#\s*if\s+0\b', stripped):
            skip_depth = 1; i += 1; continue
        if depth == 0 and start is None and not in_comment and stripped.startswith('#'):
            end = i
            while lines[end].rstrip().endswith('\\'): end += 1
            items.append(('pre', i, end)); i = end + 1; continue
        # Braces outside strings, characters and comments.
        j, text = 0, line
        while j < len(text):
            c = text[j]
            if in_comment:
                if text.startswith('*/', j): in_comment = False; j += 2; continue
                j += 1; continue
            if text.startswith('/*', j): in_comment = True; j += 2; continue
            if text.startswith('//', j): break
            if c in '"\'':
                q = c; j += 1
                while j < len(text) and text[j] != q:
                    j += 2 if text[j] == '\\' else 1
                j += 1; continue
            if start is None and not c.isspace(): start = i
            if c == '{': depth += 1
            elif c == '}':
                depth -= 1
                if depth == 0 and not re.match(r'\s*;', text[j + 1:]) and re.match(r'\s*$', text[j + 1:]) and \
                        not re.match(r'^\s*(typedef\s+)?(struct|union|enum)\b', lines[start]):
                    items.append(('item', start, i)); start = None
            elif c == ';' and depth == 0 and start is not None:
                items.append(('item', start, i)); start = None
            j += 1
        if start is None and not stripped and not in_comment:
            pass
        i += 1
    return items

items = items_of(lines)
def name_of(first, last):
    text = ' '.join(lines[first:last + 1])
    m = re.search(r'\b(\w+)\s*\(', text.split('{')[0]) if '{' in text else None
    if m: return m.group(1)
    m = re.search(r'\b(\w+)\s*(\[[^\]]*\])*\s*(=|;)', text)
    return m.group(1) if m else f'line {first + 1}'
start_test = next(k for k, (kind, a, b) in enumerate(items) if kind == 'item' and lines[a].startswith('START_TEST('))

def queued(a, b):
    """START_TEST's queue statements (one or more lines each): (first line, last line, test)."""
    found, n = [], a
    while n <= b:
        # A queued test, or one START_TEST calls itself after the queue (test_instanced_draw).
        # DXGI's (X3) run_on_d3d10(test_...) and run_on_d3d12(test_...) as well, and the older tests
        # Direct3D 9's and 8's visual.c name the other way round (depth_clamp_test()).
        # A test called with arguments as well (reflection.c's test_reflection_bound_resources(blob, ...), twice).
        if re.match(r'\s*(queue_\w+\(|run_on_\w+\(|test_\w+\(|\w+_test\(\);)', lines[n]):
            end = n
            while not lines[end].rstrip().endswith(';'): end += 1
            # A direct call is its function's test (test_reflection_bound_resources(test_..._blob, ...)); a queue
            # statement's test is the last named.
            direct = re.match(r'\s*(test_\w+)\(', lines[n])
            test = direct.group(1) if direct else re.findall(r'\b(test_\w+|\w+_test)\b', ' '.join(lines[n:end + 1]))[-1]
            found.append((n, end, test)); n = end + 1
        else:
            n += 1
    return found

_, a, b = items[start_test]
if list_only:
    print(';'.join(dict.fromkeys(t for _, _, t in queued(a, b))))
    sys.exit(0)
# START_TEST's test calls, made selectable: the condition prefixes each statement's first line.
statements = queued(a, b)
for first, last, test in statements:
    indent = re.match(r'\s*', lines[first]).group(0)
    lines[first] = f'{indent}if (tezhip_suites_selected("{test}")) {lines[first].lstrip()}'

dropped, dropped_lines, rounds = {}, set(), 0
def write(path):
    keep = set()
    for k, (kind, a, b) in enumerate(items):
        if k in dropped: continue
        keep.update(range(a, b + 1))
    text = ['#include "prelude.h"', 'int tezhip_suites_selected(const char *test);', f'#line 1 "{module_file}"']
    for n, line in enumerate(lines):
        # Lines outside every item (blank lines, comments) are kept, so line numbers stay the source's.
        inside = any(a <= n <= b for (_, a, b) in items)
        text.append(line if (n in keep or not inside) and n not in dropped_lines else '')
    open(path, 'w').write('\n'.join(text) + '\n')

def item_at(n):
    for k, (kind, a, b) in enumerate(items):
        if a <= n <= b: return k
    return None

while True:
    rounds += 1
    write(output)
    run = subprocess.run([compiler, '-fsyntax-only', '-ferror-limit=0', '-w', *flags, output], capture_output=True, text=True)
    errors = [m for m in re.finditer(r'^(.*?):(\d+):\d+: error: (.*)$', run.stderr, re.M)]
    if not errors:
        break
    progress = False
    for e in errors:
        if not e.group(1).endswith(module_file):
            sys.exit(f'adapt.py: an error in a header, the compat layer\'s to fix:\n{e.group(0)}')
        n = int(e.group(2)) - 1
        k = item_at(n)
        if k is None:
            sys.exit(f'adapt.py: an error outside every item:\n{e.group(0)}')
        if k == start_test:
            # A statement over several lines (a call with arguments) goes whole.
            span = next(((f, l) for f, l, _ in statements if f <= n <= l), (n, n))
            for line in range(span[0], span[1] + 1):
                if line not in dropped_lines: dropped_lines.add(line); progress = True
            continue
        if k not in dropped:
            dropped[k] = (name_of(items[k][1], items[k][2]), items[k][1] + 1, e.group(3)); progress = True
    if not progress or rounds > 60:
        sys.exit('adapt.py: no progress dropping items:\n' + run.stderr[:4000])

functions = [name_of(a, b) for k, (kind, a, b) in enumerate(items) if kind == 'item' and lines[a].startswith('static void test_')]
json.dump({'source': source, 'rounds': rounds, 'items': len(items),
           'dropped': [{'item': n, 'line': l, 'error': m} for n, l, m in sorted(dropped.values(), key=lambda d: d[1])],
           'start_test_lines_dropped': [n + 1 for n in sorted(dropped_lines)],
           'tests': [n for n in functions], 'tests_dropped': sorted(n for n, _, _ in dropped.values() if n in functions)},
          open(record, 'w'), indent=1)
print(f'adapt.py: {len(items)} items, {len(dropped)} dropped in {rounds} rounds; '
      f'{len(functions) - sum(1 for n, _, _ in dropped.values() if n in functions)} of {len(functions)} test functions kept')
