"""Compute structural counts for one or more .layout files in results/<name>/."""

import csv, hashlib, json, sys, time
from pathlib import Path
from mapper import detail


def inspect(path):
    root = path.parents[2] / "inputs" / path.parent.name
    m = json.loads((root / "meta.json").read_text())
    with (root / "seed.txt").open() as stream:
        for _ in range(m["n"] + 1):
            next(stream)
        edges = [tuple(map(int, r.split()[:2])) for r in stream]
    with path.open() as stream:
        xy = [tuple(map(int, next(stream).split())) for _ in range(m["n"])]
        axes = [int(r) for r in stream]
    with (path.parent / "candidates.csv").open() as stream:
        row = next(r for r in csv.DictReader(stream) if r["id"] == path.stem)
    t = time.perf_counter()
    data = detail(m, xy, edges, axes, int(row["crossings"]))
    elapsed = time.perf_counter() - t
    if data["wire_length"] != int(row["wire_length"]):
        raise ValueError("Wire length mismatch")
    with path.open("rb") as stream:
        sha = hashlib.file_digest(stream, "sha256").hexdigest()
    return dict(
        case=path.parent.name,
        id=path.stem,
        sha256=sha,
        nodes=m["n"],
        edges=m["m"],
        **data,
        counter_seconds=round(elapsed, 7),
    )


if __name__ == "__main__":
    for p in sys.argv[1:]:
        print(json.dumps(inspect(Path(p).resolve())), flush=True)
