"""Pick complete layouts from two recorded GPU runs. Never splice metrics."""

from collect import read, save
from collections import Counter, defaultdict
from pathlib import Path
import sys, hashlib
from zipfile import ZipFile


def main():
    if not __debug__:
        raise RuntimeError("Assertions required")
    prior = Path(sys.argv[1])
    old = {(x["case"], x["goal"]): x for x in read(prior / "comparison.csv")}
    choices = defaultdict(list)
    caps = {}
    tied = {}
    with ZipFile(prior / "layouts.zip") as z:
        for x in read("layouts.csv"):
            if x["group"] == "cut33" or x["method"] != "hybrid64":
                continue
            case = x["case"]
            obj = x["objective"]
            if obj == "balance":
                caps[case] = int(x["area_cap"])
            choices[case].append(
                dict(
                    case=case,
                    origin="sparse64",
                    original_goal=obj,
                    **{
                        f: int(x[f])
                        for f in [
                            "nodes",
                            "edges",
                            "width",
                            "height",
                            "area",
                            "crossings",
                            "wire_length",
                            "critical_path",
                        ]
                    },
                    cells=int(x["template_cells"]),
                    cell_source="native" if x["native_cells"] else "template",
                    route=x["archive_path"],
                    route_sha256=x["route_sha256"],
                )
            )
            if x["group"] == "large10":
                continue
            y = old[case, obj]
            assert (
                y["source_sha256"] == x["netlist_sha256"]
                and y["nodes"] == x["nodes"]
                and y["edges"] == x["edges"]
            )
            assert y["geometry"] == "pass" and y["drc"] == "18"
            if obj == "balance":
                caps[case] = int(y["cap"])
            path = y["gpu_file"] + ".route"
            choices[case].append(
                dict(
                    case=case,
                    origin="previous",
                    original_goal=obj,
                    nodes=int(y["nodes"]),
                    edges=int(y["edges"]),
                    **{
                        f: int(y["gpu_" + f])
                        for f in ["width", "height", "area", "crossings", "wire_length"]
                    },
                    critical_path=int(y["gpu_cp"]),
                    cells=int(y["gpu_cells"]),
                    cell_source="native",
                    route=path,
                    route_sha256=hashlib.sha256(z.read(path)).hexdigest(),
                )
            )
    rows = []
    for case, a in sorted(choices.items(), key=lambda item: -item[1][0]["nodes"]):
        for goal in ["area", "cross", "balance"]:

            def key(x):
                primary, secondary = (
                    ("area", "crossings") if goal == "area" else ("crossings", "area")
                )
                return (
                    x[primary],
                    x[secondary],
                    x["wire_length"],
                    x["origin"] != "previous",
                    x["original_goal"] != goal,
                )

            pool = [x for x in a if goal != "balance" or x["area"] <= caps[case]]
            r = min(pool, key=key)
            assert r["area"] == r["width"] * r["height"]
            if (case, goal) in old:
                o = old[case, goal]
                f = "area" if goal == "area" else "crossings"
                assert int(o["gpu_" + f]) >= r[f]
            rows.append(dict(objective=goal, **r, area_cap=caps[case] if goal == "balance" else ""))
    assert len(rows) == 570
    save("recommended.csv", rows)
    for g in ["area", "cross", "balance"]:
        print(g, Counter(r["origin"] for r in rows if r["objective"] == g))


if __name__ == "__main__":
    main()
