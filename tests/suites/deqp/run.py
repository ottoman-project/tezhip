#!/usr/bin/env python3
"""Suite X10's runner (tests/suites/README.md): one dEQP module's case list over Tezhip's EGL, in batches.

Each batch of cases runs in a process of its own (--deqp-caselist-file), its results read from the batch's
test log (.qpa). A case that takes its process down is recorded as Crash, one that outlives --timeout as
Timeout, and the batch goes on in a new process from the case after it. A process that stops between cases
(dEQP aborts its run after some errors, the case responsible recorded) goes on from the next case. The status of every case is dEQP's
(Pass, Fail, NotSupported, QualityWarning, CompatibilityWarning, ResourceError, InternalError, Crash,
Timeout); Pass, NotSupported, QualityWarning and CompatibilityWarning count as passes, as Khronos's
conformance does, and every other status fails unless the expectations file records it.

The expectations file maps case names, or fnmatch patterns over them, to the status expected and its
reason: {"dEQP-GLES2.functional.x.*": {"status": "Fail", "reason": "..."}}. An entry with "target": "vulkan"
or "metal" holds under that TEZHIP_GL_TARGET alone. A recorded case that passes is
reported as stale, unless its entry has "sometimes": true (its result depends on the GPU's scheduling). Writes into --results: results.json ({case: status}), failures.txt (unexpected
failures, one a line), summary.md, and the batches' logs under logs/. Exit 0 when nothing failed
unexpectedly, 1 otherwise.

  run.py <deqp executable> <case list> <expectations.json> <results dir> [--jobs N] [--batch N]
         [--timeout S] [--only PATTERN...] [-- dEQP arguments]
"""
import argparse
import collections
import concurrent.futures
import fnmatch
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

PASSING = {"Pass", "NotSupported", "QualityWarning", "CompatibilityWarning"}

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("executable", type=Path)
parser.add_argument("cases", type=Path, help="a dEQP case list (a mustpass file), one case a line")
parser.add_argument("expectations", type=Path)
parser.add_argument("results", type=Path)
parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 8) // 2))
parser.add_argument("--batch", type=int, default=250, help="cases a process (default 250)")
parser.add_argument("--timeout", type=float, default=120,
                    help="seconds a process may take beyond 2 s a case before it is killed (default 120)")
parser.add_argument("--only", nargs="+", default=[], help="fnmatch patterns over case names")
# dEQP's arguments are everything after "--", split off by hand: argparse.REMAINDER would also take this
# script's options when they follow the positional arguments.
split = sys.argv.index("--") if "--" in sys.argv else len(sys.argv)
args = parser.parse_args(sys.argv[1:split])
deqp_arguments = sys.argv[split + 1:]

cases = [line.strip() for line in args.cases.read_text().splitlines() if line.strip() and not line.startswith("#")]
if args.only:
    cases = [c for c in cases if any(fnmatch.fnmatchcase(c, p) for p in args.only)]
expectations = json.loads(args.expectations.read_text()) if args.expectations.is_file() else {}
gl_target = os.environ.get("TEZHIP_GL_TARGET", "metal")
expectations = {k: v for k, v in expectations.items() if v.get("target", gl_target) == gl_target}
exact = {k: v for k, v in expectations.items() if not any(ch in k for ch in "*?[")}
patterns = [(k, v) for k, v in expectations.items() if k not in exact]


def expected(case):
    if case in exact:
        return exact[case]
    for pattern, value in patterns:
        if fnmatch.fnmatchcase(case, pattern):
            return value
    return None


logs = args.results / "logs"
shutil.rmtree(args.results, ignore_errors=True)
logs.mkdir(parents=True)
BEGIN = re.compile(r"^#beginTestCaseResult (\S+)")
STATUS = re.compile(r'<Result StatusCode="(\w+)"')
TERMINATE = re.compile(r"^#terminateTestCaseResult (\S+)")


def read_log(path):
    """({case: status}, the case begun and never finished or None) from a .qpa log."""
    statuses, current = {}, None
    if not path.is_file():
        return statuses, None
    with open(path, errors="replace") as log:
        for line in log:
            if m := BEGIN.match(line):
                current = m.group(1)
            elif current and (m := STATUS.search(line)):
                statuses[current] = m.group(1)
            elif line.startswith("#endTestCaseResult"):
                current = None
            elif current and (m := TERMINATE.match(line)):
                statuses[current] = {"Timeout": "Timeout", "Crash": "Crash"}.get(m.group(1), m.group(1))
                current = None
    return statuses, current


def run_batch(number, batch):
    """Runs a batch, a process at a time until every case has a status."""
    statuses = {}
    remaining = list(batch)
    attempt = 0
    while remaining:
        attempt += 1
        stem = logs / f"batch-{number:04}-{attempt}"
        caselist = stem.with_suffix(".txt")
        caselist.write_text("\n".join(remaining) + "\n")
        log = stem.with_suffix(".qpa")
        command = [str(args.executable.resolve()), f"--deqp-caselist-file={caselist}", f"--deqp-log-filename={log}",
                   "--deqp-log-images=disable", "--deqp-log-shader-sources=disable", *deqp_arguments]
        started = time.monotonic()
        try:
            result = subprocess.run(command, cwd=args.executable.resolve().parent, capture_output=True, text=True,
                                    errors="replace", timeout=args.timeout + 2.0 * len(remaining))
            ended, timed_out = result.returncode, False
            output = result.stdout + result.stderr
        except subprocess.TimeoutExpired as expired:
            ended, timed_out = None, True
            output = (expired.stdout or b"").decode(errors="replace") if isinstance(expired.stdout, bytes) else (expired.stdout or "")
        found, unfinished = read_log(log)
        statuses.update(found)
        rest = [c for c in remaining if c not in found]
        if not rest:
            break
        if not found and unfinished is None and not timed_out:
            # No case begun: the process could not start testing (arguments, platform, library). Retrying
            # case by case would only repeat it.
            raise SystemExit(f"run.py: {args.executable.name} began no case (exit {ended}):\n$ {' '.join(command)}\n{output[-4000:]}")
        (stem.with_suffix(".out")).write_text(f"$ {' '.join(command)}\nexit {ended} after {time.monotonic() - started:.1f} s\n{output[-20000:]}")
        if unfinished is None and found and not timed_out:
            # The process stopped between cases (dEQP aborts its run after some errors, such as
            # GL_OUT_OF_MEMORY): the case that caused it has its result; the rest run in a new process.
            remaining = rest
            continue
        # The case that ended the process: the one begun and never finished, else the first without a result.
        culprit = unfinished if unfinished in rest else rest[0]
        statuses[culprit] = "Timeout" if timed_out else "Crash"
        remaining = rest[rest.index(culprit) + 1:]
    return statuses


batches = [cases[i:i + args.batch] for i in range(0, len(cases), args.batch)]
statuses = {}
pool = concurrent.futures.ThreadPoolExecutor(args.jobs)
try:
    for number, found in enumerate(pool.map(lambda nb: run_batch(*nb), enumerate(batches))):
        statuses.update(found)
        print(f"  batch {number + 1}/{len(batches)}: {collections.Counter(found.values()).most_common()}", flush=True)
except BaseException:
    pool.shutdown(wait=True, cancel_futures=True)
    raise
pool.shutdown()

counts = collections.Counter()
unexpected, deviations, stale = [], collections.Counter(), []
for case in cases:
    status = statuses.get(case, "Missing")
    counts[status] += 1
    expectation = expected(case)
    if status in PASSING:
        if expectation is not None and not expectation.get("sometimes"):
            stale.append(case)
    elif expectation is not None and expectation.get("status") in (status, "any"):
        deviations[expectation.get("reason", "")] += 1
    else:
        unexpected.append((case, status))

(args.results / "results.json").write_text(json.dumps({c: statuses.get(c, "Missing") for c in cases}, indent=0) + "\n")
(args.results / "failures.txt").write_text("".join(f"{c} {s}\n" for c, s in unexpected))
groups = collections.defaultdict(collections.Counter)
for case, status in unexpected:
    groups[".".join(case.split(".")[:3])][status] += 1
with open(args.results / "summary.md", "w") as summary:
    summary.write(f"# {args.executable.name}: {args.cases.name}\n\n")
    summary.write(f"{len(cases)} cases: " + ", ".join(f"{n} {s}" for s, n in counts.most_common()) + ".\n\n")
    summary.write(f"Unexpected failures: {len(unexpected)}. Recorded deviations: {sum(deviations.values())}. Stale expectations: {len(stale)}.\n")
    if groups:
        summary.write("\n## Unexpected failures by group\n\n| group | failures |\n|---|---|\n")
        for group, counter in sorted(groups.items(), key=lambda g: -sum(g[1].values())):
            summary.write(f"| {group} | " + ", ".join(f"{n} {s}" for s, n in counter.most_common()) + " |\n")
    if deviations:
        summary.write("\n## Recorded deviations\n\n")
        for reason, n in deviations.most_common():
            summary.write(f"- {n}: {reason}\n")
    if stale:
        summary.write("\n## Stale expectations (cases now passing)\n\n" + "".join(f"- {c}\n" for c in stale))
print(f"{args.executable.name}: {len(cases)} cases: " + ", ".join(f"{n} {s}" for s, n in counts.most_common())
      + f"; {len(unexpected)} unexpected failures, {sum(deviations.values())} recorded deviations, {len(stale)} stale")
sys.exit(1 if unexpected else 0)
