#!/usr/bin/env python3
"""Run Vulkan CTS (deqp-vk) groups on Tezhip's driver or a reference driver.

Run `python3 tests/apps/fetch.py cts` and build deqp-vk first. Each pattern (`dEQP-VK.api.smoke.*`) is expanded into its cases,
which run in one deqp-vk process. A case that crashes or hangs the process is recorded
as Crash or Timeout, and the run resumes after it, so one bad case does not hide the
rest: deqp-vk's watchdog ends a case after 600 seconds, or 120 without progress (deqp's
own limits, 300 and 30, are too short for some cases' first-use shader translation), so
a case that hangs costs minutes, not the run (a ray tracing case once hung a run for
nine hours, until the machine panicked). --cases runs a list of case names as it is,
such as an interrupted run's remaining cases-N.txt. Results go to
build/apps/cts-runs/<label>-<driver>.json with each case's status and, for any other
than Pass, deqp-vk's reason; deqp-vk's logs and output stay in
build/apps/cts-runs/<label>-<driver>/. A summary is printed.

Drivers:
  tezhip-metal   Tezhip's driver (build/<profile>/TezhipVulkan.json, or --build's) on Metal
  tezhip-vulkan Tezhip's driver on host Vulkan, with --host-driver as the host
  reference     --host-driver alone (MoltenVK by default)

With --expect FILE (lines `<case> <status>`, `#` comments), every case not listed
must pass or be NotSupported, and listed cases must have the listed status; the
script exits 1 on any difference. A driver must report what it cannot do, so only
listed cases may fail.
"""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import subprocess
import shutil
import sys
import time

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("patterns", nargs="*", help="case patterns, such as dEQP-VK.api.smoke.*")
parser.add_argument("--cases", type=Path, help="a file of case names, one a line, run as they are (no patterns "
                    "expanded), such as what an interrupted run left: its cases-N.txt")
parser.add_argument("--driver", choices=["tezhip-metal", "tezhip-vulkan", "reference"], default="tezhip-metal")
parser.add_argument("--profile", choices=["debug", "release"], default="release")
parser.add_argument("--build", type=Path, help="a directory holding the TezhipVulkan.json to run, such as a saved build "
                    "to compare with, or the KenteVulkan.json of one from before the rename (default: build/PROFILE)")
parser.add_argument("--host-driver", type=Path,
                    default=Path("/opt/homebrew/opt/molten-vk/etc/vulkan/icd.d/MoltenVK_icd.json"))
parser.add_argument("--loader", type=Path, default=Path("/opt/homebrew/opt/vulkan-loader/lib/libvulkan.dylib"))
parser.add_argument("--deqp", type=Path, default=root / "build/apps/cts/external/vulkancts/modules/vulkan/deqp-vk")
parser.add_argument("--label", help="name of the run's result files (default: from the first pattern)")
parser.add_argument("--timeout", type=int, default=600,
                    help="seconds a deqp-vk process may run, plus one for each case it is given")
parser.add_argument("--expect", type=Path, help="expected non-passing results")
args = parser.parse_args()
if not args.deqp.is_file():
    sys.exit(f"cts: {args.deqp} is missing; fetch the CTS and build deqp-vk (docs/vulkan.md)")
runs = root / "build/apps/cts-runs"
runs.mkdir(parents=True, exist_ok=True)
label = args.label or (re.sub(r"[^A-Za-z0-9.]+", "_", args.patterns[0].removeprefix("dEQP-VK.")).strip("_.") if args.patterns
                       else args.cases.stem)

env = dict(os.environ, VK_LOADER_LAYERS_DISABLE="~all~")
for key in ("VK_ICD_FILENAMES", "VK_ADD_DRIVER_FILES", "VK_INSTANCE_LAYERS", "TEZHIP_VULKAN_TARGET", "TEZHIP_HOST_VULKAN_DRIVER",
            "KENTE2_VULKAN_TARGET", "KENTE2_HOST_VULKAN_DRIVER"):
    env.pop(key, None)
if args.driver == "reference":
    env["VK_DRIVER_FILES"] = str(args.host_driver)
else:
    directory = args.build.resolve() if args.build else root / "build" / args.profile
    # A build from before the rename to Tezhip (through 03ce6a9) names its manifest KenteVulkan.json and reads
    # KENTE2_ variables.
    old = not (directory / "TezhipVulkan.json").exists() and (directory / "KenteVulkan.json").exists()
    env["VK_DRIVER_FILES"] = str(directory / ("KenteVulkan.json" if old else "TezhipVulkan.json"))
    if args.driver == "tezhip-vulkan":
        prefix = "KENTE2_" if old else "TEZHIP_"
        env.update({prefix + "VULKAN_TARGET": "vulkan", prefix + "HOST_VULKAN_DRIVER": str(args.host_driver)})
common = [f"--deqp-vk-library-path={args.loader}", "--deqp-log-images=disable", "--deqp-log-shader-sources=disable",
          "--deqp-visibility=hidden", "--deqp-watchdog=enable", "--deqp-watchdog-total-time-limit=600",
          "--deqp-watchdog-interval-time-limit=120"]


def expand(patterns):
    cases = []
    for pattern in patterns:
        listed = subprocess.run([args.deqp, *common, "--deqp-runmode=stdout-caselist", f"--deqp-case={pattern}",
                                 f"--deqp-log-filename={os.devnull}"], cwd=args.deqp.parent, env=env,
                                capture_output=True, text=True, timeout=300)
        matched = [line[6:] for line in listed.stdout.splitlines() if line.startswith("TEST: ")]
        if not matched:
            print(f"cts: no cases match {pattern}")
        cases += matched
    return list(dict.fromkeys(cases))


def parse(log):
    """{case: status} for the cases the log finished, and the case it began last
    without finishing, if any. A status other than Pass carries deqp-vk's reason."""
    results, current, status = {}, None, None
    for line in log.read_text(errors="replace").splitlines() if log.is_file() else []:
        if line.startswith("#beginTestCaseResult "):
            current, status = line.split(" ", 1)[1], None
        elif current and (match := re.search(r'<Result StatusCode="(\w+)">(.*?)</Result>', line)):
            status = match.group(1) if match.group(1) in ("Pass", "NotSupported") else f"{match.group(1)}: {match.group(2)}"
        elif line.startswith("#endTestCaseResult") and current:
            results[current] = status or "Unknown"
            current = None
        elif line.startswith("#terminateTestCaseResult") and current:
            results[current] = "Terminated: " + line.split(" ", 1)[-1]
            current = None
    return results, current


if not args.patterns and not args.cases:
    parser.error("give patterns or --cases")
cases = expand(args.patterns)
if args.cases:
    cases = list(dict.fromkeys(cases + [line.strip() for line in args.cases.read_text().splitlines() if line.strip()]))
if not cases:
    sys.exit(f"cts: no cases match {' '.join(args.patterns)}")
results = {}
pending = cases
fatal = None
started = time.monotonic()
scratch = runs / f"{label}-{args.driver}"
shutil.rmtree(scratch, ignore_errors=True)
scratch.mkdir(parents=True)
if True:
    attempt = 0
    while pending:
        attempt += 1
        caselist = Path(scratch) / f"cases-{attempt}.txt"
        caselist.write_text("\n".join(pending) + "\n")
        log = Path(scratch) / f"run-{attempt}.qpa"
        try:
            run = subprocess.run([args.deqp, *common, f"--deqp-caselist-file={caselist}", f"--deqp-log-filename={log}"],
                                 cwd=args.deqp.parent, env=env, capture_output=True, text=True,
                                 timeout=args.timeout + len(pending))
            ended, output = "Crash", run.stdout + run.stderr
        except subprocess.TimeoutExpired as expired:
            ended, output = "Timeout", ((expired.stdout or b"") + (expired.stderr or b"")).decode(errors="replace")
        (Path(scratch) / f"run-{attempt}.txt").write_text(output)
        finished, interrupted = parse(log)
        # Each attempt's case list and log are as large as what is left to run (over 100 MB for
        # a million cases), so a run that restarts after many crashes would fill the disk; the
        # results and the attempt's output (run-N.txt) are all that is kept.
        caselist.unlink(missing_ok=True)
        log.unlink(missing_ok=True)
        results.update(finished)
        if interrupted:
            results[interrupted] = ended
        done = set(finished) | ({interrupted} if interrupted else set())
        if not done:
            # Nothing ran: deqp-vk failed before the first case, which no retry changes.
            fatal = next((line for line in output.splitlines() if "FATAL" in line or "error" in line.lower()),
                         output.strip().splitlines()[-1] if output.strip() else "no output")
            break
        pending = [case for case in pending if case not in done]
elapsed = time.monotonic() - started

record = runs / f"{label}-{args.driver}.json"
record.write_text(json.dumps({"patterns": args.patterns + ([f"--cases {args.cases}"] if args.cases else []), "driver": args.driver, "profile": args.profile,
                              "seconds": round(elapsed, 1), "fatal": fatal, "results": results}, indent=1) + "\n")
counts = Counter(status.split(":")[0] for status in results.values())
print(f"{args.driver}: {len(results)}/{len(cases)} cases in {elapsed:.1f} s: "
      + ", ".join(f"{status} {count}" for status, count in counts.most_common()))
if fatal:
    print(f"  deqp-vk stopped before any case: {fatal}")
for case, status in sorted(results.items()):
    if status not in ("Pass", "NotSupported"):
        print(f"  {case}: {status}")
print(f"Results: {record.relative_to(root)}")

problems = []
if args.expect:
    expected = {}
    for line in args.expect.read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            case, status = line.split()
            expected[case] = status
    for case in cases:
        actual = results.get(case, "NotRun")
        want = expected.get(case)
        if (want is None and actual not in ("Pass", "NotSupported")) or (want is not None and actual != want):
            problems.append(f"{case}: {actual}, expected {want or 'Pass or NotSupported'}")
    for problem in problems:
        print("  unexpected: " + problem)
sys.exit(1 if fatal or problems else 0)
