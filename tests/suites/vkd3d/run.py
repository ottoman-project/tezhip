#!/usr/bin/env python3
"""Tezhip's external test suites, X1, X4 and X5 (tests/suites/README.md): one vkd3d .shader_test through
a shader runner over Tezhip (X1 D3D11, X5 D3D12), or with --function one test function of vkd3d's
d3d12.c API tests (X4, VKD3D_TEST_FILTER), its outcome classified against an expectations file.

vkd3d's report lines are `file:line: [context: ]Test failed: ...`, `Todo succeeded: ...` (a
failure: a todo that passes), `Todo: ...` (an expected failure), `Bug: ...`, `Test skipped: ...`,
and a closing `NAME: N tests executed (F failures, S skipped, T todo, B bugs).` The test
passes when the run finishes and every failure is a recorded deviation (a deviation's `kind`, by
default `Test failed`, may name `Todo succeeded`); the result (counts, each
unexpected failure) is written as JSON next to the log.

Usage: run.py <runner> <test.shader_test | function> <expectations.json> <results dir> [timeout seconds] [--function]
       [--runner-arg=ARG ...] [--env=NAME=VALUE ...]: arguments for the runner before the test, and
       environment for it (X6: --runner-arg=--sm-min --runner-arg=6.0)."""
import json, os, re, subprocess, sys

arguments = [a for a in sys.argv[1:] if a != '--function' and not a.startswith(('--runner-arg=', '--env='))]
function = '--function' in sys.argv[1:]
runner_args = [a.split('=', 1)[1] for a in sys.argv[1:] if a.startswith('--runner-arg=')]
extra_env = dict(a.split('=', 1)[1].split('=', 1) for a in sys.argv[1:] if a.startswith('--env='))
runner, test, expectations_path, results, *rest = arguments
timeout = int(rest[0]) if rest else 240
name = test if function else os.path.splitext(os.path.basename(test))[0]
os.makedirs(results, exist_ok=True)
deviations = json.load(open(expectations_path))['deviations']

status = 'finished'
try:
    command, env = ([runner], dict(os.environ, VKD3D_TEST_FILTER=test)) if function else ([runner, *runner_args, test], None)
    if extra_env:
        env = dict(env or os.environ, **extra_env)
    run = subprocess.run(command, capture_output=True, text=True, errors='replace', timeout=timeout, env=env)
    output, code = run.stdout + run.stderr, run.returncode
except subprocess.TimeoutExpired as e:
    output = (e.stdout or b'').decode(errors='replace') if isinstance(e.stdout, bytes) else (e.stdout or '')
    status, code = 'timeout', None
open(os.path.join(results, name + '.log'), 'w').write(output)

line = re.compile(r'^(?P<file>[\w.]+):(?P<line>\d+): (?:(?P<context>.*?): )?(?P<kind>Test failed|Todo succeeded|Todo|Bug|Fixed bug|Test skipped): (?P<message>.*)$')
# The closing summary ends its line; a message vkd3d prints without a newline (one of d3d12.c's
# skips) may come before it.
summary = re.compile(r'(?:^|(?<=[.\s]))\w+: (\d+) tests executed \((\d+) failures, (\d+) skipped, (\d+) todo, (\d+) bugs\)\.$')
counts, failures, expected = None, [], {d['id']: 0 for d in deviations}
# The compat layer's reports (compat/windows.h, tezhip_suites_hr): failed calls, and why a device
# was removed.
removals = [t for t in output.splitlines() if t.startswith('tezhip-suites: ') and 'the device was removed' in t]
for text in output.splitlines():
    m = summary.search(text)
    if m:
        counts = dict(zip(['executed', 'failures', 'skipped', 'todo', 'bugs'], map(int, m.groups())))
        continue
    m = line.match(text)
    if not m or m['kind'] not in ('Test failed', 'Todo succeeded'):
        continue
    # A deviation records `Test failed` lines, or with its `kind` `Todo succeeded` ones: checks
    # vkd3d marks todo for its own shortfall, which Tezhip passes as Direct3D does. Its `test`, when
    # given, limits it to that test (function or file stem).
    deviation = next((d for d in deviations if m['kind'] == d.get('kind', 'Test failed') and m['file'] == d['file'] and
                      d.get('test', name) == name and re.match(d['message'], m['message'])), None)
    if deviation:
        expected[deviation['id']] += 1
    else:
        failures.append(text)
if status == 'finished' and code is not None and code < 0:
    status = f'signal {-code}'
elif status == 'finished' and counts is None:
    status = 'no summary'
over = [d['id'] for d in deviations if expected[d['id']] > d.get('per_run', expected[d['id']])]
passed = status == 'finished' and not failures and not over
result = {'test': name, 'status': status, 'exit': code, 'counts': counts, 'deviations': expected, 'unexpected': failures, 'removals': removals, 'passed': passed}
json.dump(result, open(os.path.join(results, name + '.json'), 'w'), indent=1)
print(f'{name}: {status}, {counts}, deviations {expected}, unexpected {len(failures)}')
for f in removals + failures[:40]:
    print('  ' + f)
sys.exit(0 if passed else 1)
