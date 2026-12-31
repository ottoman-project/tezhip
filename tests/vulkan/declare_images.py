"""Rewrites every image type of a SPIR-V module to declare what Vulkan ignores: Depth 1 on each
(Vulkan decides depth from the comparisons that read an image), and on sampled images of no
format the format FORMAT (Vulkan reads the view's format; the format must still suit the views,
which the layer checks, and Unknown keeps them as they are); it also drops a Lod operand of
constant 0 from each OpImageFetch (a fetch without one reads level 0). A test renders the same
with the rewritten module as with the original: texture_declared.frag.spv,
shadow_declared.frag.spv (FORMAT Unknown: it samples depth views) and the storage test's
storage_declared.comp.spv and storage_write_declared.frag.spv are made by it.

usage: python3 tests/vulkan/declare_images.py IN.spv OUT.spv [FORMAT]   (FORMAT a SPIR-V image
format name, Rgba8 by default; needs spirv-dis, spirv-as and spirv-val on PATH)
"""
import re
import subprocess
import sys

source, target = sys.argv[1], sys.argv[2]
sampled_format = sys.argv[3] if len(sys.argv) > 3 else "Rgba8"
text = subprocess.run(["spirv-dis", "--raw-id", source], check=True, capture_output=True, text=True).stdout
pattern = re.compile(r"^(\s*%\w+ = OpTypeImage %\w+ \w+) (\d) (\d) (\d) (\d) (\w+)$", re.M)


declared = set()


def declare(m):
    # Two types may not become one: a type that would repeat another takes Depth 2 (unknown,
    # also ignored), and stays as it was if that repeats one too.
    sampled, image_format = m[5], m[6]
    if sampled == "1" and image_format == "Unknown":
        image_format = sampled_format
    element = m[1].split("OpTypeImage ")[1]
    for depth in ("1", "2"):
        signature = (element, depth, m[3], m[4], sampled, image_format)
        if signature not in declared:
            declared.add(signature)
            return f"{m[1]} {depth} {m[3]} {m[4]} {sampled} {image_format}"
    declared.add((element, m[2], m[3], m[4], sampled, m[6]))
    return m[0]


text, count = pattern.subn(declare, text)
if count == 0:
    sys.exit("no image types to rewrite")
zeros = set(re.findall(r"^\s*(%\w+) = OpConstant %\w+ 0$", text, re.M))


def fetch(m):
    operands = m[3].split()
    if not operands or operands[0] not in ("Lod", "Lod|ConstOffset") or operands[1] not in zeros:
        return m[0]
    rest = "" if operands[0] == "Lod" else " ConstOffset " + " ".join(operands[2:])
    return f"{m[1]} {m[2]}{rest}"


text = re.sub(r"^(\s*%\w+ = OpImageFetch %\w+) (%\w+ %\w+) ?(.*)$", fetch, text, flags=re.M)
subprocess.run(["spirv-as", "--target-env", "vulkan1.0", "-o", target, "-"], input=text, check=True, text=True)
subprocess.run(["spirv-val", "--target-env", "vulkan1.0", target], check=True)
