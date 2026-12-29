"""Cross-check structural counts against every successful original iFCN export."""

import csv, json, re, sys, time
from pathlib import Path
from mapper import detail

ROOT = Path(__file__).resolve().parent
P = Path(sys.argv[1] if len(sys.argv) > 1 else "PATH_TO_EARLIER_RAW_RUN")


def exported(path, m, seed):
    index = {k: j for j, k in enumerate(m["ids"])}
    xy = [None] * len(index)
    edges = []
    axes = []
    header = {}
    node = re.compile(rb"^(\d+), .*, (.+), \((\d+),(\d+)\);$")
    route = re.compile(rb"^\((\d+),(\d+)\): \((\d+),(\d+)\),\((\d+),(\d+)\),")
    with path.open("rb") as stream:
        for line in stream:
            ch = line[:1]
            if ch == b"#":
                if line.startswith(b"#phase map"):
                    break
                if b": " in line:
                    k, v = line[1:].strip().split(b": ", 1)
                    header[k] = v
            elif ch == b"(":
                u, v, x, y, x1, y1 = map(int, route.match(line).groups())
                a, b = index[u], index[v]
                assert xy[a] == (x, y) and (x1 - x, y1 - y) in ((1, 0), (0, 1))
                x2, y2 = xy[b]
                assert line.rstrip().endswith(f"({x2},{y2});".encode())
                assert (a, b) == seed[len(edges)]
                edges.append((a, b))
                axes.append(y1 - y)
            elif ch.isdigit():
                ident, t, x, y = node.match(line).groups()
                j = index[int(ident)]
                assert xy[j] is None and m["types"][j] == t.decode()
                xy[j] = int(x), int(y)
    assert len(edges) == len(seed) == m["m"] and all(xy)
    assert header[b"mapping mode"] == b"combinational"
    return xy, edges, axes, header


def verify(path):
    root = path.parents[2]
    m = json.loads((root / "meta.json").read_text())
    ok = json.loads(path.read_text())
    with (root / "seed.txt").open() as stream:
        for _ in range(m["n"] + 1):
            next(stream)
        seed = [tuple(map(int, r.split()[:2])) for r in stream]
    f = path.parent / ok["ifcn"]
    xy, edges, axes, header = exported(f, m, seed)
    t = time.perf_counter()
    data = detail(m, xy, edges, axes, ok["crossings"])
    elapsed = time.perf_counter() - t
    ratios = {"wire_length": b"wire length", "cells": b"cell count", "crossings": b"cross count"}
    for k, h in ratios.items():
        assert data[k] == ok[k] == int(header[h]), (f, k, data[k], ok[k], int(header[h]))
    return dict(
        path=str(f.relative_to(P)),
        device=ok["device"],
        goal=ok["objective"],
        nodes=m["n"],
        edges=m["m"],
        native_cells=ok["cells"],
        **data,
        counter_seconds=round(elapsed, 7),
    )


def main():
    if not __debug__:
        raise RuntimeError("assertions required")
    runs = sorted(p for b in ("raw", "xraw", "cutraw") for p in (P / b / "runs").rglob("ok.json"))
    data = []
    with (ROOT / "verified.csv").open("w") as stream:
        for i, p in enumerate(runs):
            row = verify(p)
            if not i:
                writer = csv.DictWriter(stream, row.keys())
                writer.writeheader()
            writer.writerow(row)
            data.append(row)
            if i % 100 == 0:
                print(i + 1, "/", len(runs), p, flush=True)
    counts = {
        k: sum(d[k] for d in data)
        for k in ("counter_seconds", "crossings", "nodes", "cells", "joins_h", "joins_v")
    }
    counts["exports"] = len(runs)
    counts["cases"] = len({p.parents[2] for p in runs})
    counts["max_native_cells"] = max(r["cells"] for r in data)
    counts["same"] = sum(d["cells"] == d["native_cells"] for d in data)
    counts["by_root"] = {
        b: sum(r["path"].startswith(b + "/") for r in data) for b in ("raw", "xraw", "cutraw")
    }
    print(counts)
    (ROOT / "verified.json").write_text(json.dumps(counts, indent=2) + "\n")


if __name__ == "__main__":
    main()
