"""Select the same Yugo tools as build.yugo for standalone Python drivers."""
from functools import cache
import hashlib
import json
from pathlib import Path
import shutil
import tomllib

ROOT = Path(__file__).resolve().parents[1]


@cache
def compiler():
    settings = ROOT / "yugo.local.toml"
    config = tomllib.loads(settings.read_text()) if settings.is_file() else {}
    mode = config.get("options", {}).get("toolchain-mode", "live")
    if mode == "live":
        path = shutil.which("yugoc")
        if not path:
            raise SystemExit("Put yugoc on PATH or select a snapshot in yugo.local.toml")
        return Path(path).resolve()
    if mode != "snapshot":
        raise SystemExit("toolchain-mode must be live or snapshot")

    # Direct cross-compiles bypass yugoc's project driver and its pin check.
    pin = config.get("toolchain", {}).get("tezhip", {})
    if not pin.get("path") or not pin.get("snapshot-sha256"):
        raise SystemExit("Set [toolchain.tezhip] path and snapshot-sha256 in yugo.local.toml")
    root = (ROOT / pin["path"]).resolve()
    manifest = (root / "snapshot.json").read_bytes()
    if hashlib.sha256(manifest).hexdigest() != pin["snapshot-sha256"]:
        raise SystemExit(f"Snapshot checksum mismatch in {root}")
    for name, expected in json.loads(manifest)["sha256"].items():
        with (root / name).open("rb") as source:
            if hashlib.file_digest(source, "sha256").hexdigest() != expected:
                raise SystemExit(f"Snapshot file changed: {root / name}")
    return root / "bin/yugoc"


def runtime(windows=False):
    # A source build keeps runtimes next to yugoc. Installations and
    # snapshots put them under lib/ beside bin/.
    directory = compiler().parent
    if (directory / "libyugo_runtime.a").is_file():
        return directory / ("runtime/x86_64-windows/hosted/yugo_runtime.lib" if windows else "libyugo_runtime.a")
    return directory.parent / "lib" / ("yugo/x86_64-windows/hosted/yugo_runtime.lib" if windows else "libyugo_runtime.a")


def directx_headers():
    # The host build publishes the headers under the profile. A Linux
    # link-only checkout may instead carry a separate copy of the SDK.
    published = ROOT / "build/release/directx-headers"
    return published if published.is_dir() else ROOT / "build/directx-headers"
