#!/usr/bin/env python3
"""Run Tezhip's suites under the Khronos validation layer and spirv-val.

Each setup is a `yugoc test` run, in Debug and Release by default.

  above         The Vulkan test clients enable the layer (TEZHIP_VALIDATE=1) and fail on
                any error it reports about their calls, including what Tezhip returns.
  below-d3d     The loader inserts the layer between the Direct3D and GL routes and host Vulkan.
  below-vulkan  ValidatedHost.json chains the layer in front of the host driver that
                Tezhip's Vulkan driver opens without the loader.
  spirv         The shader suites check Rumi's SPIR-V with spirv-val.

Below Tezhip, layer errors and warnings stop the process. Synchronization validation is
on in every layer setup unless --no-sync is given. The loader ignores a missing layer
named in VK_INSTANCE_LAYERS, so before each setup below Tezhip one suite runs with the
layer's information messages logged, and the setup fails unless the layer reported
itself active. Other VK_KHRONOS_VALIDATION_* layer settings in the environment are
passed through.

Without the layer or spirv-val, the setups that need it are skipped and the script
exits 0, or fails with --require. Logs go to build/validation.
"""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "tools"))
import toolchain

output = root / "build/validation"
layer_name = "VK_LAYER_KHRONOS_validation"
layer_file = "VkLayer_khronos_validation.json"
setups = ["above", "below-d3d", "below-vulkan", "spirv"]

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--profile", choices=["debug", "release"], action="append",
                    help="build profile to validate (repeatable; default: both)")
parser.add_argument("--setup", choices=setups, action="append", help="setup to run (repeatable; default: all)")
parser.add_argument("--layer", type=Path,
                    help=f"the layer's manifest, {layer_file}; by default VK_LAYER_PATH, VULKAN_SDK and "
                         "the Homebrew and system layer directories are searched")
parser.add_argument("--host-driver", type=Path,
                    default=Path("/opt/homebrew/opt/molten-vk/etc/vulkan/icd.d/MoltenVK_icd.json"),
                    help="host Vulkan driver manifest, passed to the build as its vulkan-driver option")
parser.add_argument("--yugoc", type=Path, help="override the build driver selected by yugo.local.toml or PATH")
parser.add_argument("--no-sync", action="store_true", help="leave synchronization validation off")
parser.add_argument("--require", action="store_true", help="fail, rather than skip, when the layer or spirv-val is missing")
args = parser.parse_args()
args.yugoc = args.yugoc or toolchain.compiler()
profiles = args.profile or ["debug", "release"]
chosen = args.setup or setups

# Suites per setup. Below Tezhip the Vulkan driver's host suites are those that name the
# vulkan-driver option as their host driver.
suites = {
    "above": ["vulkan_*"],
    "below-d3d": ["d3d1*_vulkan", "d3d9_*_vulkan", "d3d8_*_vulkan", "gl_*_vulkan"],
    "below-vulkan": ["vulkan_*_vulkan", "vulkan_to_vulkan_*"],
    "spirv": ["shader_layout", "shader_gl_layout", "vulkan_shader_*", "vulkan_split_*"],
}
# build.yugo registers this external sample only when it has been built.
if (root / "build/apps/samples/bin/renderheadless").exists():
    suites["below-vulkan"].append("renderheadless_vulkan")
# Suites a setup leaves out, and why. vulkan_varying_widths_vulkan's fragment inputs (and
# vulkan_varying_widths_depth_vulkan's, the same with a depth write) read fewer components than
# their vertex outputs. Tezhip passes these interfaces through as written. They require
# VK_KHR_maintenance4, which Tezhip leaves disabled on portability-subset hosts such
# as MoltenVK, so the layer below Tezhip flags them there.
excluded = {
    "below-vulkan": ["vulkan_varying_widths_vulkan", "vulkan_varying_widths_depth_vulkan"],
}


def search_dirs():
    for variable in ("VK_LAYER_PATH", "VK_ADD_LAYER_PATH"):
        for part in os.environ.get(variable, "").split(os.pathsep):
            if part:
                yield Path(part)
    for prefix in (os.environ.get("VULKAN_SDK"), Path.home() / ".homebrew", "/opt/homebrew", "/usr/local", "/usr"):
        if prefix:
            yield Path(prefix) / "opt/vulkan-validationlayers/share/vulkan/explicit_layer.d"
            yield Path(prefix) / "share/vulkan/explicit_layer.d"
    yield Path("/etc/vulkan/explicit_layer.d")


def layer_library(manifest):
    """The manifest's contents and the layer library it names, or None for the library."""
    try:
        data = json.loads(manifest.read_text())
        name = data["layer"]["library_path"]
    except (OSError, ValueError, KeyError, TypeError):
        return None, None
    path = Path(name)
    if path.is_absolute():
        candidates = [path]
    else:
        # A bare name is left to dlopen's search; Homebrew installs the library in the
        # prefix's lib, three levels above the manifest.
        candidates = [directory / name for directory in (manifest.parent, manifest.resolve().parent)]
        if "/" not in name:
            candidates += [directory / "../../../lib" / name for directory in (manifest.parent, manifest.resolve().parent)]
    for candidate in candidates:
        if candidate.is_file():
            return data, candidate.resolve()
    return data, None


def find_layer():
    """Writes a manifest whose library path is absolute into build/validation/layers, since
    a bare name may not be found by dlopen, and returns it with the library and version."""
    generated = output / "layers"
    manifests = [args.layer] if args.layer else \
        [d / layer_file for d in search_dirs() if d.resolve() != generated.resolve()]
    for manifest in manifests:
        if not manifest.is_file():
            continue
        data, library = layer_library(manifest)
        if library:
            data["layer"]["library_path"] = str(library)
            generated.mkdir(parents=True, exist_ok=True)
            (generated / layer_file).write_text(json.dumps(data, indent=1) + "\n")
            return generated / layer_file, library, data["layer"].get("api_version", "?")
        if args.layer:
            sys.exit(f"validate: {manifest} names no layer library that exists")
    if args.layer:
        sys.exit(f"validate: {args.layer} does not exist")
    return None, None, None


def driver_library(manifest):
    data = json.loads(manifest.read_text())
    name = data["ICD"]["library_path"]
    if "/" not in name:
        return name
    path = Path(name)
    return str((path if path.is_absolute() else manifest.parent / path).resolve(strict=True))


def environment(**settings):
    env = dict(os.environ)
    for key in ("TEZHIP_VALIDATE", "VK_INSTANCE_LAYERS", "VK_LAYER_PATH", "VK_ADD_LAYER_PATH", "TEZHIP_VALIDATED_DRIVER",
                "TEZHIP_VALIDATION_LAYER", "VK_KHRONOS_VALIDATION_LOG_FILENAME"):
        env.pop(key, None)
    if not args.no_sync:
        env["VK_KHRONOS_VALIDATION_VALIDATE_SYNC"] = "1"
    env.update(settings)
    return env


def yugoc(command, profile, *rest, env=None, log):
    """Runs yugoc, writing its output to `log`, and returns its exit status."""
    argv = [args.yugoc, command, *(["--release"] if profile == "release" else []), *rest]
    with open(log, "w") as file:
        return subprocess.run(argv, cwd=root, env=env, stdout=file, stderr=subprocess.STDOUT).returncode


def summary(log):
    """(passed, failed, skipped) from a test log, or None, and the suites that failed."""
    text = Path(log).read_text(errors="replace")
    totals = re.findall(r"^(\d+) passed, (\d+) failed, (\d+) skipped$", text, re.M)
    failed = sorted(set(re.findall(r"^([\w*.-]+): failed", text, re.M)) |
                    set(re.findall(r"suite '([^']+)' failed", text)))
    return (tuple(map(int, totals[-1])) if totals else None), failed


def listed(profile, patterns, env):
    log = output / f"{profile}-list.txt"
    if yugoc("test", profile, "--list", *patterns, env=env, log=log):
        sys.exit(f"validate: cannot list tests, see {log.relative_to(root)}")
    return [line for line in log.read_text().splitlines() if re.fullmatch(r"[\w.-]+", line)]


def layer_active(profile, setup, suite, env):
    """Runs `suite` with the layer's information messages logged and reports whether the
    layer announced itself."""
    log = output / f"{profile}-{setup}-probe.txt"
    messages = output / f"{profile}-{setup}-layer.txt"
    messages.unlink(missing_ok=True)
    probe = dict(env, VK_KHRONOS_VALIDATION_REPORT_FLAGS="error,warn,info",
                 VK_KHRONOS_VALIDATION_DEBUG_ACTION="VK_DBG_LAYER_ACTION_LOG_MSG",
                 VK_KHRONOS_VALIDATION_LOG_FILENAME=str(messages))
    yugoc("test", profile, suite, *options(profile, setup), env=probe, log=log)
    return messages.is_file() and "Khronos Validation Layer Active" in messages.read_text(errors="replace")


def options(profile, setup):
    """The host driver the suites name: the real one, or below Tezhip's Vulkan driver, the
    driver that chains the layer in front of it."""
    driver = root / "build" / profile / "ValidatedHost.json" if setup == "below-vulkan" else args.host_driver.resolve()
    return ["--option", f"vulkan-driver={driver}"]


output.mkdir(parents=True, exist_ok=True)
manifest, library, version = find_layer()
try:
    host_library = driver_library(args.host_driver)
except (OSError, ValueError, KeyError, TypeError) as error:
    sys.exit(f"validate: cannot read the host driver manifest {args.host_driver}: {error}")
spirv_val = shutil.which("spirv-val")
print(f"layer       {f'{library} ({version})' if library else 'not found'}")
print(f"host driver {host_library}")
print(f"spirv-val   {spirv_val or 'not on PATH'}")
print(f"sync        {'off' if args.no_sync else 'on'}")

fatal = dict(VK_KHRONOS_VALIDATION_REPORT_FLAGS="error,warn",
             VK_KHRONOS_VALIDATION_DEBUG_ACTION="VK_DBG_LAYER_ACTION_LOG_MSG,VK_DBG_LAYER_ACTION_BREAK")
problems = []
# Why setups were skipped, with what to install.
missing = {}
no_layer = "the validation layer was not found; install it (Homebrew: vulkan-validationlayers) or pass --layer"
no_spirv_val = "spirv-val is not on PATH; install SPIRV-Tools (Homebrew: spirv-tools)"
for profile in profiles:
    for setup in chosen:
        lacking = no_spirv_val if setup == "spirv" and not spirv_val else \
            no_layer if setup != "spirv" and not library else None
        if lacking:
            missing.setdefault(lacking, []).append(setup)
            print(f"{profile:8} {setup:13} skipped")
            continue
        if setup == "above":
            env = environment(TEZHIP_VALIDATE="1", VK_LAYER_PATH=str(manifest.parent))
        elif setup == "below-d3d":
            env = environment(VK_LAYER_PATH=str(manifest.parent), VK_INSTANCE_LAYERS=layer_name, **fatal)
        elif setup == "below-vulkan":
            env = environment(TEZHIP_VALIDATED_DRIVER=host_library, TEZHIP_VALIDATION_LAYER=str(library), **fatal)
            log = output / f"{profile}-{setup}-build.txt"
            if yugoc("build", profile, "validated_host_driver", log=log):
                problems.append(f"{profile} {setup}: building ValidatedHost.json failed; see {log.relative_to(root)}")
                print(f"{profile:8} {setup:13} build failed")
                continue
        else:
            env = environment()
        if setup.startswith("below"):
            selection = listed(profile, suites[setup], env)
            if not selection or not layer_active(profile, setup, selection[0], env):
                problems.append(f"{profile} {setup}: the layer did not report itself active; see "
                                f"{(output / f'{profile}-{setup}-probe.txt').relative_to(root)}")
                print(f"{profile:8} {setup:13} layer inactive")
                continue
        log = output / f"{profile}-{setup}.txt"
        leave_out = [word for name in excluded.get(setup, []) for word in ("--exclude", name)]
        status = yugoc("test", profile, *suites[setup], *leave_out, *options(profile, setup), env=env, log=log)
        totals, failed = summary(log)
        where = log.relative_to(root)
        if status == 0 and totals and totals[0] > 0 and totals[1] == 0:
            print(f"{profile:8} {setup:13} {totals[0]:3} passed   {where}")
        else:
            counts = f"{totals[0]} passed, {totals[1]} failed" if totals else f"exit {status}"
            print(f"{profile:8} {setup:13} FAILED ({counts})   {where}")
            named = ", ".join(failed[:6]) + (f" and {len(failed) - 6} more" if len(failed) > 6 else "")
            problems.append(f"{profile} {setup}: {named or counts}; see {where}")

if problems:
    print("\nFailed:\n  " + "\n  ".join(problems))
    sys.exit(1)
if missing:
    print("\nSkipped:\n  " + "\n  ".join(f"{', '.join(dict.fromkeys(names))}: {reason}"
                                         for reason, names in missing.items()))
    sys.exit(1 if args.require else 0)
print("\nAll passed.")
