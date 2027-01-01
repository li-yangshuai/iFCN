import json
import os
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src/layout/python"))
from ifcn.verify_sat import source_structure, verify_sat_bytes
from ifcn.sequential.solve_global_clock_z3 import DEFAULT_Z3_ROOT, load_z3

Z3_ROOT = Path(os.environ.get("IFCN_TEST_Z3_ROOT", str(DEFAULT_Z3_ROOT)))
try:
    load_z3(Z3_ROOT)
    HAS_Z3 = True
except RuntimeError:
    HAS_Z3 = False


def chain(count=32):
    inputs = [f"a{i}" for i in range(count)]
    gates = [f"w{i}" for i in range(count - 2)] + ["y"]
    source = ("module m(" + ",".join(inputs + ["y"]) + "); input " + ",".join(inputs)
              + "; output y; wire " + ",".join(gates[:-1]) + ";\n")
    nodes = [{"id": i, "name": name, "type": "input", "is_input": True, "is_output": False}
             for i, name in enumerate(inputs)]
    edges = []
    for index, gate in enumerate(gates):
        left = "a0" if index == 0 else gates[index - 1]
        source += f"assign {gate} = {left} & a{index + 1};\n"
        nodes.append({"id": count + index, "name": gate, "type": "and", "is_input": False, "is_output": gate == "y"})
        edges.extend([[0 if index == 0 else count + index - 1, count + index], [index + 1, count + index]])
    return (source + "endmodule").encode(), {"schema": "ifcn.dag.v1", "nodes": nodes, "edges": edges,
                                              "input_count": count, "output_count": 1}


class StructureTests(unittest.TestCase):
    def test_parse_large_source_without_truth_table(self):
        source, _ = chain(64)
        parsed = source_structure(source)
        self.assertEqual(len(parsed["input_ports"]), 64)
        self.assertEqual(len(parsed["order"]), 63)
        self.assertNotIn("truth_table", parsed)

    def test_ansi_and_constants_are_parsed_without_lowering(self):
        parsed = source_structure(b"module m(input a,b, output y); assign y=(a ^ b) | 1'b0; endmodule")
        self.assertEqual(parsed["input_ports"], ["a", "b"])
        self.assertEqual(parsed["assignments"]["y"][0], "|")

    def test_literal_digit_is_not_a_numeric_port(self):
        source = (b"module m(1,y); input wire 1; output wire y; "
                  b"assign y=1 ^ 1/*width*/'B 1; endmodule")
        parsed = source_structure(source)
        self.assertEqual(parsed["assignments"]["y"],
                         ("^", ("value", "ifcn_name_31"), ("value", "1'b1")))

    def test_rejects_invalid_source(self):
        for source in (b"module m(a,y); input a; output y; assign y=z; endmodule",
                       b"module m(a,y); input a; output y; assign y=~y; endmodule",
                       b"module m(a,y); input a; output y; assign a=y; endmodule",
                       b"module m(a,y); input a; output y; assign y=a; assign y=~a; endmodule"):
            with self.subTest(source=source), self.assertRaises(ValueError):
                source_structure(source)


@unittest.skipUnless(HAS_Z3, "Optional Z3 unavailable; set IFCN_TEST_Z3_ROOT for SAT regressions")
class SatTests(unittest.TestCase):
    def test_nested_parity_at_scalar_depth_limit(self):
        _, dag = chain(3)
        expr = "(" * 256 + "a0 & a1 & a2" + " ~^ a1)" * 256
        source = f"module m(input a0,a1,a2,output y); assign y={expr}; endmodule".encode()
        report = verify_sat_bytes(source, json.dumps(dag).encode(), z3_root=Z3_ROOT)
        self.assertEqual(report["status"], "equivalent", report)

    def test_non_ansi_wire_ports_and_uppercase_binary(self):
        _, dag = chain(3)
        source = (b"module m(a0,a1,a2,y); input wire a0,a1,a2; output wire y; "
                  b"assign y=(a0 & a1 & a2) | 1'B /*zero*/ 0; endmodule")
        for digit, expected in ((b"0", "equivalent"), (b"1", "not_equivalent")):
            modified = source.replace(b"*/ 0", b"*/ " + digit)
            report = verify_sat_bytes(modified, json.dumps(dag).encode(), z3_root=Z3_ROOT)
            self.assertEqual(report["status"], expected, report)

    def test_numeric_source_names_and_port_wire_redeclaration_are_audited(self):
        source = b'module m(1,2,22); input 1,2; output 22; wire 22; assign 22=1 & 2; endmodule'
        dag = {'schema': 'ifcn.dag.v1', 'input_count': 2, 'output_count': 1,
               'nodes': [{'id': 0, 'name': 'ifcn_name_31', 'type': 'input', 'is_input': True, 'is_output': False},
                         {'id': 1, 'name': 'ifcn_name_32', 'type': 'input', 'is_input': True, 'is_output': False},
                         {'id': 2, 'name': 'ifcn_name_3232', 'type': 'and', 'is_input': False, 'is_output': True}],
               'edges': [[0, 2], [1, 2]]}
        result = verify_sat_bytes(source, json.dumps(dag).encode(), z3_root=Z3_ROOT)
        self.assertEqual(result['status'], 'equivalent', result)
        self.assertEqual(result['source_identifier_map'], {'1': 'ifcn_name_31', '2': 'ifcn_name_32', '22': 'ifcn_name_3232'})
        dag['nodes'][-1]['type'] = 'or'
        result = verify_sat_bytes(source, json.dumps(dag).encode(), z3_root=Z3_ROOT)
        self.assertEqual(result['status'], 'not_equivalent', result)

    def test_32_input_equivalence_without_enumeration(self):
        source, dag = chain()
        report = verify_sat_bytes(source, json.dumps(dag).encode(), z3_root=Z3_ROOT)
        self.assertEqual(report["status"], "equivalent", report)
        self.assertEqual(report["vectors_checked"], 0)
        self.assertEqual(report["proof"], "output_difference_miter_unsat")
        self.assertEqual(len(report["input_mapping"]), 32)

    def test_wrong_gate_returns_named_counterexample(self):
        source, dag = chain()
        dag["nodes"][-1]["type"] = "or"
        report = verify_sat_bytes(source, json.dumps(dag).encode(), z3_root=Z3_ROOT)
        self.assertEqual(report["status"], "not_equivalent", report)
        example = report["counterexamples"][0]
        self.assertEqual(len(example["inputs"]), 32)
        self.assertNotEqual(example["source_outputs"], example["dag_outputs"])

    def test_port_mismatch_never_passes(self):
        source, dag = chain()
        dag["nodes"][-1]["name"] = "different_output"
        report = verify_sat_bytes(source, json.dumps(dag).encode(), z3_root=Z3_ROOT)
        self.assertEqual(report["status"], "unsupported")
        self.assertIsNone(report["equivalent"])

    def test_expired_budget_is_not_equivalence(self):
        source, dag = chain()
        report = verify_sat_bytes(source, json.dumps(dag).encode(), z3_root=Z3_ROOT, timeout_seconds=1e-12)
        self.assertEqual(report["status"], "unknown", report)
        self.assertIsNone(report["equivalent"])


if __name__ == "__main__":
    unittest.main()
