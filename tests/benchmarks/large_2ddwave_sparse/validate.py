"""Independently read accepted candidates, recheck routes, then count template sites."""

import argparse, csv, json, os, subprocess, sys
from pathlib import Path
from time import monotonic
from geometry import geometry
from mapper import detail
from hashlib import sha256


def require(test, msg):
    if not test:
        raise ValueError(msg)


def validate(x, folder, inputs, reparse=False):
    root = inputs / x
    out = folder / x
    meta = json.loads((root / "meta.json").read_text())
    hdl = (
        Path(__file__).resolve().parent
        if meta["source"].startswith("inputs/generated/")
        else Path(os.environ["IFCN_ROOT"])
    ) / meta["source"]
    require(sha256(hdl.read_bytes()).hexdigest() == meta["source_sha256"], hdl)
    n = meta["n"]
    with (root / "seed.txt").open() as f:
        for _ in range(n + 1):
            next(f)
        edges = [tuple(map(int, line.split()[:2])) for line in f]
    refs = {}
    for row in csv.DictReader((out / "selected.csv").open()):
        k = row["id"]
        if k in refs:
            require(
                all(
                    refs[k][s] == row[s]
                    for s in ("width", "height", "area", "wire_length", "crossings")
                ),
                row,
            )
        else:
            refs[k] = row
    for j, (k, row) in enumerate(refs.items()):
        start = monotonic()
        obj = out / (k + ".layout")
        options = ["--reparse"] if reparse and not j else []
        task = [
            sys.executable,
            "-B",
            str(Path(__file__).with_name("check.py")),
            str(root),
            str(obj),
            "--route",
            str(obj.with_suffix(".route")),
            *options,
        ]
        proc = subprocess.run(task, stdout=subprocess.PIPE, text=True)
        require(proc.returncode == 0, (x, k, proc.stdout))
        report = json.loads(proc.stdout)
        require(report["passed"] and report["check_count"] == 18 and report["layout_legal"], report)
        with obj.open() as f:
            xy = [tuple(map(int, next(f).split())) for i in range(n)]
            axes = list(map(int, f))
        metrics = geometry(meta, xy, edges, axes)
        for key, value in metrics.items():
            require(
                report[key] == value and (key not in row or int(row[key]) == value),
                (x, k, key, value, report[key]),
            )
        cells = detail(meta, xy, edges, axes, metrics["crossings"])
        require(cells["wire_length"] == report["wire_length"], (x, k, cells))
        report.update(
            template_model=cells,
            geometry_passed=True,
            total_validation_s=round(monotonic() - start, 4),
        )
        obj.with_suffix(".check.json").write_text(json.dumps(report, indent=2) + "\n")
        print(
            x,
            k,
            report["check_count"],
            metrics,
            cells["cells"],
            report["total_validation_s"],
            flush=True,
        )
        del xy, axes


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Python assertions must be enabled")
    p = argparse.ArgumentParser()
    p.add_argument("cases", nargs="+")
    p.add_argument("--folder", type=Path, default=Path("results"))
    p.add_argument("--inputs", type=Path, default=Path("inputs"))
    p.add_argument("--reparse", action="store_true")
    args = p.parse_args()
    for x in args.cases:
        validate(x, args.folder, args.inputs, args.reparse)
