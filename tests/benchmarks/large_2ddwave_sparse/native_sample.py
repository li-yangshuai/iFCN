"""Expand and verify bounded routes in temporary directories with the iFCN binary."""

from concurrent.futures import ThreadPoolExecutor
import csv, json, os, subprocess, tempfile
from pathlib import Path
from check import restore, digest


def run(item):
    f, metrics = item
    case = f.parent.name
    k = f.name.split(".")[0]
    route = f.with_name(k + ".route")
    assert metrics["route_sha256"] == digest(route)
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "layout.ifcn"
        info = restore(route, path, 500000)
        assert info["paths"] == metrics["edges"] and info["route_points"] == metrics["route_points"]
        res = subprocess.check_output([str(exe), str(path), "--no-io-contraction"], text=True)
        count, cross = map(int, res.split()[:2])
        assert (count, cross) == (metrics["template_model"]["cells"], metrics["crossings"]), (
            f,
            res,
        )
        return [case, k, metrics["layout_sha256"], count, cross, info["ifcn_sha256"]]


if __name__ == "__main__":
    assert __debug__
    exe = Path(os.environ["IFCN_ROOT"]) / "build/ifcn_mapping_metrics"
    all_results = [
        (f, json.loads(f.read_text())) for f in sorted(Path("results").glob("*__*/*.check.json"))
    ]
    small = [t for t in all_results if t[1]["route_points"] <= 500000]
    print(len(small), len(all_results), sum(t[1]["route_points"] for t in small), flush=True)
    with ThreadPoolExecutor(5) as pool, open("native/checked.csv", "w") as stream:
        w = csv.writer(stream)
        w.writerow(
            ["case", "id", "layout_sha256", "native_cells", "native_crossings", "ifcn_sha256"]
        )
        for row in pool.map(run, small):
            w.writerow(row)
    print("OK")
