#!/usr/bin/env python3
"""rumi.d3d12_layout_stage through `rumic d3d12`: D3D12 stages laid out for their root
signatures. Resources reached through descriptor tables become arrays over the
heaps (CBVs, SRVs and UAVs set 0, samplers set 1), indexed from the root block, the push-constant
block, of which a stage pushes the words up to the last it reads. Each stage's reflection must name
them exactly, for Metal (a binding a variable) and for host Vulkan (a binding a descriptor type,
the variables of a type its aliases); its MSL must compile and its SPIR-V pass spirv-val. A
register no root parameter binds is refused."""
import argparse
import re
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("compiler", type=Path)
parser.add_argument("--spirv-val", default=shutil.which("spirv-val"))
args = parser.parse_args()
here = Path(__file__).resolve().parent
scene = here.parent / "scene"


def spirv_ops(name, data):
    words = struct.unpack(f"<{len(data) // 4}I", data)
    ops = {}
    pos = 5
    while pos < len(words):
        size = words[pos] >> 16
        if not size or pos + size > len(words):
            raise ValueError(f"{name}: malformed SPIR-V at word {pos}")
        ops.setdefault(words[pos] & 0xffff, []).append(words[pos + 1:pos + size])
        pos += size
    return ops


def check_descriptor_indices(name, ops):
    # OpAccessChain's first index selects the descriptor in the runtime array.
    # A heap offset or an alias lookup can replace the original DXIL index.
    decorated = {op[0] for op in ops.get(71, []) if op[1] == 5300}
    descriptors = {op[0] for op in ops.get(71, []) if op[1] == 34}  # DescriptorSet
    indices = [op[3] for op in ops.get(65, []) if op[2] in descriptors and op[1] in decorated]
    if not indices:
        failures.append(f"{name}: no nonuniform descriptor accesses")
    elif not set(indices) <= decorated:
        failures.append(f"{name}: missing NonUniform on final descriptor indices {sorted(set(indices) - decorated)}")


def root_signature(tables, flags=0):
    """A version 1.0 RTS0 part: one descriptor table a parameter, each a list of ranges
    (type: 0 SRV, 1 UAV, 2 CBV, 3 sampler; count; base register; space), each range after the one
    before, visible to every stage."""
    header, params, payloads = 24, 12 * len(tables), b""
    entries = []
    for ranges in tables:
        offset = header + params + len(payloads)
        entries.append(struct.pack("<3I", 0, 0, offset))
        payloads += struct.pack("<2I", len(ranges), offset + 8)
        for kind, count, base, space in ranges:
            payloads += struct.pack("<5I", kind, count, base, space, 0xffffffff)
    samplers = header + params + len(payloads)
    return struct.pack("<6I", 1, len(tables), header, 0, samplers, flags) + b"".join(entries) + payloads


def constants_signature(register, space, values, visibility=5):
    """A version 1.0 RTS0 part of one root constants parameter."""
    payload = struct.pack("<3I", register, space, values)
    return struct.pack("<6I", 1, 1, 24, 0, 24 + 12 + len(payload), 0) + struct.pack("<3I", 1, visibility, 36) + payload


def descriptor_signature(kinds, flags=0):
    """A version 1.0 RTS0 part of root descriptors (D3D12_ROOT_PARAMETER_TYPE 2 CBV, 3 SRV, 4 UAV),
    numbered from register 0 per kind in space 0 and visible to every stage."""
    header, count = 24, len(kinds)
    payloads = header + 12 * count
    params = b"".join(struct.pack("<3I", kind, 0, payloads + 8 * k) for k, kind in enumerate(kinds))
    descriptors = b"".join(struct.pack("<2I", kinds[:i].count(kind), 0) for i, kind in enumerate(kinds))
    return struct.pack("<6I", 1, count, header, 0, payloads + 8 * count, flags) + params + descriptors


def static_sampler_signature():
    """A version 1.0 RTS0 part: a table of t0, and a static linear sampler at s0 (13 words: filter,
    three address modes, bias, anisotropy, comparison, border, min and max LOD, register, space,
    visibility)."""
    header, params = 24, 12
    table = struct.pack("<2I", 1, header + params + 8) + struct.pack("<5I", 0, 1, 0, 0, 0xffffffff)
    samplers = header + params + len(table)
    sampler = struct.pack("<4If3I2f3I", 0x15, 1, 1, 1, 0.0, 1, 0, 0, 0.0, 3.4e38, 0, 0, 0)
    return (struct.pack("<6I", 1, 1, header, 1, samplers, 0) + struct.pack("<3I", 0, 0, header + params) + table + sampler)


def cbv_bounds_signature():
    """A version 1.0 RTS0 part matching tests/d3d12/cbv_bounds.c: root CBV b0, root CBV b1, a
    descriptor table containing CBV b2, root SRV t0, and root UAV u0."""
    header, count = 24, 5
    p0 = header + 12 * count
    table = struct.pack("<2I", 1, p0 + 16 + 8) + struct.pack("<5I", 2, 1, 2, 0, 0xffffffff)
    p2 = p0 + 16
    p3 = p2 + len(table)
    p4 = p3 + 8
    params = (struct.pack("<3I", 2, 0, p0) + struct.pack("<3I", 2, 0, p0 + 8)
              + struct.pack("<3I", 0, 0, p2) + struct.pack("<3I", 3, 0, p3) + struct.pack("<3I", 4, 0, p4))
    payloads = struct.pack("<2I", 0, 0) + struct.pack("<2I", 1, 0) + table + struct.pack("<2I", 0, 0) + struct.pack("<2I", 0, 0)
    return struct.pack("<6I", 1, count, header, 0, header + len(params) + len(payloads), 0) + params + payloads


# (fixture, root signature file or bytes, stage, reflection lines expected for Metal, then the
# resources' lines for host Vulkan, the head lines being the same; None where host Vulkan refuses
# the stage as unsupported). Host Vulkan's set 0 binds
# VkDescriptorType b + 2 at binding b: sampled images 0, uniform buffers 4, storage buffers 5.
CASES = [
    # A query reads the acceleration structure's address from the root block or a heap entry.
    (here.parent / "d3d12/rays.cs.dxil", here.parent / "d3d12/rays.root.bin", "cs",
     ["stage compute", "push 28", "direct 0", "local 8 8 1", "resource set=0 binding=0 kind=7"],
     ["resource set=0 binding=6 kind=7"]),
    (scene / "tile.frag.dxbc", scene / "tile.1_1.rootsig", "ps",
     ["stage fragment", "push 8", "direct 0", "resource set=1 binding=0 kind=0", "resource set=0 binding=0 kind=2"],
     ["resource set=1 binding=0 kind=0", "resource set=0 binding=0 kind=2"]),
    # DXIL's variables come texture first.
    (scene / "tile.frag.dxil", scene / "tile.1_1.rootsig", "ps",
     ["stage fragment", "push 8", "direct 0", "resource set=0 binding=0 kind=2", "resource set=1 binding=0 kind=0"],
     ["resource set=0 binding=0 kind=2", "resource set=1 binding=0 kind=0"]),
    (scene / "tint.frag.dxbc", scene / "tint.1_1.rootsig", "ps",
     ["stage fragment", "push 12", "direct 0", "resource set=0 binding=0 kind=6", "resource set=1 binding=0 kind=0",
      "resource set=0 binding=1 kind=2"],
     ["resource set=0 binding=4 kind=6", "resource set=1 binding=0 kind=0", "resource set=0 binding=0 kind=2"]),
    (scene / "tile.vert.dxbc", scene / "tile.1_1.rootsig", "vs", ["stage vertex", "push 0", "direct 0"], []),
    # Shader model 5.1 (d3d12_spaces.hlsl): t2 space1, s0 space1, b3 space4 and u1 space3, the
    # sampler in the second table, the rest in the first after another range.
    # A static sampler: the device's static sampler heap, set 2, at its index (0 here).
    (scene / "tile.frag.dxbc", static_sampler_signature(), "ps",
     ["stage fragment", "push 4", "direct 0", "resource set=2 binding=0 kind=0", "resource set=0 binding=0 kind=2"],
     ["resource set=2 binding=0 kind=0", "resource set=0 binding=0 kind=2"]),
    # Root descriptors (rootviews.cs.hlsl): a root CBV, SRV and UAV read by the addresses in the
    # root block's 6 words, physical pointers of both.
    (here.parent / "d3d12" / "rootviews.cs.dxbc", descriptor_signature([2, 3, 4]), "cs",
     ["stage compute", "push 24", "direct 0", "local 16 1 1"], []),
    (here.parent / "d3d11" / "windows.dxil", descriptor_signature([3, 3, 3, 4, 4, 4]), "cs",
     ["stage compute", "push 48", "direct 0", "local 1 1 1"], []),
    (here.parent / "d3d12" / "cbv_bounds.cs.dxil", cbv_bounds_signature(), "cs",
     ["stage compute", "push 36", "direct 0", "local 16 1 1", "resource set=0 binding=0 kind=6"],
     ["resource set=0 binding=4 kind=6"]),
    # CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED. Two textures alias one Vulkan binding.
    (here / "direct.cs.dxil", descriptor_signature([4], flags=0x400), "cs",
     ["stage compute", "push 8", "direct 0", "local 8 1 1", "resource set=0 binding=0 kind=2", "resource set=0 binding=1 kind=2"],
     ["resource set=0 binding=0 kind=2"]),
    (here / "ordered.ps.dxil", root_signature([], flags=0x400), "ps",
     ["stage fragment", "push 0", "direct 0", "resource set=0 binding=0 kind=3"],
     ["resource set=0 binding=1 kind=3"]),
    (here / "mixed.cs.dxil", root_signature([], flags=0x400), "cs",
     ["stage compute", "push 0", "direct 0", "local 8 1 1", "resource set=0 binding=0 kind=3", "resource set=0 binding=1 kind=3"],
     ["resource set=0 binding=1 kind=3"]),
    # A read-only buffer and a writable one use the same four-byte word layout.
    (here.parent / "d3d12" / "products.cs.dxil", root_signature([[(0, 1, 0, 0), (1, 1, 0, 0)]]), "cs",
     ["stage compute", "push 4", "direct 0", "local 64 1 1", "resource set=0 binding=0 kind=7", "resource set=0 binding=1 kind=7"],
     ["resource set=0 binding=5 kind=7"]),
    # Root constants (constants.ps.hlsl): b0 reads the root block's 8 words, and no resource.
    (here.parent / "d3d12" / "constants.ps.dxbc", constants_signature(0, 0, 8), "ps",
     ["stage fragment", "push 32", "direct 0"], []),
    (here / "d3d12_spaces.ps.dxbc", root_signature([[(0, 4, 0, 0), (0, 1, 2, 1), (2, 1, 3, 4), (1, 1, 1, 3)], [(3, 1, 0, 1)]]), "ps",
     ["stage fragment", "push 8", "direct 0", "resource set=0 binding=0 kind=6", "resource set=1 binding=0 kind=0",
      "resource set=0 binding=1 kind=2", "resource set=0 binding=2 kind=7"],
     ["resource set=0 binding=4 kind=6", "resource set=1 binding=0 kind=0", "resource set=0 binding=0 kind=2",
      "resource set=0 binding=5 kind=7"]),
]

metal = shutil.which("xcrun") and subprocess.run(["xcrun", "-sdk", "macosx", "-f", "metal"], capture_output=True).returncode == 0
failures = []
with tempfile.TemporaryDirectory(prefix="tezhip-d3d12-layout-") as work:
    # DXBC and DXIL both map SV_StencilRef to FragStencilRefEXT. The execution mode
    # must survive reading the generated SPIR-V, including on hosts without the extension.
    for api, source in (("d3d11", "dxbc"), ("d3d12", "dxil")):
        fixture = here.parent / api / f"stencil_ref.ps_ref.{source}"
        for language in (source, "spirv"):
            name = f"{source} stencil export via {language}"
            spv = Path(work) / f"{source}-{language}.spv"
            run = subprocess.run([args.compiler, language, "spirv", fixture, spv],
                                 capture_output=True, text=True, timeout=30)
            if run.returncode:
                failures.append(f"{name}: {run.stderr.strip()}")
                break
            fixture = spv
            data = spv.read_bytes()
            ops = spirv_ops(name, data)
            if b"SPV_EXT_shader_stencil_export\0" not in data or (5013,) not in ops.get(17, []):
                failures.append(f"{name}: missing stencil extension or capability")
            if (ops[15][0][1], 5027) not in ops.get(16, []):
                failures.append(f"{name}: missing StencilRefReplacingEXT")
            if args.spirv_val:
                valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.2", spv],
                                       capture_output=True, text=True, timeout=30)
                if valid.returncode:
                    failures.append(f"{name}: {valid.stderr.strip()}")
    # A direct heap access already has a runtime array before a root signature is applied.
    direct = Path(work) / "direct.spv"
    run = subprocess.run([args.compiler, "dxil", "spirv", here / "direct.cs.dxil", direct],
                         capture_output=True, text=True, timeout=30)
    if run.returncode:
        failures.append(f"standalone direct.cs.dxil: {run.stderr.strip()}")
    else:
        capabilities = spirv_ops("direct.cs.dxil", direct.read_bytes()).get(17, [])
        # RuntimeDescriptorArray, ShaderNonUniform and SampledImageArrayNonUniformIndexing.
        for capability in (5302, 5301, 5307):
            if capabilities.count((capability,)) != 1:
                failures.append(f"standalone direct.cs.dxil: expected one declaration of capability {capability}")
        if args.spirv_val:
            valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.2", direct],
                                   capture_output=True, text=True, timeout=30)
            if valid.returncode:
                failures.append(f"standalone direct.cs.dxil: {valid.stderr.strip()}")
    # The operand of OpImageSampleDrefExplicitLod is the combined OpSampledImage.
    # Vary the image, sampler, both, and neither to check the decoration in both paths.
    signature = Path(work) / "nonuniform_sample.rts0"
    signature.write_bytes(descriptor_signature([4], 0xc00))
    source = here / "nonuniform_sample.cs.dxil"
    sample = Path(work) / "nonuniform_sample.spv"
    for command in (["dxil", "spirv", source, sample],
                    ["d3d12", "spirv", source, signature, sample, "cs"]):
        name = f"{command[0]} nonuniform sample"
        run = subprocess.run([args.compiler, *command], capture_output=True, text=True, timeout=30)
        if run.returncode:
            failures.append(f"{name}: {run.stderr.strip()}")
            continue
        ops = spirv_ops(name, sample.read_bytes())
        if command[0] == "d3d12":
            check_descriptor_indices(name, ops)
        decorated = {op[0] for op in ops.get(71, []) if op[1] == 5300}
        pairs = {op[1]: (op[2] in decorated, op[3] in decorated) for op in ops.get(86, [])}
        samples = [op[2] for op in ops.get(90, [])]
        combinations = {(False, False), (True, False), (False, True), (True, True)}
        if len(samples) != 4 or {pairs.get(i) for i in samples} != combinations:
            failures.append(f"{name}: expected all four image and sampler index combinations")
        for i in samples:
            if i in pairs and (i in decorated) != any(pairs[i]):
                failures.append(f"{name}: wrong NonUniform on sampled image %{i} for {pairs[i]}")
        if args.spirv_val:
            valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.2", sample],
                                   capture_output=True, text=True, timeout=30)
            if valid.returncode:
                failures.append(f"{name}: {valid.stderr.strip()}")
    for n, (fixture, root, stage, expected, vulkan) in enumerate(CASES):
        name = f"{fixture.name} as {stage}"
        if isinstance(root, bytes):
            path = Path(work) / f"root{n}.rts0"
            path.write_bytes(root)
            root = path
        out = Path(work) / f"{n}.metal"
        run = subprocess.run([args.compiler, "d3d12", "msl", fixture, root, out, stage], capture_output=True, text=True, timeout=30)
        if run.returncode:
            failures.append(f"{name}: rumic failed: {run.stderr.strip()}")
            continue
        lines = [line for line in run.stdout.splitlines() if not line.startswith("entry ") and not line.startswith("input ")]
        if lines != expected:
            failures.append(f"{name}: reflection\n  got      {lines}\n  expected {expected}")
        if metal:
            compiled = subprocess.run(["xcrun", "-sdk", "macosx", "metal", "-w", "-c", out, "-o", out.with_suffix(".air")],
                                      capture_output=True, text=True, timeout=120)
            if compiled.returncode:
                failures.append(f"{name}: the MSL does not compile:\n{compiled.stderr[:2000]}")
        spv = Path(work) / f"{n}.spv"
        run = subprocess.run([args.compiler, "d3d12", "spirv", fixture, root, spv, stage], capture_output=True, text=True, timeout=30)
        if vulkan is None:
            if run.returncode == 0 or ".unsupported" not in run.stderr:
                failures.append(f"{name}: host Vulkan should refuse the stage as unsupported: {run.stderr.strip()}")
            continue
        if run.returncode:
            failures.append(f"{name}: rumic spirv failed: {run.stderr.strip()}")
            continue
        lines = [line for line in run.stdout.splitlines() if not line.startswith("entry ") and not line.startswith("input ")]
        want = [line for line in expected if not line.startswith("resource ")] + vulkan
        if lines != want:
            failures.append(f"{name}: host Vulkan reflection\n  got      {lines}\n  expected {want}")
        if fixture.name == "windows.dxil":
            # Eight rawBufferLoad masks select 4,3,1,1,3,1,1,3 words. Physical root
            # pointers carry no bounds, so disabled lanes must not issue memory reads.
            loads = spirv_ops(name, spv.read_bytes()).get(61, [])  # OpLoad
            physical = sum(op[3:] == (2, 4) for op in loads)  # Aligned 4
            if physical != 17:
                failures.append(f"{name}: expected 17 physical word loads, got {physical}")
        if fixture.name == "cbv_bounds.cs.dxil":
            # Three dynamic root CBV row loads and one dynamic table CBV row load must each be
            # guarded by an unsigned bounds check and conditional branch before loading.
            cbv_ops = spirv_ops(name, spv.read_bytes())
            row_loads = sum(op[3:] == (2, 16) for op in cbv_ops.get(61, []))  # OpLoad Aligned 16
            if row_loads != 3 or len(cbv_ops.get(250, [])) < 4 or len(cbv_ops.get(176, [])) < 4:
                failures.append(f"{name}: expected 3 guarded physical CBV row loads, got {row_loads}")
        if fixture.name in ("direct.cs.dxil", "ordered.ps.dxil", "mixed.cs.dxil", "products.cs.dxil"):
            data = spv.read_bytes()
            words = struct.unpack(f"<{len(data) // 4}I", data)
            offset, ops = 5, []
            images, arrays, modes = {}, [], set()
            blocks, uniforms, readonly = set(), set(), set()
            while offset < len(words) and words[offset] >> 16:
                size, op = words[offset] >> 16, words[offset] & 0xffff
                ops.append(op)
                if op == 16 and size >= 3:  # OpExecutionMode
                    modes.add(words[offset + 2])
                if op == 25 and size >= 9:  # OpTypeImage
                    images[words[offset + 1]] = words[offset + 8]
                if op == 29 and size == 3:  # OpTypeRuntimeArray
                    arrays.append(words[offset + 2])
                if op == 59 and size >= 4 and words[offset + 3] == 2:  # OpVariable Uniform
                    uniforms.add(words[offset + 2])
                if op == 71 and size == 3:  # OpDecorate
                    if words[offset + 2] == 3:  # BufferBlock
                        blocks.add(words[offset + 1])
                    if words[offset + 2] == 24:  # NonWritable
                        readonly.add(words[offset + 1])
                offset += size
            if offset != len(words):
                failures.append(f"{name}: malformed SPIR-V instruction length")
        if fixture.name == "direct.cs.dxil":
            # Only the second Load consumes status. Check OpImageFetch,
            # OpImageSparseFetch and OpImageSparseTexelsResident independently.
            if any(ops.count(op) != 1 for op in (95, 313, 316)):
                failures.append(f"{name}: expected one ordinary fetch and one fetch with residency")
            if sum(element in images for element in arrays) != 1:
                failures.append(f"{name}: both texture handles should share one descriptor array type")
        if fixture.name == "ordered.ps.dxil":
            if "[[raster_order_group(0)]]" not in out.read_text():
                failures.append(f"{name}: heap UAV missing its Metal raster order group")
            if 5366 not in modes:  # PixelInterlockOrderedEXT
                failures.append(f"{name}: heap UAV missing ordered pixel interlock mode")
            # OpBeginInvocationInterlockEXT, OpImageRead, OpImageWrite, OpEndInvocationInterlockEXT.
            ordered = [5364, 98, 99, 5365]
            if [op for op in ops if op in ordered] != ordered:
                failures.append(f"{name}: expected the read and write inside one fragment interlock")
        if fixture.name == "mixed.cs.dxil":
            # OpAtomicUMax needs R32ui (33). The write-only UAV stays formatless.
            if sorted(images.values()) != [0, 33] or ops.count(239) != 1 or ops.count(99) != 1:
                failures.append(f"{name}: expected distinct atomic and write-only heap accesses")
        if fixture.name == "products.cs.dxil":
            if len(blocks) != 1 or sum(element in blocks for element in arrays) != 1:
                failures.append(f"{name}: expected a shared word block and descriptor array")
            if len(uniforms) != 2 or len(readonly) != 1 or not readonly <= uniforms:
                failures.append(f"{name}: expected distinct SRV and UAV access permissions")
        if args.spirv_val:
            valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.2", spv], capture_output=True, text=True, timeout=30)
            if valid.returncode:
                failures.append(f"{name}: spirv-val: {(valid.stdout + valid.stderr).strip()}")
    # vkd3d's non-uniform compute shader (fxc's shader model 5.1, read from the fetched vkd3d
    # sources, never copied: unbounded arrays of CBVs, typed buffers, textures and UAVs indexed
    # with NonUniformResourceIndex, one unbounded array bound through a bounded range) laid out
    # for its test's root signature. Its SPIR-V decorates the non-uniform accesses.
    vkd3d = here.parent.parent / "build" / "third_party" / "vkd3d" / "tests" / "d3d12.c"
    if vkd3d.exists():
        source = vkd3d.read_text()
        at = source.find("uint i = c1[NonUniformResourceIndex(id)].value;")
        words = []
        if at >= 0:
            start = source.index("#endif", at)
            words = [int(w, 16) for w in re.findall(r"0x[0-9a-f]{8}", source[start:source.index("};", start)])]
        if not words:
            failures.append("vkd3d's non-uniform shader was not found in d3d12.c")
        else:
            program = Path(work) / "nonuniform.dxbc"
            program.write_bytes(struct.pack(f"<{len(words)}I", *words))
            unbounded = 0xffffffff
            ranges = [(0, unbounded, 2, 1, 0), (0, unbounded, 2, 2, 0), (2, unbounded, 2, 1, 64), (1, 1, 1, 4, 128),
                      (1, unbounded, 1, 1, 128), (1, 65, 1, 2, 127), (1, unbounded, 1, 3, 192)]
            payload = struct.pack("<2I", len(ranges), 24 + 12 + 8) + b"".join(struct.pack("<5I", *r) for r in ranges)
            root = Path(work) / "nonuniform.rts0"
            root.write_bytes(struct.pack("<6I", 1, 1, 24, 0, 24 + 12 + len(payload), 0) + struct.pack("<3I", 0, 0, 24 + 12) + payload)
            spv = Path(work) / "nonuniform.spv"
            run = subprocess.run([args.compiler, "d3d12", "spirv", program, root, spv, "cs"], capture_output=True, text=True, timeout=30)
            if run.returncode:
                failures.append(f"vkd3d's non-uniform shader: rumic spirv failed: {run.stderr.strip()}")
            else:
                # Check each nonuniform descriptor class independently. Missing a use
                # while indexing a later variable can leave the decoration intact.
                data = spv.read_bytes()
                check_descriptor_indices("vkd3d's non-uniform shader", spirv_ops("nonuniform.dxbc", data))
                # OpCapability, two words. ShaderNonUniform, uniform buffer,
                # sampled image, uniform texel buffer and storage texel buffer indexing.
                for capability in (5301, 5306, 5307, 5311, 5312):
                    if struct.pack("<2I", (2 << 16) | 17, capability) not in data:
                        failures.append(f"vkd3d's non-uniform shader: missing capability {capability}")
                if args.spirv_val:
                    valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.2", spv], capture_output=True, text=True, timeout=30)
                    if valid.returncode:
                        failures.append(f"vkd3d's non-uniform shader: spirv-val: {(valid.stdout + valid.stderr).strip()}")
            out = Path(work) / "nonuniform.metal"
            run = subprocess.run([args.compiler, "d3d12", "msl", program, root, out, "cs"], capture_output=True, text=True, timeout=30)
            if run.returncode:
                failures.append(f"vkd3d's non-uniform shader: rumic msl failed: {run.stderr.strip()}")
            elif metal:
                compiled = subprocess.run(["xcrun", "-sdk", "macosx", "metal", "-w", "-c", out, "-o", out.with_suffix(".air")],
                                          capture_output=True, text=True, timeout=120)
                if compiled.returncode:
                    failures.append(f"vkd3d's non-uniform shader: the MSL does not compile:\n{compiled.stderr[:2000]}")
    # SM 6.6 image atomics need an R64ui operation. Only the D3D12 path
    # remaps views through Tezhip's alias table.
    # Exercise direct handles and a single register with a consumed compare-exchange result.
    for name, signature, opcode in (("typed_atomic", root_signature([], 0x400), 239),
                                    ("texture_exchange", root_signature([[(1, 2, 0, 0)]]), 230),
                                    ("texture_ops", root_signature([], 0x400), 234),
                                    ("typed_buffer_atomic", root_signature([], 0x400), None)):
        root = Path(work) / f"{name}.rts0"
        root.write_bytes(signature)
        program = here.parent / "d3d12" / f"{name}.cs.dxil"
        for target in ("spirv", "msl", "standalone"):
            out = Path(work) / f"{name}.{target}"
            cmd = (["dxil", "spirv", program, out] if target == "standalone"
                   else ["d3d12", target, program, root, out, "cs"])
            run = subprocess.run([args.compiler, *cmd], capture_output=True, text=True, timeout=30)
            if target == "msl" or opcode is None:
                if not run.returncode or ".unsupported" not in run.stderr:
                    failures.append(f"{name}: expected unsupported on {target}: {run.stderr.strip()}")
                continue
            if run.returncode:
                failures.append(f"{name}: {run.stderr.strip()}")
                continue
            data = out.read_bytes()
            ops = spirv_ops(name, data)
            wide = {t[0] for t in ops.get(21, []) if t[1:] == (64, 0)}
            if not {(11,), (12,), (5016,)}.issubset(ops.get(17, [])) or b"SPV_EXT_shader_image_int64" not in data:
                failures.append(f"{name}: missing 64-bit image capability or extension")
            if not any(t[1] in wide and t[7] == 40 for t in ops.get(25, [])):
                failures.append(f"{name}: missing R64ui image")
            if len(ops.get(opcode, [])) != 1 or ops[opcode][0][0] not in wide:
                failures.append(f"{name}: expected one 64-bit atomic of opcode {opcode}")
            if name == "texture_ops":
                if target == "spirv":
                    check_descriptor_indices(name, ops)
                # OpAtomic* consumes OpImageTexelPointer's result. Decorating only the
                # descriptor access chain misses the final nonuniform operand.
                decorated = {op[0] for op in ops.get(71, []) if op[1] == 5300}
                for code in (229, 230, 234, 236, 237, 238, 239, 240, 241, 242):
                    if len(ops.get(code, [])) != 1 or ops[code][0][0] not in wide:
                        failures.append(f"{name}: expected one 64-bit operation of opcode {code}")
                    elif (ops[code][0][2] in decorated) != (code not in (236, 238)):
                        failures.append(f"{name}: wrong NonUniform on the pointer of opcode {code}")
            if target == "standalone":
                # Output buffers can have OpArrayLength as well. Check that the
                # original UAV bindings (set 3) survived without a set 0 table.
                sets = {op[2] for op in ops.get(71, []) if op[1] == 34}
                if sets != {3}:
                    failures.append(f"{name}: unexpected standalone descriptor sets {sets}")
            elif 68 not in ops or "resource set=0 binding=6 kind=7" not in run.stdout:
                failures.append(f"{name}: missing view lookup")
            if args.spirv_val:
                valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.2", out], capture_output=True, text=True, timeout=30)
                if valid.returncode:
                    failures.append(f"{name}: {valid.stderr.strip()}")

    # A ray generation shader can mix TraceRay with an inline query. Verify
    # that both survive in the same entry point, independent of export order.
    library = here.parent / "d3d12"
    run = subprocess.run([args.compiler, "d3d12-library", "spirv", library / "rays.inline.dxil",
                          library / "rays.root.bin", library / "rays.local.bin", Path(work) / "inline"],
                         capture_output=True, text=True, timeout=30)
    if run.returncode:
        failures.append(f"rays.inline.dxil: {run.stderr.strip()}")
    else:
        mixed = 0
        for module in Path(work).glob("inline.*.spv"):
            ops = spirv_ops(module.name, module.read_bytes())
            # OpTraceRayKHR, OpRayQueryInitializeKHR and OpRayQueryProceedKHR.
            if 4445 in ops and 4473 in ops and 4477 in ops:
                mixed += 1
            if args.spirv_val:
                valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.2", module], capture_output=True, text=True, timeout=30)
                if valid.returncode:
                    failures.append(f"{module.name}: {valid.stderr.strip()}")
        if mixed != 1:
            failures.append("rays.inline.dxil: expected one shader with a trace and an inline query")

    # rumic models a host with subgroup support in the vertex stage.
    root = Path(work) / "empty.rts0"
    root.write_bytes(root_signature([]))
    vertex = here.parent / "d3d12/first.vs.dxil"
    spv = Path(work) / "first.spv"
    for command in (["dxil", "spirv", vertex, spv], ["d3d12", "spirv", vertex, root, spv, "vs"]):
        run = subprocess.run([args.compiler, *command], capture_output=True, text=True, timeout=30)
        if run.returncode:
            failures.append(f"{command[0]} vertex waves: {run.stderr.strip()}")
        else:
            ops = spirv_ops(vertex.name, spv.read_bytes())
            if 338 not in ops or (63,) not in ops.get(17, []):
                failures.append(f"{command[0]} vertex waves: missing BroadcastFirst or GroupNonUniformArithmetic")
            for op, name in ((354, "UMin"), (357, "UMax"), (360, "BitwiseOr")):
                if not any(len(args_) == 5 and args_[3] == 0 for args_ in ops.get(op, [])):
                    failures.append(f"{command[0]} vertex waves: missing OpGroupNonUniform{name} reduction")
            if args.spirv_val:
                valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.2", spv], capture_output=True, text=True, timeout=30)
                if valid.returncode:
                    failures.append(f"{command[0]} vertex waves: {valid.stderr.strip()}")
    run = subprocess.run([args.compiler, "d3d12", "msl", vertex, root, Path(work) / "first.metal", "vs"],
                         capture_output=True, text=True, timeout=30)
    if not run.returncode or ".unsupported" not in run.stderr:
        failures.append(f"vertex waves: expected unsupported on Metal: {run.stderr.strip()}")

    # Double-precision compute (shaderFloat64 on Vulkan; rejected on Metal).
    doubles_root = Path(work) / "doubles.rts0"
    doubles_root.write_bytes(descriptor_signature([2, 3, 4]))
    doubles_spv = Path(work) / "doubles.spv"
    doubles_dxil = here.parent / "d3d12/doubles.cs.dxil"
    for frontend in ("dxil", "d3d12"):
        def double_stage(target, out):
            args_in = [doubles_dxil, doubles_root, out, "cs"] if frontend == "d3d12" else [doubles_dxil, out]
            return subprocess.run([args.compiler, frontend, target, *args_in], capture_output=True, text=True, timeout=30)

        run = double_stage("spirv", doubles_spv)
        if run.returncode:
            failures.append(f"{frontend} doubles.cs.dxil: {run.stderr.strip()}")
        else:
            ops = spirv_ops("doubles.cs.dxil", doubles_spv.read_bytes())
            if (10,) not in ops.get(17, []):  # Float64
                failures.append(f"{frontend} doubles.cs.dxil: missing Float64 capability")
            if not any(t[1] == 64 for t in ops.get(22, [])):  # OpTypeFloat 64
                failures.append(f"{frontend} doubles.cs.dxil: missing 64-bit float type")
            if args.spirv_val:
                valid = subprocess.run([args.spirv_val, "--target-env", "vulkan1.2", doubles_spv], capture_output=True, text=True, timeout=30)
                if valid.returncode:
                    failures.append(f"{frontend} doubles.cs.dxil: {valid.stderr.strip()}")
        run = double_stage("msl", Path(work) / "doubles.metal")
        if not run.returncode or ".unsupported" not in run.stderr:
            failures.append(f"{frontend} doubles.cs.dxil: expected unsupported on Metal: {run.stderr.strip()}")

    # A register no root parameter binds: the 5.1 stage without its UAV's range.
    missing = Path(work) / "missing.rts0"
    missing.write_bytes(root_signature([[(0, 1, 2, 1), (2, 1, 3, 4)], [(3, 1, 0, 1)]]))
    run = subprocess.run([args.compiler, "d3d12", "msl", here / "d3d12_spaces.ps.dxbc", missing, Path(work) / "missing.metal", "ps"],
                         capture_output=True, text=True, timeout=30)
    if run.returncode == 0:
        failures.append("d3d12_spaces.ps.dxbc: laid out without its UAV's range")
for failure in failures:
    print("FAIL:", failure)
print(f"{len(CASES) + 15} cases, {len(failures)} failures" + ("" if args.spirv_val else " (no spirv-val)"))
raise SystemExit(1 if failures else 0)
