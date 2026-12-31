"""Check the opt-in sync reports through the D3D9 ABI, and the watcher's gap policy."""
import os
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from d3d9_watch import Presents


def run(client, enabled=True):
    env = dict(os.environ, TEZHIP_D3D9_SYNC="1" if enabled else "0")
    with subprocess.Popen([client], env=env, stderr=subprocess.PIPE, text=True) as process:
        log = process.communicate()[1]
        assert process.returncode == 0, log
    rows = [dict(word.split("=", 1) for word in line.split()[1:])
            for line in log.splitlines() if line.startswith("tezhip_d9 ")]
    assert bool(rows) == enabled, log
    last, submits, submitted_ns = {}, {}, {}
    for row in rows:
        assert int(row["pid"]) == process.pid and int(row["host_tid"]) > 0 and row["wine_tid"] == "0", row
        assert 0 <= int(row["cpu_ns"]) <= int(row["thread_cpu_ns"]) and int(row["wall_ns"]) >= 0, row
        device = row["device"]
        if row["event"] == "submit":
            assert row["success"] == "true", row
            submits[device] = submits.get(device, 0) + 1
            submitted_ns[device] = submitted_ns.get(device, 0) + int(row["wall_ns"])
        elif row["event"] in ("present", "close"):
            now = int(row["at_ns"])
            previous = last.get(device)
            assert int(row["interval_ns"]) == (now - int(previous["at_ns"]) if previous else 0), row
            same_thread = previous and row["host_tid"] == previous["host_tid"]
            cpu = int(row["thread_cpu_ns"]) - int(previous["thread_cpu_ns"]) if same_thread else -1
            assert int(row["interval_cpu_ns"]) == cpu, row
            assert int(row["submits"]) == submits.pop(device, 0), row
            assert int(row["submit_ns"]) == submitted_ns.pop(device, 0), row
            assert 0 <= int(row["max_lock_ns"]) <= int(row["lock_ns"]), row
            if row["event"] == "close":
                last.pop(device, None)
            else:
                last[device] = row
        else:
            assert row["event"] == "lock", row
    assert not (last or submits or submitted_ns)
    return rows


def check_watcher():
    tracker = Presents(12, 0.5)
    frame = "tezhip_d9 event=present pid=12 device=1 status=0 host_tid=39 wine_tid=244"
    tracker.record(frame.replace("pid=12", "pid=13"), 0)
    tracker.record(frame.replace("status=0", "status=-1"), 0)
    assert not tracker.stalled(1)
    tracker.record(frame, 1)
    tracker.record(frame.replace("device=1", "device=2"), 1.25)
    tracker.record("tezhip_d9 event=submit pid=12 device=1 host_tid=51 wine_tid=300", 1.375)
    assert not tracker.stalled(1.49)
    assert tracker.stalled(1.5) == [frame]
    context = tracker.context("client", [frame])
    assert "Thread_39 wine_tid=244 wine_hex=00f4" in context
    assert "Thread_51 wine_tid=300 wine_hex=012c" in context
    tracker.record(frame.replace("device=1", "device=2").replace("present", "close"), 1.625)
    assert not tracker.stalled(2)
    tracker.record(frame, 2)
    assert tracker.stalled(2.5) == [frame]


check_watcher()
clear, queries, contention = sys.argv[1:]
run(clear, enabled=False)
frames = run(clear)
assert any(r["event"] == "present" and int(r["status"]) < 0 for r in frames)
assert any(int(r.get("waits", 0)) for r in frames)
end = run(queries)[-1]
assert end["event"] == "close" and 0 < int(end["query_flushes"]) <= int(end["queries"])
assert 0 <= int(end["pending"]) < int(end["queries"]) and int(end["query_ns"]) > 0
rows = run(contention)
assert len([r for r in rows if r["event"] == "present" and r["status"] == "0"]) == 8
locks = [r for r in rows if r["event"] == "lock"]
assert 0 < len(locks) <= sum(int(r.get("contended", 0)) for r in rows), rows
assert len({r["host_tid"] for r in rows}) == 2, rows
