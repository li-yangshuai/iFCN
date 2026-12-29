"""Join measured candidates, exported geometries, CPU controls and native validation."""

from pathlib import Path
import csv, json, hashlib, statistics, re
from collections import Counter


def read(path):
    with Path(path).open(encoding="utf-8-sig") as f:
        return list(csv.DictReader(f))


def save(name, rows):
    with open(name, "w", newline="", encoding="utf-8-sig") as out:
        w = csv.DictWriter(out, fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows(rows)


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def pct(c, g):
    return round(100 * (1 - g / c), 6) if c else ""


def median(rows, k):
    return round(statistics.median(r[k] for r in rows if r[k] != ""), 4)


def main():
    if not __debug__:
        raise RuntimeError("Assertions required")
    files = read("inputs/coverage.csv")
    assert len(files) == 227
    native = {(r["case"], r["id"]): r for r in read("native/checked.csv")}
    for i in sorted({r["id"] for r in read("results/voter/selected.csv")}):
        ident = "voter", i
        folder = Path("native") / ("voter_" + i)
        count, cross = folder.with_suffix(".txt").read_text().split()[:2]
        j = json.loads(folder.with_suffix(".json").read_text())
        assert j["ifcn_sha256"] == sha(folder.with_suffix(".ifcn"))
        native[ident] = dict(
            layout_sha256=j["layout_sha256"],
            native_cells=count,
            native_crossings=cross,
            ifcn_sha256=j["ifcn_sha256"],
        )
    save(
        "native_checks.csv",
        [
            dict(
                folder=k[0],
                candidate=k[1],
                **{
                    m: v[m]
                    for m in ("layout_sha256", "native_cells", "native_crossings", "ifcn_sha256")
                },
            )
            for k, v in native.items()
        ],
    )
    old = {(r["case"], r["goal"]): r for r in read("inputs/previous.csv")}
    data = []
    pairs = []
    coverage = []
    seen = set()
    hashes = set()
    used = set()
    native_hashes = set()
    for r in files:
        is_cut = r["result"] in ("derived", "cut_fixture")
        is_large = r["result"] == "node_limit"
        folder = Path(r["source"]).stem if is_large else r["case"].replace("/", "__")
        test = r["kind"] == "comb" or is_cut
        group = "large10" if is_large else "cut33" if is_cut else "other180" if test else "not_DAG"
        coverage.append(
            dict(
                source=r["source"],
                source_sha256=r["source_sha256"],
                group=group,
                category=r["kind"],
                folder=folder if test else "",
                case=r["case"],
                nodes=r["parsed_nodes"],
                result="gate_pass" if test else r["result"],
                checks=18 if test else "",
                objectives=3 if test else 0,
                candidates=64 if test else 0,
                earlier_sequential=r["sequential"],
                note="" if test else r["reason"],
            )
        )
        if not test:
            continue
        work = Path("results") / folder
        log = (work / "log").read_text()
        assert "IFCN_GPU_NAME NVIDIA GeForce RTX 5060 Laptop GPU" in log
        stats = dict(re.findall(r"(\w+)=([\d.]+)", log))
        assert int(stats["trial"]) == 64
        can = read(work / "candidates.csv")
        assert len(can) == 64 and all(x["match"] == "1" for x in can)
        assert sum(int(x["compact"]) for x in can) == int(stats["compact"])
        selected = read(work / "selected.csv")
        assert len(selected) == 6 and selected[:3] == read(work / "cpu/selected.csv")
        by = {}
        for row in selected:
            k = row["id"]
            goal = row["objective"]
            dev = row["device"]
            name = (folder, k)
            seen.add(name)
            c = can[int(k)]
            assert c["id"] == k
            j = json.loads((work / (k + ".check.json")).read_text())
            assert (
                j["layout_legal"]
                and j["geometry_passed"]
                and j["passed"]
                and len(set(j["checks"])) == 18
            )
            assert j["nodes"] == int(r["parsed_nodes"]) == int(stats["n"]) and j["edges"] == int(
                stats["m"]
            )
            if not is_cut or r["result"] == "cut_fixture":
                assert r["source_sha256"] == j["source_sha256"]
            if dev == "cpu":
                assert sha(work / "cpu" / (k + ".layout")) == j["layout_sha256"]
            attrs = ("width", "height", "area", "crossings", "wire_length")
            assert all(j[a] == int(row[a]) == int(c[a]) for a in attrs)
            assert j["area"] == j["height"] * j["width"]
            if goal == "balance":
                assert j["area"] <= int(row["area_cap"])
            hashes.add((folder, j["layout_sha256"]))
            cells = j["template_model"]["cells"]
            observed = ""
            if name in native:
                a = native[name]
                assert (
                    a["layout_sha256"] == j["layout_sha256"]
                    and int(a["native_cells"]) == cells
                    and int(a["native_crossings"]) == j["crossings"]
                )
                observed = cells
                used.add(name)
                native_hashes.add((folder, j["layout_sha256"]))
            x = dict(
                group=group,
                case=r["case"],
                objective=goal,
                method="reference4" if dev == "cpu" else "hybrid64",
                nodes=j["nodes"],
                edges=j["edges"],
                candidate=int(k),
                order=c["order"],
                variant=int(c["variant"]),
                **{a: j[a] for a in attrs},
                critical_path=j["critical_path"],
                template_cells=cells,
                native_cells=observed,
                area_cap=row["area_cap"],
                checks=18,
                archive_path=j["route"],
                layout_sha256=j["layout_sha256"],
                route_sha256=j["route_sha256"],
                netlist_sha256=j["source_sha256"],
                source=r["source"],
            )
            data.append(x)
            by[dev, goal] = x
        for goal in ["area", "cross", "balance"]:
            a, b = by["cpu", goal], by["gpu", goal]
            oldrow = old.get((r["case"], goal))
            if not is_cut and not is_large:
                assert oldrow and oldrow["source_sha256"] == a["netlist_sha256"]
            out = dict(
                group=group,
                case=r["case"],
                objective=goal,
                nodes=a["nodes"],
                edges=a["edges"],
                ref_id=a["candidate"],
                hybrid_id=b["candidate"],
                ref_width=a["width"],
                ref_height=a["height"],
                width=b["width"],
                height=b["height"],
                checks=18,
            )
            for field in ("area", "crossings", "wire_length", "critical_path", "template_cells"):
                out["ref_" + field] = a[field]
                out[field] = b[field]
                out["reduction_" + field + "_pct"] = pct(a[field], b[field])
            for field in ["area", "crossings"]:
                last = int(oldrow["gpu_" + field]) if oldrow and not is_cut else ""
                out["previous_gpu_" + field] = last
                out["reduction_vs_previous_" + field + "_pct"] = (
                    pct(last, b[field]) if last != "" else ""
                )
            out.update(ref_file=a["archive_path"], hybrid_file=b["archive_path"])
            pairs.append(out)
    assert used == set(native)
    assert len(data) == 223 * 6 and len(pairs) == 223 * 3
    assert len(set((r["case"], r["objective"], r["method"]) for r in data)) == len(data)
    save("coverage.csv", coverage)
    save("layouts.csv", data)
    save("comparison.csv", pairs)
    big = sorted((x for x in pairs if x["group"] == "large10"), key=lambda x: x["nodes"])
    save("large10.csv", big)
    summary = []
    for group in ["large10", "other180", "comb190", "cut33"]:
        for goal in ["area", "cross", "balance"]:
            rows = [
                r
                for r in pairs
                if r["objective"] == goal
                and (r["group"] == group or group == "comb190" and r["group"] != "cut33")
            ]
            stat = dict(group=group, objective=goal, n=len(rows))
            for s in ["area", "crossings", "wire_length", "template_cells"]:
                stat[s + "_better"] = sum(r[s] < r["ref_" + s] for r in rows)
                stat[s + "_equal"] = sum(r[s] == r["ref_" + s] for r in rows)
                stat[s + "_worse"] = sum(r[s] > r["ref_" + s] for r in rows)
                stat[s + "_med_pct"] = median(rows, "reduction_" + s + "_pct")
            summary.append(stat)
    save("summary.csv", summary)
    print(
        "tests",
        len(data) // 6,
        "paired",
        len(pairs),
        "files",
        len(seen),
        "unique_coordinates_and_axes",
        len(hashes),
        "native",
        len(used),
        "native_hashes",
        len(native_hashes),
    )
    for r in summary:
        print(
            r["group"],
            r["objective"],
            *[
                str(r[s + "_better"])
                + "/"
                + str(r[s + "_equal"])
                + "/"
                + str(r[s + "_worse"])
                + " "
                + str(r[s + "_med_pct"])
                for s in ["area", "crossings", "wire_length", "template_cells"]
            ],
        )
    for g, t in [("area", "area"), ("cross", "crossings")]:
        reg = [r for r in pairs if r["group"] == "other180" and r["objective"] == g]
        print(
            "vs_previous",
            g,
            Counter((r[t] > r["previous_gpu_" + t]) - (r[t] < r["previous_gpu_" + t]) for r in reg),
            median(reg, "reduction_vs_previous_" + t + "_pct"),
        )


if __name__ == "__main__":
    main()
