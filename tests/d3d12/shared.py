"""Count native creations at submission, after the D3D12 client has released all but one PSO."""
import os
import re
import subprocess
import sys
from pathlib import Path


def counts(*flags):
    result = subprocess.run([*sys.argv[1:], *flags], env=dict(os.environ, TEZHIP_PACKET_COUNTS="1"),
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(result.stdout, end="")
    result.check_returncode()
    found = re.findall(r"tezhip_target created=(\d+) compiled=(\d+)", result.stdout)
    if len(found) != 1 or found[0][1] != "1":
        sys.exit("expected a single translation of the compute shader")
    hits = result.stdout.count("tezhip_d3d12 reused_unsupported_stage=3")
    if hits != (7 if "--unsupported" in flags else 0):
        sys.exit(f"unexpected number of reused unsupported stages: {hits}")
    return int(found[0][0])


single = counts()
racing = counts("--concurrent")
if os.environ["TEZHIP_D3D12_TARGET"] == "vulkan" and racing != single:
    sys.exit(f"extra native objects for identical Vulkan pipelines: {racing} versus {single}")
counts("--unsupported", Path(__file__).with_name("typed_buffer_atomic.cs.dxil"))
