"""Independent domain checks for fixed-geometry clock-contract path repair.

These small exhaustive cases establish clock/path semantics; they are not
benchmark evidence of an optimization gain on the circuit suite.
"""
from copy import deepcopy
from itertools import product
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src/layout/python"))
from ifcn import clock_repair
from ifcn import clock_repair_policy


def rectangle_snapshot():
    paths = [([[x, 1] for x in range(7)] + [[6, 2], [6, 3]]),
             ([[x, 5] for x in range(7)] + [[6, 4], [6, 3]])]
    return {
        "nodes": [{"id": 0, "x": 0, "y": 1, "is_input": True},
                  {"id": 1, "x": 0, "y": 5, "is_input": True},
                  {"id": 2, "x": 6, "y": 3, "is_output": True}],
        "edges": [[0, 2], [1, 2]], "layers": [[0, 1], [2]],
        "routes": [{"source": i, "target": 2, "path": p} for i, p in enumerate(paths)],
        "routed": False, "native_mapping_valid": False,
        "clock_feedback": {"status": "infeasible_fixed_geometry",
                           "route_edges": [[0, 2], [1, 2]],
                           "conflict_witness": [{"route_index": 0}]},
    }


def anchored_contract(points, fixed_epochs):
    """Synthetic difference system for window semantics/transport tests.

    Native provenance and physical route construction are covered separately
    by the C++ oracle and CLI integration tests, not by this fixture.
    """
    zero = len(points)
    constraints = [{"from": i, "to": zero, "upper": 0} for i in range(zero)]
    for i, epoch in fixed_epochs.items():
        constraints.extend(({"from": zero, "to": i, "upper": epoch},
                            {"from": i, "to": zero, "upper": -epoch}))
    return {"status": "feasible", "positions": [list(p) for p in points],
            "retained_constraints": constraints}


def replacement_option(routes):
    return {"route_replacements": routes}


class ClockPathRangeTests(unittest.TestCase):
    def test_ranges_match_exhaustive_hold_advance_sequences(self):
        for length in range(1, 10):
            for same_phase_tiles in range(1, 6):
                for primary_input in (False, True):
                    reachable = []
                    for steps in product((0, 1), repeat=length):
                        if steps[-1] != 1 or (not primary_input and steps[0] != 1):
                            continue
                        if any(not any(steps[start:start + same_phase_tiles])
                               for start in range(length - same_phase_tiles + 1)):
                            continue
                        reachable.append(sum(steps))
                    with self.subTest(length=length, same_phase_tiles=same_phase_tiles,
                                      primary_input=primary_input):
                        actual = clock_repair.path_epoch_range(
                            length, primary_input=primary_input,
                            max_same_phase=same_phase_tiles)
                        self.assertEqual(tuple(actual), (min(reachable), max(reachable)))
                        self.assertEqual(sorted(set(reachable)),
                                         list(range(actual[0], actual[1] + 1)))

    def test_gate_boundaries_do_not_double_count_a_one_edge_route(self):
        self.assertEqual(tuple(clock_repair.path_epoch_range(1, primary_input=False)), (1, 1))
        self.assertEqual(tuple(clock_repair.path_epoch_range(4, primary_input=True)), (1, 4))
        self.assertEqual(tuple(clock_repair.path_epoch_range(4, primary_input=False)), (2, 4))
        self.assertEqual(tuple(clock_repair.path_epoch_range(7, max_same_phase=1)), (7, 7))


class FrozenPathGeometryTests(unittest.TestCase):
    def test_concrete_pool_keeps_nodes_other_routes_and_parent_box(self):
        base = rectangle_snapshot()
        saved = deepcopy(base)
        for release in ([[0, 2]], [[0, 2], [1, 2]]):
            pool = clock_repair.generate_path_pool(base, release, max_paths=6)
            self.assertTrue(pool)
            self.assertEqual(len(pool), len({o["option_id"] for o in pool}))
            original = clock_repair.routes_of(base)
            for option in pool:
                geometry = clock_repair.FrozenGeometry(base, release)
                after = deepcopy(base)
                changed = []
                delta = 0
                replacement_edges = set()
                for route in option["route_replacements"]:
                    edge = route["source"], route["target"]
                    replacement_edges.add(edge)
                    path = tuple(map(tuple, route["path"]))
                    self.assertTrue(geometry.accepts(edge, path))
                    self.assertEqual(len(path), len(set(path)))
                    self.assertEqual(path[0], geometry.nodes[edge[0]])
                    self.assertEqual(path[-1], geometry.nodes[edge[1]])
                    self.assertTrue(all(abs(a[0] - b[0]) + abs(a[1] - b[1]) == 1
                                        for a, b in zip(path, path[1:])))
                    self.assertFalse(set(path[1:-1]) & geometry.gates)
                    self.assertTrue(all(0 <= x <= 6 and 1 <= y <= 5 for x, y in path))
                    geometry.add(edge, path)
                    delta += len(path) - len(original[edge])
                    if path != original[edge]:
                        changed.append(list(edge))
                    next(r for r in after["routes"] if (r["source"], r["target"]) == edge)["path"] = route["path"]
                self.assertEqual(replacement_edges, set(map(tuple, release)))
                self.assertEqual(option["changed_edges"], changed)
                self.assertTrue(changed)
                self.assertEqual(option["wire_delta"], delta)
                self.assertTrue(clock_repair.frozen_candidate_matches(base, after, option["route_replacements"]))
                self.assertEqual(after["nodes"], base["nodes"])
                for edge, path in clock_repair.routes_of(after).items():
                    if edge not in replacement_edges:
                        self.assertEqual(path, original[edge])
        self.assertEqual(base, saved)

    def test_pool_is_independent_of_clock_feedback_and_deterministic(self):
        base = rectangle_snapshot()
        hidden = deepcopy(base)
        hidden.pop("clock_feedback")
        expected = clock_repair.generate_path_pool(base, [[0, 2]], max_paths=7)
        self.assertEqual(expected, clock_repair.generate_path_pool(hidden, [[0, 2]], max_paths=7))
        self.assertEqual(expected, clock_repair.generate_path_pool(base, [[0, 2]], max_paths=7))
        self.assertGreater(len({len(o["route_replacements"][0]["path"]) for o in expected}), 1,
                           "The finite pool must expose lengthening as well as geometry choices")

    def test_crossings_require_perpendicular_straight_sources(self):
        base = {"nodes": [{"id": 0, "x": 0, "y": 2}, {"id": 1, "x": 4, "y": 2},
                          {"id": 2, "x": 2, "y": 0}, {"id": 3, "x": 2, "y": 4}],
                "routes": [{"source": 0, "target": 1, "path": [[x, 2] for x in range(5)]},
                           {"source": 2, "target": 3, "path": [[2, y] for y in range(5)]}]}
        geometry = clock_repair.FrozenGeometry(base, [(2, 3)])
        self.assertTrue(geometry.accepts((2, 3), tuple((2, y) for y in range(5))))
        for path in (
            ((2, 0), (1, 0), (1, 1), (1, 2), (2, 2), (2, 3), (2, 4)),
            ((2, 0), (2, 1), (1, 1), (1, 2), (2, 2), (3, 2), (3, 3), (2, 3), (2, 4)),
        ):
            self.assertFalse(geometry.accepts((2, 3), path))

    def test_same_source_can_share_a_trunk_but_cannot_split_and_rejoin(self):
        base = {"nodes": [{"id": 0, "x": 0, "y": 2}, {"id": 1, "x": 4, "y": 1},
                          {"id": 2, "x": 4, "y": 3}],
                "routes": [{"source": 0, "target": 1,
                            "path": [[0, 2], [1, 2], [2, 2], [3, 2], [3, 1], [4, 1]]}]}
        geometry = clock_repair.FrozenGeometry(base)
        shared = ((0, 2), (1, 2), (2, 2), (2, 3), (3, 3), (4, 3))
        rejoined = ((0, 2), (0, 3), (1, 3), (2, 3), (2, 2), (3, 2), (4, 2), (4, 3))
        self.assertTrue(geometry.accepts((0, 2), shared))
        self.assertFalse(geometry.accepts((0, 2), rejoined))

    def test_invalid_path_shapes_are_rejected_before_evaluation(self):
        base = rectangle_snapshot()
        geometry = clock_repair.FrozenGeometry(base, [(0, 2)])
        original = clock_repair.routes_of(base)[(0, 2)]
        malformed = [original[1:], original[:-1], original[:2] + original[1:],
                     (original[0], original[-1]),
                     ((0, 1), (0, 0), (1, 0), (2, 0), (3, 0), (4, 0), (5, 0), (6, 0),
                      (6, 1), (6, 2), (6, 3)),
                     ((0, 1), (0, 2), (0, 3), (0, 4), (0, 5), (1, 5), (2, 5),
                      (3, 5), (4, 5), (5, 5), (6, 5), (6, 4), (6, 3))]
        for path in malformed:
            self.assertFalse(geometry.accepts((0, 2), path))
        for release in ([], [[9, 10]], [[0, 2], [0, 2]]):
            with self.assertRaises(ValueError):
                clock_repair.generate_path_pool(base, release)

    def test_final_acceptance_checks_exact_frozen_geometry(self):
        base = rectangle_snapshot()
        option = clock_repair.generate_path_pool(base, [[0, 2]], max_paths=3)[0]
        good = deepcopy(base)
        good["routes"][0]["path"] = deepcopy(option["route_replacements"][0]["path"])
        self.assertTrue(clock_repair.frozen_candidate_matches(base, good, option["route_replacements"]))
        for change in ("node", "frozen_route", "replacement", "edges", "layers"):
            bad = deepcopy(good)
            if change == "node":
                bad["nodes"][0]["x"] += 1
            elif change == "frozen_route":
                bad["routes"][1]["path"][1][0] += 1
            elif change == "replacement":
                bad["routes"][0]["path"] = deepcopy(base["routes"][0]["path"])
            elif change == "edges":
                bad["edges"].pop()
            else:
                bad["layers"] = [[0], [1, 2]]
            self.assertFalse(clock_repair.frozen_candidate_matches(base, bad, option["route_replacements"]))


class ContactWindowTests(unittest.TestCase):
    def test_shared_contact_detects_conflict_hidden_by_endpoint_window(self):
        points = [(0, 0), (4, 0), (2, 0), (9, 9)]
        contract = anchored_contract(points, {0: 0, 1: 4, 2: 3})
        windows = clock_repair.ContactWindows(contract)
        self.assertEqual(windows.upper(0, 1), 4)
        self.assertEqual(windows.upper(1, 0), -4)
        self.assertIsNone(windows.upper(0, 3))
        self.assertEqual(windows.upper(3, 0), 0)
        path = [[x, 0] for x in range(5)]
        self.assertTrue(clock_repair.path_epoch_range(4, primary_input=True)[0] <= 4 <= 4)
        rejection = windows.reject(path, primary_input=True)
        self.assertEqual(rejection["kind"], "contact_window_disjoint")
        self.assertEqual(rejection["segment"], [0, 2])
        self.assertEqual(rejection["frozen_range"], [3, 3])
        self.assertEqual(rejection["path_range"], [0, 2])

    def test_endpoint_ablation_accepts_a_real_internal_contact_contradiction(self):
        contract = anchored_contract([(0, 0), (4, 0), (2, 0)], {0: 0, 1: 4, 2: 3})
        contract["windows"] = [{"edge": [0, 1], "lower": 4, "upper": 4}]
        snapshot = {"nodes": [{"id": 0, "is_input": True}, {"id": 1}]}
        option = {"option_id": "crossing_contact", "route_replacements": [
            {"source": 0, "target": 1, "path": [[x, 0] for x in range(5)]}]}
        endpoint = clock_repair.endpoint_filter(snapshot, [option], contract)
        contact = clock_repair.window_filter(snapshot, [option], contract)
        self.assertIsNone(endpoint[0][1])
        self.assertEqual(contact[0][1]["kind"], "contact_window_disjoint")
        self.assertEqual(contact[0][1]["segment"], [0, 2])

    def test_endpoint_filter_handles_unbounded_and_missing_windows_without_false_rejection(self):
        snapshot = {"nodes": [{"id": 0, "is_input": True}, {"id": 1}]}
        option = {"option_id": "route", "route_replacements": [
            {"source": 0, "target": 1, "path": [[0, 0], [1, 0], [2, 0]]}]}
        for window in (None, {"edge": [0, 1], "lower": None, "upper": None},
                       {"edge": [0, 1], "lower": 2, "upper": None},
                       {"edge": [0, 1], "lower": None, "upper": 1}):
            contract = {"status": "feasible", "windows": [window] if window else []}
            self.assertIsNone(clock_repair.endpoint_filter(snapshot, [option], contract)[0][1])
        for window in ({"edge": [0, 1], "lower": 3, "upper": None},
                       {"edge": [0, 1], "lower": None, "upper": 0}):
            contract = {"status": "feasible", "windows": [window]}
            self.assertEqual(clock_repair.endpoint_filter(snapshot, [option], contract)[0][1]["kind"],
                             "endpoint_window_disjoint")

    def test_all_subpath_gate_boundaries_match_exhaustive_steps(self):
        # Freeze exactly two contacts at a candidate epoch difference. A
        # rejection must be equivalent to impossibility in the local binary
        # advance system, including contact pairs away from both gates.
        for length in range(1, 8):
            for primary_input in (True, False):
                path = [(x, 0) for x in range(length + 1)]
                valid_steps = []
                for steps in product((0, 1), repeat=length):
                    if not steps[-1] or (not primary_input and not steps[0]):
                        continue
                    if any(not any(steps[k:k + 4]) for k in range(length - 3)):
                        continue
                    valid_steps.append(steps)
                for start in range(length):
                    for end in range(start + 1, length + 1):
                        local_values = {sum(s[start:end]) for s in valid_steps}
                        for advance in range(end - start + 2):
                            contract = anchored_contract([path[start], path[end]], {0: 0, 1: advance})
                            rejected = clock_repair.ContactWindows(contract).reject(path, primary_input)
                            with self.subTest(length=length, primary_input=primary_input,
                                              start=start, end=end, advance=advance):
                                self.assertEqual(rejected is None, advance in local_values)

    def test_individually_passing_paths_do_not_prove_shared_new_tile_feasibility(self):
        nodes = [{"id": 0, "is_input": True}, {"id": 1},
                 {"id": 2, "is_input": True}, {"id": 3}]
        contract = anchored_contract([(2, 3), (4, 3), (3, 0), (3, 4)], {0: 0, 1: 2, 2: 0, 3: 4})
        paths = [{"source": 0, "target": 1, "path": [[2, 3], [3, 3], [4, 3]]},
                 {"source": 2, "target": 3, "path": [[3, y] for y in range(5)]}]
        option = replacement_option(paths)
        filtered = clock_repair.window_filter({"nodes": nodes}, [option], contract)
        self.assertIsNone(filtered[0][1], "Independent necessary windows should allow each isolated route")
        # Both sink epochs equal their edge lengths, forcing every edge to
        # advance. The new shared crossing would need epochs 1 and 3 at once.
        shared = (3, 3)
        arrivals = [tuple(map(tuple, r["path"])).index(shared) for r in paths]
        self.assertEqual(arrivals, [1, 3])
        self.assertNotEqual(*arrivals)

    def test_unavailable_and_remaining_infeasible_contracts_are_not_passes(self):
        option = replacement_option([])
        for status, reason in (("cancelled", "contract_unavailable"),
                               ("invalid", "contract_unavailable"),
                               ("infeasible_fixed_geometry", "remaining_constraints_infeasible")):
            actual = clock_repair.window_filter({"nodes": []}, [option], {"status": status})
            self.assertEqual(actual[0][1]["kind"], reason)
        bad = anchored_contract([(0, 0)], {0: 0})
        bad["retained_constraints"].append({"from": 0, "to": 0, "upper": -1})
        with self.assertRaises(ValueError):
            clock_repair.ContactWindows(bad)


class ClockRepairProtocolTests(unittest.TestCase):
    """Temporary transport stubs test control accounting, never circuit gains."""
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="ifcn-clock-repair-test-")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.source = self.root / "source.v"
        self.source.write_text("module test(input a,b,output y); assign y=a&b; endmodule\n")
        self.binary = self.root / "native-stub"
        self.binary.write_bytes(b"offline clock-repair protocol stub")
        self.snapshot = self.root / "snapshot.json"
        self.base = rectangle_snapshot()
        self.snapshot.write_text(json.dumps(self.base))
        self.run_count = 0
        self.contract_requests = []
        self.evaluation_requests = []
        self.contract_epoch = None
        self.contract_mutation = None
        self.candidate_mutation = None
        self.success_transport = False

    def native(self, command, directory, seconds):
        request = json.loads(Path(command[4]).read_text())
        destination = Path(command[5])
        if command[1] == "clock-contract":
            self.contract_requests.append(deepcopy(request))
            points = sorted({tuple(p) for r in self.base["routes"] for p in r["path"]})
            index = {p: i for i, p in enumerate(points)}
            epochs = {index[(n["x"], n["y"])]: 0 for n in self.base["nodes"] if n.get("is_input")}
            if self.contract_epoch is not None:
                sink = self.base["nodes"][-1]
                epochs[index[(sink["x"], sink["y"])]] = self.contract_epoch
            contract = anchored_contract(points, epochs)
            contract.update(schema="ifcn.clock_contract.v1", snapshot_id=request["snapshot_id"], release_edges=request["release_edges"],
                            geometry_valid=True)
            if self.contract_mutation:
                self.contract_mutation(contract, request)
            destination.write_text(json.dumps(contract))
            return 0, 0.002
        self.assertEqual(command[1], "evaluate")
        self.evaluation_requests.append(deepcopy(request))
        candidate = deepcopy(self.base)
        by_edge = {(r["source"], r["target"]): r for r in candidate["routes"]}
        for route in request["route_replacements"]:
            by_edge[(route["source"], route["target"])]["path"] = route["path"]
        candidate.update(routed=self.success_transport, native_mapping_valid=self.success_transport)
        candidate["evaluation"] = {"status": "valid" if self.success_transport else "clock_infeasible",
                                   "snapshot_id": request["snapshot_id"]}
        if self.candidate_mutation:
            self.candidate_mutation(candidate)
        destination.write_text(json.dumps(candidate))
        return (0 if self.success_transport else 10), 0.003

    def run_repair(self, condition="clock_window", **kwargs):
        self.run_count += 1
        settings = dict(condition=condition, max_evaluations=2, max_contracts=1,
                        max_paths=6, evaluation_seconds=0.2, contract_seconds=0.2, wall_seconds=10)
        settings.update(kwargs)
        with patch.object(clock_repair, "_native", self.native):
            return clock_repair.run_clock_contract_repair(
                self.binary, self.source, self.snapshot, self.root / f"run-{self.run_count}", **settings)

    def test_control_conditions_share_the_pool_and_account_for_analysis(self):
        original = self.snapshot.read_bytes()
        self.contract_epoch = 1  # Every length >= 8 path needs at least two advances.
        geometry = self.run_repair("path_geometry")
        window = self.run_repair("clock_window")
        self.assertEqual(geometry["snapshot_sha256"], window["snapshot_sha256"])
        self.assertEqual(geometry["pool_sha256"], window["pool_sha256"])
        self.assertEqual(geometry["pool_count"], window["pool_count"])
        self.assertGreater(geometry["pool_count"], 0)
        self.assertEqual(geometry["evaluations"], 2)
        self.assertEqual(window["evaluations"], 0)
        self.assertEqual(window["window_rejections"], window["pool_count"])
        self.assertEqual(geometry["contract_calls"], 1)
        self.assertEqual(window["contract_calls"], 1)
        self.assertEqual(geometry["contract_native_seconds"], 0.002)
        self.assertEqual(window["contract_native_seconds"], 0.002)
        self.assertEqual(geometry["native_seconds"], 0.006)
        self.assertEqual(window["native_seconds"], 0)
        self.assertEqual(self.snapshot.read_bytes(), original)
        self.assertTrue(all(p["operations"] == [] and "route_replacements" in p
                            for p in self.evaluation_requests))

    def test_three_filter_conditions_share_an_identical_unfiltered_pool(self):
        self.contract_epoch = 1
        self.contract_mutation = lambda c, r: c.update(windows=[
            {"edge": e, "lower": 1, "upper": 1} for e in r["release_edges"]])
        results = [self.run_repair(c) for c in ("path_geometry", "endpoint_window", "clock_window")]
        self.assertEqual(len({r["pool_sha256"] for r in results}), 1)
        self.assertEqual(len({r["pool_count"] for r in results}), 1)
        self.assertEqual([r["evaluations"] for r in results], [2, 0, 0])
        self.assertTrue(all(r["contract_calls"] == 1 for r in results))
        self.assertTrue(all(r["contract_native_seconds"] == 0.002 for r in results))
        self.assertTrue(all(r["generation_seconds"] >= 0 and r["window_seconds"] >= 0 for r in results))

    def test_centralized_policy_is_an_exact_deterministic_algorithm_alias(self):
        specialized = self.run_repair("clock_window")
        central = self.run_repair("centralized")
        for key in ("pool_sha256", "pool_count", "evaluations", "contract_calls", "status", "selected_path",
                    "window_rejections", "native_seconds", "contract_native_seconds"):
            self.assertEqual(specialized[key], central[key])
        self.assertEqual([e["option_id"] for e in specialized["events"]],
                         [e["option_id"] for e in central["events"]])
        self.assertEqual(central["model_call_count"], 0)
        self.assertEqual(central["model_calls"], [])

    def test_stale_snapshot_release_and_geometry_bindings_cannot_generate_actions(self):
        for key, wrong in (("schema", "stale_contract_version"), ("snapshot_id", "wrong snapshot"),
                           ("release_edges", [[1, 2]]), ("geometry_valid", False)):
            with self.subTest(key=key):
                self.contract_mutation = lambda c, r, k=key, v=wrong: c.update({k: v})
                result = self.run_repair()
                self.assertEqual(result["evaluations"], 0)
                self.assertEqual(result["pool_count"], 0)
                self.assertEqual(result["contracts"][0]["status"], "invalid_binding")
                self.assertEqual(result["status"], "unrecovered")
                self.assertIsNone(result["selected_path"])

    def test_passing_necessary_windows_still_requires_native_global_validation(self):
        result = self.run_repair()
        self.assertEqual(result["window_rejections"], 0)
        self.assertEqual(result["evaluations"], 2)
        self.assertEqual(result["status"], "unrecovered")
        self.assertIsNone(result["selected_path"])
        self.assertTrue(all(not e["accepted"] and not e["valid"] for e in result["events"]))

    def test_a_valid_claim_cannot_override_changed_frozen_nodes_or_snapshot(self):
        self.success_transport = True
        for mutation in (lambda c: c["nodes"][0].update(x=1),
                         lambda c: c["evaluation"].update(snapshot_id="stale result")):
            self.candidate_mutation = mutation
            with patch.object(clock_repair, "checked", return_value=(True, {"2": 2}, {"passed": True})):
                result = self.run_repair(max_evaluations=1)
            self.assertEqual(result["evaluations"], 1)
            self.assertFalse(result["events"][0]["geometry_fixed"])
            self.assertFalse(result["events"][0]["accepted"])
            self.assertIsNone(result["selected_path"])

    def test_duplicate_concrete_proposals_do_not_consume_extra_evaluations(self):
        pool = clock_repair.generate_path_pool(self.base, [[0, 2]], max_paths=4)
        self.assertGreaterEqual(len(pool), 2)
        with patch.object(clock_repair, "generate_path_pool", return_value=pool[:2] + deepcopy(pool[:2])):
            result = self.run_repair(max_evaluations=10)
        self.assertEqual(result["pool_count"], 4)
        self.assertEqual(result["evaluations"], 2)
        self.assertEqual(len({json.dumps(p["route_replacements"], sort_keys=True)
                              for p in self.evaluation_requests}), 2)

    def test_frozen_fanout_dependency_requests_a_fresh_larger_contract(self):
        self.base = {
            "nodes": [{"id": 0, "x": 0, "y": 2, "is_input": True},
                      {"id": 1, "x": 6, "y": 1, "is_output": True},
                      {"id": 2, "x": 6, "y": 3, "is_output": True}],
            "edges": [[0, 1], [0, 2]], "layers": [[0], [1, 2]],
            "routes": [{"source": 0, "target": 1,
                        "path": [[0, 2], [1, 2], [2, 2], [3, 2], [3, 1], [4, 1], [5, 1], [6, 1]]},
                       {"source": 0, "target": 2,
                        "path": [[0, 2], [1, 2], [2, 2], [3, 2], [3, 3], [4, 3], [5, 3], [6, 3]]}],
            "clock_feedback": {"status": "infeasible_fixed_geometry", "route_edges": [[0, 1], [0, 2]],
                               "conflict_witness": [{"route_index": 0}]},
            "routed": False, "native_mapping_valid": False,
        }
        self.snapshot.write_text(json.dumps(self.base))
        dependencies = clock_repair.fanout_release_requests(self.base, [[0, 1]])
        self.assertEqual(dependencies, [{"edge": [0, 2], "shared_trunk_edges": 3,
                                        "reason": "frozen_same_source_trunk"}])
        self.assertEqual(clock_repair.fanout_release_requests(self.base, [[0, 1], [0, 2]]), [])

        def contract_for_release(contract, request):
            if len(request["release_edges"]) == 1:
                target = contract["positions"].index([6, 1])
                zero = len(contract["positions"])
                contract["retained_constraints"].extend([
                    {"from": zero, "to": target, "upper": 1},
                    {"from": target, "to": zero, "upper": -1}])

        self.contract_mutation = contract_for_release
        result = self.run_repair(max_contracts=2, max_evaluations=1)
        self.assertEqual([r["release_edges"] for r in self.contract_requests],
                         [[[0, 1]], [[0, 1], [0, 2]]])
        self.assertEqual(result["contracts"][0]["routing_release_requests"], dependencies)
        self.assertEqual(result["contract_calls"], 2)
        self.assertEqual(result["evaluations"], 1)
        self.assertEqual(result["events"][0]["contract_index"], 2,
                         "A larger coalition must use newly solved bounds, not the smaller release contract")

    def test_no_fanout_does_not_ask_for_or_query_a_frozen_sibling(self):
        # Make two simple source-tree branches with a common one-edge trunk.
        self.base = {
            "nodes": [{"id": 0, "x": 0, "y": 1, "is_input": True},
                      {"id": 1, "x": 4, "y": 0, "is_output": True},
                      {"id": 2, "x": 4, "y": 2, "is_output": True}],
            "edges": [[0, 1], [0, 2]], "layers": [[0], [1, 2]],
            "routes": [{"source": 0, "target": 1,
                        "path": [[0, 1], [1, 1], [1, 0], [2, 0], [3, 0], [4, 0]]},
                       {"source": 0, "target": 2,
                        "path": [[0, 1], [1, 1], [1, 2], [2, 2], [3, 2], [4, 2]]}],
            "clock_feedback": {"status": "infeasible_fixed_geometry", "route_edges": [[0, 1], [0, 2]],
                               "conflict_witness": [{"route_index": 0}]},
            "routed": False, "native_mapping_valid": False,
        }
        self.snapshot.write_text(json.dumps(self.base))
        # Empty local pool triggers a sibling request in the full algorithm.
        with patch.object(clock_repair, "generate_path_pool", return_value=[]):
            full = self.run_repair("clock_window", max_contracts=2)
        self.assertEqual(full["contract_calls"], 2)
        self.assertEqual(self.contract_requests[-1]["release_edges"], [[0, 1], [0, 2]])
        self.contract_requests.clear()
        with patch.object(clock_repair, "generate_path_pool", return_value=[]), \
                patch.object(clock_repair, "fanout_release_requests", side_effect=AssertionError("Fanout ablation called dependency tool")):
            ablated = self.run_repair("no_fanout", max_contracts=2)
        self.assertEqual(ablated["contract_calls"], 1)
        self.assertEqual([r["release_edges"] for r in self.contract_requests], [[[0, 1]]])
        self.assertNotIn("routing_release_requests", ablated["contracts"][0])

    def test_model_actions_control_contract_and_path_stages_with_separate_allowances(self):
        self.base["clock_feedback"]["conflict_witness"].append({"route_index": 1})
        self.snapshot.write_text(json.dumps(self.base))
        config = {"fcnpilot_root": "/unused", "max_calls": 6, "timeout_seconds": 2}
        captured, fake_clock = [], [1000.0]
        original_native = self.native
        def timed_native(*args):
            result = original_native(*args)
            fake_clock[0] += result[1]
            return result
        self.native = timed_native
        def choose(condition, sid, options, context, model_config, *, history, deadline):
            captured.append(deepcopy({"condition": condition, "snapshot_id": sid, "options": options,
                                      "context": context, "config": model_config, "history": history,
                                      "deadline": deadline}))
            fake_clock[0] += 0.75
            selected = options[1]["option_id"]
            return selected, {"model_calls": 3, "seconds": 0.75,
                "calls": [{"role": role, "option_id": selected, "response": {"model_call_started": True}}
                          for role in ("clock", "routing", "planner")],
                "selected_option_id": selected, "usage": {"totalTokens": 300}}
        with patch.object(clock_repair_policy, "select_repair_action", side_effect=choose), \
                patch.object(clock_repair.time, "monotonic", side_effect=lambda: fake_clock[0]):
            result = self.run_repair("llm_negotiated", max_contracts=2, model_config=config)
        self.assertEqual([c["context"]["action_kind"] for c in captured], ["query_contract", "evaluate_paths"])
        self.assertEqual([c["config"]["max_calls"] for c in captured], [3, 3])
        self.assertEqual(result["model_stage_allowances"], {"contract": 3, "path": 3})
        self.assertEqual(result["model_stage_used"], {"contract": 3, "path": 3})
        self.assertEqual(result["model_call_count"], 6)
        self.assertEqual(len(result["model_calls"]), 6)
        self.assertEqual([d["stage"] for d in result["policy_decisions"]], ["contract", "path"])
        self.assertEqual(self.contract_requests[0]["release_edges"], captured[0]["options"][1]["release_edges"])
        self.assertEqual(self.evaluation_requests[0]["route_replacements"], captured[1]["options"][1]["route_replacements"])
        for call in captured:
            self.assertEqual(call["context"]["nodes"], self.base["nodes"])
            self.assertEqual(call["context"]["edges"], self.base["edges"])
            self.assertEqual(call["context"]["fixed_original_routes"], self.base["routes"])
            self.assertEqual(call["context"]["original_negative_cycle"], self.base["clock_feedback"]["conflict_witness"])
            self.assertIn("output_epoch_caps", call["context"])
            self.assertIn("observed_contracts", call["context"])
            self.assertEqual(call["deadline"], 1010.0)
        self.assertTrue(all("route_replacements" in o and "endpoint_windows" in o
                            for o in captured[1]["options"]))
        self.assertEqual(result["model_seconds"], 1.5)
        self.assertEqual(result["contract_native_seconds"], 0.004)
        self.assertEqual(result["native_seconds"], 0.006)
        self.assertAlmostEqual(result["total_seconds"], 1.510)
        self.assertEqual(result["evaluations"], 2)
        self.assertEqual(result["status"], "unrecovered", "Model votes cannot certify native-infeasible paths")
        self.assertTrue(all(not event["accepted"] for event in result["events"]))

    def test_model_slates_deduplicate_actual_path_edits_before_spending_calls(self):
        pool = clock_repair.generate_path_pool(self.base, [[0, 2]], max_paths=3)
        original = pool[0]
        duplicate = deepcopy(original)
        duplicate["option_id"] = "same_edit_different_id"
        received = []
        def choose(condition, sid, options, context, config, **kwargs):
            received.append(deepcopy(options))
            return options[0]["option_id"], {"model_calls": 3, "seconds": 0,
                "calls": [{"response": {}, "role": r} for r in ("clock", "routing", "planner")]}
        with patch.object(clock_repair, "generate_path_pool", return_value=[original, duplicate, pool[1]]), \
                patch.object(clock_repair_policy, "select_repair_action", side_effect=choose):
            result = self.run_repair("llm_independent", max_evaluations=5,
                                    model_config={"max_calls": 6, "fcnpilot_root": "/unused"})
        self.assertEqual(len(received), 1, "Single contract choice should not consume model calls")
        self.assertEqual(len(received[0]), 2)
        self.assertEqual(result["model_stage_used"], {"contract": 0, "path": 3})
        self.assertEqual(result["evaluations"], 2)


if __name__ == "__main__":
    unittest.main()
