#!/usr/bin/env python3
"""Regression checks for feedback-aware compact cyclic placement/routing."""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

from ifcn_clock_support import occupied_tile_phases


def main() -> int:
    if len(sys.argv) not in (2, 3):
        raise SystemExit(
            "usage: test_cyclic_compact_area_report.py "
            "<area-layout.ifcn.json> [cells-layout.ifcn.json]"
        )

    report_path = Path(sys.argv[1])
    report = json.loads(report_path.read_text(encoding="utf-8"))
    ifcn = report_path.with_suffix("").read_text(encoding="utf-8")
    optimization = report["geometry_optimization"]

    assert report["mapping_mode"] == "sequential"
    assert report["geometry_objective"] == "area"
    assert optimization["objective_mode"] == "area"
    assert ifcn.count("#geometry objective: area") == 1
    assert report["mapping_drc"] is True
    assert report["directed_cycle_present"] is True
    assert report["feedback_routes"] == 1
    # Clocking is assigned to ordered coarse tiles.  Fine QCA cells and
    # L0/L1/L2 crossover pillars inherit their enclosing tile's phase and do
    # not add latency occurrences.
    assert report["initiation_interval"] == 4
    assert report["bbox_area"] == report["bbox_width"] * report["bbox_height"]
    assert report["phase_granularity"] == "tile"
    assert report["tile_phase_drc_scope"] == "ordered_route_tiles"
    assert report["tile_phase_drc"] is True
    assert report["max_same_phase_tiles"] == 4
    assert report["minimum_gate_advance"] == 0
    assert report["align_state_outputs"] is False
    assert report["state_output_alignment_arcs"] == 0
    assert 1 <= report["max_observed_same_phase_tile_run"] <= 4
    assert report["tile_clock_resources"] >= 1
    assert ifcn.count("#phase granularity: tile") == 1
    assert ifcn.count("#minimum gate advance epochs: 0") == 1
    assert ifcn.count("#state outputs aligned: false") == 1
    assert "#phase granularity: qca_cell" not in ifcn
    assert "#physical phase map" not in ifcn
    assert "#physical phase trace" not in ifcn
    stale_physical_clock_keys = {
        "physical_clock_resources",
        "max_same_phase_cells",
        "max_observed_same_phase_run",
        "physical_phase_drc",
    }
    assert stale_physical_clock_keys.isdisjoint(report)
    assert not any(key.startswith("physical_phase_") for key in report)

    tile_phases = occupied_tile_phases(ifcn)
    assert len(tile_phases) == report["tile_clock_resources"]

    measured_max_run = 0
    route_texts = re.findall(
        r"(?m)^\(\d+,\d+\):\s*((?:\(\d+,\d+\),?)+);$", ifcn
    )
    assert len(route_texts) == report["routes"]
    for route_text in route_texts:
        route = [
            (int(x), int(y))
            for x, y in re.findall(r"\((\d+),(\d+)\)", route_text)
        ]
        assert route and all(tile in tile_phases for tile in route)
        run = 1
        measured_max_run = max(measured_max_run, run)
        for previous_tile, current_tile in zip(route, route[1:]):
            previous = tile_phases[previous_tile]
            current = tile_phases[current_tile]
            assert (current - previous) % 4 in (0, 1)
            run = run + 1 if current == previous else 1
            measured_max_run = max(measured_max_run, run)
            assert run <= report["max_same_phase_tiles"]
    assert measured_max_run == report["max_observed_same_phase_tile_run"]

    # Rank zero must remain the smallest tile-clock-feasible geometry. Its
    # timing constraint is independent of the number of QCA cells emitted
    # inside each tile.
    assert optimization["selected_rank"] == 0
    assert report["bbox_width"] <= 5
    assert report["bbox_height"] <= 7
    assert report["bbox_area"] <= 35
    assert report["mapped_unique_xy_sites"] <= 177
    assert report["mapped_unique_xy_sites"] <= report["mapped_qca_cells"]
    assert report["mapped_qca_cells"] == report["mapped_layer_cell_records"]
    assert report["route_steps"] <= 32

    assert optimization["objective"] == (
        "mapped_footprint_nm2_layer_cell_records_bbox_area_route_steps_"
        "max_dimension_perimeter_unique_xy_crossovers"
    )
    footprint_nm2 = (
        18 + (report["mapped_footprint_width_sites"] - 1) * 20
    ) * (
        18 + (report["mapped_footprint_height_sites"] - 1) * 20
    )
    assert optimization["selected_mapped_footprint_nm2"] == footprint_nm2
    assert optimization["selected_mapped_layer_cell_records"] == report[
        "mapped_layer_cell_records"
    ]
    assert optimization["selected_mapped_unique_xy_sites"] == report[
        "mapped_unique_xy_sites"
    ]
    assert optimization["selected_mapped_crossover_segments"] == report[
        "crossover_segments"
    ]
    assert optimization["compaction_seed_policy"] == (
        "top_mapped_objective_lexicographic_geometry"
    )
    assert optimization["compaction_candidate_retention"] == (
        "all_legal_strict_seed_improvements"
    )
    assert optimization["local_search_model"] == (
        "physical_netlist_best_first_move_swap_full_reroute"
    )
    assert optimization["local_search_seed_policy"] == (
        "top_mapped_distinct_node_placements"
    )
    assert optimization["local_search_queue_policy"] == (
        "per_seed_best_first_round_robin"
    )
    assert optimization["local_search_enabled"] is False
    assert optimization["local_search_state_budget"] == 0
    assert optimization["local_search_seed_limit"] == 4
    assert optimization["local_search_node_limit"] == 10
    assert optimization["local_search_seed_candidates"] == 0
    assert optimization["local_search_states_generated"] == 0
    assert optimization["local_search_states_attempted"] == 0
    assert optimization["local_search_routed_states"] == 0
    assert optimization["local_search_candidates_added"] == 0
    assert optimization["local_search_fallback_distinct_candidates"] == (
        optimization["local_search_input_candidates"]
    )
    assert optimization["local_search_input_candidates"] == optimization[
        "compaction_output_candidates"
    ]
    assert optimization[
        "local_search_fallback_distinct_candidates_retained"
    ] == optimization["local_search_fallback_distinct_candidates"]
    assert optimization["local_search_fallback_pool_fully_retained"] is True
    assert optimization["local_search_fallback_best_retained"] is True
    assert optimization["local_search_budget_exhausted"] is False

    assert optimization["q_filtered_placement_candidates"] > 0
    assert optimization["legacy_placement_fallback_candidates"] > 0
    assert optimization["routing_window_templates"] > 0
    assert optimization["bounded_routing_attempts"] > 0
    assert optimization["unbounded_routing_attempts"] > 0
    assert optimization["compaction_seed_candidates"] == 16
    assert optimization["global_pnr_optimality_claimed"] is False
    assert optimization["optimization_stage_order"] == (
        "route_enumeration_then_seam_compaction_then_local_move_swap_full_reroute"
    )
    if len(sys.argv) == 3:
        cells_report = json.loads(Path(sys.argv[2]).read_text(encoding="utf-8"))
        cells_optimization = cells_report["geometry_optimization"]
        assert cells_report["module"] == report["module"]
        assert cells_report["clocking_mode"] == report["clocking_mode"]
        assert cells_report["geometry_objective"] == "cells"
        assert cells_optimization["objective_mode"] == "cells"
        assert cells_optimization["objective"] == (
            "mapped_layer_cell_records_footprint_nm2_bbox_area_route_steps_"
            "max_dimension_perimeter_unique_xy_crossovers"
        )
        # The cells-first winner is selected from the same deterministic base
        # flow and must never use more mapped layer-cell records than the
        # area-first winner used as its comparison boundary.
        assert cells_report["mapped_layer_cell_records"] <= report[
            "mapped_layer_cell_records"
        ]
        assert cells_optimization["selected_mapped_layer_cell_records"] == (
            cells_report["mapped_layer_cell_records"]
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
