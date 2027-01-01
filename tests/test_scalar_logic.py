"""Checks for the independent scalar expression and truth-table oracle."""

import itertools
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src/layout/python"))
from ifcn.logic import analyze, evaluate, expression_tree, canonicalize_identifiers
from ifcn.frontend import normalize_verilog
from ifcn.verify_logic import source_analysis
from ifcn.verify_sat import source_structure


class ScalarLogicTests(unittest.TestCase):
    def test_normalized_header_preserves_positional_connections(self):
        for header, expected in (
            ("(a,b,z,y); input wire a,b; output wire y,z;", ["a", "b", "z", "y"]),
            ("(input a,output z,input b,output y);", ["a", "z", "b", "y"]),
        ):
            source = "module top" + header + " assign y=a; assign z=b; endmodule"
            normalized, _ = normalize_verilog(source)
            result = analyze(normalized.encode())
            self.assertEqual(result["header_ports"], expected)
            self.assertEqual(result["truth_table"], source_analysis(source.encode(), 2)["truth_table"])

    def test_escaped_and_plain_verilog_2005_references_share_a_signal(self):
        for name in ("always_ff", "always_comb", "always_latch"):
            for declaration, use in ((name, "\\" + name), ("\\" + name, name)):
                source = f"module top(input {declaration} ,output y); assign y=~{use} ; endmodule"
                normalized, metadata = normalize_verilog(source)
                self.assertEqual(analyze(normalized.encode())["truth_table"], [[1], [0]])
                self.assertEqual(source_analysis(source.encode(), 1)["truth_table"], [[1], [0]])
                self.assertEqual(source_structure(source.encode())["input_ports"], metadata["inputs"])

    def test_escape_starts_a_new_token_even_next_to_a_keyword(self):
        for source in (
            r"module top(input wire\a , input wire\wirea , output y); assign y=wirea; endmodule",
            r"module\top (a,wirea,y); input\a ,wirea; output\y ; wire\n ; assign\n =wirea; assign\y =n; endmodule",
        ):
            with self.subTest(source=source):
                normalized, _ = normalize_verilog(source)
                normalized_truth = analyze(normalized.encode())
                self.assertEqual(normalized_truth["header_ports"], ["a", "wirea", "y"])
                self.assertEqual(normalized_truth["truth_table"], [[0], [1], [0], [1]])
                self.assertEqual(source_analysis(source.encode(), 2)["truth_table"], normalized_truth["truth_table"])
                self.assertEqual(source_structure(source.encode())["input_ports"], ["a", "wirea"])

    def test_latch_is_a_legal_signal_name(self):
        source = "module top(input latch,output y); assign y=~latch; endmodule"
        normalized, _ = normalize_verilog(source)
        self.assertEqual(analyze(normalized.encode())["truth_table"], [[1], [0]])
        with self.assertRaises(ValueError):
            normalize_verilog("module top(input a,output reg y); always @(a) y=a; endmodule")

    def test_iterative_frontend_handles_wide_reductions_and_unary_chains(self):
        for op, count in (("&", 4128), ("|", 1050)):
            names = [f"a{i}" for i in range(count)]
            source = f"module top(input {','.join(names)},output y); assign y={op.join(names)}; endmodule"
            normalized, _ = normalize_verilog(source)
            graph = source_structure(normalized.encode())
            self.assertEqual(len(graph["order"]), count - 1)
            for bit in (0, 1):
                signals = dict.fromkeys(names, bit)
                signals[names[-1]] ^= 1
                for target in graph["order"]:
                    signals[target] = evaluate(graph["assignments"][target], signals)
                self.assertEqual(signals["y"], int(op == "|"))
        for count in (1200, 1201):
            source = f"module top(input a,output y); assign y={'~' * count}a; endmodule"
            normalized, _ = normalize_verilog(source)
            self.assertEqual(analyze(normalized.encode())["truth_table"], [[count % 2], [1 - count % 2]])

    def test_expression_limits_are_independent_of_python_stack(self):
        parity = "(" * 256 + "a" + " ~^ b)" * 256
        for expr in (parity, "a" + " ^ b" * 2048, "~" * 8000 + "a"):
            source = f"module top(input a,b,output y); assign y={expr}; endmodule".encode()
            self.assertEqual(source_analysis(source, 2)["truth_table"], [[0], [0], [1], [1]])
            self.assertEqual(source_structure(source)["order"], ["y"])
        with self.assertRaisesRegex(ValueError, "nesting"):
            expression_tree("(" + parity + ")")

    def test_scalar_precedence_and_parentheses(self):
        for a, b, c in itertools.product((0, 1), repeat=3):
            signals = dict(a=a, b=b, c=c)
            self.assertEqual(evaluate(expression_tree("a | b & ~c"), signals), a | (b & (1 - c)))
            self.assertEqual(evaluate(expression_tree("(a | b) & ~c"), signals), (a | b) & (1 - c))
            self.assertEqual(evaluate(expression_tree("a ^ b & c"), signals), a ^ (b & c))

    def test_xnor_precedence_and_token_boundaries(self):
        # Preserve the distinction between XNOR and XOR with an inverted operand.
        for expression, expected in (
            ("a ^~ b & c", "11100001"),
            ("a~^b&c", "11100001"),
            ("a ^ ~b & c", "01001011"),
            ("a ^/*gap*/~b & c", "01001011"),
            ("a ^\n ~b & c", "01001011"),
            ("(a ^~ b) & c", "01000001"),
        ):
            with self.subTest(expression=expression):
                source = f"module t(input a,b,c,output y); assign y={expression}; endmodule"
                rows = [[int(bit)] for bit in expected]
                self.assertEqual(source_analysis(source.encode(), 3)["truth_table"], rows)
                normalized, _ = normalize_verilog(source)
                self.assertEqual(analyze(normalized.encode())["truth_table"], rows)
        self.assertEqual(expression_tree("a ~^ b ^ c | d"),
                         expression_tree("((~(a ^ b)) ^ c) | d"))
        for expr in ("^~a", "a ^~", "a ~^ & b"):
            with self.subTest(expression=expr), self.assertRaises(ValueError):
                expression_tree(expr)

    def test_assignment_order_does_not_change_semantics(self):
        data = b"module top(a,b,y); input a,b; output y; wire n; assign y=~n; assign n=a & b; endmodule"
        self.assertEqual(analyze(data)["truth_table"], [[1], [1], [1], [0]])

    def test_unsupported_or_unresolved_logic_fails(self):
        with self.assertRaises(ValueError):
            expression_tree("a ? b : c")
        for source in (
            b"module top(a,y); input a; output y; assign y=missing & a; endmodule",
            b"module top(a,y); input a; output y; wire n; assign y=n; assign n=y; endmodule",
            b"module top(a,y); input a; output y; assign y=a; assign y=~a; endmodule",
        ):
            with self.subTest(source=source), self.assertRaises(ValueError):
                analyze(source)

    def test_binary_constants_and_comment_stripping(self):
        data = b"""// Constant forms in a scalar expression.
module top(a,y); input a; output y;
assign y=(a & 1'b1) ^ (0 | 1); /* invert input */
endmodule
"""
        self.assertEqual(analyze(data)["truth_table"], [[1], [0]])

    def test_c17_numeric_names_preserve_original_boolean_function(self):
        root = Path(__file__).resolve().parents[1]
        raw = (root / "benchmarks/ISCAS85/c17.v").read_bytes()
        normalized, frontend = normalize_verilog(raw.decode())
        original = source_analysis(raw, 11)
        sat = source_structure(raw)
        expected = []
        for a, b, c, d, e in itertools.product((0, 1), repeat=5):
            common = 1 ^ (c & d)
            expected.append([(a & c) | (b & common), (b & common) | (e & common)])
        self.assertEqual(original["truth_table"], expected)
        self.assertEqual(analyze(normalized.encode())["truth_table"], expected)
        self.assertEqual(frontend["inputs"], sat["input_ports"])
        self.assertEqual(frontend["identifier_map"], original["identifier_map"])
        self.assertEqual(frontend["identifier_map"], sat["identifier_map"])
        self.assertEqual(set(frontend["identifier_map"]), {"1", "2", "3", "6", "7", "22", "23"})

    def test_escaped_names_are_collision_free_and_mapping_is_reversible(self):
        source = (r"module m(\a[0] ,ifcn_name_615b305d,\y/out ); "
                  r"input \a[0] ,ifcn_name_615b305d; output \y/out ; wire \y/out ; "
                  r"assign \y/out = \a[0] & ifcn_name_615b305d; endmodule")
        normalized, metadata = normalize_verilog(source)
        mapping = metadata["identifier_map"]
        self.assertEqual(mapping["a[0]"], "ifcn_name_615b305d_")
        self.assertEqual(len(mapping), len(set(mapping.values())))
        self.assertEqual(source_analysis(source.encode(), 11)["truth_table"], [[0], [0], [0], [1]])
        self.assertEqual(analyze(normalized.encode())["truth_table"], [[0], [0], [0], [1]])
        self.assertEqual(canonicalize_identifiers(normalized), (normalized, {}))
        escaped_comment = r"module m(\a//b ,y); input \a//b ; output y; assign y=\a//b ; endmodule"
        self.assertEqual(analyze(escaped_comment.encode())["truth_table"], [[0], [1]])
        escaped_keyword = r"module m(\always ,y); input \always ; output y; assign y=\always ; endmodule"
        normalized, metadata = normalize_verilog(escaped_keyword)
        self.assertIn("always", metadata["identifier_map"])
        self.assertEqual(analyze(normalized.encode())["truth_table"], [[0], [1]])

    def test_declared_legacy_digits_do_not_rename_based_constants(self):
        source = "module m(1,y); input 1; output y; assign y=1 ^ 1'b1; endmodule"
        text, mapping = canonicalize_identifiers(source)
        self.assertIn("1'b1", text)
        self.assertEqual(mapping, {"1": "ifcn_name_31"})
        self.assertEqual(analyze(source.encode())["truth_table"], [[1], [0]])
        # An escaped numeric name alone does not turn an ordinary literal
        # into the nonstandard bare-name extension used by old benchmarks.
        escaped = r"module m(\1 ,y); input \1 ; output y; assign y=\1 & 1; endmodule"
        text, _ = canonicalize_identifiers(escaped)
        self.assertIn("& 1;", text)
        self.assertEqual(analyze(escaped.encode())["truth_table"], [[0], [1]])
        undeclared = "module m(a,y); input a; output y; assign y=a & 2; endmodule"
        self.assertEqual(canonicalize_identifiers(undeclared), (undeclared, {}))
        with self.assertRaises(ValueError):
            source_analysis(undeclared.encode(), 11)

    def test_wire_redeclaration_of_ports_is_legal_but_duplicate_ports_are_not(self):
        source = "module m(a,y); input a; output y; wire a,y; assign y=~a; endmodule"
        normalized, _ = normalize_verilog(source)
        self.assertEqual(analyze(normalized.encode())["truth_table"], [[1], [0]])
        self.assertEqual(source_analysis(source.encode(), 11)["truth_table"], [[1], [0]])
        self.assertEqual(source_structure(source.encode())["input_ports"], ["a"])
        for source in ("module m(a,y); input a,a; output y; assign y=a; endmodule",
                       "module m(a); input a; output a; assign a=~a; endmodule",
                       "module m(a,y); input a; output y; wire y,y; assign y=a; endmodule"):
            for parse in (normalize_verilog, lambda text: source_analysis(text.encode(), 11),
                          lambda text: source_structure(text.encode())):
                with self.subTest(source=source, parser=parse), self.assertRaises(ValueError):
                    parse(source)


if __name__ == "__main__":
    unittest.main()
