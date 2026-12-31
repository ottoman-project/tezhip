#!/usr/bin/env python3
"""Tezhip's external test suites, X2 and X3 (tests/suites/README.md): one of Wine's test functions (d3d11's,
or with --module dxgi DXGI's), alone in
its process (TEZHIP_SUITES_TEST), single-threaded (WINETEST_NO_MT_D3D), on the "windows" platform
(todo_wine checks must pass, as on Windows), classified against tests/suites/wine/expectations.json.

Wine's report lines are `d3d11.c:<line>: [<context>: ]Test failed: ...`, `Test succeeded inside
todo block: ...` (a failure), `Test marked todo: ...`, `Tests skipped: ...`, and a closing
`<pid>:d3d11: N tests executed (T marked as todo, F as flaky, X failures), S skipped.` A test the
adaptation dropped (it does not compile against Tezhip's header) exits 77, which CTest reports as
skipped; its reason is in the result. A test that checked nothing, skipping all it would test, exits 78.

Usage: run.py [--module <name>] <executable> <test> <adaptation.json> <expectations.json> <results dir> [timeout]"""
import json, os, re, subprocess, sys

arguments = sys.argv[1:]
module = 'd3d11'
if arguments[:1] == ['--module']:
    module, arguments = arguments[1], arguments[2:]
executable, test, adaptation, expectations_path, results, *rest = arguments
timeout = int(rest[0]) if rest else 600
os.makedirs(results, exist_ok=True)
deviations = json.load(open(expectations_path))['deviations']
record = json.load(open(adaptation))
dropped = next((d for d in record['dropped'] if d['item'] == test), None)
if dropped:
    result = {'test': test, 'status': 'not compiled', 'error': f"line {dropped['line']}: {dropped['error']}", 'passed': False}
    json.dump(result, open(os.path.join(results, test + '.json'), 'w'), indent=1)
    print(f"{test}: not compiled against Tezhip's header: {result['error']}")
    sys.exit(77)

env = dict(os.environ, TEZHIP_SUITES_TEST=test, WINETEST_NO_MT_D3D='1', WINETEST_PLATFORM='windows', WINETEST_DEBUG='1')
status = 'finished'
try:
    run = subprocess.run([executable, module], capture_output=True, text=True, errors='replace', timeout=timeout, env=env)
    output, code = run.stdout + run.stderr, run.returncode
except subprocess.TimeoutExpired as e:
    output = e.stdout.decode(errors='replace') if isinstance(e.stdout, bytes) else (e.stdout or '')
    status, code = 'timeout', None
open(os.path.join(results, test + '.log'), 'w').write(output)

line = re.compile('^' + re.escape(module) + r'\.c:(?P<line>\d+):\S* (?P<kind>Test failed|Test succeeded inside todo block|Test succeeded inside flaky todo block|Test marked todo|Test marked flaky|Tests skipped): (?P<message>.*)$')
summary = re.compile(r'^[0-9a-f]+:' + re.escape(module) + r':\S* (\d+) tests executed \((\d+) marked as todo, (\d+) as flaky, (\d+) failures?\), (\d+) skipped\.$')
counts, failures, expected = None, [], {d['id']: 0 for d in deviations}
for text in output.splitlines():
    m = summary.match(text)
    if m:
        counts = dict(zip(['executed', 'todo', 'flaky', 'failures', 'skipped'], map(int, m.groups())))
        continue
    m = line.match(text)
    if not m or m['kind'] not in ('Test failed', 'Test succeeded inside todo block'):
        continue
    # A deviation may be limited to one test and to report lines of the source (`test`, `lines`).
    deviation = next((d for d in deviations if re.search(d['message'], m['message']) and d.get('test', test) == test
                      and int(m['line']) in d.get('lines', [int(m['line'])])), None)
    if deviation:
        expected[deviation['id']] += 1
    else:
        failures.append(text)
removals = [t for t in output.splitlines() if t.startswith('tezhip-suites: ') and 'the device was removed' in t]
if status == 'finished' and code is not None and code < 0:
    status = f'signal {-code}'
elif status == 'finished' and counts is None:
    status = 'no summary'
elif status == 'finished' and counts['executed'] == 0 and counts['skipped'] > 0 and not failures:
    # The test checked nothing: it skipped all it would test (no device, a feature not offered). That is no pass.
    status = 'skipped'
passed = status == 'finished' and not failures
result = {'test': test, 'status': status, 'exit': code, 'counts': counts, 'deviations': expected, 'unexpected': failures,
          'removals': removals, 'passed': passed}
json.dump(result, open(os.path.join(results, test + '.json'), 'w'), indent=1)
print(f'{test}: {status}, {counts}, deviations {expected}, unexpected {len(failures)}')
for f in removals + failures[:40]:
    print('  ' + f)
sys.exit(0 if passed else 78 if status == 'skipped' else 1)
