"""Regression checks for scalar netlists entering the Large 2DDWave planner."""

from pathlib import Path
import sys
import tempfile
import unittest

BACKEND = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BACKEND / "src" / "algorithm"))
from main import large_2ddwave as wave


class LargeParseTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name)
        self.source = self.work / "test.v"

    def parse(self, body):
        self.source.write_text("module top(input a, output y);\n" + body + "\nendmodule\n")
        return wave.parse_circuit(self.source, self.work)[0]

    def test_private_copy_does_not_overwrite_input_verilog(self):
        source = self.work / "input.v"
        for parse in (wave.parse_circuit, wave.parse_sparse_circuit):
            for rhs in ("1'b1", "missing"):
                with self.subTest(parse=parse, rhs=rhs):
                    original = f"// original\nmodule top(input a,output y); assign y={rhs}; endmodule\n".encode()
                    source.write_bytes(original)
                    if rhs == "missing":
                        with self.assertRaisesRegex(RuntimeError, "Undriven"):
                            parse(source, self.work)
                    else:
                        parse(source, self.work)
                    self.assertEqual(source.read_bytes(), original)
                    self.assertEqual(list(self.work.iterdir()), [source])

    def test_escaped_input_drives_the_named_output(self):
        self.source.write_text(r"module top(input wire\a , input wire\wirea , output y); assign y=wirea; endmodule")
        circuit, _ = wave.parse_circuit(self.source, self.work)
        self.assertEqual({circuit.getNodeName(i) for i in circuit.getInputNodesIndex}, {"a", "wirea"})
        output, = circuit.getOutputNodesIndex
        driver, = circuit.get_fanins(output)
        self.assertEqual(circuit.getNodeName(driver), "wirea")

    def test_deep_assignments_and_aliases(self):
        # These 28,000 assignments contract to a legal 7,001-node design.
        # Both assignment orders must fit the normal process stack.
        depth = 7000
        names = ["a"] + [f"n{i}" for i in range(4 * depth - 1)] + ["y"]
        wires = "wire " + ",".join(names[1:-1]) + ";\n"
        assignments = [f"assign {target} = {'~' if i % 4 == 3 else ''}{source};"
                       for i, (source, target) in enumerate(zip(names, names[1:]))]
        for reverse in (False, True):
            with self.subTest(reverse=reverse):
                order = reversed(assignments) if reverse else assignments
                circuit = self.parse(wires + "\n".join(order))
                self.assertEqual(circuit.effective_nodes_num, depth + 1)
                self.assertEqual(circuit.total_layers, depth + 1)
                self.assertEqual(circuit.differ_layer_route_pairs, [])
                self.assertEqual(set(circuit.same_layer_route_pairs), set(range(1, depth + 1)))

    def test_layer_statistics_match_effective_edges(self):
        source = BACKEND.parents[2] / "benchmarks/ISCAS85/c6288.v"
        circuit = wave.parse_circuit(source, self.work)[0]
        levels = {node: i for i, layer in enumerate(circuit.layer_nodes) for node in layer}
        expected = {(u, v) for u, v in circuit.effective_edges if levels[u] + 1 != levels[v]}
        self.assertGreater(circuit.total_layers, 256)
        self.assertEqual(set(circuit.differ_layer_route_pairs), expected)

    def test_deep_unary_expression(self):
        circuit = self.parse("assign y = " + "~" * 8000 + "a;")
        self.assertEqual(circuit.effective_nodes_num, 2)
        with self.assertRaisesRegex(RuntimeError, "nesting"):
            self.parse("assign y = " + "(" * 8000 + "a" + ")" * 8000 + ";")

    def test_source_parentheses_and_operator_depth_are_independent(self):
        def write_expression(expr):
            self.source.write_text(f"module top(input a,b,output y); assign y={expr}; endmodule\n")

        # The original 86 groups must survive all the way through routing.
        write_expression("a | b ^ a & (" * 86 + "a & b" + ")" * 86)
        self.assertTrue(wave.generate(self.source, self.work, "initial").is_file())

        # Each group adds one pair of parentheses and two operator levels.
        prefix, suffix = "a | b & (" * 256, ")" * 256
        write_expression(prefix + "a" + suffix)
        self.assertEqual(wave.parse_circuit(self.source, self.work)[0].OutputNodesNum, 1)
        for extra in ("(a)", "a & b"):
            with self.subTest(extra=extra), self.assertRaisesRegex(RuntimeError, "nesting"):
                write_expression(prefix + extra + suffix)
                wave.parse_circuit(self.source, self.work)

    def test_flat_and_at_desktop_limit(self):
        names = [f"x{i}" for i in range(4128)]
        self.source.write_text("module top(input " + ",".join(names) + ", output y);\n"
                               "assign y = " + " & ".join(names) + ";\nendmodule\n")
        circuit = wave.parse_circuit(self.source, self.work)[0]
        self.assertEqual(circuit.effective_nodes_num, 8255)
        self.assertEqual(circuit.effective_edges_num, 8254)

    def test_alias_must_not_collapse_a_gate_port(self):
        for signal in ("a", "~a"):
            for operator in ("&", "|"):
                with self.subTest(signal=signal, operator=operator):
                    circuit = self.parse(f"wire x; assign x={signal}; assign y=x {operator} {signal};")
                    output, = circuit.getOutputNodesIndex
                    self.assertEqual(len(set(circuit.get_fanins(output))), 2)
                    path = wave.generate(self.source, self.work, "initial")
                    self.assertTrue(path.is_file())

    def test_one_bit_literals_in_expressions(self):
        for expression, expected in (("a & 1'b1", "output"), ("1'B0 | a", "output"),
                                     ("a & 1 'B 1", "output"), ("a ^ 1'b/*one*/1", "not"),
                                     ("1/*width*/'b 0", "and"),
                                     ("1'b1 ^ a", "not"), ("~1'b1 ^ a", "output"),
                                     ("a & 1'b0", "and"), ("a | 1'B1", "or")):
            with self.subTest(expression=expression):
                circuit = self.parse(f"assign y = {expression};")
                output, = circuit.getOutputNodesIndex
                self.assertEqual(circuit.getNodeTypeString(output), expected)
        for expression, error in (("missing & 1'b0", "Undriven"), ("y | 1'b1", "Cyclic"),
                                  ("a | 1 'B x", "Invalid"), ("a & 1'b 11", "Invalid"),
                                  ("a & 1'bx", "Invalid"), ("a | 1'b11", "Invalid")):
            with self.subTest(expression=expression), self.assertRaisesRegex(RuntimeError, error):
                self.parse(f"assign y = {expression};")


if __name__ == "__main__":
    unittest.main()
