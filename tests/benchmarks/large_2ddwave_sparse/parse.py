"""Export initial 2DDWave DAGs from the iFCN root, using pre-track ALAP rank orders.

Keep the original native parser and make_plan's structural and port checks.
Remove the 8255-node front-end guard only in memory. Suppress the three
X/Y _assign_tracks rounds because the new solver assigns its own tracks.
The seed coordinates are permutation indices, NOT physical layout tiles.
"""

import argparse
import concurrent.futures
import csv
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import resource
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parent
CLI = Path("src/layout/backend/src/algorithm/main/large_2ddwave.py").resolve()
MODE = "ALAP rank before _assign_tracks; 3 X/Y track assignment rounds skipped"


def digest(f):
    with f.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def write_json(path, data):
    with path.open("w") as out:
        json.dump(data, out)
        out.write("\n")


def prep(row, out):
    t0 = time.monotonic()
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    resource.setrlimit(
        resource.RLIMIT_STACK, (256 * 1024**2, resource.getrlimit(resource.RLIMIT_STACK)[1])
    )
    resource.setrlimit(resource.RLIMIT_AS, (6 * 1024**3, resource.getrlimit(resource.RLIMIT_AS)[1]))
    path = Path(row["source"])
    if digest(path) != row["source_sha256"]:
        raise RuntimeError(f"Unexpected source {path}")
    spec = importlib.util.spec_from_file_location("large_2ddwave", CLI)
    module = importlib.util.module_from_spec(spec)
    code = CLI.read_text()
    marker = "if parser.effective_nodes_num >= 8256:"
    if code.count(marker) != 1:
        raise RuntimeError("Unexpected iFCN parser limit")
    exec(
        compile(code.replace(marker, "if parser.effective_nodes_num > 1000000:"), str(CLI), "exec"),
        module.__dict__,
    )
    from src import large_wave_plan

    calls = []

    def defer_track_assignment(coords, axis, *unused):
        calls.append(axis)

    large_wave_plan._assign_tracks = defer_track_assignment
    output = out / path.stem
    if output.exists():
        raise FileExistsError(output)
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        tmp = Path(tmp)
        parser, aliases = module.parse_circuit(path.resolve(), tmp)
        parse_time = time.monotonic() - t0
        ids, edges, xy, axes = module.make_plan(parser)
        n = len(ids)
        m = len(edges)
        inputs = parser.InputNodesNum
        assert calls == [0, 1] * 3
        assert n == int(row["parsed_nodes"]) == parser.effective_nodes_num
        assert m == len(axes) == parser.effective_edges_num
        assert set(ids[:inputs]) == set(parser.getInputNodesIndex)
        assert len(set(ids)) == n == len(xy)
        assert all((x == i and y == inputs - 1 - i) for i, (x, y) in enumerate(xy[:inputs]))
        assert all(inputs <= x == y < n for x, y in xy[inputs:])
        assert len({x for x, _ in xy}) == n
        index = {v: i for i, v in enumerate(ids)}
        types = [parser.getNodeTypeString(v) for v in ids]
        outputs = [index[v] for v in parser.getOutputNodesIndex]
        meta = dict(
            n=n,
            m=m,
            ids=ids,
            inputs=inputs,
            types=types,
            outputs=outputs,
            source=path.as_posix(),
            source_sha256=digest(path),
        )
        names = dict(
            names=[parser.getNodeName(v) for v in ids],
            aliases=aliases,
            module=parser.moduleName,
            file_name=parser.fileName,
            total_layers=parser.total_layers,
        )
        incoming = bytearray(n)
        outgoing = bytearray(n)
        with (tmp / "seed.txt").open("w") as stream:
            stream.write(f"{n} {inputs} {m}\n")
            for x, y in xy:
                stream.write(f"{x} {y}\n")
            for (s, t), axis in zip(edges, axes, strict=True):
                u, v = index[s], index[t]
                assert axis in (0, 1) and v >= inputs
                assert xy[u][0] < xy[v][0] and xy[u][1] < xy[v][1]
                assert not (outgoing[u] & (1 << axis)) and not (incoming[v] & (1 << (1 - axis)))
                outgoing[u] |= 1 << axis
                incoming[v] |= 1 << (1 - axis)
                stream.write(f"{u} {v} {axis}\n")
        assert not any(incoming[:inputs]) and all(incoming[inputs:])
        assert all(
            o != 3 or types[v].lower() not in ("and", "or", "maj", "majority")
            for v, o in enumerate(outgoing)
        )
        write_json(tmp / "meta.json", meta)
        write_json(tmp / "names.json", names)
        audit = dict(
            source=path.as_posix(),
            n=n,
            m=m,
            inputs=inputs,
            outputs=len(outputs),
            right=axes.count(0),
            down=axes.count(1),
            levels=parser.total_layers,
            source_sha256=digest(path),
            seed_sha256=digest(tmp / "seed.txt"),
            meta_sha256=digest(tmp / "meta.json"),
            names_sha256=digest(tmp / "names.json"),
            initial_plan=MODE,
            port_exclusivity="pass",
            two_axis_monotonicity="pass",
            parse_s=round(parse_time, 4),
            elapsed_s=round(time.monotonic() - t0, 4),
            peak_kib=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss,
        )
        write_json(tmp / "audit.json", audit)
        (tmp / "input.v").unlink()
        tmp.rename(output)
        print(
            "PASS",
            path,
            n,
            m,
            inputs,
            len(outputs),
            audit["elapsed_s"],
            audit["peak_kib"],
            flush=True,
        )


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out", type=Path, default=ROOT / "inputs")
    p.add_argument("--coverage", type=Path, default=ROOT / "inputs" / "coverage.csv")
    p.add_argument("--only", action="append")
    p.add_argument("--child")
    a = p.parse_args()
    if not __debug__:
        raise ValueError("Use Python without -O")
    with a.coverage.open(encoding="utf-8-sig") as inp:
        data = sorted(
            (r for r in csv.DictReader(inp) if r["result"] == "node_limit"),
            key=lambda r: int(r["parsed_nodes"]),
        )
    assert len(data) == 10
    target = {Path(r["source"]).stem: r for r in data}
    if a.child:
        return prep(target[a.child], a.out)
    a.out.mkdir(parents=True, exist_ok=True)
    env = dict(
        os.environ,
        IFCN_LAYOUT_BINDINGS_DIR=str(Path("build").resolve()),
        CUDA_VISIBLE_DEVICES="-1",
        OPENBLAS_NUM_THREADS="1",
        OMP_NUM_THREADS="1",
        MKL_NUM_THREADS="1",
        PYTHONDONTWRITEBYTECODE="1",
    )

    def run(name):
        command = [
            sys.executable,
            "-B",
            __file__,
            "--out",
            a.out,
            "--coverage",
            a.coverage,
            "--child",
            name,
        ]
        status = subprocess.run(command, env=env)
        return name, status.returncode

    names = a.only or list(target)
    others = [k for k in names if k != "hyp"]
    with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
        results = list(pool.map(run, others))
    if "hyp" in names:
        results.append(run("hyp"))
    print(results, flush=True)
    if any(rc for _, rc in results):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
