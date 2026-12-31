"""Check recorded packets and native replay alongside pixel readback."""
import os
import subprocess
import sys

frontend, *command = sys.argv[1:]
modes = ("grid", "scissor", "batched") if frontend == "d3d11" else ("grid", "batched")
for mode in modes:
    run = subprocess.run(command, env=dict(os.environ, TEZHIP_SCENE=mode, TEZHIP_PACKET_COUNTS="1",
                                           TEZHIP_REPLAY_COUNTS="1"),
                         stderr=subprocess.PIPE, text=True)
    if run.returncode:
        sys.exit(run.stderr or f"client exited with {run.returncode}")
    batches = 2 if mode == "batched" else 256
    frames = dict(tezhip_packets=0, tezhip_replay=0)
    for line in run.stderr.splitlines():
        source, _, fields = line.partition(" ")
        if source not in frames:
            print(line, file=sys.stderr)
            continue
        counts = dict(field.split("=") for field in fields.split())
        if int(counts["draws"]) == 0:
            continue
        frames[source] += 1
        expected = dict(draws=256, scissor=batches)
        if source == "tezhip_packets":
            expected.update(draw=batches)
            if frontend == "d3d11" and mode != "batched":
                # D3D11 binds the pixel stage's texture and sampler as one table.
                expected.update(pipeline=1, vertex=1, index=1, viewport=1, set=1 if mode == "scissor" else 256)
            elif frontend == "d3d9":
                # D3D9 binds the pixel stage's samplers as one table of combined image-samplers, and pushes the
                # half-pixel offset once after its pipeline.
                expected.update(pipeline=1, vertex=1, index=1, viewport=1, set=batches, push=1)
            elif frontend == "d3d12":
                # D3D12 binds its two heaps once a pass; a texture change pushes its table's heap
                # index, a root block word.
                expected.update(pipeline=1, vertex=1, index=1, viewport=1, set=2, push=batches)
        else:
            # Native calls: state that does not change binds once per pass, and
            # only the texture set follows the texture changes.
            textures = dict(grid=256, scissor=1, batched=2)[mode]
            expected.update(pipeline=1, vertex=1, viewport=1)
            if frontend == "vulkan":
                expected.update(set0=textures)
            elif frontend in ("d3d11", "d3d9"):
                expected.update(set3=textures)
            else:
                expected.update(set0=1, set1=1, set2=0)
        if any(int(counts[key]) != value for key, value in expected.items()):
            sys.exit(f"{frontend} {mode} {source} expected {expected}, observed {counts}")
    if frames["tezhip_packets"] == 0 or frames["tezhip_packets"] != frames["tezhip_replay"]:
        sys.exit(f"{frontend} {mode} recorded and replayed different pass counts {frames}")
