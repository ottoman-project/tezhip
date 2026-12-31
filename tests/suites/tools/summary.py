#!/usr/bin/env python3
"""Tezhip's external test suites (tests/suites/README.md): a Markdown triage report of one suite run's
results (the JSON files tests/suites/vkd3d/run.py writes, one per test file).

Each file is classified by how it ended: passed (every failure a recorded deviation); crashed
after Tezhip removed the device (with the removal's execution error); crashed after a call Tezhip
refused (the runner goes on with the NULL object, as on Windows it would); failed checks; or a
timeout. Refused calls and removals are grouped with the files that hit them.

Usage: summary.py <results dir> <title> [--library <path>]"""
import argparse, collections, glob, json, os, re

parser = argparse.ArgumentParser()
parser.add_argument('results')
parser.add_argument('title')
parser.add_argument('--library', default='')
args = parser.parse_args()
results = sorted((json.load(open(f)) for f in glob.glob(os.path.join(args.results, '*.json'))), key=lambda r: r['test'])

def refusals(r):
    """The calls Tezhip refused, from the compat layer's reports in the run's log."""
    log = os.path.join(args.results, r['test'] + '.log')
    calls = []
    if not os.path.exists(log):
        return calls
    for line in open(log, errors='replace'):
        m = re.match(r'^tezhip-suites: (\S+) returned (0x[0-9a-f]+)', line)
        # The runner's feature queries are a recorded deviation; DXGI_ERROR_DEVICE_REMOVED is
        # every later call's answer once a removal (reported apart) has happened.
        if m and m.group(1) != 'ID3D11Device::CheckFeatureSupport' and m.group(2) != '0x887a0005':
            calls.append((m.group(1), m.group(2)))
    return calls

totals = collections.Counter()
outcome = {}
removed = collections.defaultdict(list)
refused = collections.defaultdict(list)
for r in results:
    for k, v in (r.get('counts') or {}).items():
        totals[k] += v
    for k, v in (r['deviations'].items() if r.get('counts') else []):
        totals['deviation ' + k] += v
    calls = refusals(r)
    for call in sorted(set(calls)):
        refused[call].append(r['test'])
    for text in r.get('removals', []):
        m = re.search(r'\(reason (0x\w+)\): (.*)$', text)
        removed[(m.group(1), m.group(2))].append(r['test'])
    if r['passed']:
        outcome[r['test']] = 'passed'
    elif r['status'] == 'not compiled':
        outcome[r['test']] = 'not compiled'
    elif r['status'] == 'skipped':
        outcome[r['test']] = 'skipped everything'
    elif r['status'] == 'timeout':
        outcome[r['test']] = 'timeout'
    elif r['status'] != 'finished':
        outcome[r['test']] = 'crashed after a device removal' if r.get('removals') else ('crashed after a refused call' if calls else 'crashed')
    else:
        outcome[r['test']] = 'failed checks'

print(f'# {args.title}\n')
if args.library:
    print(f'Library: `{args.library}`.\n')
by = collections.Counter(outcome.values())
print(f'{len(results)} tests: ' + ', '.join(f'{v} {k}' for k, v in by.most_common()) + '.\n')
deviated = ', '.join(f"{v} the recorded deviation {k[10:]}" for k, v in totals.items() if k.startswith('deviation ') and v)
print(f"Checks: {totals['executed']} executed, {totals['failures']} failed" + (f" (of which {deviated})" if deviated else '')
      + f", {totals['skipped']} skipped, {totals['todo']} todo" + (f", {totals['bugs']} bugs" if 'bugs' in totals else '')
      + ", in the runs that finished; a crashed run's counts are lost with its summary.\n")
uncompiled = [r for r in results if outcome[r['test']] == 'not compiled']
if uncompiled:
    print("## Not compiled against Tezhip's header\n")
    print('| Test | First error |\n|---|---|')
    for r in uncompiled:
        print(f"| {r['test']} | `{r['error']}` |")
    print()
if removed:
    print('## Device removals\n')
    print('| Reason | Execution error | Files |\n|---|---|---|')
    for (reason, error), tests in sorted(removed.items(), key=lambda x: -len(x[1])):
        print(f'| {reason} | `{error}` | {len(tests)}: {", ".join(tests)} |')
    print()
if refused:
    print('## Calls Tezhip refused\n')
    print('A refusal is not a defect by itself: the tests make invalid calls on purpose. It matters where a check '
          'of the test fails or the test crashes after it.\n')
    print('| Call | HRESULT | Files |\n|---|---|---|')
    for (call, hr), tests in sorted(refused.items(), key=lambda x: (-len(x[1]), x[0])):
        print(f'| {call} | {hr} | {len(tests)}: {", ".join(tests)} |')
    print()
failed = [r for r in results if outcome[r['test']] == 'failed checks']
if failed:
    print('## Unexpected failures of the files that finished\n')
    for r in failed:
        print(f"- **{r['test']}** ({len(r['unexpected'])}):")
        for line in r['unexpected'][:6]:
            print(f'  - `{line}`')
        if len(r['unexpected']) > 6:
            print(f"  - and {len(r['unexpected']) - 6} more")
    print()
print('## Files\n')
print('| Test | Outcome | Executed | Failed | Skipped | Todo | Unexpected failures |\n|---|---|---|---|---|---|---|')
for r in results:
    c = r.get('counts') or {}
    print(f"| {r['test']} | {outcome[r['test']]} | {c.get('executed', '')} | {c.get('failures', '')} | {c.get('skipped', '')} | {c.get('todo', '')} | {len(r.get('unexpected', []))} |")
