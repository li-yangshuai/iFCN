"""Regress the same sparse solver on the previous smaller benchmark files."""

import concurrent.futures as cf
import csv, json, os, subprocess, sys, traceback
from pathlib import Path

ROOT = Path(__file__).resolve().parent
IFCN = Path(os.environ.get("IFCN_ROOT", "."))
os.environ.update(
    IFCN_ROOT=str(IFCN),
    IFCN_LAYOUT_BINDINGS_DIR=str(IFCN / "build"),
    OPENBLAS_NUM_THREADS="1",
    OMP_NUM_THREADS="4",
    MKL_NUM_THREADS="1",
    PYTHONDONTWRITEBYTECODE="1",
)
os.chdir(ROOT)
C = ROOT / "inputs" / "coverage.csv"
rows = [
    r
    for r in csv.DictReader(C.open(encoding="utf-8-sig"))
    if r["result"] in ("standard", "extended", "derived", "cut_fixture")
]


def key(r):
    return r["case"].replace("/", "__")


items = {key(r): r for r in rows}
assert len(items) == len(rows) == 213


def prepare(k):
    os.chdir(IFCN)
    import parse

    r = items[k].copy()
    if r["result"] == "derived":
        f = ROOT / "inputs" / "generated" / (Path(r["case"]).name + ".v")
        r.update(source=str(f), source_sha256=parse.digest(f))
    folder = ROOT / "inputs" / k
    if folder.exists():
        return
    import tempfile

    with tempfile.TemporaryDirectory(dir=ROOT / "inputs") as tmp:
        parse.prep(r, Path(tmp))
        (Path(tmp) / Path(r["source"]).stem).rename(folder)
    if r["result"] == "derived":
        for name in ["meta", "audit"]:
            target = folder / (name + ".json")
            data = json.loads(target.read_text())
            data["source"] = str(f.relative_to(ROOT))
            if name == "audit":
                data["meta_sha256"] = parse.digest(folder / "meta.json")
            parse.write_json(target, data)


def pre(k):
    out = Path("results") / k
    (out / "cpu").mkdir(parents=True, exist_ok=True)
    with (out / "parse.log").open("w") as log:
        subprocess.run(
            [sys.executable, "-B", __file__, "child", k], check=True, stdout=log, stderr=log
        )
    subprocess.run(["bash", "orders.sh", k], check=True)
    with (out / "cpu/log").open("w") as log:
        subprocess.run(
            [
                "work/solve",
                "inputs/" + k + "/seed.txt",
                "work/" + k + ".bin",
                str(out / "cpu"),
                "--cpu-reference",
            ],
            check=True,
            env=dict(os.environ, CUDA_VISIBLE_DEVICES="-1"),
            stderr=log,
        )
    return k


def run(k):
    out = Path("results") / k
    subprocess.run(["bash", "one.sh", k], check=True, stdout=subprocess.DEVNULL)
    assert (out / "selected.csv").read_bytes().startswith((out / "cpu/selected.csv").read_bytes())
    for f in (out / "cpu").glob("*.layout"):
        assert f.read_bytes() == (out / f.name).read_bytes(), k
    with (out / "audit.log").open("w") as log:
        subprocess.run([sys.executable, "-B", "validate.py", k], check=True, stdout=log, stderr=log)
    return k


def pool(func, n):
    errors = []
    with cf.ThreadPoolExecutor(n) as executor:
        handles = {executor.submit(func, k): k for k in items}
        for i, f in enumerate(cf.as_completed(handles)):
            k = handles[f]
            try:
                print(i + 1, func.__name__, f.result(), "pass", flush=True)
            except Exception:
                traceback.print_exc()
                errors.append(k)
    if errors:
        raise RuntimeError(errors)


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Run with assertions enabled")
    if sys.argv[1] == "child":
        prepare(sys.argv[2])
    elif sys.argv[1] == "pre":
        pool(pre, 4)
    elif sys.argv[1] == "run":
        pool(run, 3)
    else:
        raise ValueError("expected pre or run")
