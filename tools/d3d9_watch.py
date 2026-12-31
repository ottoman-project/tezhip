#!/usr/bin/env python3
"""Watch a running TEZHIP_D3D9_SYNC=1 client and sample it during a gap in successful Presents.

Pass the macOS pid printed in the trace and a regular file receiving the client's stderr.
Only new reports from that process count. The watcher never starts or stops the client.
"""
import argparse
from collections import OrderedDict
from datetime import datetime
import os
from pathlib import Path
import subprocess
import sys
import time


class Presents:
    def __init__(self, pid, threshold):
        self.pid = str(pid)
        self.threshold = threshold
        self.last = {}
        self.threads = OrderedDict()

    def record(self, line, now):
        if not line.startswith("tezhip_d9 event="):
            return
        fields = dict(word.split("=", 1) for word in line.split() if "=" in word)
        device = fields.get("device", "")
        if fields.get("pid") != self.pid or not device.isdecimal():
            return
        # Wine warnings use hex IDs. Preserve the most recent observed pairs
        # across devices so a previous submitter or waiter can be located too.
        host, wine = fields.get("host_tid", ""), fields.get("wine_tid", "")
        if host.isdecimal() and wine.isdecimal() and int(host) and int(wine):
            self.threads[host] = int(wine)
            self.threads.move_to_end(host)
            if len(self.threads) > 128:
                self.threads.popitem(last=False)
        if fields["event"] == "close":
            self.last.pop(device, None)
        elif fields["event"] == "present" and fields.get("status") == "0":
            self.last[device] = (now, line.rstrip())

    def stalled(self, now):
        # One stack file covers all threads, including other stalled devices.
        due = [key for key, (at, _) in self.last.items() if now - at >= self.threshold]
        return [self.last.pop(key)[1] for key in due]

    def context(self, name, due):
        pairs = [f"Thread_{host} wine_tid={wine} wine_hex={wine:04x}" for host, wine in self.threads.items()]
        return "\n".join([datetime.now().astimezone().isoformat(), name, *due, *pairs]) + "\n"


def identity(pid):
    # Verify the supplied PID still belongs to the same process before sampling.
    return subprocess.run(["/bin/ps", "-p", str(pid), "-o", "lstart=,comm="],
                          capture_output=True, text=True).stdout.strip()


def check_sample(path):
    # sample can exit successfully with only a binary list if the client exits early.
    if path.is_file():
        with path.open(errors="replace") as report:
            for line in report:
                if "Thread_" in line:
                    return True
                if line.startswith("Binary Images:"):
                    break
    print(f"No thread stacks found in {path}", file=sys.stderr)
    return False


def watch(pid, log, out, threshold, limit):
    name = identity(pid)
    if not name:
        raise SystemExit(f"Cannot find macOS process {pid}")
    tracker = Presents(pid, threshold)
    out.mkdir(parents=True, exist_ok=True)
    count = 0
    failed = False
    sampler = None
    with log.open("rb") as stream:
        stream.seek(0, os.SEEK_END)
        pending = b""
        print(f"Watching {pid} for gaps of {threshold * 1000:g} ms in {log}", flush=True)
        while count < limit:
            try:
                os.kill(pid, 0)
            except ProcessLookupError:
                break
            data = stream.read(65536)
            if data:
                lines = (pending + data).split(b"\n")
                pending = lines.pop()[-4096:]
                now = time.monotonic()
                for line in lines:
                    if line.startswith(b"tezhip_d9 "):
                        tracker.record(line.decode("ascii", "replace"), now)
                if len(data) == 65536:
                    continue
            if sampler is not None and sampler.poll() is not None:
                if sampler.returncode:
                    return sampler.returncode
                if not check_sample(path):
                    failed = True
                sampler = None
            if sampler is None:
                due = tracker.stalled(time.monotonic())
                if due:
                    if identity(pid) != name:
                        break
                    stem = out / f"d3d9-{pid}-{time.time_ns()}"
                    stem.with_suffix(".txt").write_text(tracker.context(name, due))
                    path = stem.with_suffix(".sample.txt")
                    print(f"Present gap detected, sampling {pid} into {path}", flush=True)
                    sampler = subprocess.Popen(["/usr/bin/sample", str(pid), "1", "5", "-file", str(path)])
                    count += 1
            time.sleep(min(threshold / 10, 0.025))
    if sampler is not None:
        if sampler.wait():
            return sampler.returncode
        if not check_sample(path):
            failed = True
    return int(failed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pid", type=int, help="macOS PID, decimal")
    parser.add_argument("log", type=Path)
    parser.add_argument("--out", type=Path, default=Path("build/d3d9-stalls"))
    parser.add_argument("--ms", type=int, default=500)
    parser.add_argument("--limit", type=int, default=3, help="maximum captures in one session")
    args = parser.parse_args()
    if min(args.pid, args.ms, args.limit) < 1 or not args.log.is_file():
        parser.error("expected a running PID, a regular log file and positive --ms and --limit")
    return watch(args.pid, args.log, args.out, args.ms / 1000, args.limit)


if __name__ == "__main__":
    sys.exit(main())
