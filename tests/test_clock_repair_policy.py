"""Offline causal-control and budget checks for repair model policies."""
from copy import deepcopy
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src/layout/python"))
from ifcn import clock_repair_policy as policy
from ifcn.cooperation import digest


def options():
    return [
        {"option_id": "z_first", "action_kind": "query_contract", "release_edges": [[3, 7]],
         "clock_evidence": {"status": "unknown"}},
        {"option_id": "a_second", "action_kind": "query_contract", "release_edges": [[3, 7], [3, 8]],
         "routing_dependency": {"shared_trunk_edges": 2}},
        {"option_id": "m_third", "action_kind": "query_contract", "release_edges": [[4, 7]]},
    ]


def response(role, snapshot, option_id, **updates):
    result = {"schema": "ifcn.cooperation_model_result.v1", "status": "ok", "role": role,
              "model_call_started": True, "tools_enabled": [], "elapsed_seconds": 0.25,
              "decision": {"schema": "ifcn.cooperation_decision.v1", "snapshot_id": snapshot,
                           "role": role, "option_id": option_id, "rationale": "Use the offered frozen-snapshot repair."},
              "usage": {"input": 20, "output": 5, "totalTokens": 25, "reasoning": 0}}
    result.update(updates)
    return result


class RepairPolicyTests(unittest.TestCase):
    def setUp(self):
        self.config = {"fcnpilot_root": "/unused/config", "model": "test/test", "max_calls": 6,
                       "timeout_seconds": 5.0}
        self.context = {"action_kind": "query_contract", "snapshot_area": 45,
                        "clock_constraints": [{"from": 0, "to": 1, "upper": 1}],
                        "geometric_obstacles": [[2, 2]], "native_evaluations_remaining": 24}
        self.history = [{"evaluation": 1, "status": "clock_infeasible", "option_id": "earlier"}]

    def invoke(self, condition, votes=("a_second", "a_second", "z_first"), **kwargs):
        captured = []
        def model(config, role, sid, slate, context, prior, timeout):
            captured.append({"role": role, "snapshot_id": sid, "options": deepcopy(slate),
                             "context": deepcopy(context), "prior": deepcopy(prior), "timeout": timeout})
            return response(role, sid, votes[len(captured) - 1])
        with patch.object(policy, "model_choice", side_effect=model):
            selected, trace = policy.select_repair_action(condition, "frozen-sha", options(),
                self.context, self.config, history=self.history, **kwargs)
        return selected, trace, captured

    def test_every_condition_receives_identical_actions_and_public_evidence(self):
        contexts, slates = [], []
        for condition in policy.CONDITIONS:
            selected, trace, calls = self.invoke(condition)
            self.assertEqual(selected, "a_second")
            self.assertEqual(len(calls), 3)
            for call in calls:
                self.assertEqual(call["options"], options())
                self.assertEqual(call["context"]["execution_history"], self.history)
                self.assertEqual(call["context"]["clock_constraints"], self.context["clock_constraints"])
                contexts.append(digest(call["context"]))
                slates.append(digest(call["options"]))
            self.assertEqual(trace["context_sha256"], contexts[-1])
            self.assertEqual(trace["options_sha256"], slates[-1])
        self.assertEqual(len(set(contexts)), 1)
        self.assertEqual(len(set(slates)), 1)

    def test_single_planner_receives_its_own_current_decision_messages(self):
        _, trace, calls = self.invoke("llm_single")
        self.assertEqual([c["role"] for c in calls], ["planner"] * 3)
        self.assertEqual([len(c["prior"]) for c in calls], [0, 1, 2])
        self.assertTrue(all(m["role"] == "planner" for c in calls for m in c["prior"]))
        self.assertEqual(trace["model_calls"], 3)

    def test_independent_experts_cannot_see_peer_proposals_but_all_votes_count(self):
        selected, trace, calls = self.invoke("llm_independent")
        self.assertEqual([c["role"] for c in calls], ["clock", "routing", "planner"])
        self.assertEqual([c["prior"] for c in calls], [[], [], []])
        self.assertEqual(selected, "a_second", "Clock and Routing can outvote Planner")
        self.assertEqual(trace["votes"], {"a_second": 2, "z_first": 1})
        self.assertEqual(trace["visible_proposal_revisions"], 0)

    def test_negotiated_experts_receive_concrete_peer_actions_and_record_revision(self):
        selected, trace, calls = self.invoke("llm_negotiated", ("z_first", "a_second", "a_second"))
        self.assertEqual(selected, "a_second")
        self.assertEqual([len(c["prior"]) for c in calls], [0, 1, 2])
        self.assertEqual(calls[1]["prior"][0]["role"], "clock")
        self.assertEqual(calls[2]["prior"][-1]["role"], "routing")
        self.assertEqual(calls[1]["prior"][0]["option_id"], "z_first")
        self.assertEqual(trace["visible_proposal_revisions"], 1)
        self.assertTrue(trace["disagreement"])

    def test_plurality_tie_preserves_common_original_order_not_identifier_sort(self):
        for condition in policy.CONDITIONS:
            selected, trace, _ = self.invoke(condition, ("a_second", "m_third", "z_first"))
            self.assertEqual(selected, "z_first")
            self.assertEqual(trace["selected_by_rule"], "plurality_then_original_option_order")

    def test_each_role_can_change_the_aggregate_decision(self):
        for index in range(3):
            tied = ["a_second", "m_third", "z_first"]
            # Make the selected role support whichever other non-first action
            # is present, turning an original-order tie into a majority.
            target = "a_second" if tied[index] != "a_second" else "m_third"
            votes = list(tied)
            votes[index] = target
            selected, _, _ = self.invoke("llm_independent", votes)
            self.assertEqual(selected, target)

    def test_remaining_budget_is_charged_conservatively_without_retry(self):
        for remaining in (0, 1, 2, 3, 10):
            with self.subTest(remaining=remaining):
                self.config["max_calls"] = remaining
                selected, trace, calls = self.invoke("llm_negotiated")
                self.assertEqual(len(calls), min(3, remaining))
                self.assertEqual(trace["model_calls"], len(calls))
                self.assertEqual(trace["actual_model_calls"], len(calls))
                self.assertEqual(trace["termination_reason"], "model_budget_exhausted" if remaining < 3 else "completed")
                if not remaining:
                    self.assertEqual(selected, "z_first")

    def test_only_one_action_requires_no_model_call(self):
        with patch.object(policy, "model_choice") as call:
            selected, trace = policy.select_repair_action("llm_single", "snapshot", options()[:1],
                                                        self.context, self.config)
        call.assert_not_called()
        self.assertEqual(selected, "z_first")
        self.assertEqual(trace["model_calls"], 0)
        self.assertEqual(trace["termination_reason"], "single_available_action")

    def test_deadline_limits_each_call_and_stops_later_calls(self):
        with patch.object(policy.time, "monotonic", side_effect=[10.0, 10.25, 11.01, 11.02]):
            selected, trace, calls = self.invoke("llm_negotiated", deadline=11.0)
        self.assertEqual(len(calls), 1)
        self.assertAlmostEqual(calls[0]["timeout"], 0.75)
        self.assertEqual(trace["termination_reason"], "wall_budget_exhausted")
        self.assertEqual(trace["model_calls"], 1)
        self.assertEqual(selected, "a_second")

    def test_invalid_binding_or_certification_override_is_rejected(self):
        mutations = (
            lambda r: r["decision"].update(snapshot_id="other"),
            lambda r: r["decision"].update(role="placement"),
            lambda r: r["decision"].update(option_id="invented"),
            lambda r: r["decision"].update(certified=True),
            lambda r: r["decision"].update(rationale="  "),
            lambda r: r.update(tools_enabled=["execute"]),
            lambda r: r.update(model_call_started=False),
            lambda r: r.update(schema="other"),
            lambda r: r.update(status="error"),
        )
        for mutation in mutations:
            with self.subTest(mutation=mutation):
                def model(config, role, sid, slate, context, prior, timeout):
                    value = response(role, sid, "a_second")
                    mutation(value)
                    return value
                with patch.object(policy, "model_choice", side_effect=model) as call:
                    selected, trace = policy.select_repair_action("llm_negotiated", "s", options(),
                                                                 self.context, self.config)
                self.assertEqual(call.call_count, 3)
                self.assertEqual(selected, "z_first")
                self.assertEqual(trace["fallbacks"], 3)
                self.assertEqual(trace["valid_responses"], 0)
                self.assertTrue(all(m["source"] == "deterministic_fallback" for m in trace["messages"]))

    def test_adapter_attempts_provider_calls_and_usage_are_separate(self):
        values = [response("clock", "s", "a_second"),
                  {"status": "error", "model_call_started": False, "elapsed_seconds": 0.1},
                  {"status": "error", "model_call_started": True, "elapsed_seconds": 0.2,
                   "usage": {"input": 10, "output": None, "totalTokens": 10}}]
        with patch.object(policy, "model_choice", side_effect=values):
            _, trace = policy.select_repair_action("llm_negotiated", "s", options(), self.context, self.config)
        self.assertEqual(trace["model_calls"], 3)
        self.assertEqual(trace["actual_model_calls"], 2)
        self.assertEqual(trace["valid_responses"], 1)
        self.assertEqual(trace["fallbacks"], 2)
        self.assertEqual(trace["usage"]["totalTokens"], 35)
        self.assertEqual(trace["usage"]["input"], 30)
        self.assertAlmostEqual(trace["reported_model_seconds"], 0.55)

    def test_malformed_adapter_result_still_consumes_an_attempt(self):
        with patch.object(policy, "model_choice", return_value=None):
            selected, trace = policy.select_repair_action("llm_single", "s", options(), self.context, self.config)
        self.assertEqual((selected, trace["model_calls"], trace["actual_model_calls"], trace["fallbacks"]),
                         ("z_first", 3, 0, 3))

    def test_parent_transport_failure_has_unknown_provider_start_not_zero_usage(self):
        values = [
            {"status": "error", "error": {"code": "adapter_timeout"}, "model_call_started": False},
            {"status": "error", "error": {"code": "adapter_failed"}, "model_call_started": False},
            {"schema": "ifcn.cooperation_model_result.v1", "status": "error",
             "error": {"code": "model_configuration"}, "model_call_started": False},
        ]
        saved = deepcopy(values)
        with patch.object(policy, "model_choice", side_effect=values):
            selected, trace = policy.select_repair_action("llm_single", "s", options(), self.context, self.config)
        self.assertEqual(selected, "z_first")
        self.assertEqual(trace["model_calls"], 3)
        self.assertEqual(trace["actual_model_calls"], 0, "This counts confirmed starts only")
        self.assertEqual(trace["unknown_model_calls"], 2)
        starts = [c["response"]["model_call_started"] for c in trace["calls"]]
        self.assertEqual(starts, [None, None, False])
        self.assertIn("not zero usage", trace["calls"][0]["response"]["accounting_note"])
        self.assertEqual(values, saved, "Accounting normalization must not mutate transport records")

    def test_schema_tagged_adapter_pre_provider_failure_remains_known_false(self):
        value = {"schema": "ifcn.cooperation_model_result.v1", "status": "error",
                 "error": {"code": "adapter_failed"}, "model_call_started": False}
        with patch.object(policy, "model_choice", return_value=value):
            _, trace = policy.select_repair_action("llm_single", "s", options(), self.context, self.config)
        self.assertEqual(trace["unknown_model_calls"], 0)
        self.assertTrue(all(c["response"]["model_call_started"] is False for c in trace["calls"]))

    def test_inputs_are_not_mutated_and_path_specific_alias_is_available(self):
        slate = [{"option_id": "a", "action_kind": "evaluate_paths", "route_replacements": [
            {"source": 0, "target": 1, "path": [[0, 0], [1, 0], [2, 0]]}]},
                 {"option_id": "b", "action_kind": "evaluate_paths", "route_replacements": [
            {"source": 0, "target": 1, "path": [[0, 0], [0, 1], [1, 1], [2, 1], [2, 0]]}]}]
        saved = deepcopy((slate, self.context, self.config, self.history))
        def mutating_transport(config, role, sid, options, context, prior, timeout):
            options[0]["route_replacements"][0]["path"][0][0] = 99
            context["clock_constraints"].clear()
            prior.clear()
            return response(role, sid, "b")
        with patch.object(policy, "model_choice", side_effect=mutating_transport):
            selected, trace = policy.select_path_option("llm_single", "s", slate, self.context,
                                                        self.config, history=self.history)
        self.assertEqual((slate, self.context, self.config, self.history), saved)
        self.assertEqual(trace["options"], slate)
        self.assertEqual(trace["context"]["clock_constraints"], self.context["clock_constraints"])
        self.assertEqual(selected, "b")
        self.assertIs(policy.select_path_option, policy.select_repair_action)

    def test_invalid_requests_fail_before_transport(self):
        cases = [
            {"condition": "unknown"}, {"snapshot_id": "bad\nvalue"}, {"options": []},
            {"options": options() * 2}, {"options": [{"option_id": str(i)} for i in range(65)]},
            {"options": [{"option_id": True}]}, {"context": []},
            {"model_config": {"max_calls": True}}, {"model_config": {"max_calls": -1}},
            {"model_config": {"timeout_seconds": float("nan")}},
            {"model_config": {"timeout_seconds": 0}}, {"history": {}},
            {"deadline": float("inf")}, {"context": {"bad": float("nan")}},
        ]
        for updates in cases:
            with self.subTest(updates=updates):
                params = dict(condition="llm_single", snapshot_id="s", options=options(), context=self.context,
                              model_config=self.config)
                params.update(updates)
                with patch.object(policy, "model_choice") as call, self.assertRaises((ValueError, TypeError)):
                    policy.select_repair_action(**params)
                call.assert_not_called()


if __name__ == "__main__":
    unittest.main()
