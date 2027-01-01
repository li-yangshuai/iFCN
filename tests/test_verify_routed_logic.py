"""Tests of the independent source-to-routed-DAG Boolean audit."""
import copy
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[1] / "src/layout/python"))
from ifcn.verify_logic import verify_bytes
from ifcn.verify_sat import verify_sat_bytes
from ifcn.frontend import normalize_verilog

SOURCE=b'module top(a,b,z); input a,b; output z; wire n; assign n=a & b; assign z=n; endmodule\n'
DAG={'schema':'ifcn.dag.v1','input_count':2,'output_count':1,'nodes':[
    {'id':0,'name':'a','type':'input','is_input':True,'is_output':False},
    {'id':1,'name':'b','type':'input','is_input':True,'is_output':False},
    {'id':2,'name':'n','type':'and','is_input':False,'is_output':True},
], 'edges':[[0,2],[1,2]]}

class RoutedLogicAuditTests(unittest.TestCase):
    def audit(self,dag=None,source=SOURCE):
        return verify_bytes(source,json.dumps(dag or DAG).encode())

    def test_explicit_source_alias_and_full_truth_table(self):
        result=self.audit()
        self.assertEqual(result['status'],'equivalent')
        self.assertEqual(result['vectors_checked'],4)
        self.assertEqual(result['output_mapping'][0]['alias_chain'],['z','n'])
        self.assertEqual(result['source_truth_sha256'],result['dag_truth_sha256'])

    def test_invalid_port_list_cannot_certify_a_matching_body(self):
        for header in (b"a,b", b"a,b,y", b"a,b,z,z", b"{a,b},z", b"a,b,,z", b"a,b,z!"):
            source = SOURCE.replace(b"(a,b,z)", b"(" + header + b")")
            with self.subTest(header=header):
                with self.assertRaises(ValueError):
                    normalize_verilog(source.decode())
                for verify in (verify_bytes, verify_sat_bytes):
                    result = verify(source, json.dumps(DAG).encode())
                    self.assertEqual(result["status"], "unsupported", result)
                    self.assertIsNone(result["equivalent"])
                    self.assertRegex(result["reason"], "port|header")

    def test_implicit_output_alias_is_not_a_declared_driver(self):
        source = SOURCE.replace(b"wire n;", b"")
        for verify in (verify_bytes, verify_sat_bytes):
            result = verify(source, json.dumps(DAG).encode())
            self.assertEqual(result["status"], "unsupported", result)
            self.assertIn("Undeclared", result["reason"])

    def test_keyword_fused_to_escaped_input_cannot_pass_verification(self):
        source = rb"module top(input wire\a , input wire\wirea , output y); assign y=wirea; endmodule"
        dag = copy.deepcopy(DAG)
        dag["nodes"][0]["name"] = "wirea"
        dag["nodes"][1]["name"] = "wirewirea"
        dag["nodes"][2].update(name="y", type="output")
        dag["edges"] = [[0, 2]]
        for verify in (verify_bytes, verify_sat_bytes):
            with self.subTest(verify=verify):
                result = verify(source, json.dumps(dag).encode())
                self.assertEqual(result["status"], "unsupported", result)
                self.assertIn("Input name mismatch", result["reason"])

    def test_rejects_assignments_to_externally_driven_inputs(self):
        for header in (b"module top(a,b,z); input a,b; output z;",
                       b"module top(input a,b,output z);"):
            result = self.audit(source=header + b"assign a=b; assign z=a; endmodule")
            self.assertEqual(result["status"], "unsupported")
            self.assertIn("Cannot drive input ports: a", result["reason"])
            self.assertEqual(result["vectors_checked"], 0)

    def test_real_gate_change_gives_named_counterexamples(self):
        dag=copy.deepcopy(DAG);dag['nodes'][2]['type']='or'
        result=self.audit(dag)
        self.assertEqual(result['status'],'not_equivalent')
        self.assertFalse(result['equivalent'])
        self.assertEqual(result['mismatch_count'],2)
        self.assertEqual(result['counterexamples'][0],{'inputs':{'a':0,'b':1},'source_outputs':{'z':0},'dag_outputs':{'z':1}})

    def test_missing_output_name_does_not_trigger_function_matching(self):
        dag=copy.deepcopy(DAG);dag['nodes'][2]['name']='mystery'
        result=self.audit(dag)
        self.assertEqual(result['status'],'unsupported')
        self.assertIsNone(result['equivalent'])
        self.assertEqual(result['vectors_checked'],0)

    def test_scalar_ansi_has_the_same_named_interface(self):
        source=b'module top(input wire a, b, output z);wire n;assign n=a & b;assign z=n;endmodule\n'
        result=self.audit(source=source)
        self.assertEqual(result['status'],'equivalent')
        self.assertEqual(result['input_ports'],['a','b'])
        self.assertEqual(result['output_ports'],['z'])

    def test_non_ansi_wire_ports_and_spaced_binary_digits(self):
        source = (b"module top(a,b,z); input wire a,b; output wire z; wire n; "
                  b"assign n=(a & 1 'B 1) & (b | 1'b/*zero*/0); assign z=n; endmodule")
        result = self.audit(source=source)
        self.assertEqual(result["status"], "equivalent", result)
        self.assertEqual(result["vectors_checked"], 4)
        changed = source.replace(b"1 'B 1", b"1 'B 0")
        self.assertEqual(self.audit(source=changed)["status"], "not_equivalent")

    def test_named_numeric_interface_is_audited_without_boolean_rewriting(self):
        source=b'module top(1,2,22); input 1,2; output 22; wire 22; assign 22=1 & 2; endmodule'
        dag=copy.deepcopy(DAG)
        for node,name in zip(dag['nodes'],('ifcn_name_31','ifcn_name_32','ifcn_name_3232')):
            node['name']=name
        result=self.audit(dag,source)
        self.assertEqual(result['status'],'equivalent',result)
        self.assertEqual(result['source_identifier_map'],{'1':'ifcn_name_31','2':'ifcn_name_32','22':'ifcn_name_3232'})
        dag['nodes'][-1]['type']='or'
        self.assertEqual(self.audit(dag,source)['status'],'not_equivalent')

    def test_input_order_cannot_substitute_for_input_names(self):
        dag=copy.deepcopy(DAG);dag['nodes'][0]['name']='renamed'
        self.assertEqual(self.audit(dag)['status'],'unsupported')

    def test_unknown_constant_type_is_not_inferred_from_name(self):
        dag=copy.deepcopy(DAG);dag['nodes'][2].update(name='n',type='const1')
        self.assertEqual(self.audit(dag)['status'],'unsupported')

    def test_fanin_loss_is_not_evaluated_as_unary_and(self):
        dag=copy.deepcopy(DAG);dag['edges'].pop()
        result=self.audit(dag)
        self.assertEqual(result['status'],'unsupported')
        self.assertIn('supported arity is 2',result['reason'])

    def test_inverted_source_output_is_not_guessed_as_alias(self):
        source=SOURCE.replace(b'assign z=n;',b'assign z=~n;')
        self.assertEqual(self.audit(source=source)['status'],'unsupported')

    def test_bounded_audit_rejects_excessive_input_count(self):
        result=verify_bytes(SOURCE,json.dumps(DAG).encode(),max_inputs=1)
        self.assertEqual(result['status'],'unsupported')
        self.assertIn('outside exhaustive limit',result['reason'])

    def test_exact_names_preserve_output_order_without_permutation(self):
        source=b'module t(a,b,s,c);input a,b;output s,c;wire n;assign s=a | b;assign c=a & b;endmodule\n'
        dag=copy.deepcopy(DAG);dag['output_count']=2
        dag['nodes'][2].update(name='s',type='and')
        dag['nodes'].append({'id':3,'name':'c','type':'or','is_input':False,'is_output':True})
        dag['edges'] += [[0,3],[1,3]]
        result=self.audit(dag,source)
        self.assertEqual(result['status'],'not_equivalent')
        self.assertEqual(result['mismatch_count'],2)
        self.assertEqual([m['dag_node_id'] for m in result['output_mapping']],[2,3])

    def test_standalone_cli_reports_equivalence_and_oracle_hash(self):
        root = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            source, dag, output = base / 'source.v', base / 'dag.json', base / 'report.json'
            source.write_bytes(SOURCE)
            dag.write_text(json.dumps(DAG))
            run = subprocess.run([sys.executable, str(root / 'src/layout/python/ifcn/verify_logic.py'),
                                  '--source', str(source), '--dag', str(dag), '--output', str(output)],
                                 capture_output=True, text=True, timeout=10)
            self.assertEqual(run.returncode, 0, run.stderr)
            report = json.loads(output.read_text())
            self.assertEqual(report['status'], 'equivalent')
            self.assertEqual(report['source_oracle_sha256'],
                             hashlib.sha256((root / 'src/layout/python/ifcn/logic.py').read_bytes()).hexdigest())

    def test_standalone_cli_rejects_mismatch_and_unsupported_graph(self):
        root = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            source, dag = base / 'source.v', base / 'dag.json'
            source.write_bytes(SOURCE)
            for kind, expected_status, expected_code in (
                ('or', 'not_equivalent', 1), ('unknown', 'unsupported', 2),
            ):
                changed = copy.deepcopy(DAG)
                changed['nodes'][2]['type'] = kind
                dag.write_text(json.dumps(changed))
                output = base / f'{kind}.json'
                run = subprocess.run([sys.executable, str(root / 'src/layout/python/ifcn/verify_logic.py'),
                                      '--source', str(source), '--dag', str(dag), '--output', str(output)],
                                     capture_output=True, text=True, timeout=10)
                self.assertEqual(run.returncode, expected_code, run.stderr)
                self.assertEqual(json.loads(output.read_text())['status'], expected_status)

if __name__=='__main__':
    unittest.main()
