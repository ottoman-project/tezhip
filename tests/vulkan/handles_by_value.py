"""Rewrites a SPIR-V module's function parameters that are pointers to images, samplers or
sampled images (UniformConstant, as glslang passes GLSL's opaque types) to take the handles
themselves, as SPIR-V allows: each call loads its arguments first, and each function's loads
of such a parameter become the parameter. texture_separate.frag.spv is made by it.

usage: python3 tests/vulkan/handles_by_value.py IN.spv OUT.spv   (needs spirv-dis, spirv-as and
spirv-val on PATH)
"""
import re
import subprocess
import sys

source, target = sys.argv[1], sys.argv[2]
text = subprocess.run(["spirv-dis", "--raw-id", source], check=True, capture_output=True, text=True).stdout
lines = text.splitlines()
bound = int(re.search(r"; Bound: (\d+)", text)[1])

handles = {m[1] for m in re.finditer(r"%(\d+) = Op(?:TypeImage|TypeSampler|TypeSampledImage)\b", text)}
pointers = {}   # pointer type id -> pointee handle type id
for m in re.finditer(r"%(\d+) = OpTypePointer UniformConstant %(\d+)", text):
    if m[2] in handles: pointers[m[1]] = m[2]
variables = {}  # handle variable id -> pointee type id
for m in re.finditer(r"%(\d+) = OpVariable %(\d+) UniformConstant", text):
    if m[2] in pointers: variables[m[1]] = pointers[m[2]]

out = []
parameters = {}   # parameter id -> handle type id
renamed = {}      # load result id -> parameter id
for line in lines:
    m = re.match(r"(\s*%\d+ = OpTypeFunction )(.*)", line)
    if m:
        out.append(m[1] + " ".join("%" + pointers.get(word[1:], word[1:]) for word in m[2].split()))
        continue
    m = re.match(r"(\s*)%(\d+) = OpFunctionParameter %(\d+)$", line)
    if m and m[3] in pointers:
        parameters[m[2]] = pointers[m[3]]
        out.append(f"{m[1]}%{m[2]} = OpFunctionParameter %{pointers[m[3]]}")
        continue
    m = re.match(r"\s*%(\d+) = OpLoad %\d+ %(\d+)$", line)
    if m and m[2] in parameters:
        renamed[m[1]] = m[2]
        continue
    m = re.match(r"(\s*)(%\d+ = OpFunctionCall %\d+ %\d+)(.*)", line)
    if m:
        arguments = []
        for word in m[3].split():
            if word[1:] in variables:
                out.append(f"{m[1]}%{bound} = OpLoad %{variables[word[1:]]} {word}")
                arguments.append(f"%{bound}")
                bound += 1
            else:
                arguments.append(word)
        out.append(f"{m[1]}{m[2]} " + " ".join(arguments))
        continue
    out.append(line)
result = "\n".join(out) + "\n"
for old, new in renamed.items():
    result = re.sub(rf"%{old}\b", f"%{new}", result)
result = re.sub(r"; Bound: \d+", f"; Bound: {bound}", result)
subprocess.run(["spirv-as", "--preserve-numeric-ids", "--target-env", "vulkan1.0", "-o", target, "-"], input=result, text=True, check=True)
subprocess.run(["spirv-val", "--target-env", "vulkan1.0", target], check=True)
