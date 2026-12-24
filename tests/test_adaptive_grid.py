#!/usr/bin/env python3
"""Check fixed-clock GA search results against the exported geometry and phases."""
import argparse
import json
import re
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent / "benchmarks"))
from generate_regular_layouts import ga_grid_options
from ifcn.layout_validation import export_native_ifcn, validate_candidate


BENCHMARKS = Path(__file__).resolve().parents[1] / "benchmarks"
PHASES = {
    "USE": ((1, 2, 3, 4), (4, 3, 2, 1), (3, 4, 1, 2), (2, 1, 4, 3)),
    "RES": ((4, 1, 2, 3), (1, 2, 1, 4), (2, 3, 4, 1), (1, 4, 3, 2)),
    "2DDWave": ((1, 2, 3, 4), (2, 3, 4, 1), (3, 4, 1, 2), (4, 1, 2, 3)),
}
# RES has adjacent tiles one phase apart without a directed routing arc.
STEP = {(1, 0): "R", (-1, 0): "L", (0, 1): "D", (0, -1): "U"}
DIRECTIONS = {
    "USE": (("RU", "RD", "RU", "RD"), ("LU", "LD", "LU", "LD")) * 2,
    "RES": (("RD", "RD", "RU", "RD"), ("RD", "D", "L", "LD"),
            ("R", "RD", "RU", "RD"), ("LU", "LD", "LU", "LD")),
    "2DDWave": (("RD",) * 4,) * 4,
}


def run(binary, scheme, case, *options, suite="TOY", expected=0):
    with tempfile.TemporaryDirectory(prefix="ifcn-adaptive-grid-") as directory:
        output = Path(directory) / "candidate.json"
        result = subprocess.run([binary, scheme, BENCHMARKS / suite / f"{case}.v", output, *options],
                                cwd=directory, capture_output=True, text=True, timeout=15)
        assert result.returncode == expected, (result.args, result.stdout, result.stderr)
        if expected == 2:
            assert not output.exists()
            return
        candidate = json.loads(output.read_text())
        assert candidate["scheme"] == scheme
        assert candidate["auto_grid"] == ("--auto-grid" in options)
        assert candidate["stop_after_first"] == ("--stop-after-first" in options)
        return candidate


def check_clock_export(candidate, scheme, origin, width, height):
    with tempfile.TemporaryDirectory() as directory:
        output = Path(directory) / "layout.ifcn"
        assert export_native_ifcn(candidate, output, "heuristic", fixed_scheme=scheme) == (width, height)
        text = output.read_text()
    assert f"#clock scheme: {scheme}\n" in text and "encoding=periodic_hex_2bit_row_major" in text
    assert text.count("\ntile(") == 1
    rows = bytes.fromhex(re.search(r"tile\(0,0\):0x([0-9a-f]{8});", text)[1])
    # Validate the entire repeat even on a board narrower than four tiles.
    dx = origin[0] + candidate["offset_x"]
    dy = origin[1] + candidate["offset_y"]
    for y in range(max(height, 4)):
        for x in range(max(width, 4)):
            phase = (rows[y % 4] >> (2 * (x % 4))) & 3
            assert phase + 1 == PHASES[scheme][(y + dy) % 4][(x + dx) % 4]


def validate(candidate):
    assert candidate["routed"] and candidate["native_layout_valid"]
    assert candidate["attempts"] > 0 and candidate["legal_incumbents"] > 0
    assert candidate["physical_cells"] > 0
    template = PHASES[candidate["scheme"]]
    directions = DIRECTIONS[candidate["scheme"]]
    dx, dy = candidate["offset_x"], candidate["offset_y"]
    assert 0 <= dx < 4 and 0 <= dy < 4
    phases = {(p["x"], p["y"]): p["phase"] for p in candidate["cells"]}
    for (x, y), phase in phases.items():
        assert 0 <= x < candidate["grid_width"] and 0 <= y < candidate["grid_height"]
        assert phase == template[(y + dy) % 4][(x + dx) % 4], (candidate["scheme"], x, y)
    nodes = {node["id"]: (node["x"], node["y"]) for node in candidate["nodes"]}
    used = set(nodes.values())
    assert len(used) == len(nodes) == candidate["parsed_nodes"]
    inputs = [nodes[node["id"]] for node in candidate["nodes"] if node["is_input"]]
    assert len(inputs) == candidate["parsed_inputs"] and all(phases[p] == 1 for p in inputs)
    if candidate["scheme"] == "2DDWave":
        assert len({x + y for x, y in inputs}) == 1

    assert sorted([r["source"], r["target"]] for r in candidate["routes"]) == sorted(candidate["edges"])
    # Lift phases to absolute times at every tile, including shared wires and crossings.
    checked = validate_candidate(candidate)
    assert checked["passed"], checked["errors"]
    epochs = checked["clock_timing"]["node_epochs"]
    owners = {}
    length = 0
    for route in candidate["routes"]:
        path = list(map(tuple, route["path"]))
        assert path[0] == nodes[route["source"]] and path[-1] == nodes[route["target"]]
        assert epochs[route["target"]] == epochs[route["source"]] + len(path) - 1
        for a, b in zip(path, path[1:]):
            assert abs(a[0] - b[0]) + abs(a[1] - b[1]) == 1
            assert phases[b] == phases[a] % 4 + 1
            step = STEP[b[0] - a[0], b[1] - a[1]]
            assert step in directions[(a[1] + dy) % 4][(a[0] + dx) % 4], (candidate["scheme"], a, b)
            length += 1
        for before, point, after in zip(path, path[1:], path[2:]):
            axis = "H" if before[1] == after[1] else "V" if before[0] == after[0] else "bend"
            owners.setdefault(point, {}).setdefault(route["source"], set()).add(axis)
        used.update(path)
    assert length == candidate["route_length"]
    for point, nets in owners.items():
        if len(nets) > 1:
            assert len(nets) == 2 and {"H"} in nets.values() and {"V"} in nets.values(), (point, nets)
    assert sum(len(nets) > 1 for nets in owners.values()) == candidate["crossings"]
    assert used == set(phases) and len(used) == candidate["occupied_tiles"]
    xs, ys = zip(*used)
    assert (min(xs), min(ys)) == (candidate["used_min_x"], candidate["used_min_y"])
    width, height = max(xs) - min(xs) + 1, max(ys) - min(ys) + 1
    assert (width, height) == (candidate["used_width"], candidate["used_height"])
    assert width * height == candidate["used_area"]
    check_clock_export(candidate, candidate["scheme"], (min(xs), min(ys)), width, height)


def check_benchmark_grid():
    args = argparse.Namespace(ga_width=None, ga_height=None, ga_timeout=3.0)
    flags, timeout = ga_grid_options(args)
    assert flags == ["--auto-grid", "--budget", 3.0] and timeout > 3
    args.ga_width = 6
    assert ga_grid_options(args) == (["--grid-width", 6], 3.0)
    args.ga_height = 7
    assert ga_grid_options(args) == (["--grid-width", 6, "--grid-height", 7], 3.0)

    # Exercise both axes, including empty tiles, even for a zero-offset GA winner.
    for scheme in ("USE", "RES"):
        pattern = PHASES[scheme]
        nodes = [dict(id=0, name="a", type="input", x=2, y=1),
                 dict(id=1, name="y", type="output", x=4, y=3)]
        candidate = {"nodes": nodes, "routes": [], "offset_x": 1, "offset_y": 2,
                     "cells": [dict(p, phase=pattern[(p["y"] + 2) % 4][(p["x"] + 1) % 4])
                               for p in nodes]}
        check_clock_export(candidate, scheme, (2, 1), 3, 3)
        candidate["cells"][0]["phase"] = candidate["cells"][0]["phase"] % 4 + 1
        try:
            check_clock_export(candidate, scheme, (2, 1), 3, 3)
        except ValueError as error:
            assert "disagrees" in str(error)
        else:
            raise AssertionError("An incorrect occupied tile phase was accepted")


def main():
    check_benchmark_grid()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    binary = parser.parse_args().binary.resolve()
    for scheme in PHASES:
        for case in ("xor2", "mux21"):
            winner = run(binary, scheme, case, "--auto-grid", "--budget", "3")
            assert winner["budget_seconds"] == 3
            validate(winner)
        for case, inputs, outputs in (
            ("mux41", {"in0", "in1", "in2", "in3", "s0", "s1"}, {"out"}),
            ("FA", {"x", "y", "cin"}, {"s", "cout"}),
            ("RCA2", {"a0", "a1", "b0", "b1", "cin"}, {"sum0", "sum1", "cout"}),
        ):
            first = run(binary, scheme, case, "--auto-grid", "--stop-after-first", "--budget", "2")
            assert first["budget_seconds"] == 2 and not first["timed_out"]
            assert first["legal_incumbents"] == 1
            assert {n["name"] for n in first["nodes"] if n["is_input"]} == inputs
            assert {n["name"] for n in first["nodes"] if n["is_output"]} == outputs
            validate(first)

        # A 16-input tree stresses simultaneous launches and shared branches.
        parity = run(binary, scheme, "parity", "--auto-grid", "--stop-after-first",
                     "--budget", "3", "--population", "64", suite="IWLS93")
        validate(parity)
        assert parity["parsed_inputs"] == 16 and parity["parsed_nodes"] > 100
        assert {n["name"] for n in parity["nodes"] if n["is_output"]} == {"pq"}
        assert parity["legal_incumbents"] == 1 and not parity["timed_out"]

    # With three inputs, a compact board needs an earlier launch diagonal
    # than the unshifted template's x + y = 4. Allow either orientation.
    first = run(binary, "2DDWave", "mux21", "--auto-grid", "--stop-after-first")
    validate(first)
    assert first["legal_incumbents"] == 1 and not first["timed_out"]
    assert (first["offset_x"] + first["offset_y"]) % 4 != 0
    assert first["used_area"] <= 16

    manual = run(binary, "USE", "xor2", "--grid-width", "3", "--grid-height", "5", "--stop-after-first")
    validate(manual)
    assert (manual["grid_width"], manual["grid_height"]) == (3, 5)
    assert manual["attempts"] == 1 and manual["offset_x"] == manual["offset_y"] == 0

    expired = run(binary, "USE", "xor2", "--auto-grid", "--budget", "1e-12", expected=1)
    assert expired["timed_out"] and not expired["routed"] and not expired["native_layout_valid"]
    assert expired["legal_incumbents"] == 0 and "nodes" not in expired
    run(binary, "USE", "xor2", "--auto-grid", "--grid-width", "4", expected=2)
    run(binary, "RES", "xor2", "--auto-grid", "--budget", "0", expected=2)
    run(binary, "RES", "xor2", "--budget", "1", expected=2)


if __name__ == "__main__":
    main()
