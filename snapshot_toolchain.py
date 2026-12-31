#!/usr/bin/env python3
"""Snapshot a built Yugolang toolchain without modifying its source repository."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import tempfile


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            result.update(chunk)
    return result.hexdigest()


def inputs(source):
    files = {}
    for name in ("yugoc", "yugo-bindgen"):
        files["bin/" + name] = source / "build/release" / name
    for name in ("libyugo_runtime.a",):
        files["lib/" + name] = source / "build/release" / name
    for flavor in ("instrumented", "deterministic"):
        name = "libyugo_runtime_" + flavor + ".a"
        candidate = source / "build/release" / name
        if candidate.is_file():
            files["lib/" + name] = candidate
    # The runtimes of the Windows build, where yugoc looks for them beside its library.
    for system in ("x86_64-windows", "x86-windows"):
        for mode in ("freestanding", "hosted"):
            candidate = source / "build/release/runtime" / system / mode / "yugo_runtime.lib"
            if candidate.is_file():
                files[f"lib/yugo/{system}/{mode}/yugo_runtime.lib"] = candidate
    # Standard library modules also embed data such as unicode/assets/*.bin.
    for path in sorted((source / "stdlib").rglob("*")):
        if path.is_file():
            files["lib/yugo/" + path.relative_to(source / "stdlib").as_posix()] = path
    if not any(key.startswith("lib/yugo/core/") for key in files):
        raise RuntimeError("source has no core standard library")
    # yugoc loads the build-script API from lib/yugo-build beside its own bin/
    # (Yugo src/build/script.cpp, api_path), so a snapshot that drives
    # `yugoc build` carries the API version its compiler was built with.
    build_api = source / "tools/build"
    if not (build_api / "build/build.yugo").is_file():
        raise RuntimeError("source has no scripted build API")
    for path in sorted(build_api.rglob("*")):
        if path.is_file():
            files["lib/yugo-build/" + path.relative_to(build_api).as_posix()] = path
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--configure-local", action="store_true",
                        help="select this snapshot in a new yugo.local.toml beside this script")
    args = parser.parse_args()
    source = args.source.expanduser().resolve()
    output = args.output.expanduser().resolve()
    if output == source or source in output.parents:
        parser.error("snapshot must be outside the Yugolang repository")
    if output.exists():
        parser.error("output already exists; choose a new snapshot directory")
    settings = Path(__file__).resolve().with_name("yugo.local.toml")
    if args.configure_local and settings.exists():
        parser.error("yugo.local.toml exists; omit --configure-local and update its path and hash manually")
    files = inputs(source)
    before = {name: digest(path) for name, path in files.items()}
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".toolchain-", dir=output.parent) as temporary:
        staged = Path(temporary) / "toolchain"
        staged.mkdir()
        for name, path in files.items():
            target = staged / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, target)
            if digest(target) != before[name]:
                raise RuntimeError("source changed during copy: " + str(path))
        after = {name: digest(path) for name, path in inputs(source).items()}
        if before != after:
            raise RuntimeError("toolchain changed while copying; retry after the build finishes")
        manifest = {"source": str(source), "sha256": before}
        (staged / "snapshot.json").write_text(json.dumps(manifest, indent=2) + "\n")
        staged.rename(output)
    checksum = digest(output / "snapshot.json")
    if args.configure_local:
        path = output.relative_to(settings.parent) if output.is_relative_to(settings.parent) else output
        with settings.open("x") as local:
            local.write(f'[toolchain.tezhip]\npath = {json.dumps(str(path), ensure_ascii=False)}\n'
                        f'snapshot-sha256 = "{checksum}"\n\n[options]\ntoolchain-mode = "snapshot"\n')
    print(json.dumps({"toolchain": str(output), "snapshot_sha256": checksum,
                      "compiler_sha256": before["bin/yugoc"], "files": len(files)}, indent=2))


if __name__ == "__main__":
    main()
