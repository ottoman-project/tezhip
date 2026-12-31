#!/usr/bin/env python3
"""Suite X11: Rumi's GLSL front end against glslang, the reference compiler.

The corpus is every vertex and fragment shader (.vert, .frag) under the pinned glslang's Test
directory (tests/suites/fetch.py glslang) whose first #version directive, outside comments, is
`#version 100` or `#version 300 es`, or desktop 110, 120, 130, 140, 150 or 330 (with or without a profile): GLSL ES 1.00 and 3.00
and desktop GLSL 1.30 to 3.30, accepted and refused; and the geometry shaders (.geom) of
1.50 and 3.30
alike; and `#version 310 es`, its compute shaders (.comp) with them; and desktop 4.00, its tessellation shaders
(.tesc, .tese) with them. Files without a #version are left out.

  oracle `glslangValidator FILE` (tests/suites/build_glslang.py). Without -V or -G it validates
          GLSL under OpenGL semantics, as glslang's own tests compile these files
          (gtests/AST.FromFile.cpp: Semantics::OpenGL, Target::AST); the stage comes from the
          extension and the ES profile from the #version. Exit 0 is accepted, 2 refused while
          compiling, 3 refused when the one stage is linked. It stops at its first error (no -C).
  Rumi    `<build>/rumic glsl-check <vert|frag> FILE`: diagnostics on stderr in glslang's form,
          exit 0 accepted, 1 refused. A probe shader checks the subcommand first; when rumic is
          missing or answers with its usage, Rumi's side of every case is "unavailable" and the
          oracle is still reported.

A case passes when both accept or both refuse. tests/suites/glsl/expectations.json lists known
differences, keyed by the file's path under Test/:

  {"100.frag": {"rumi": "accepted" | "refused", "reason": "why this is not a Rumi defect"}}

A listed file whose Rumi outcome is the one recorded is an expected difference and does not fail
the run; a listed file on which both now agree is reported as stale. A difference not listed, or
rumic crashing, timing out or exiting otherwise, fails its case.

The results directory receives oracle.json (glslang's verdict on each corpus file, for later runs
and Rumi's author), results.json (each case: both outcomes, first errors and output) and
summary.md. The exit status is 1 when a case fails, 2 when the run cannot start.

  python3 tests/suites/glsl_corpus.py [--build DIR] [--results DIR] [--jobs N] [--only NAME...] [--timeout S]
"""
import argparse
import concurrent.futures
import json
import os
import re
import subprocess
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
root = here.parents[1]
third_party = root / "build/third_party"
tests = third_party / "glslang/Test"
validator = third_party / "glslang-install/bin/glslangValidator"
STAGES = {".vert": "vert", ".frag": "frag", ".geom": "geom", ".comp": "comp", ".tesc": "tesc", ".tese": "tese"}
OUTPUT_LIMIT = 4096   # characters of each tool's output kept in results.json
PROBE = "#version 100\nvoid main()\n{\n    gl_Position = vec4(0.0);\n}\n"

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--build", type=Path, default=root / "build/release", help="the build directory holding rumic")
parser.add_argument("--results", type=Path, default=root / "build/suites/results/x11")
parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 8) // 2))
parser.add_argument("--only", nargs="+", default=[], help="corpus files (path under Test/, or stem) to run")
parser.add_argument("--timeout", type=int, default=60, help="seconds for each glslang or rumic process")
parser.add_argument("--expectations", type=Path, default=here / "glsl/expectations.json")
args = parser.parse_args()
expectations_path = args.expectations


def fail(message):
    """Stops before any case runs: exit status 2, kept apart from 1 (a case failed)."""
    print(f"glsl_corpus: {message}", file=sys.stderr)
    sys.exit(2)


def shown(path):
    """`path` relative to the repository when under it (symbolic links, like the build's rumic, kept)."""
    path = Path(os.path.abspath(path))
    return str(path.relative_to(root)) if path.is_relative_to(root) else str(path)


if not tests.is_dir():
    fail(f"{shown(tests)} is missing; run tests/suites/fetch.py glslang")
if not validator.is_file():
    fail(f"{shown(validator)} is missing; run tests/suites/build_glslang.py")

VERSION = re.compile(r"^[ \t]*#[ \t]*version\b[ \t]*([^\n]*)", re.M)
COMMENT = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)


def first_version(text):
    """The first #version directive's argument, comments blanked (their newlines kept), or None."""
    text = COMMENT.sub(lambda m: "\n" * m.group(0).count("\n"), text)
    match = VERSION.search(text)
    return match.group(1).split() if match else None


def corpus():
    cases = []
    for path in sorted(tests.rglob("*")):
        if path.suffix in STAGES and path.is_file():
            version = first_version(path.read_bytes().decode("latin-1"))
            # Geometry stages are desktop 1.50's, 3.30's and 4.00's.
            geometry_version = path.suffix != ".geom" or (version is not None and version[0] in ("150", "330", "400"))
            if version and geometry_version and (version == ["100"] or version in (["300", "es"], ["310", "es"]) or version[0] in ("110", "120", "130", "140", "150", "330", "400")):
                cases.append((path.relative_to(tests).as_posix(), STAGES[path.suffix]))
    return cases


def run(command):
    """(exit code or None after a timeout, stdout and stderr)."""
    try:
        result = subprocess.run([str(c) for c in command], capture_output=True, text=True, errors="replace",
                                timeout=args.timeout, stdin=subprocess.DEVNULL)
        return result.returncode, result.stdout + result.stderr
    except subprocess.TimeoutExpired as e:
        output = e.stdout.decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or "")
        return None, output


def first_error(output):
    """The first diagnostic error line, not the closing count (`ERROR: N compilation errors.`)."""
    lines = [line.strip() for line in output.splitlines()]
    errors = [line for line in lines if line.startswith("ERROR:")]
    specific = [line for line in errors if not re.match(r"ERROR: \d+ compilation errors?\.", line)]
    return (specific or errors or [""])[0]


def oracle(name, stage):
    code, output = run([validator, tests / name])
    accepted = code == 0
    phase = None if accepted else {2: "compile", 3: "link"}.get(code, "timeout" if code is None else f"exit {code}")
    return {"stage": stage, "accepted": accepted, "exit": code, "phase": phase,
            "first_error": "" if accepted else first_error(output), "output": output[:OUTPUT_LIMIT]}


def outcome(code):
    if code == 0:
        return "accepted"
    if code == 1:
        return "refused"
    if code is None:
        return "timeout"
    return f"signal {-code}" if code < 0 else f"exit {code}"


def probe_rumi(rumic):
    """None when rumic has glsl-check, otherwise why Rumi's side is unavailable."""
    if not rumic.is_file():
        return f"{shown(rumic)} is missing"
    probe = args.results / "probe.vert"
    probe.write_text(PROBE)
    code, output = run([rumic, "glsl-check", "vert", probe])
    if code not in (0, 1) and "usage:" in output.lower():
        return f"{shown(rumic)} has no glsl-check subcommand (it answers with its usage, exit {code})"
    return None


def rumi(rumic, name, stage):
    code, output = run([rumic, "glsl-check", stage, tests / name])
    result = outcome(code)
    # A refusal's first error; a crash's last words.
    last = ([line.strip() for line in output.splitlines() if line.strip()] or [""])[-1]
    return {"outcome": result, "exit": code, "first_error": "" if result == "accepted" else (first_error(output) or last),
            "output": output[:OUTPUT_LIMIT]}


def load_expectations():
    expected = json.loads(expectations_path.read_text())
    if not isinstance(expected, dict):
        fail(f"{shown(expectations_path)} must be an object keyed by corpus file")
    for name, entry in expected.items():
        if not isinstance(entry, dict) or entry.get("rumi") not in ("accepted", "refused") or not entry.get("reason"):
            fail(f"{shown(expectations_path)}: {name} needs \"rumi\" (accepted or refused) and a \"reason\"")
    return expected


def verdict(case, expected):
    glslang = "accepted" if case["glslang"]["accepted"] else "refused"
    side = case["rumi"]["outcome"]
    listed = expected.get(case["file"])
    if side == "unavailable":
        return "oracle only"
    if side not in ("accepted", "refused"):
        return "rumic failed"
    if side == glslang:
        return "stale expectation" if listed else "agrees"
    if listed and listed["rumi"] == side:
        return "expected difference"
    return f"glslang {glslang}, Rumi {side}"


FAILING = ("rumic failed", "glslang accepted, Rumi refused", "glslang refused, Rumi accepted")


def cell(text):
    """Markdown table cell text: an error line as code, pipes escaped."""
    text = text.replace("`", "'").replace("|", "\\|")
    return f"`{text}`" if text else ""


def summary(cases, unavailable, rumic):
    accepted = [c for c in cases if c["glslang"]["accepted"]]
    phases = {phase: sum(1 for c in cases if c["glslang"]["phase"] == phase) for phase in ("compile", "link")}
    other = len(cases) - len(accepted) - sum(phases.values())
    lines = ["# X11 run: Rumi's GLSL front end against glslang\n",
             f"Oracle: `{shown(validator)}` ({glslang_version}), OpenGL semantics. "
             f"Rumi: `{shown(rumic)} glsl-check`" + (f", unavailable: {unavailable}." if unavailable else ".") + "\n",
             (f"{len(cases)} of the {len(names)}" if args.only else f"{len(cases)}") +
             " corpus files (the `.vert` and `.frag` files of glslang's Test directory whose first `#version` is 100, 300 es, 310 es, 110, 120, 130, 140, 150 or 330): "
             f"glslang accepts {len(accepted)} and refuses {len(cases) - len(accepted)} "
             f"({phases['compile']} while compiling, {phases['link']} at link" + (f", {other} otherwise" if other else "") + ").\n"]
    if unavailable:
        lines.append("Rumi's side is unavailable, so no case is compared; `oracle.json` holds glslang's verdicts.\n")
    else:
        counts = {}
        for c in cases:
            counts[c["verdict"]] = counts.get(c["verdict"], 0) + 1
        lines.append("Verdicts: " + "; ".join(f"{v} {n}" for v, n in sorted(counts.items(), key=lambda x: -x[1])) + ".\n")
        failed = [c for c in cases if c["verdict"] in FAILING]
        if failed:
            lines += ["## Differences and failures\n", "| File | glslang | Rumi | glslang's first error | Rumi's first error |",
                      "|---|---|---|---|---|"]
            lines += [f"| {c['file']} | {'accepted' if c['glslang']['accepted'] else 'refused'} | {c['rumi']['outcome']} | "
                      f"{cell(c['glslang']['first_error'])} | {cell(c['rumi']['first_error'])} |" for c in failed]
            lines.append("")
        known = [c for c in cases if c["verdict"] == "expected difference"]
        if known:
            lines += ["## Expected differences\n", "| File | glslang | Rumi | Reason |", "|---|---|---|---|"]
            lines += [f"| {c['file']} | {'accepted' if c['glslang']['accepted'] else 'refused'} | {c['rumi']['outcome']} | "
                      f"{expected[c['file']]['reason']} |" for c in known]
            lines.append("")
        stale = [c["file"] for c in cases if c["verdict"] == "stale expectation"]
        if stale:
            lines.append(f"Stale expectations (both now agree; remove them from `{shown(expectations_path)}`): {', '.join(stale)}.\n")
    if unknown:
        lines.append(f"Expectations naming no corpus file: {', '.join(unknown)}.\n")
    lines += ["## Files\n", "| File | Stage | glslang | glslang's first error | Rumi | Rumi's first error | Verdict |",
              "|---|---|---|---|---|---|---|"]
    for c in cases:
        g = c["glslang"]
        state = "accepted" if g["accepted"] else f"refused ({g['phase']})"
        lines.append(f"| {c['file']} | {c['stage']} | {state} | {cell(g['first_error'])} | {c['rumi']['outcome']} | "
                     f"{cell(c['rumi']['first_error'])} | {c['verdict']} |")
    return "\n".join(lines) + "\n"


args.results.mkdir(parents=True, exist_ok=True)
expected = load_expectations()
cases = corpus()
names = {name for name, _ in cases}
unknown = sorted(set(expected) - names)
if args.only:
    cases = [(name, stage) for name, stage in cases if name in args.only or Path(name).stem in args.only]
    if not cases:
        fail(f"no corpus file matches {' '.join(args.only)}")
glslang_version = (run([validator, "--version"])[1].splitlines() or ["unknown version"])[0]
rumic = args.build / "rumic"
unavailable = probe_rumi(rumic)


def case(item):
    name, stage = item
    side = {"outcome": "unavailable", "exit": None, "first_error": "", "output": ""} if unavailable else rumi(rumic, name, stage)
    result = {"file": name, "stage": stage, "glslang": oracle(name, stage), "rumi": side}
    result["verdict"] = verdict(result, expected)
    return result


with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
    results = list(pool.map(case, cases))
for c in results:
    g = c["glslang"]
    print(f"  x11 {c['file']}: glslang {'accepted' if g['accepted'] else 'refused'}, Rumi {c['rumi']['outcome']}: {c['verdict']}")

# oracle.json: glslang's verdicts, merged with an earlier run's when only some files ran.
oracle_path = args.results / "oracle.json"
files = {}
if args.only and oracle_path.is_file():
    files = json.loads(oracle_path.read_text()).get("files", {})
for c in results:
    files[c["file"]] = {k: v for k, v in c["glslang"].items() if k != "output"}
fetched = json.loads((third_party / "glslang/.tezhip-fetch.json").read_text())
oracle_path.write_text(json.dumps({
    "glslang": glslang_version, "source": fetched[2], "sha256": fetched[3],
    "command": "glslangValidator FILE (OpenGL semantics; stage from the extension)",
    "corpus": "glslang's Test/*.vert and *.frag whose first #version is 100, 300 es, 110, 120, 130, 140, 150 or 330",
    "files": dict(sorted(files.items()))}, indent=1) + "\n")
(args.results / "results.json").write_text(json.dumps({"rumic": shown(rumic), "rumi_unavailable": unavailable, "cases": results},
                                                      indent=1) + "\n")
(args.results / "summary.md").write_text(summary(results, unavailable, rumic))

failed = [c for c in results if c["verdict"] in FAILING]
accepted = sum(1 for c in results if c["glslang"]["accepted"])
print(f"x11: {len(results)} corpus files, glslang accepts {accepted} and refuses {len(results) - accepted}; " +
      (f"Rumi unavailable ({unavailable})" if unavailable else
       f"Rumi agrees on {sum(1 for c in results if c['verdict'] in ('agrees', 'stale expectation'))}, "
       f"{sum(1 for c in results if c['verdict'] == 'expected difference')} expected differences, {len(failed)} failed"))
sys.exit(1 if failed else 0)
