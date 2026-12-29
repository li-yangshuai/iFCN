"""Exercise the real CUDA executable, including CPU replay of every packed score."""
from pathlib import Path
import os
import re
import subprocess
import sys


def seed(width, layers):
    # Distinct input ranks on a common diagonal. Each layer has two legal
    # launches per source and distinct incoming ports at every target.
    n = width * layers
    edges = [(u, (u // width + 1) * width + (u + axis) % width, axis)
             for u in range(n - width) for axis in (0, 1)]
    lines = [f"{n} {width} {len(edges)}"]
    lines.extend(f"{v} {(v // width + 1) * width - v % width - 1}" for v in range(n))
    lines.extend(f"{u} {v} {d}" for u, v, d in edges)
    return "\n".join(lines) + "\n"


def run(exe, payload, goal, slack=0, *, hidden=False):
    command = [exe, "--objective", goal]
    if goal == "balance":
        command.extend(["--area-slack", str(slack)])
    env = dict(os.environ, IFCN_CUDA_VERIFY="1")
    if hidden:
        env["CUDA_VISIBLE_DEVICES"] = "-1"
    return subprocess.run(command, input=payload, env=env, text=True,
                          capture_output=True, timeout=20)


def score(result, goal):
    if result.returncode:
        raise AssertionError(result.stderr)
    match = re.search(r"Packed area (\d+), crossings (\d+), wire length (\d+) tiles", result.stderr)
    area, cross, length = map(int, match.groups())
    coords = [tuple(map(int, row.split())) for row in result.stdout.splitlines()[:-1]]
    assert area == (1 + max(x for x, y in coords)) * (1 + max(y for x, y in coords))
    return (area, cross, length) if goal == "area" else (cross, area, length)


def main(cpu, gpu):
    graph = seed(35, 3)
    missing = run(gpu, graph, "area", hidden=True)
    assert missing.returncode == 3 and not missing.stdout, missing
    last = None
    for goal, slack in [("area", 0), ("cross", 0), ("balance", 0), ("balance", 3), ("balance", 5)]:
        device = run(gpu, graph, goal, slack)
        if device.returncode == 3 and goal == "area":
            print(device.stderr)
            return 77
        cpu_result = run(cpu, graph, goal, slack)
        before, after = score(cpu_result, goal), score(device, goal)
        assert after <= before, (before, after)
        match = re.search(r"^IFCN_CUDA (\d+) (\d+) ([01])$", device.stderr, re.M)
        count, batches, improved = map(int, match.groups())
        assert count >= batches > 0 and improved == int(after < before)
        assert re.search(r"^IFCN_GPU_NAME .+", device.stderr, re.M)
        timing = re.search(r"^IFCN_TRIAL_TIMING (\S+) (\S+)$", device.stderr, re.M)
        assert all(float(v) > 0 for v in timing.groups())
        if goal == "area":
            reference = before[0]
        if goal == "balance":
            limit = reference * (100 + slack) // 100
            assert f"IFCN_BALANCE {slack} {reference} {limit}\n" in device.stderr
            assert after[1] <= limit and (last is None or after <= last)
            last = after
        print(goal, slack, count, "verified candidates", before, after)
    return 0


if __name__ == "__main__":
    sys.exit(main(*map(Path, sys.argv[1:])))
