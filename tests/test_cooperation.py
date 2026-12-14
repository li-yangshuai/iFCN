"""Offline regression checks for conditional FCN collaboration.

Model transport and native scheduling use temporary stubs; geometric/absolute
clock acceptance is the real independent validator. These are protocol tests,
not benchmark evidence of algorithm or model gains.
"""
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src/layout/python"))
from ifcn import cooperation


def and_candidate(width=3, output_epoch=1):
    target = width - 1
    nodes = [
        {"id": 0, "name": "a", "type": "input", "x": 0, "y": 0,
         "is_input": True, "is_output": False},
        {"id": 1, "name": "b", "type": "input", "x": 0, "y": 2,
         "is_input": True, "is_output": False},
        {"id": 2, "name": "y", "type": "and", "x": target, "y": 1,
         "is_input": False, "is_output": True},
    ]
    paths = [[[x, y] for x in range(width)] + [[target, 1]] for y in (0, 2)]
    cells = []
    for x, y in sorted({tuple(p) for path in paths for p in path}):
        phase = output_epoch + 1 if (x, y) == (target, 1) else 1
        if output_epoch == 2 and x == target and y != 1:
            phase = 2
        cells.append({"x": x, "y": y, "phase": phase})
    return {"schema": "ifcn.native_candidate.v1", "algorithm": "offline_protocol_fixture",
            "routed": True, "native_mapping_valid": True, "phase_count": 4,
            "nodes": nodes, "edges": [[0, 2], [1, 2]], "layers": [[0, 1], [2]],
            "routes": [{"source": source, "target": 2, "path": path}
                       for source, path in enumerate(paths)], "cells": cells,
            "metrics": {"physical_cells": 20 + width * 10},
            "evaluation": {"status": "valid"}}


class CooperationGeometryTests(unittest.TestCase):
    def setUp(self):
        self.base = {"nodes": [
            {"id": 0, "x": 0, "y": 0, "is_input": True},
            {"id": 1, "x": 1, "y": 1},
            {"id": 2, "x": 2, "y": 1},
            {"id": 3, "x": 3, "y": 2, "is_output": True}],
            "edges": [[0, 1], [1, 2], [2, 3]]}

    def test_joint_moves_are_atomic_and_do_not_mutate_parent(self):
        saved = deepcopy(self.base)
        swap = [{"op": "move", "node": 1, "x": 2, "y": 1},
                {"op": "move", "node": 2, "x": 1, "y": 1}]
        result = cooperation.apply_edits(self.base, swap, allow_port_moves=False)
        self.assertEqual((result[1], result[2]), ((2, 1), (1, 1)))
        self.assertEqual(self.base, saved)
        with self.assertRaises(ValueError):
            cooperation.apply_edits(self.base, swap[:1], allow_port_moves=False)
        with self.assertRaises(ValueError):
            cooperation.apply_edits(self.base, swap + [swap[0]], allow_port_moves=False)

    def test_locked_ports_and_exact_coordinate_types_are_enforced(self):
        for node in (0, 3):
            with self.subTest(node=node), self.assertRaises(ValueError):
                cooperation.apply_edits(self.base, [{"op": "move", "node": node, "x": 3, "y": 3}],
                                        allow_port_moves=False)
        for x in (-1, 4096, True, 1.5):
            with self.subTest(x=x), self.assertRaises(ValueError):
                cooperation.apply_edits(self.base, [{"op": "move", "node": 1, "x": x, "y": 3}],
                                        allow_port_moves=True)
        moved = cooperation.apply_edits(self.base, [{"op": "move", "node": 0, "x": 0, "y": 1}],
                                        allow_port_moves=True)
        self.assertEqual(moved[0], (0, 1))

    def test_placement_response_releases_requested_cells_within_parent_box(self):
        anchor = {"option_id": "anchor", "operations": []}
        request = {"option_id": "corridor", "node_free_cells": [[1, 1]]}
        alternatives = cooperation.placement_options(self.base, anchor, request, False)
        self.assertTrue(alternatives)
        self.assertEqual(len({cooperation.digest(p["operations"]) for p in alternatives}), len(alternatives))
        for option in alternatives:
            self.assertEqual(option["responds_to"], "corridor")
            self.assertIn([1, 1], option["released_cells"])
            self.assertTrue(cooperation.compatible(self.base, option, request, False))
            after = cooperation.apply_edits(self.base, option["operations"], allow_port_moves=False)
            self.assertTrue(all(0 <= x <= 3 and 0 <= y <= 2 for x, y in after.values()))
            self.assertEqual(after[0], (0, 0))
            self.assertEqual(after[3], (3, 2))
        locked_request = {"option_id": "locked", "node_free_cells": [[0, 0]]}
        self.assertEqual(cooperation.placement_options(self.base, anchor, locked_request, False), [])
        self.assertFalse(cooperation.compatible(self.base, anchor, request, False))

    def test_anchor_pool_preserves_locked_ports_and_has_distinct_joint_edits(self):
        options = cooperation.anchors(self.base, False)
        self.assertTrue(options)
        self.assertEqual(len({cooperation.digest(o["operations"]) for o in options}), len(options))
        for option in options:
            after = cooperation.apply_edits(self.base, option["operations"], allow_port_moves=False)
            self.assertEqual(after[0], (0, 0))
            self.assertEqual(after[3], (3, 2))

    def test_clock_sources_take_priority_over_missing_nets(self):
        feedback = {"nodes": self.base["nodes"], "routes": [], "clock_feedback": {
            "status": "infeasible_fixed_geometry", "route_edges": [[1, 2], [2, 3]],
            "conflict_witness": [{"route_index": 0}, {"route_index": 0}, {"route_index": 1}],
            "witness_upper_sum": -1}}
        options = cooperation.clock_options(self.base, feedback)
        self.assertEqual(options[0]["focus_edge"], [1, 2])
        self.assertEqual({tuple(o["focus_edge"]) for o in options}, {(1, 2), (2, 3)})
        self.assertEqual(options[0]["witness_occurrences"], 2)
        self.assertTrue(all(o["evidence_kind"] == "negative_cycle_source" for o in options))
        blind = cooperation.clock_options(self.base, feedback, use_witness=False)
        self.assertEqual({tuple(o["focus_edge"]) for o in blind}, {(0, 1), (1, 2), (2, 3)})
        self.assertTrue(all(not o["requires_geometry_change"] and o["witness_occurrences"] == 0 for o in blind))

    def test_unmappable_witness_cannot_certify_missing_routes(self):
        feedback = {"routes": [{"source": 0, "target": 1}], "clock_feedback": {
            "status": "infeasible_fixed_geometry", "route_edges": [[0, 1]],
            "conflict_witness": [{"route_index": 999}], "witness_upper_sum": -1}}
        options = cooperation.clock_options(self.base, feedback)
        self.assertEqual({tuple(o["focus_edge"]) for o in options}, {(1, 2), (2, 3)})
        self.assertTrue(all(o["evidence_kind"] == "routing_or_length_heuristic" for o in options))
        self.assertTrue(all(not o["requires_geometry_change"] for o in options))

    def test_route_options_are_full_permutations_without_duplicate_straight_requests(self):
        base = {"nodes": [{"id": 0, "x": 0, "y": 0}, {"id": 1, "x": 3, "y": 0}],
                "edges": [[0, 1]]}
        options = cooperation.routing_options(base, cooperation.positions(base), [{"focus_edge": [0, 1]}])
        self.assertEqual(len(options), 1, "Straight corridors must not advertise the same request twice")
        self.assertEqual(options[0]["routing_order"], [[0, 1]])
        self.assertEqual(options[0]["corridor"], [[1, 0], [2, 0]])
        richer = cooperation.routing_options(self.base, cooperation.positions(self.base),
                                             [{"focus_edge": [1, 2]}, {"focus_edge": [2, 3]}])
        self.assertEqual(len({o["option_id"] for o in richer}), len(richer))
        for option in richer:
            self.assertEqual(sorted(option["routing_order"]), sorted(self.base["edges"]))
            self.assertEqual(option["routing_order"][0], option["focus_edge"])

    def test_real_independent_validation_enforces_output_absolute_epoch_caps(self):
        baseline = and_candidate()
        good, caps, _ = cooperation.checked(baseline)
        self.assertTrue(good)
        self.assertEqual(caps, {"2": 1})
        delayed = and_candidate(output_epoch=2)
        self.assertTrue(cooperation.checked(delayed)[0], "Delayed fixture must itself be globally legal")
        valid, actual, audit = cooperation.checked(delayed, caps)
        self.assertFalse(valid)
        self.assertEqual(actual, {"2": 2})
        self.assertIn("epoch cap", audit["errors"][0])
        self.assertTrue(cooperation.checked(delayed, {"2": 2})[0])
        self.assertFalse(cooperation.checked(baseline, {"other_output": 1})[0])
        baseline["native_mapping_valid"] = False
        self.assertFalse(cooperation.checked(baseline)[0])

    def test_spatial_quote_costs_describe_one_real_bundle_not_componentwise_minima(self):
        anchor = {"option_id": "anchor", "operations": [{"op": "move", "node": 3, "x": 2, "y": 2}]}
        focus = [{"option_id": "net_0_1", "focus_edge": [0, 1]},
                 {"option_id": "net_1_2", "focus_edge": [1, 2]},
                 {"option_id": "net_2_3", "focus_edge": [2, 3]}]
        # The smaller-area alternative needs two additional movements. A
        # quote may not combine its area with the zero moves of anchor_only.
        compact = [{"op": "move", "node": 2, "x": 1, "y": 0},
                   {"op": "move", "node": 3, "x": 1, "y": 2}]
        bundles = [
            {"option_id": "area_winner", "routing": {"focus_edge": [0, 1]},
             "placement": {"operations": compact, "released_cells": [[2, 1], [2, 2]],
                           "estimated_node_area": 999}},
            {"option_id": "anchor_only", "routing": {"focus_edge": [0, 1]},
             "placement": {"operations": anchor["operations"], "released_cells": [],
                           "estimated_node_area": 1}},
            {"option_id": "other_net", "routing": {"focus_edge": [1, 2]},
             "placement": {"operations": anchor["operations"], "released_cells": [],
                           "estimated_node_area": 1}},
        ]
        saved = deepcopy((self.base, anchor, focus, bundles))
        quoted = cooperation.spatial_quotes(self.base, anchor, focus, bundles, True)
        self.assertEqual([o["option_id"] for o in quoted], ["net_0_1", "net_1_2"])
        quote = quoted[0]["spatial_quote"]
        self.assertEqual(quote["bundle_id"], "area_winner")
        self.assertEqual(quote["compatible_bundle_count"], 2)
        self.assertEqual((quote["estimated_node_area"], quote["extra_moved_nodes"], quote["extra_displacement"]),
                         (6, 2, 3))
        representative = next(b for b in bundles if b["option_id"] == quote["bundle_id"])
        self.assertEqual(quote["released_cells"], representative["placement"]["released_cells"])
        self.assertIn("generated bundles only", quote["guarantee"])
        self.assertIn("not a binding downstream offer", quote["guarantee"])
        self.assertEqual((self.base, anchor, focus, bundles), saved)

    def test_witness_preservation_uses_actual_inequalities_not_route_or_bound_identity(self):
        witness = [
            {"from_position": [0, 0], "to_position": [1, 0], "upper": 0,
             "bound_id": 10, "route_index": 0, "kind": "step_upper"},
            {"from_position": [1, 0], "to_position": [0, 0], "upper": -1,
             "bound_id": 11, "route_index": 1, "kind": "gate_input_advance"},
        ]
        previous = {"clock_feedback": {"status": "infeasible_fixed_geometry", "conflict_witness": witness}}
        renamed = deepcopy(witness)
        for bound in renamed:
            bound.update(bound_id=999, route_index=999, kind="another_source")
        current = {"clock_feedback": {"status": "infeasible_fixed_geometry", "constraints": renamed}}
        self.assertEqual(cooperation.witness_change(previous, current),
                         {"old_witness_preserved": True, "old_witness_changed_bounds": 0})
        for change in ({"from_position": [0, 1]}, {"to_position": [1, 1]}, {"upper": 1}):
            with self.subTest(change=change):
                changed = deepcopy(current)
                changed["clock_feedback"]["constraints"][0].update(change)
                self.assertEqual(cooperation.witness_change(previous, changed),
                                 {"old_witness_preserved": False, "old_witness_changed_bounds": 1})
        # The virtual zero variable is not the physical tile at coordinate
        # (0, 0), even when both have zero epoch in one feasible assignment.
        anchor_proof = {"clock_feedback": {"status": "infeasible_fixed_geometry", "conflict_witness": [
            {"from_position": None, "to_position": [0, 0], "upper": 0}]}}
        physical = {"clock_feedback": {"status": "feasible", "constraints": [
            {"from_position": [0, 0], "to_position": [0, 0], "upper": 0}]}}
        self.assertFalse(cooperation.witness_change(anchor_proof, physical)["old_witness_preserved"])

    def test_witness_comparison_is_unknown_without_two_completed_constraint_systems(self):
        proof = {"clock_feedback": {"status": "infeasible_fixed_geometry", "conflict_witness": [
            {"from_position": [0, 0], "to_position": [1, 0], "upper": -1}]}}
        for previous, current in ((None, proof), (proof, {}), (proof, {"clock_feedback": {"status": "cancelled"}}),
                                  ({"clock_feedback": {"status": "invalid"}}, proof)):
            with self.subTest(previous=previous, current=current):
                self.assertEqual(cooperation.witness_change(previous, current),
                                 {"old_witness_preserved": None, "old_witness_changed_bounds": None})


class CooperationModelTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="ifcn-cooperation-model-test-")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.adapter = self.root / "adapter.py"
        self.config = {"fcnpilot_root": self.root, "node": sys.executable, "adapter": self.adapter}
        self.options = [{"option_id": "option_a", "operations": []},
                        {"option_id": "option_b", "operations": []}]
        self.snapshot = "a" * 64

    def make_adapter(self, mutation=""):
        self.adapter.write_text("import json, sys\nrequest=json.load(sys.stdin)\n"
            "decision={'schema':'ifcn.cooperation_decision.v1','snapshot_id':request['snapshot_id'],"
            "'role':request['role'],'option_id':'option_b','rationale':'Choose supplied alternative.'}\n"
            "result={'schema':'ifcn.cooperation_model_result.v1','status':'ok','role':request['role'],"
            "'provider':'offline','model':'test','model_call_started':True,'tools_enabled':[],"
            "'decision':decision,'usage':{'input':7,'output':3}}\n" + mutation + "\nprint(json.dumps(result))\n")

    def choose(self):
        return cooperation.model_choice(self.config, "placement", self.snapshot, self.options,
                                        {"round": 1}, [], 1.0)

    def test_valid_model_decision_is_bound_to_snapshot_role_and_supplied_option(self):
        self.make_adapter()
        result = self.choose()
        self.assertEqual(result["status"], "ok")
        self.assertEqual(result["decision"]["option_id"], "option_b")
        self.assertEqual(result["snapshot_id"], self.snapshot)
        self.assertEqual(result["options_sha256"], cooperation.digest(self.options))
        self.assertEqual(result["usage"], {"input": 7, "output": 3})

    def test_stale_unknown_wrong_role_and_malformed_decisions_fail_closed(self):
        for mutation in (
                "decision['snapshot_id']='b'*64",
                "decision['option_id']='not_an_option'",
                "decision['role']='clock'",
                "result['decision']=['malformed']",
                "result['decision']='malformed'",
                "decision['schema']='other_schema'",
                "result['tools_enabled']=['shell']",
                "result['model_call_started']=False"):
            with self.subTest(mutation=mutation):
                self.make_adapter(mutation)
                result = self.choose()
                self.assertEqual(result["status"], "error")
                self.assertIsNone(result.get("decision"))


class CooperationRunAccountingTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="ifcn-cooperation-accounting-")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.source = self.root / "and.v"
        self.source.write_text("module top(input a,input b,output y); assign y=a&b; endmodule\n")
        self.binary = self.root / "native-stub"
        self.binary.write_bytes(b"Offline scheduling fixture, subprocess.run is mocked.\n")
        self.baseline = self.root / "baseline.json"
        cooperation.write_json(self.baseline, and_candidate())
        self.anchor = {"option_id": "contract", "operations": [{"op": "move", "node": 2, "x": 1, "y": 1}],
                       "estimated_node_area": 6}

    def run_condition(self, condition, *, delayed=False, stale=False, duplicate=False):
        observed = []
        def native(command, **kwargs):
            self.assertEqual(command[1], "evaluate")
            self.assertEqual(command.count("--budget"), 1)
            self.assertEqual(command[6], "--budget")
            self.assertEqual(command[-1], "--allow-port-moves")
            self.assertNotIn("multi_agent", command)
            proposal = json.loads(Path(command[4]).read_text())
            observed.append(proposal)
            candidate = and_candidate(2, output_epoch=2 if delayed else 1)
            if len(observed) == 1:
                candidate.update(routed=False, native_mapping_valid=False, routes=[],
                                 evaluation={"status": "routing_failed"})
            candidate["evaluation"]["snapshot_id"] = "wrong-parent" if stale else proposal["snapshot_id"]
            cooperation.write_json(Path(command[5]), candidate)
            return subprocess.CompletedProcess(command, 0 if len(observed) > 1 else 1,
                                               stdout=b"", stderr=b"")
        # Supply a fixed partial-action pool to isolate scheduler accounting
        # and acceptance from the quality of each policy's search heuristics.
        route = {"option_id": "fixed_route", "focus_edge": [1, 2],
                 "routing_order": [[0, 2], [1, 2]] if duplicate else [[1, 2], [0, 2]],
                 "node_free_cells": [], "corridor": [[0, 1]]}
        with patch.object(cooperation, "anchors", return_value=[self.anchor]), \
                patch.object(cooperation, "routing_options", return_value=[route]), \
                patch.object(cooperation.subprocess, "run", side_effect=native), \
                patch.object(cooperation, "compatible", return_value=False):
            summary = cooperation.run_cooperation(self.binary, self.source, self.baseline,
                self.root / condition, condition=condition, max_evaluations=2,
                evaluation_seconds=0.25, wall_seconds=5, allow_port_moves=True)
        return summary, observed

    def test_all_controls_accept_legal_improvements_despite_heuristic_corridor_mismatch(self):
        first_proposals = []
        for condition in ("greedy", "independent", "negotiated"):
            with self.subTest(condition=condition):
                summary, observed = self.run_condition(condition)
                self.assertEqual(summary["evaluations"], len(observed))
                self.assertEqual(len(observed), 2)
                self.assertEqual(summary["accepted_updates"], 1)
                self.assertEqual(summary["final_metrics"]["area_tiles"], 6)
                self.assertEqual(summary["baseline_output_epochs"], summary["final_output_epochs"])
                native_events = [e for e in summary["events"] if "evaluation" in e]
                self.assertEqual([e["evaluation"] for e in native_events], [1, 2])
                self.assertEqual(len({e["proposal_sha256"] for e in native_events}), 2)
                self.assertFalse(native_events[-1]["contract_satisfied"])
                self.assertTrue(native_events[-1]["accepted"])
                self.assertEqual(summary["model_calls"], [])
                output = Path(summary["selected_path"]).parent
                self.assertEqual(len(list(output.glob("evaluation_*/proposal.json"))), 2)
                self.assertEqual(len(list(output.glob("evaluation_*/event.json"))), 2)
                first_proposals.append(observed[0])
        self.assertEqual(first_proposals[0], first_proposals[1])
        self.assertEqual(first_proposals[0], first_proposals[2])

    def test_smaller_legal_candidate_exceeding_delay_cap_is_not_retained(self):
        summary, observed = self.run_condition("negotiated", delayed=True)
        self.assertEqual(len(observed), 2)
        self.assertEqual(summary["accepted_updates"], 0)
        self.assertEqual(summary["baseline_metrics"], summary["final_metrics"])
        self.assertEqual(Path(summary["selected_path"]).read_bytes(), self.baseline.read_bytes())
        event = [e for e in summary["events"] if "evaluation" in e][-1]
        self.assertFalse(event["valid"])
        self.assertEqual(event["output_epochs"], {"2": 2})

    def test_stale_native_snapshot_is_not_accepted_as_a_legal_improvement(self):
        with patch.object(cooperation, "clock_options", wraps=cooperation.clock_options) as select_clock:
            summary, observed = self.run_condition("negotiated", stale=True)
        self.assertTrue(select_clock.call_args_list)
        self.assertTrue(all(call.args[1] is None for call in select_clock.call_args_list),
                        "Stale native constraints must not guide a subsequent clock decision")
        self.assertEqual(len(observed), 2)
        self.assertEqual(summary["accepted_updates"], 0)
        self.assertEqual(Path(summary["selected_path"]).read_bytes(), self.baseline.read_bytes())
        final = [e for e in summary["events"] if "evaluation" in e][-1]
        self.assertFalse(final["valid"])
        audit = json.loads(Path(final["candidate_path"]).with_name("validation.json").read_text())
        self.assertIn("another snapshot", audit["errors"][0])
        self.assertIsNone(final["feedback_status"])
        self.assertEqual(final["clock_witness_bound_count"], 0)

    def test_visible_hidden_quotes_offer_same_focus_pool_and_three_model_choices(self):
        focus = [{"option_id": "net_0_2", "focus_edge": [0, 2], "witness_occurrences": 0},
                 {"option_id": "net_1_2", "focus_edge": [1, 2], "witness_occurrences": 0}]
        routes = [{"option_id": "route_a", "focus_edge": [0, 2], "routing_order": [[0, 2], [1, 2]],
                   "node_free_cells": [], "corridor": [[1, 0]]},
                  {"option_id": "route_b", "focus_edge": [1, 2], "routing_order": [[1, 2], [0, 2]],
                   "node_free_cells": [], "corridor": [[1, 2]]}]
        def places(base, anchor, route, allow_port_moves):
            operations = deepcopy(anchor["operations"])
            if route["option_id"] == "route_a":
                operations.append({"op": "move", "node": 0, "x": 1, "y": 0})
            return [{"option_id": "place_" + route["option_id"], "operations": operations,
                     "released_cells": [], "estimated_node_area": 6, "responds_to": route["option_id"]}]
        captures, proposals = {}, {}
        for condition in ("llm_negotiated_quotes", "llm_quotes_hidden"):
            calls, observed = [], []
            def select(config, role, sid, options, context, messages, timeout):
                calls.append(deepcopy({"role": role, "snapshot_id": sid, "options": options,
                                      "context": context, "messages": messages}))
                # Choose the same actual focus in both arms despite its
                # different quote-based/default ordering, isolating access.
                selected = next(o for o in options if o["option_id"] == "net_1_2") if role == "clock" else options[0]
                return {"status": "ok", "model_call_started": True,
                        "decision": {"option_id": selected["option_id"]}, "usage": {"input": 1, "output": 1}}
            def native(command, **kwargs):
                proposal = json.loads(Path(command[4]).read_text())
                observed.append(proposal)
                candidate = and_candidate(2)
                if len(observed) == 1:
                    candidate.update(routed=False, native_mapping_valid=False, routes=[],
                                     evaluation={"status": "routing_failed"})
                candidate["evaluation"]["snapshot_id"] = proposal["snapshot_id"]
                cooperation.write_json(Path(command[5]), candidate)
                return subprocess.CompletedProcess(command, 0, stdout=b"", stderr=b"")
            with patch.object(cooperation, "anchors", return_value=[self.anchor]), \
                    patch.object(cooperation, "clock_options", return_value=focus), \
                    patch.object(cooperation, "routing_options", return_value=routes), \
                    patch.object(cooperation, "placement_options", side_effect=places), \
                    patch.object(cooperation, "model_choice", side_effect=select), \
                    patch.object(cooperation.subprocess, "run", side_effect=native):
                summary = cooperation.run_cooperation(self.binary, self.source, self.baseline,
                    self.root / condition, condition=condition, max_evaluations=2,
                    evaluation_seconds=0.25, wall_seconds=5, allow_port_moves=True,
                    model_config={"max_calls": 3, "timeout_seconds": 1})
            self.assertEqual([c["role"] for c in calls], ["clock", "routing", "placement"])
            self.assertEqual(len(summary["model_calls"]), 3)
            self.assertEqual(summary["evaluations"], len(observed))
            self.assertEqual(len(observed), 2)
            self.assertEqual(summary["accepted_updates"], 1)
            captures[condition], proposals[condition] = calls, observed
        visible, hidden = captures["llm_negotiated_quotes"], captures["llm_quotes_hidden"]
        strip_quotes = lambda options: [{k: v for k, v in o.items() if k != "spatial_quote"}
                                       for o in options]
        self.assertEqual(strip_quotes(visible[0]["options"]), strip_quotes(hidden[0]["options"]))
        self.assertTrue(all("spatial_quote" in o for o in visible[0]["options"]))
        self.assertTrue(all("spatial_quote" not in o for o in hidden[0]["options"]))
        self.assertNotIn("spatial_quotes", hidden[0]["context"])
        self.assertEqual(visible[0]["options"][0]["option_id"], "net_0_2")
        self.assertEqual(hidden[0]["options"][0]["option_id"], "net_0_2")
        self.assertEqual(visible[1]["options"], hidden[1]["options"])
        self.assertEqual(visible[2]["options"], hidden[2]["options"])
        self.assertEqual(proposals["llm_negotiated_quotes"], proposals["llm_quotes_hidden"])

    def test_equal_prices_preserve_exact_proposals_and_unequal_prices_change_default_choice(self):
        # Deliberately reverse lexical option-ID order. A cost tie must keep
        # the witness/focus order, not silently reorder equal-cost options.
        focus = [{"option_id": "z_first", "focus_edge": [0, 2]},
                 {"option_id": "a_second", "focus_edge": [1, 2]}]
        routes = [{"option_id": "route_a", "focus_edge": [0, 2], "routing_order": [[0, 2], [1, 2]],
                   "node_free_cells": [], "corridor": [[1, 0]]},
                  {"option_id": "route_b", "focus_edge": [1, 2], "routing_order": [[1, 2], [0, 2]],
                   "node_free_cells": [], "corridor": [[1, 2]]}]
        for equal_prices in (True, False):
            runs = {}
            for condition in ("negotiated_quotes", "quotes_hidden"):
                observed = []
                def places(base, anchor, route, allow_port_moves):
                    operations = deepcopy(anchor["operations"])
                    if not equal_prices and route["option_id"] == "route_a":
                        operations.append({"op": "move", "node": 0, "x": 1, "y": 0})
                    return [{"option_id": "place_" + route["option_id"], "operations": operations,
                             "released_cells": [], "estimated_node_area": 6, "responds_to": route["option_id"]}]
                def native(command, **kwargs):
                    proposal = json.loads(Path(command[4]).read_text())
                    observed.append(proposal)
                    candidate = and_candidate(2)
                    candidate.update(routed=False, native_mapping_valid=False, routes=[],
                                     evaluation={"status": "routing_failed", "snapshot_id": proposal["snapshot_id"]})
                    cooperation.write_json(Path(command[5]), candidate)
                    return subprocess.CompletedProcess(command, 1, stdout=b"", stderr=b"")
                with patch.object(cooperation, "anchors", return_value=[self.anchor]), \
                        patch.object(cooperation, "clock_options", return_value=focus), \
                        patch.object(cooperation, "routing_options", return_value=routes), \
                        patch.object(cooperation, "placement_options", side_effect=places), \
                        patch.object(cooperation.subprocess, "run", side_effect=native):
                    summary = cooperation.run_cooperation(self.binary, self.source, self.baseline,
                        self.root / f"prices_{equal_prices}_{condition}", condition=condition,
                        max_evaluations=2, evaluation_seconds=0.25, wall_seconds=5, allow_port_moves=True)
                self.assertEqual(summary["evaluations"], 2)
                self.assertEqual(len(observed), 2)
                self.assertEqual(summary["model_calls"], [])
                choices = [m["option_id"] for e in summary["events"] for m in e.get("messages", [])
                           if m["role"] == "clock"]
                selected = [e for e in summary["events"] if e.get("selected_spatial_cost") is not None]
                self.assertTrue(selected)
                self.assertTrue(all(e["selected_cost_matches_quote"] for e in selected))
                runs[condition] = (summary, observed, choices, selected)
            visible, hidden = runs["negotiated_quotes"], runs["quotes_hidden"]
            if equal_prices:
                self.assertEqual(visible[1], hidden[1], "Equal quotes changed executable native proposals")
                self.assertEqual(visible[2], hidden[2])
                self.assertEqual(visible[2], ["z_first", "a_second"])
                self.assertTrue(all(e["selected_spatial_cost"] == [6, 0, 0] for e in visible[3] + hidden[3]))
            else:
                self.assertEqual(visible[2][0], "a_second")
                self.assertEqual(hidden[2][0], "z_first")
                self.assertNotEqual(visible[1][1], hidden[1][1])
                self.assertEqual(visible[3][0]["selected_spatial_cost"], [6, 0, 0])
                self.assertEqual(hidden[3][0]["selected_spatial_cost"], [6, 1, 1])

    def test_duplicate_exact_proposals_are_logged_without_hidden_native_retries(self):
        summary, observed = self.run_condition("negotiated", duplicate=True)
        self.assertEqual(len(observed), 1)
        self.assertEqual(summary["evaluations"], 1)
        self.assertEqual(summary["evaluation_budget"], 2)
        self.assertEqual(summary["accepted_updates"], 0)
        self.assertTrue(any(e["status"] == "duplicate_exact_proposal" for e in summary["events"]))
        self.assertEqual(len(list(Path(summary["selected_path"]).parent.glob("evaluation_*"))), 1)

    def test_occupied_output_is_preserved_before_any_native_evaluation(self):
        output = self.root / "occupied"
        output.mkdir()
        keep = output / "keep.txt"
        keep.write_text("retained")
        with patch.object(cooperation.subprocess, "run") as native, self.assertRaises(ValueError):
            cooperation.run_cooperation(self.binary, self.source, self.baseline, output)
        native.assert_not_called()
        self.assertEqual(keep.read_text(), "retained")


if __name__ == "__main__":
    unittest.main()
