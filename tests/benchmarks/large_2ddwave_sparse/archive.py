"""Archive selected layouts. Re-read each stored node and edge from the .route file."""

from pathlib import Path
import json, hashlib, csv, zipfile


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def audit(folder):
    root = Path("inputs") / folder.name
    meta = json.loads((root / "meta.json").read_text())
    names = json.loads((root / "names.json").read_text())["names"]
    idx = meta["ids"]
    with (root / "seed.txt").open() as f:
        head = next(f)
        for i in idx:
            next(f)
        edges = [tuple(map(int, line.split()[:2])) for line in f]
    assert len(edges) == meta["m"]
    keys = sorted(set(r["id"] for r in csv.DictReader((folder / "selected.csv").open())))
    for key in keys:
        raw = folder / (key + ".layout")
        route = raw.with_suffix(".route")
        check = json.loads(raw.with_suffix(".check.json").read_text())
        assert sha(raw) == check["layout_sha256"] and sha(route) == check["route_sha256"]
        with raw.open() as pos, route.open() as src:
            coords = [tuple(map(int, next(pos).split())) for i in idx]
            assert any(line.startswith("### nodeIndex,") for line in src)
            for node, name, kind, (x, y) in zip(idx, names, meta["types"], coords, strict=True):
                assert next(src) == f"{node}, {name}, {kind}, ({x},{y});\n"
            assert any(line.startswith("### {node1,") for line in src)
            for (u, v), p in zip(edges, pos, strict=True):
                x, y = coords[u]
                a, b = coords[v]
                d = "XY"[int(p)]
                assert next(src) == f"@{idx[u]},{idx[v]},{x},{y},{a},{b},{d}\n"
            tail = src.read()
            assert "@" not in tail and tail.count("tile(") == 1
        yield raw, route, check


def main():
    if not __debug__:
        raise RuntimeError("Assertions required")
    C = 0
    with zipfile.ZipFile("routes.zip", "w", compression=zipfile.ZIP_DEFLATED, compresslevel=3) as z:
        for folder in sorted(Path("results").iterdir()):
            for raw, route, check in audit(folder):
                z.write(route, str(route))
                z.write(raw.with_suffix(".check.json"))
                C += 1
            for name in [
                "candidates.csv",
                "log",
                "selected.csv",
                "seed.time",
                "solve.time",
                "cpu/log",
                "cpu/selected.csv",
            ]:
                z.write(folder / name)
    with zipfile.ZipFile("routes.zip") as z:
        assert z.testzip() is None
        print("Archived", C, "independent candidate files;", len(z.namelist()), "files")


if __name__ == "__main__":
    main()
