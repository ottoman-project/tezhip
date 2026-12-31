"""The vkcube gate: the pinned, unmodified vkcube on Tezhip's Metal target, Tezhip's host
Vulkan target and the reference driver, with presented frames captured and compared.

Each driver runs vkcube windowed for --count frames (`--c`), with the test-only capture
(tests/apps/capture.m, inserted with DYLD_INSERT_LIBRARIES) writing the listed frames
under build/apps/vkcube/<driver>. vkcube's spin advances by a fixed step each frame, so
frame N is the same scene on every driver. Each frame is then checked:
- on each driver: the four corners are vkcube's clear color, 0.2 UNORM, so (51, 51, 51);
  the cube covers at least MIN_COVER of the frame; and each listed frame differs from
  the one before in at least MIN_MOTION of the frame, since the cube spins;
- across drivers: a texel differs when a channel differs by more than --channel, and at
  most --fraction of the frame may differ.
With --validate, each Tezhip run also passes vkcube's --validate, and its output must have
no "WARNING :" or "ERROR :" line; the layer is found through --layer-path.

vkcube exits 0 after its frames; cube.c asserts every Vulkan result. Windows open briefly.
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

CLEAR = (51, 51, 51)
MIN_COVER = 0.05
MIN_MOTION = 0.01
root = Path(__file__).resolve().parents[2]

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("--profile", default="release")
parser.add_argument("--frames", default="1,60,240", help="comma-separated frame numbers, ascending")
parser.add_argument("--count", type=int, default=300, help="frames each run draws")
parser.add_argument("--loader", type=Path, default=Path("/opt/homebrew/opt/vulkan-loader/lib/libvulkan.dylib"))
parser.add_argument("--reference", type=Path, default=Path("/opt/homebrew/opt/molten-vk/etc/vulkan/icd.d/MoltenVK_icd.json"))
parser.add_argument("--channel", type=int, default=1)
parser.add_argument("--fraction", type=float, default=0.0001)
parser.add_argument("--validate", action="store_true")
parser.add_argument("--layer-path", type=Path, default=root / "build/validation/layers")
args = parser.parse_args()
frames = [int(f) for f in args.frames.split(",")]
if not frames or frames != sorted(set(frames)) or frames[0] < 1 or frames[-1] >= args.count:
    parser.error("frames must be ascending, positive and below --count")
build = root / "build" / args.profile
vkcube = build / "vkcube.app/Contents/MacOS/vkcube"
capture = build / "libtezhip_capture.dylib"
tezhip = build / "TezhipVulkan.json"
for needed in (vkcube, capture, tezhip):
    if not needed.exists():
        sys.exit(f"vkcube: {needed} is missing; build vkcube_app and tezhip_capture")
runs = root / "build/apps/vkcube"
drivers = {"tezhip-metal": (tezhip, {"TEZHIP_VULKAN_TARGET": "metal"}),
           "tezhip-vulkan": (tezhip, {"TEZHIP_VULKAN_TARGET": "vulkan", "TEZHIP_HOST_VULKAN_DRIVER": str(args.reference)}),
           "reference": (args.reference, {})}


def run(name, manifest, extra, validate):
    directory = runs / name
    directory.mkdir(parents=True, exist_ok=True)
    for old in directory.glob("frame-*.ppm"):
        old.unlink()
    env = dict(os.environ, VK_DRIVER_FILES=str(manifest), DYLD_LIBRARY_PATH=str(args.loader.parent), **extra)
    for key in ("VK_ICD_FILENAMES", "VK_ADD_DRIVER_FILES", "VK_INSTANCE_LAYERS", "TEZHIP_VULKAN_TARGET"):
        if key not in extra:
            env.pop(key, None)
    command = [str(vkcube), "--c", str(args.count)]
    if validate:
        env["VK_LAYER_PATH"] = str(args.layer_path)
        command.append("--validate")
    else:
        env.update(DYLD_INSERT_LIBRARIES=str(capture), TEZHIP_CAPTURE_DIR=str(directory),
                   TEZHIP_CAPTURE_FRAMES=",".join(map(str, frames)))
    done = subprocess.run(command, env=env, capture_output=True, text=True, timeout=300)
    (directory / ("validate.txt" if validate else "run.txt")).write_text(done.stdout + done.stderr)
    if done.returncode != 0:
        sys.exit(f"vkcube on {name} exited {done.returncode}:\n{done.stdout[-2000:]}{done.stderr[-2000:]}")
    if validate:
        flagged = [line for line in done.stdout.splitlines() if "WARNING :" in line or "ERROR :" in line]
        if flagged:
            sys.exit(f"vkcube --validate on {name} reported:\n" + "\n".join(flagged[:10]))
        print(f"{name}: --validate clean")


def read_ppm(path):
    data = path.read_bytes()
    fields, at = [], 0
    while len(fields) < 4:
        while data[at:at + 1].isspace():
            at += 1
        start = at
        while not data[at:at + 1].isspace():
            at += 1
        fields.append(data[start:at])
    if fields[0] != b"P6" or fields[3] != b"255":
        raise ValueError(f"{path} is not an 8-bit binary PPM")
    width, height = int(fields[1]), int(fields[2])
    return width, height, data[at + 1:at + 1 + width * height * 3]


images = {}
failures = []
for name, (manifest, extra) in drivers.items():
    if args.validate and name != "reference":
        run(name, manifest, extra, True)
    run(name, manifest, extra, False)
    previous = None
    for frame in frames:
        path = runs / name / f"frame-{frame}.ppm"
        if not path.is_file():
            failures.append(f"{name}: frame {frame} was not captured")
            continue
        width, height, texels = read_ppm(path)
        images[name, frame] = (width, height, texels)
        corners = [(0, 0), (width - 1, 0), (0, height - 1), (width - 1, height - 1)]
        for x, y in corners:
            at = 3 * (y * width + x)
            if tuple(texels[at:at + 3]) != CLEAR:
                failures.append(f"{name} frame {frame}: corner ({x}, {y}) is {tuple(texels[at:at + 3])}, not {CLEAR}")
        cover = sum(1 for i in range(0, len(texels), 3) if tuple(texels[i:i + 3]) != CLEAR) / (width * height)
        if cover < MIN_COVER:
            failures.append(f"{name} frame {frame}: the cube covers {cover:.3f} of the frame")
        if previous is not None and len(previous) == len(texels):
            moved = sum(1 for i in range(0, len(texels), 3) if texels[i:i + 3] != previous[i:i + 3]) / (width * height)
            if moved < MIN_MOTION:
                failures.append(f"{name} frame {frame}: only {moved:.4f} of the frame changed since the last listed frame")
        previous = texels
        print(f"{name} frame {frame}: {width}x{height}, cube covers {cover:.3f}")

for name in ("tezhip-metal", "tezhip-vulkan"):
    for frame in frames:
        if (name, frame) not in images or ("reference", frame) not in images:
            continue
        width, height, texels = images[name, frame]
        ref_width, ref_height, reference = images["reference", frame]
        if (width, height) != (ref_width, ref_height):
            failures.append(f"{name} frame {frame}: {width}x{height}, the reference's {ref_width}x{ref_height}")
            continue
        differ = sum(1 for i in range(0, len(texels), 3)
                     if max(abs(texels[i + k] - reference[i + k]) for k in range(3)) > args.channel)
        share = differ / (width * height)
        print(f"{name} frame {frame}: {differ} texels ({share:.6f}) differ from the reference by more than {args.channel}")
        if share > args.fraction:
            failures.append(f"{name} frame {frame}: {share:.6f} of the frame differs from the reference")

if failures:
    sys.exit("vkcube:\n  " + "\n  ".join(failures))
print("vkcube: all frames match")
