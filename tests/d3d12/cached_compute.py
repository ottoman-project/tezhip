"""A fresh D3D12 device in each process. Successful launches check the dispatch results."""
import os
from itertools import chain
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def launch(operation, shader, enabled=True, sets=False):
    env = dict(os.environ, TEZHIP_VULKAN_COMPUTE_CACHE="1" if enabled else "0")
    if sets:
        env["TEZHIP_DESCRIPTOR_HEAP"] = "0"
    subprocess.run([program, shader, operation, blob], env=env, check=True, timeout=60)


def reseal(data):
    """Simulate well-formed native blobs, including the checksum after the stable header."""
    a, b = 0x9E3779B97F4A7C15, 0xC2B2AE3D27D4EB4F
    mask = (1 << 64) - 1
    for part in (data[:48], data[56:]):
        words = (int.from_bytes(part[i:i+8], "little") for i in range(0, len(part), 8))
        for word in chain((len(part),), words):
            a = ((a ^ word) * 0xFF51AFD7ED558CCD) & mask
            a ^= a >> 32
            b = (((b + word) ^ (b >> 29)) * 0x9FB21C651E98DF25) & mask
    return data[:48] + struct.pack("<Q", a ^ b) + data[56:]


program, bits, different = sys.argv[1:]
with tempfile.TemporaryDirectory() as work:
    blob = Path(work) / "pipeline.bin"
    launch("--save", bits, enabled=False)
    if blob.stat().st_size != 48:
        sys.exit("expected a portable identity without native data")
    launch("--reject", bits)
    launch("--save", bits)
    saved = blob.read_bytes()
    version = struct.unpack_from("<I", saved, 4)[0]
    if len(saved) < 68 or version not in (2, 3) or struct.unpack_from("<I", saved, 28)[0] or saved[56:60] != b"TZSP":
        sys.exit("expected a native compute blob with a tagged module and no static samplers")
    launch("--save", bits)
    if saved[:48] != blob.read_bytes()[:48]:
        sys.exit("unstable header for identical pipeline and driver")
    blob.write_bytes(saved)
    print(f"native compute bytes: {len(saved) - 68}", flush=True)
    launch("--load", bits)
    # A launcher groups blobs by the first 48 bytes. Native heaps and sets can
    # emit identical SPIR-V but need separate compiled pipelines.
    launch("--save", bits, sets=True)
    indexed = blob.read_bytes()
    if struct.unpack_from("<I", indexed, 4)[0] != 3:
        sys.exit("expected the descriptor set cache format")
    launch("--load", bits, sets=True)
    if version == 2:
        launch("--stale", bits)
        blob.write_bytes(saved)
    else:
        # Also exercise the version check on hosts with only descriptor sets.
        if saved[:48] != indexed[:48]:
            sys.exit("different headers for the same descriptor set layout")
        blob.write_bytes(reseal(saved[:4] + struct.pack("<I", 2) + saved[8:]))
    launch("--stale", bits, sets=True)
    # Same original shader and driver, but a changed translated module or an
    # older untagged payload. Both must request a retry, even on a host that
    # exports no driver data. A fresh retry must produce a usable replacement.
    blob.write_bytes(reseal(saved[:60] + bytes([saved[60] ^ 1]) + saved[61:]))
    launch("--stale", bits)
    blob.write_bytes(reseal(saved[:56] + saved[68:]))
    launch("--stale", bits)
    launch("--save", bits)
    launch("--load", bits)
    launch("--reject", different)
    launch("--reject", bits, enabled=False)
    blob.write_bytes(saved[:48])
    launch("--reject", bits)
    blob.write_bytes(saved[:48] + bytes([saved[48] ^ 1]) + saved[49:])
    launch("--reject", bits)
    blob.write_bytes(saved[:-1])
    launch("--reject", bits)
    blob.write_bytes(saved[:-1] + bytes([saved[-1] ^ 1]))
    launch("--reject", bits)
