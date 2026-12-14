#!/usr/bin/env python3
"""Reproducible, post-route-audited physical-feedback benchmark revision."""
import argparse, json, platform, subprocess, sys, time
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(Path(__file__).parent))
from audit_sequential_layout import safe_audit,mutation_audit,digest
sys.path.insert(0, str(ROOT / 'tests/benchmarks'))
import run_sequential_rtl_experiments as native
from benchmark_markdown import table
ORIGINAL_REFERENCE=native.reference_functions

def references():
    result=ORIGINAL_REFERENCE()
    for width in (2,4,6,8):
        result[f'johnson{width}_revision']=(width,(),lambda q,i,w=width:((q<<1)&((1<<w)-1)) | (1-((q>>(w-1))&1)))
    for width in (2,4,8):
        result[f'ring{width}_revision']=(width,(),lambda q,i,w=width:((q<<1)&((1<<w)-1)) | ((q>>(w-1))&1))
        result[f'togglebank{width}_revision']=(width,(),lambda q,i,w=width:q^((1<<w)-1))
    return result
native.reference_functions=references

def input_paths():
    baseline = ROOT / 'benchmarks/SEQUENTIAL/rtl_v'
    scaling = ROOT / 'benchmarks/SEQUENTIAL/scaling'
    paths = [p for p in baseline.glob('*.v') if p.stem in ORIGINAL_REFERENCE()]
    paths.extend(scaling / f'{name}.v' for name in references() if name not in ORIGINAL_REFERENCE())
    return sorted(paths, key=lambda p: p.stem)

def run(rtl,out,args,env):
    out.mkdir(parents=True,exist_ok=True);module=native.module_name(rtl)
    record=dict(design=module,rtl=str(rtl.relative_to(ROOT)),rtl_sha256=digest(rtl),mode=args.mode,stages=[],status='started')
    def stage(name,cmd,directory=out,timeout=args.timeout):
        directory.mkdir(parents=True,exist_ok=True)
        s=native.run_stage(name,cmd,directory,env,timeout)
        record['stages'].append(s);return s
    source=out/'yosys.json';script=out/'synthesis.ys'
    script.write_text(native.yosys_script(rtl,module,source).replace('abc -g AND,OR',f'abc -g {args.basis}'))
    if stage('synthesis',[str(args.yosys),'-s',str(script)])['status']!='success':record['status']='synthesis_failed';return record
    seq=out/'seqir.json';cut=out/'cut.v';state=out/'state.json'
    if stage('conversion',[sys.executable,str(ROOT/'src/layout/python/ifcn/sequential/yosys_json_to_seqir.py'),str(source),'-o',str(seq),'--top',module,'--legacy-cut-verilog',str(cut),'--state-manifest',str(state),'--compact-legacy-names'])['status']!='success':record['status']='conversion_failed';return record
    seqir=json.loads(seq.read_text());manifest=json.loads(state.read_text())
    record.update(state_bits=len(seqir['registers']),comb_nodes=len(seqir['combinational_nodes']),transition=native.verify_transition_relation(module,seqir))
    if record['transition']['status']!='pass':record['status']='semantic_mismatch';return record
    layout=out/'layout.ifcn';problem=out/'clock_problem.json';solution=out/'solution.tsv'
    command=[str(args.pnr),str(cut),str(layout)]
    for boundary in manifest['ifcn_sequential_pnr']['state_arguments']:command+=['--state',boundary]
    command+=['--ii',args.ii,'--spacing',str(args.spacing),'--route-search-cost',str(args.route_cost),'--compaction-max-states','256','--compaction-seeds',('0' if args.mode=='raw' else '16')]
    geometry=stage('geometry',command+['--clock-problem-out',str(problem),'--clock-problem-ranks',str(args.ranks),'--defer-phase'])
    if geometry['status']!='success':record['status']=geometry['status'];return record
    record['geometry_candidates']=native.parse_geometry_candidate_count((ROOT/geometry['stdout']).read_text())
    record['attempts']=[];selected=None;started=time.monotonic()
    for rank in range(min(args.ranks,record['geometry_candidates'])):
        if rank and time.monotonic()-started>args.ladder:record['status']='clock_budget';break
        ranked=Path(str(problem)+f'.rank-{rank}.json');summary=out/f'z3_rank_{rank}.json'
        solved=stage(f'z3_rank_{rank}',[sys.executable,str(ROOT/'src/layout/python/ifcn/sequential/solve_global_clock_z3.py'),str(ranked),str(solution),'--summary',str(summary),'--z3-root',str(args.z3_root),'--timeout-ms',str(args.z3_timeout)],timeout=max(args.timeout,args.z3_timeout/1000+5))
        attempt=dict(rank=rank,status=solved['status'],seconds=solved['duration_seconds'])
        if summary.exists():attempt['summary']=json.loads(summary.read_text())
        record['attempts'].append(attempt)
        if solved['status']=='success':selected=rank;break
        if solved['status'] not in ('unknown','unsat','limit','timeout'):record['status']=solved['status'];return record
    record['selected_rank']=selected
    if selected is None:
        if record['status']=='started':record['status']='clock_unresolved' if any(a['status']!='unsat' for a in record['attempts']) or len(record['attempts'])<record['geometry_candidates'] else 'all_candidates_unsat'
        return record
    final=stage('finalize',command+['--geometry-rank',str(selected),'--phase-solution',str(solution)])
    record['status']=final['status']
    if final['status']!='success':return record
    record.update(metrics=json.loads(Path(str(layout)+'.json').read_text()),layout=native.report_path(layout),layout_sha256=digest(layout))
    text=layout.read_text();record['postroute_audit']=safe_audit(text,manifest,references()[module]);record['fault_injection']=mutation_audit(text,manifest,references()[module])
    if record['postroute_audit']['status']!='pass':record['status']='postroute_audit_failed'
    return record

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--output',type=Path,required=True);p.add_argument('--mode',choices=['raw','compact'],default='compact');p.add_argument('--design',action='append',default=[]);p.add_argument('--timeout',type=float,default=60);p.add_argument('--z3-timeout',type=int,default=5000);p.add_argument('--ranks',type=int,default=64);p.add_argument('--ladder',type=float,default=60);p.add_argument('--ii',default='4,8,12,16,20,24');p.add_argument('--spacing',type=int,default=2);p.add_argument('--route-cost',type=float,default=80);p.add_argument('--pnr',type=Path,default=native.DEFAULT_CYCLIC_PNR);p.add_argument('--yosys',type=Path,default=native.DEFAULT_YOSYS);p.add_argument('--z3-root',type=Path,default=native.DEFAULT_Z3_ROOT);p.add_argument('--resume',action='store_true');p.add_argument('--basis',choices=['AND,OR','AND','OR'],default='AND,OR');args=p.parse_args();args.output=args.output.resolve();args.output.mkdir(parents=True,exist_ok=True)
    env=native.local_yosys_environment(args.yosys)
    all_paths=input_paths()
    if args.design:all_paths=[path for path in all_paths if path.stem in args.design]
    command_line=[sys.executable,*sys.argv]
    environment=dict(platform=platform.platform(),python=platform.python_version(),cpu=next((l.split(':',1)[1].strip() for l in Path('/proc/cpuinfo').read_text().splitlines() if l.startswith('model name')),''),git_commit=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip(),pnr_sha256=digest(args.pnr),runner_sha256=digest(__file__),audit_sha256=digest(ROOT/'tests/revision/audit_sequential_layout.py'),yosys=subprocess.check_output([str(args.yosys),'-V'],env=env,text=True).strip())
    records=[]
    for rtl in all_paths:
        target=args.output/rtl.stem/'result.json'
        if args.resume and target.exists():records.append(json.loads(target.read_text()));continue
        print(rtl.stem,flush=True);start=time.monotonic()
        try:record=run(rtl,args.output/rtl.stem,args,env)
        except Exception as exc:record=dict(design=rtl.stem,status='runner_error',error=str(exc))
        record['wall_seconds']=time.monotonic()-start
        record['stage_seconds']=sum(s['duration_seconds'] for s in record.get('stages',[]))
        record['runtime_components']={k:sum(s['duration_seconds'] for s in record.get('stages',[]) if s['name'].startswith(prefix)) for k,prefix in [('frontend','s'),('conversion','conversion'),('geometry','geometry'),('solver','z3_'),('finalize','finalize')]}
        target.parent.mkdir(parents=True,exist_ok=True);target.write_text(json.dumps(record,indent=2)+'\n');records.append(record)
        summary=dict(schema='ifcn.revision-suite.v1',command=command_line,environment=environment,configuration={k:str(v) if isinstance(v,Path) else v for k,v in vars(args).items()},records=records)
        (args.output/'summary.json').write_text(json.dumps(summary,indent=2)+'\n')
        print(record['status'],round(record['wall_seconds'],3),flush=True)
    rows = []
    for record in records:
        metrics = record.get("metrics", {})
        rows.append((record["design"], record["status"], metrics.get("nodes"),
                     metrics.get("initiation_interval"), metrics.get("bbox_area"),
                     metrics.get("mapped_qca_cells"), record.get("wall_seconds")))
    native.atomic_text(args.output / "README.md", table(
        "Feedback routing", ("Circuit", "Status", "Nodes", "II", "Tiles", "Cells", "Time (s)"), rows))
    print(f"done {len(records)} cases; {sum(r['status']=='success' for r in records)} successful",flush=True)
if __name__=='__main__':main()
