"""Makes an OpSwitch on a 16-bit value's 32-bit extension switch on the 16-bit value itself,
for tests/vulkan/storage16.c (glslang switches only on 32-bit integers).

glslang writes `switch (int(s))`, with `s` an int16_t, as

    %w = OpSConvert %int %s
         OpSwitch %w %default -2 %a 0 %b 3 %c

which this turns into `OpSwitch %s ...`: the case literals keep their values, now 16-bit ones
(one word each, sign-extended as SPIR-V asks of a signed type narrower than 32 bits).

usage: python3 tests/vulkan/short_switch.py IN.spv OUT.spv   (needs spirv-dis, spirv-as and
spirv-val on PATH)
"""
import re
import subprocess
import sys

source, target = sys.argv[1], sys.argv[2]
text = subprocess.run(["spirv-dis", "--raw-id", source], check=True, capture_output=True, text=True).stdout
widened = {}
for match in re.finditer(r"^\s*(%\d+) = OpSConvert %\d+ (%\d+)$", text, re.M):
    widened[match.group(1)] = match.group(2)
switches = 0
def narrow(match):
    global switches
    selector = match.group(2)
    if selector not in widened:
        return match.group(0)
    switches += 1
    return match.group(1) + widened[selector] + match.group(3)
text = re.sub(r"^(\s*OpSwitch )(%\d+)( .*)$", narrow, text, flags=re.M)
if switches != 1:
    sys.exit(f"expected one switch on a widened value, found {switches}")
subprocess.run(["spirv-as", "--target-env", "vulkan1.0", "-o", target, "-"], check=True, input=text, text=True)
subprocess.run(["spirv-val", "--target-env", "vulkan1.0", target], check=True)
