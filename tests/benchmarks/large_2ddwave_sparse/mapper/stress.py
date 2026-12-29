"""Synthetic adversarial layouts plus direct calls to the native iFCN counter."""

from collections import defaultdict
from itertools import permutations
from pathlib import Path
from random import Random
from tempfile import TemporaryDirectory
import json, subprocess, os
from mapper import detail

ROOT = Path(__file__).resolve().parent
NATIVE = Path(os.environ.get("IFCN_ROOT", ".")) / "build/ifcn_mapping_metrics"
rng = Random(10297)


def net(types, xy, ea, ids=None):
    return (
        dict(
            types=types,
            ids=list(range(len(types))) if ids is None else ids,
            n=len(types),
            m=len(ea),
        ),
        xy,
        [(a, b) for a, b, d in ea],
        [d for a, b, d in ea],
    )


def grid(h, w, order, spacing=1):
    # Vertical launches occupy earlier input rows. Horizontal launches cover
    # every one of the vertical; all turns are at least two tiles outside.
    n = w + h
    s = (n - 1) * spacing
    xy = [(s - spacing * i, spacing * i) for i in range(n)]
    dest = [
        (x + 1, s + 2 + 2 * i) if i < w else (s + 2 + 2 * (n - i), y + 1)
        for i, (x, y) in enumerate(xy)
    ]
    ids = list(order) + list(range(n, 2 * n))
    pairs = [(i, n + i, int(i < w)) for i in range(n)]
    rng.shuffle(pairs)
    return net(["input"] * n + ["output"] * n, xy + dest, pairs, ids)


def native(args, path):
    m, xy, edges, axes = args
    ids = m["ids"]
    with path.open("w") as out:
        print("#mapping mode: combinational\n#nodes info", file=out)
        for j, (x, y) in enumerate(xy):
            print(f"{ids[j]}, n{ids[j]}, {m['types'][j]}, ({x},{y});", file=out)
        print("#nodes info\n#paths info", file=out)
        for (u, v), d in zip(edges, axes):
            p = list(xy[u])
            pts = [f"({p[0]},{p[1]})"]
            for a in [d, 1 - d]:
                while p[a] < xy[v][a]:
                    p[a] += 1
                    pts.append(f"({p[0]},{p[1]})")
            print(f"({ids[u]},{ids[v]}): " + ",".join(pts) + ";", file=out)
        print("#paths info", file=out)
    return tuple(map(int, subprocess.check_output([NATIVE, path, "--no-io-contraction"]).split()))


def test(path):
    tally = defaultdict(int)

    def check(label, args, expected=None):
        d = detail(*args)
        if expected is not None:
            for k, v in expected.items():
                assert d[k] == v, (d, k, v)
        ref = native(args, path)
        assert ref == (d["cells"], d["crossings"]), (label, args, d, ref)
        tally[label] += 1
        return d

    for p in permutations(range(5)):
        check("2x3_all_source_orders", grid(2, 3, p), {"crossings": 6})
    for h, w in [(1, 32), (32, 1), (7, 7), (9, 15), (1, 260), (260, 1)]:
        for rev in (True, False):
            ids = list(range(w + h))
            if rev:
                ids.reverse()
            check("full_corridor", grid(h, w, ids), {"lifted_runs": h if rev else w})
            check("gapped_corridor", grid(h, w, ids, 2), {"lifted_runs": w * h})
        for j in range(3):
            rng.shuffle(ids)
            check("mixed_lift_order", grid(h, w, ids), {"crossings": h * w})
    for d in (0, 1):
        for t in ("fanout", "wire", "not", "output"):
            check(
                "two_launch_ports",
                net(
                    ["input", t, "output", "output"],
                    [(0, 0), (1, 1), (2, 3), (3, 2)],
                    [(0, 1, d), (1, 2, 1), (1, 3, 0)],
                ),
            )
        for d2 in (0, 1):
            check(
                "straight_or_turn_inv",
                net(["input", "not", "output"], [(0, 0), (1, 1), (2, 2)], [(0, 1, d), (1, 2, d2)]),
            )
        check("sink_inv", net(["input", "not"], [(0, 0), (1, 1)], [(0, 1, d)]))
    # Gate fanout sharing starting directions, touch at a bend, or
    # entering a gate through the body of a segment must be rejected.
    invalid = [
        net(["input", "output", "output"], [(0, 0), (2, 1), (1, 2)], [(0, 1, 0), (0, 2, 0)]),
        net(["input", "output"], [(0, 0), (0, 1)], [(0, 1, 1)]),
        net(["input", "output", "input"], [(0, 0), (3, 1), (2, 0)], [(0, 1, 0)]),
        net(["input", "output", "input"], [(0, 0), (3, 1), (3, 0)], [(0, 1, 0)]),
        net(["input", "output"], [(0, 0), (1, 1)], [(0, 1, 1), (0, 1, 0)]),
        net(["input", "output"], [(0, 0), (1, 1)], [(0, 1, 0)], [7, 7]),
        net(
            ["input", "input", "and", "output", "output"],
            [(0, 1), (1, 0), (2, 2), (3, 4), (4, 3)],
            [(0, 2, 0), (1, 2, 1), (2, 3, 1), (2, 4, 0)],
        ),
    ]
    for args in invalid:
        try:
            detail(*args)
        except ValueError:
            continue
        raise RuntimeError(f"invalid geometry accepted {args}")
    # A sparse 1.7-billion-tile path catches accidentally dense allocations.
    sparse = detail(*net(["input", "output"], [(0, 0), (900000000, 800000000)], [(0, 1, 0)]))
    assert sparse["cells"] == 8500000001
    return dict(
        native_matches=sum(tally.values()),
        families=dict(tally),
        invalid_rejected=len(invalid),
        sparse_cells=sparse["cells"],
    )


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("assertions required")
    with TemporaryDirectory(dir=ROOT) as wd:
        result = test(Path(wd) / "case.ifcn")
    print(result)
    (ROOT / "stress.json").write_text(json.dumps(result, indent=2) + "\n")
