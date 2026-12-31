"""Rewrites glslang's ModfStruct and FrexpStruct as GLSL.std.450 Modf and Frexp, which write
their second result through a pointer, for tests/vulkan/glslfn.c.

glslang writes `f = modf(x, w)` as

    %r = OpExtInst %ResType %1 ModfStruct %x
    %w1 = OpCompositeExtract %T %r 1
          OpStore %w %w1
    %f = OpCompositeExtract %T %r 0

which this turns into `%f = OpExtInst %T %1 Modf %x %w` (and FrexpStruct into Frexp alike).

usage: python3 tests/vulkan/split_glslfn.py IN.spv OUT.spv   (needs spirv-dis, spirv-as and
spirv-val on PATH)
"""
import re
import subprocess
import sys

source, target = sys.argv[1], sys.argv[2]
text = subprocess.run(["spirv-dis", "--raw-id", source], check=True, capture_output=True, text=True).stdout
pattern = re.compile(
    r"^\s*(%\w+) = OpExtInst %\w+ (%\w+) (Modf|Frexp)Struct (%\w+)\n"
    r"\s*(%\w+) = OpCompositeExtract %\w+ \1 1\n"
    r"\s*OpStore (%\w+) \5\n"
    r"\s*(%\w+) = OpCompositeExtract (%\w+) \1 0\n", re.M)
text, count = pattern.subn(lambda m: f"{m[7]} = OpExtInst {m[8]} {m[2]} {m[3]} {m[4]} {m[6]}\n", text)
if count != 2:
    sys.exit(f"expected 2 struct instructions to rewrite, found {count}")
subprocess.run(["spirv-as", "--target-env", "vulkan1.0", "-o", target, "-"], input=text, check=True, text=True)
subprocess.run(["spirv-val", "--target-env", "vulkan1.0", target], check=True)
