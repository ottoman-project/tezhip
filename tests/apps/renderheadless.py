"""Runs Sascha Willems' unmodified renderheadless sample on a Tezhip target and on a
reference driver, and compares the PPM images they write.

renderheadless draws three depth-tested triangles into an RGBA8 color attachment with a
depth attachment, copies the result into a linear host-visible image, reads it through
vkGetImageSubresourceLayout and writes headless.ppm in its working directory, here
build/apps/renderheadless/<target>-<driver>. A texel
differs when any channel is off by more than 1; at most 0.0001 of the texels may differ.
The image must also hold more than its clear color.

usage: renderheadless.py SAMPLE TEZHIP_MANIFEST metal|vulkan REFERENCE_MANIFEST LOADER

The sample opens the Vulkan loader by name, so its directory goes in DYLD_LIBRARY_PATH.

On the vulkan target, TEZHIP_HOST_VULKAN_DRIVER (or REFERENCE_MANIFEST) names Tezhip's
host driver.
"""
import os
import subprocess
import sys
from pathlib import Path

if len(sys.argv) != 6 or sys.argv[3] not in ("metal", "vulkan"):
    sys.exit(__doc__)
sample, tezhip, target, reference = Path(sys.argv[1]), sys.argv[2], sys.argv[3], sys.argv[4]
loader = str(Path(sys.argv[5]).parent)
runs = Path(__file__).resolve().parents[2] / "build/apps/renderheadless"


def run(name, manifest, extra):
    """Runs the sample in a fresh directory and returns its image's size and texels."""
    directory = runs / f"{target}-{name}"
    directory.mkdir(parents=True, exist_ok=True)
    (directory / "headless.ppm").unlink(missing_ok=True)
    env = dict(os.environ, VK_DRIVER_FILES=str(manifest), DYLD_LIBRARY_PATH=loader, VK_LOADER_LAYERS_DISABLE="~all~", **extra)
    for key in ("VK_ICD_FILENAMES", "VK_ADD_DRIVER_FILES", "VK_INSTANCE_LAYERS"):
        env.pop(key, None)
    # The reference run only supplies the expected image. Below Tezhip, tests/validate.py
    # makes the validation layer stop at any error, and the sample's own render pass
    # leaves its depth clear unsynchronized, so that run takes the layer's defaults.
    if name == "reference":
        for key in [k for k in env if k.startswith("VK_KHRONOS_VALIDATION_")]:
            del env[key]
    # The sample waits for a key at the end; stdin at end of file lets it exit.
    done = subprocess.run([str(sample.resolve())], cwd=directory, env=env, stdin=subprocess.DEVNULL,
                          capture_output=True, text=True, timeout=120)
    image = directory / "headless.ppm"
    if done.returncode != 0 or not image.is_file():
        sys.exit(f"renderheadless on {name} failed with exit {done.returncode}:\n{done.stdout}{done.stderr}")
    parts = image.read_bytes().split(b"\n", 4)
    if len(parts) != 5 or parts[0] != b"P6" or parts[3] != b"255":
        sys.exit(f"renderheadless on {name} wrote an unexpected image header")
    width, height = int(parts[1]), int(parts[2])
    if len(parts[4]) != width * height * 3:
        sys.exit(f"renderheadless on {name} wrote {len(parts[4])} bytes of texels for {width}x{height}")
    return width, height, parts[4]


extra = {"TEZHIP_VULKAN_TARGET": target}
if target == "vulkan":
    extra["TEZHIP_HOST_VULKAN_DRIVER"] = os.environ.get("TEZHIP_HOST_VULKAN_DRIVER", reference)
width, height, texels = run(f"tezhip-{target}", tezhip, extra)
ref_width, ref_height, ref_texels = run("reference", reference, {})
if (width, height) != (ref_width, ref_height):
    sys.exit(f"image is {width}x{height}, the reference's {ref_width}x{ref_height}")
differ = sum(1 for i in range(0, len(texels), 3) if max(abs(texels[i + k] - ref_texels[i + k]) for k in range(3)) > 1)
colors = len({texels[i:i + 3] for i in range(0, len(texels), 3)})
print(f"renderheadless on tezhip-{target}: {width}x{height}, {colors} colors, {differ} texels differ from the reference")
if colors < 100:
    sys.exit("the image holds little beyond its clear color")
if differ > width * height // 10000:
    sys.exit(f"{differ} texels differ, more than 0.0001 of the image")
