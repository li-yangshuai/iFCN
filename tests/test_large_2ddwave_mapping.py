"""Compare Large's exact track sweep with the expanded physical mapper."""

from pathlib import Path
import subprocess
import sys
import tempfile


def render(nodes, routes):
    lines = ["#mapping mode: combinational", "#nodes info"]
    for i, (kind, point) in enumerate(nodes):
        lines.append(f"{i}, n{i}, {kind}, {point};")
    lines += ["#nodes info", "#paths info"]
    for source, target, path in routes:
        lines.append(f"({source},{target}): " + ",".join(map(str, path)) + ";")
    return "\n".join(lines + ["#paths info", ""])


def bend(start, finish, right):
    x, y = start
    u, v = finish
    if right:
        return [(i, y) for i in range(x, u)] + [(u, j) for j in range(y, v + 1)]
    return [(x, j) for j in range(y, v)] + [(i, v) for i in range(x, u + 1)]


def check_large_netlist(tool, directory, *, energy=False):
    # One unused input and a named output alias that drives the final output.
    nodes = [("input", (0, 1)), ("input", (1, 0)), ("output", (1, 2)), ("output", (2, 3))]
    routes = [(i, j, bend(nodes[i][1], nodes[j][1], False)) for i, j in ((0, 2), (2, 3))]
    tag = "#algorithm: 2ddwave_lgd_large\n"
    header = (tag + "#primary output nodes: 2,3\n#input sync: Aligned\n"
              "#gates number: 4\n#input/output: 2 / 2\n#edges number: 2\n#wire length: 4\n")
    layout = header + render(nodes, routes)
    periodic = (layout + "#phase map\n"
                "#phase codec: phase_count=4, block_size=4, encoding=periodic_hex_2bit_row_major\n"
                "tile(0,0):0xe4394e93;\n#phase map\n")
    packed = periodic.replace("periodic_hex", "packed_hex")
    occupied = sorted({p for _, _, path in routes for p in path} | {point for _, point in nodes})
    entries = [f"({x},{y}):{(2 + x + y) % 4};" for x, y in occupied]
    expanded = layout + "#phase map\n" + " ".join(entries) + "\n#phase map\n"
    # A perpendicular crossing is legal. Move only the bend of the second
    # wire to overlap one unit of the first track, preserving both endpoints.
    crossing = tag + render([("input", (0, 1)), ("input", (1, 0)),
                             ("output", (3, 1)), ("output", (2, 2))],
                            [(0, 2, [(0, 1), (1, 1), (2, 1), (3, 1)]),
                             (1, 3, [(1, 0), (1, 1), (1, 2), (2, 2)])])
    overrides = "#physical phase map\n(0,5,0):0;\n(0,10,1):0;\n#physical phase map\n"
    absolute = (tag + "#absolute bbox: (8,8)-(9,9)\n#layout area: width: 2, height: 2, area: 4\n" +
                render([("input", (8, 8)), ("output", (9, 9))], [(0, 1, [(8, 8), (9, 8), (9, 9)])]))
    cases = {
        "absolute": (absolute, None),
        "legacy_bbox": (absolute.replace("(8,8)-(9,9)", "8, 8"), None),
        "encoded_absolute": ("#absolute bbox: (8, 8)-(9,9)\n" + absolute.replace("#absolute bbox: (8,8)-(9,9)\n", "") +
                             "#phase count: 4\n#block size: 4x4\n#encoded phase map\n(0,0):0xe4394e93;\n#encoded phase map\n", None),
        "inconsistent_bbox": (absolute.replace("-(9,9)", "-(10,10)"), "layout dimensions"),
        "negative_bbox": (absolute.replace("(8,8)-", "(-8,8)-"), "coordinate"),
        "reversed_bbox": (absolute.replace("-(9,9)", "-(7,9)"), "absolute bbox"),
        "only_bbox": (absolute.replace("#layout area: width: 2, height: 2, area: 4\n", "")
                              .replace("-(9,9)", "-(8,9)"), "layout dimensions"),
        "mixed_dimensions": (absolute.replace("width: 2, height: 2", "Width: 2, Height: 2"), None),
        "short_mixed": ("#layout area: Width: 2, Height: 4, Area: 8\n" + periodic, "layout dimensions"),
        "duplicate_width": (absolute.replace("width: 2,", "width: 2, Width: 1,"), "layout dimensions"),
        "duplicate_area": ("#layout area: width: 1, height: 1\n" + absolute, "Duplicate 2DDWave"),
        "duplicate_edges": ("#edges number: 1\n" + layout, "Duplicate 2DDWave"),
        "duplicate_sync": ("#input sync: Misaligned\n" + layout, "Duplicate 2DDWave"),
        "outside_bbox": (absolute.replace("(8,8)-(9,9)", "(9,8)-(10,9)"), "layout dimensions"),
        "wrong_area": (absolute.replace("area: 4", "area: 5"), "layout dimensions"),
        "short_width": ("#layout area: width: 2, height: 4, area: 8\n" + periodic, "layout dimensions"),
        "mixed_case": (periodic.replace("#algorithm:", "#Algorithm:"), None),
        "mixed_case_bad": (periodic.replace("#algorithm:", "#Algorithm:").replace("e4394e93", "00000000"),
                           "Invalid 2DDWave clock template"),
        "duplicate_algorithm": ("#algorithm: other\n" + periodic, "Duplicate or late 2DDWave algorithm"),
        "duplicate_phase_count": ("#phase count: 4\n#phase count: 4\n" + periodic, "phase count"),
        "duplicate_inputs": (layout.replace("n1, input", "n0, input"), "duplicate 2DDWave port"),
        "duplicate_outputs": (layout.replace("n3, output", "n2, output"), "duplicate 2DDWave port"),
        "duplicate_io": (layout.replace("n2, output", "n0, output"), "duplicate 2DDWave port"),
        "escaped_alias": (layout.replace("n2, output", "\\n0, output"), "duplicate 2DDWave port"),
        "omitted_output": (layout.replace("nodes: 2,3", "nodes: 2").replace("2 / 2", "2 / 1"),
                           "Missing 2DDWave output terminal"),
        "conflicting_physical": (periodic + overrides, "Invalid 2DDWave physical phase"),
        "conflicting_expanded": (expanded + overrides, "Invalid 2DDWave physical phase"),
        "physical_wrong_origin": (periodic + overrides.replace("(0,10,1):0;", ""), "Invalid 2DDWave clock"),
        "early_count": ("#phase count: 3\n" + layout, "requires four phases"),
        "early_scheme": ("#clock scheme: USE\n" + layout, "requires the 2DDWave clock scheme"),
        "early_outputs": ("#primary output nodes: 2,7\n" + layout.replace("#primary output nodes: 2,3\n", ""),
                          "unknown node 7"),
        "no_physical_map": ("#physical phase trace: layer_aware_xyz\n" + periodic, "requires a physical phase map"),
        "partial_physical_map": ("#physical phase trace: layer_aware_xyz\n" + periodic +
                                 "#physical phase map\n(0,5,0):1;\n#physical phase map\n", "missing mapped cell"),
        "late_algorithm": (periodic[len(tag):] + tag, "late 2DDWave algorithm"),
        "missing_declared_map": (layout + "#phase count: 4\n", "Missing 2DDWave phase map"),
        "implicit_clock": (layout + "#clock scheme: 2DDWave\n", None),
        "implicit_shift": (layout + "#phase origin: top-left=(1,2)\n#pattern offset: (1,1)\n", None),
        "implicit_early": ("#phase origin: top-left=(1,2)\n#pattern offset: 1,1\n" + layout, None),
        "implicit_fixed": (layout + "#phase origin: (1,2)\n#fixed clock template original origin: (1,0)\n", None),
        "straight_crossing": (crossing, None),
        "shared_track": (crossing.replace("(1, 2)", "(2, 1)"), "overlap at (1,1)"),
        "packed": (packed, None),
        "indented_valid": ("  " + packed.replace("\n", "\r\n  "), None),
        "indented_invalid": ("  " + packed.replace("e4394e93", "00000000"), "Invalid 2DDWave clock template"),
        "packed_all_zero": (packed.replace("e4394e93", "00000000"), "Invalid 2DDWave clock template"),
        "expanded_shifted": (expanded, None),
        "expanded_wrong": (expanded.replace("(0,2):0;", "(0,2):2;"), "Invalid 2DDWave clock template"),
        "expanded_missing": (expanded.replace(entries[0], ""), "missing occupied tile"),
        "three_phase_period": (periodic.replace("phase_count=4, block_size=4", "phase_count=3, block_size=3")
                                      .replace("e4394e93", "000000"), "requires four phases"),

        "periodic": (periodic, None),
        "shifted": (periodic.replace("e4394e93", "394e93e4"), None),
        "all_zero_clock": (periodic.replace("e4394e93", "00000000"), "Invalid 2DDWave clock template"),
        "missing_period": (periodic.replace("tile(0,0):0xe4394e93;", ""), "Missing periodic"),
        "valid": (layout, None),
        "legacy": (tag + render(nodes, routes), None),
        "missing_alias_route": (header + render(nodes, routes[:1]), "wrong number of input ports"),
        "truncated": (layout.split("#paths info")[0], "wrong number of input ports"),
        "unclosed": (layout.rsplit("#paths info", 1)[0], "section is not closed"),
        "only_input": (tag + render(nodes[:1], []), "Missing 2DDWave inputs or routes"),
        "unknown_output": (layout.replace("nodes: 2,3", "nodes: 2,7"), "unknown node 7"),
        "missing_output": (layout.replace("nodes: 2,3", "nodes: 2"), "header counts"),
        "wrong_edge_count": (layout.replace("edges number: 2", "edges number: 3"), "header counts"),
        "wrong_length": (layout.replace("wire length: 4", "wire length: 5"), "header counts"),
    }
    for kind in ("wire", "fanout"):
        sink = absolute.replace("n1, output", f"n1, {kind}")
        cases[f"sink_{kind}"] = (sink, None)
        cases[f"sink_{kind}_explicit"] = ("#primary output nodes: 1\n" + sink, None)
    clocks = {}
    for name, (contents, error) in cases.items():
        path = directory / f"large_{name}.ifcn"
        path.write_text(contents, encoding="utf-8")
        options = [path.with_suffix(""), "--qca-only"] if energy else ["--no-io-contraction"]
        result = subprocess.run([tool, path, *options], capture_output=True, text=True, timeout=10)
        if error is None:
            assert result.returncode == 0, (name, result.stderr)
            if energy and name.startswith("sink_"):
                qca = (directory / f"large_{name}_energy_input.qca").read_text().splitlines()
                assert qca.count("cell_function=QCAD_CELL_OUTPUT") == 1 and "psz=n1" in qca, name
            if energy and (name.startswith("implicit") or name == "periodic"):
                qca = directory / f"large_{name}_energy_input.qca"
                clocks[name] = [int(line.split("=")[1]) for line in qca.read_text().splitlines()
                                if line.startswith("cell_options.clock=")]
        else:
            assert result.returncode > 0 and error in result.stderr, (name, result.stderr)

    if energy:
        phases = clocks["periodic"]
        assert len(set(phases)) == 4 and clocks["implicit_clock"] == phases
        assert clocks["implicit_shift"] == clocks["implicit_early"] == clocks["implicit_fixed"]
        assert clocks["implicit_shift"] == [(p + 1) % 4 for p in phases]


def check(tool, path, case, *, crossings=None, error=None):
    # The untagged fixture exercises the original route expansion. Misleading
    # header counts ensure the optimized path derives metrics from geometry.
    results = []
    for prefix in ("", "#algorithm: 2ddwave_lgd_large\n#cell count: 1\n#cross count: 999\n"):
        path.write_text(prefix + case, encoding="utf-8")
        result = subprocess.run([tool, path, "--no-io-contraction", "--timing"],
                                capture_output=True, text=True, timeout=10)
        if error:
            if not result.returncode or error not in result.stderr:
                raise AssertionError((case, result))
            continue
        if result.returncode:
            raise AssertionError((case, result.stderr))
        cells, cross, elapsed = result.stdout.split()
        if int(cells) <= 1 or float(elapsed) != 0 or (
                crossings is not None and int(cross) != crossings):
            raise AssertionError((case, result.stdout))
        results.append((cells, cross))
    if not error and results[0] != results[1]:
        raise AssertionError((case, results))


def exercise(tool, path):
    # Adjacent and separated lifts on both legs. Reverse the ID order to
    # change which route is lifted, and transpose to exercise both axes.
    wires = [((0, 3), (7, 8), True), ((2, 0), (4, 7), False),
             ((3, 1), (4, 6), False), ((5, 0), (6, 7), False),
             ((6, 4), (8, 6), True)]
    for order in (wires, wires[::-1]):
        for transpose in (False, True):
            nodes, routes = [], []
            for a, b, right in order:
                if transpose:
                    a, b, right = a[::-1], b[::-1], not right
                i = len(nodes)
                nodes += [("input", a), ("output", b)]
                routes.append((i, i + 1, bend(a, b, right)))
            check(tool, path, render(nodes, routes), crossings=4)

    # A forked inverter omits the nominal input boundary. Each leg of
    # its first route has length one, so the only interior tile is a bend.
    points = [(0, 0), (1, 1), (2, 2), (3, 4)]
    nodes = list(zip(["input", "not", "output", "output"], points))
    routes = [(i, j, bend(points[i], points[j], right))
              for i, j, right in [(0, 1, True), (1, 2, True), (1, 3, False)]]
    check(tool, path, render(nodes, routes), crossings=0)

    # A common launch track requires the general mapping algorithm.
    nodes = [("input", (0, 0)), ("output", (3, 2)), ("output", (5, 1))]
    routes = [(0, i, bend((0, 0), nodes[i][1], True)) for i in (1, 2)]
    check(tool, path, render(nodes, routes), crossings=0)

    nodes = [("input", (0, 0)), ("output", (2, 2))]
    route = [(0, 1, bend((0, 0), (2, 2), True))]
    check(tool, path, render(nodes + [("input", (1, 0))], route), error="crosses a logic node")
    check(tool, path, render(nodes, [(0, 1, [(0, 0), (2, 0), (2, 2)])]),
          error="non-adjacent step")
    check(tool, path, render([nodes[0], ("and", (2, 2))], route),
          error="wrong number of input ports")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        exercise(sys.argv[1], Path(directory) / "one-bend.ifcn")
        check_large_netlist(sys.argv[1], Path(directory))
