import json, os, subprocess, tempfile, unittest
from pathlib import Path
from audit_sequential_layout import safe_audit,mutation_audit
ROOT = Path(__file__).resolve().parents[2]
PNR = Path(os.environ.get('IFCN_CYCLIC_PNR', ROOT / 'build/ifcn_paper_cyclic_pnr'))
REFERENCE = os.environ.get('IFCN_REFERENCE_CYCLIC_PNR')

TEXT='''#mapping mode: sequential
#nodes info
0, d, output, (1,1);
1, inv, not, (1,0);
#paths info
#iteration_distance=1
(0,1): (1,1),(0,1),(0,0),(1,0);
#iteration_distance=0
(1,0): (1,0),(1,1);
'''
MANIFEST={'state_boundaries':[{'q_signal':'q','data_event':'d'}],'cut_dag':{'primary_inputs':[]}}
SPEC=(1,(),lambda q,i:1-q)
class IndependentAuditTests(unittest.TestCase):
    def test_truth_and_all_mutations(self):
        self.assertEqual(safe_audit(TEXT,MANIFEST,SPEC)['cases'],2)
        report=mutation_audit(TEXT,MANIFEST,SPEC)
        self.assertEqual(report['total'],4)
        self.assertEqual(report['detected'],4)
    def test_gate_fault_is_semantic_mismatch(self):
        report=safe_audit(TEXT.replace('inv, not','inv, wire'),MANIFEST,SPEC)
        self.assertEqual(report['status'],'fail');self.assertEqual(report['mismatches'],2)
    def test_disconnected_geometry_cannot_pass_boolean_audit(self):
        report=safe_audit(TEXT.replace('(0,0),(1,0)','(0,3),(1,0)'),MANIFEST,SPEC)
        self.assertEqual(report['status'],'rejected')
    def test_wrong_state_identity_is_rejected(self):
        self.assertEqual(safe_audit(TEXT,{'state_boundaries':[{'q_signal':'q','data_event':'x'}],'cut_dag':{'primary_inputs':[]}},SPEC)['status'],'rejected')
class RankedExportTests(unittest.TestCase):
    def test_batched_problems_equal_individual_exports(self):
        pnr=PNR
        with tempfile.TemporaryDirectory() as d:
            root=Path(d);cut=root/'cut.v';cut.write_text('module t(q,d);input q;output d;assign d=~q;endmodule\n')
            common=[str(pnr),str(cut),str(root/'layout.ifcn'),'--state','d:q','--defer-phase']
            batch=root/'batch.json';subprocess.run(common+['--clock-problem-out',str(batch),'--clock-problem-ranks','3'],check=True,capture_output=True,timeout=20)
            paths=list(root.glob('batch.json.rank-*.json'));self.assertGreaterEqual(len(paths),1)
            for path in paths:
                rank=path.name.split('rank-')[1].split('.')[0];single=root/f'single{rank}.json'
                subprocess.run(common+['--geometry-rank',rank,'--clock-problem-out',str(single)],check=True,capture_output=True,timeout=20)
                self.assertEqual(path.read_bytes(),single.read_bytes())

class SequentialOutputAliasFusionTests(unittest.TestCase):
    def test_sr_aliases_fuse_but_toggle_self_loop_falls_back(self):
        pnr=PNR
        self.assertTrue(pnr.exists(),pnr)
        with tempfile.TemporaryDirectory() as d:
            root=Path(d)
            sr=root/'sr.v'
            sr.write_text(
                'module sr(q0,q1,i0,i1,d0,d1);'
                'input q0,q1,i0,i1;output d0,d1;'
                'wire d0,d1,n0,n1;'
                'assign n0=q1&i0;assign d0=~n0;'
                'assign n1=q0&i1;assign d1=~n1;endmodule\n')
            toggle=root/'toggle.v'
            toggle.write_text(
                'module toggle(q,d);input q;output d;'
                'assign d=~q;endmodule\n')
            cases=(
                (sr,['--state','d0:q0','--state','d1:q1'],
                 {'i0','i1','n0','n1','d0','d1'},2),
                (toggle,['--state','d:q'],{'d','~q'},1),
            )
            for cut,states,expected_events,feedback_count in cases:
                problem=root/f'{cut.stem}.json'
                run=subprocess.run(
                    [str(pnr),str(cut),str(root/'layout.ifcn'),*states,
                     '--ii','4,8,12,16,20,24,28,32',
                     '--compaction-max-states','32','--compaction-seeds','2',
                     '--clock-problem-out',str(problem),'--defer-phase'],
                    capture_output=True,text=True,timeout=120)
                self.assertEqual(run.returncode,0,run.stderr)
                exported=json.loads(problem.read_text())
                self.assertEqual(set(exported['events']),expected_events)
                self.assertEqual(
                    sum(route['iteration_distance']==1
                        for route in exported['routes']),feedback_count)
            self.assertNotIn('~n0',json.loads((root/'sr.json').read_text())['events'])
            self.assertIn('~q',json.loads((root/'toggle.json').read_text())['events'])
            repeat=root/'sr-repeat.json'
            run=subprocess.run(
                [str(pnr),str(sr),str(root/'layout-repeat.ifcn'),
                 '--state','d0:q0','--state','d1:q1',
                 '--ii','4,8,12,16,20,24,28,32',
                 '--compaction-max-states','32','--compaction-seeds','2',
                 '--clock-problem-out',str(repeat),'--defer-phase'],
                capture_output=True,text=True,timeout=120)
            self.assertEqual(run.returncode,0,run.stderr)
            self.assertEqual((root/'sr.json').read_bytes(),repeat.read_bytes())

    def test_ambiguous_boundaries_and_incoming_q_edges_are_rejected(self):
        pnr=PNR
        with tempfile.TemporaryDirectory() as d:
            root=Path(d)
            overlap=root/'overlap.v'
            overlap.write_text(
                'module overlap(q0,q1,d0,d1);input q0,q1;'
                'output d0,d1;assign d0=~q0;assign d1=~q1;endmodule\n')
            q_sink=root/'q_sink.v'
            q_sink.write_text(
                'module q_sink(q0,q1,d0,d1,d2);input q0,q1;'
                'output d0,d1,d2;assign d0=q0&q1;'
                'assign d1=~q1;assign d2=~q1;endmodule\n')
            cases=(
                (overlap,['--state','d0:q0','--state','q0:q1'],
                 'also used as another state Q event'),
                (q_sink,['--state','d1:q0','--state','d2:d0'],
                 'incoming edge to Q pseudo input'),
            )
            for cut,states,message in cases:
                run=subprocess.run(
                    [str(pnr),str(cut),str(root/'layout.ifcn'),*states,
                     '--clock-problem-out',str(root/'problem.json'),
                     '--defer-phase'],capture_output=True,text=True,timeout=20)
                self.assertNotEqual(run.returncode,0)
                self.assertIn(message,run.stderr)

class ComponentAnchorTests(unittest.TestCase):
    def test_disconnected_banks_get_origins(self):
        with tempfile.TemporaryDirectory() as d:
            root=Path(d)
            for count in (1,2):
                cut=root/f'cut{count}.v';qs=[f'q{i}' for i in range(count)];ds=[f'd{i}' for i in range(count)]
                cut.write_text('module t('+','.join(qs+ds)+');input '+','.join(qs)+';output '+','.join(ds)+';'+''.join(f'assign d{i}=~q{i};' for i in range(count))+'endmodule\n')
                states=[x for i in range(count) for x in ['--state',f'd{i}:q{i}']]
                def export(binary, name):
                    problem = root / f'{name}{count}.json'
                    subprocess.run([str(binary), str(cut), str(root / 'out.ifcn'), *states,
                                    '--clock-problem-out', str(problem), '--defer-phase'],
                                   check=True, capture_output=True, timeout=20)
                    return json.loads(problem.read_text())

                current = export(PNR, 'current')
                self.assertEqual(len(current['anchors']), count)
                self.assertTrue(all(a['epoch'] == 0 for a in current['anchors']))
                if REFERENCE:
                    old = export(REFERENCE, 'reference')
                    if count == 1:
                        self.assertEqual(old, current)
                    else:
                        self.assertEqual(len(old['anchors']), 1)
                if count > 1:
                    run=subprocess.run([str(PNR),str(cut),str(root/'out.ifcn'),*states],capture_output=True,text=True,timeout=20)
                    self.assertEqual(run.returncode,0,run.stderr)
                    self.assertIn('paper_cyclic_pnr=success',run.stdout)

    def test_checker_supports_unary_identity_fanout(self):
        text=TEXT.replace('inv, not','inv, fanout')
        report=safe_audit(text,MANIFEST,(1,(),lambda q,i:q))
        self.assertEqual(report['status'],'pass')
        self.assertEqual(report['cases'],2)

if __name__=='__main__':unittest.main()
