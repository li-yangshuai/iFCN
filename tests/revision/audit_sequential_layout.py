#!/usr/bin/env python3
"""Independent post-route sampled-state Boolean audit; NOT cell dynamics.

Reads gate functions, edges and iteration distances from the exported IFCN,
not from SeqIR. State/input identity is supplied by the frontend manifest.
Geometry checks cover every exported path, its terminal identity and adjacency.
"""
import argparse, copy, hashlib, importlib.util, itertools, json, re
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]

def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

def parse_layout(text):
    nodes, routes, distance = {}, [], None
    for line in text.splitlines():
        match = re.fullmatch(r'\s*(\d+),\s*([^,]+),\s*([^,]+),\s*\((-?\d+),(-?\d+)\);', line)
        if match:
            identifier, name, kind, x, y = match.groups()
            nodes[int(identifier)] = dict(name=name.strip(),kind=kind.strip().lower(),xy=(int(x),int(y)))
        match = re.fullmatch(r'#iteration_distance=(\d+)',line.strip())
        if match:
            distance = int(match[1])
        match = re.fullmatch(r'\((\d+),(\d+)\):\s*(.*);', line.strip())
        if match and '(' in match[3]:
            if distance is None:
                raise ValueError('route missing iteration-distance annotation')
            coordinates = [tuple(map(int,p)) for p in re.findall(r'\((-?\d+),(-?\d+)\)',match[3])]
            routes.append(dict(source=int(match[1]),sink=int(match[2]),distance=distance,path=coordinates))
            distance = None
    if not nodes or not routes:
        raise ValueError('empty layout')
    return nodes,routes

def audit(text, manifest, specification):
    nodes,routes = parse_layout(text)
    width,input_names,reference = specification
    by_name = {v['name']:k for k,v in nodes.items()}
    if len(by_name)!=len(nodes):
        raise ValueError('duplicate node name')
    boundaries = manifest['state_boundaries']
    state_ids = {}
    for item in boundaries:
        signal=item['q_signal']
        bit=int(re.search(r'\[(\d+)\]',signal)[1]) if '[' in signal else 0
        state_ids[by_name[item['data_event']]]=bit
    if sorted(state_ids.values()) != list(range(width)):
        raise ValueError('state identity mismatch')
    primary = {by_name[p['event']]: p['signal'] for p in manifest['cut_dag']['primary_inputs']}
    if set(primary.values())!=set(input_names):
        raise ValueError('primary-input identity mismatch')
    incoming={n:[] for n in nodes}
    seen=set()
    for route in routes:
        source,sink=route['source'],route['sink']
        if (source,sink) in seen:
            raise ValueError('duplicate route')
        seen.add((source,sink))
        if source not in nodes or sink not in nodes:
            raise ValueError('unknown terminal')
        path=route['path']
        if len(path)<2 or path[0]!=nodes[source]['xy'] or path[-1]!=nodes[sink]['xy']:
            raise ValueError('route endpoint mismatch')
        if any(abs(a[0]-b[0])+abs(a[1]-b[1])!=1 for a,b in zip(path,path[1:])):
            raise ValueError('non-adjacent path coordinates')
        if route['distance'] not in (0,1):
            raise ValueError('unsupported iteration distance')
        if route['distance']==1 and source not in state_ids:
            raise ValueError('feedback source is not a named state boundary')
        incoming[sink].append(route)
    arities={'input':0,'output':1,'wire':1,'buf':1,'fanout':1,'not':1,'and':2,'or':2,'xor':2,'maj':3,'majority':3,'const0':0,'const1':0}
    for identifier,node in nodes.items():
        if node['kind'] not in arities or len(incoming[identifier])!=arities[node['kind']]:
            raise ValueError(f"unsupported gate/arity: {node}")
    pending=set(nodes)-set(primary)
    order=[]
    ready=set(primary)
    while pending:
        selected=sorted(n for n in pending if all(r['distance']==1 or r['source'] in ready for r in incoming[n]))
        if not selected:
            raise ValueError('cycle in distance-zero graph')
        order.extend(selected);ready.update(selected);pending.difference_update(selected)
    cases=0; mismatches=[];truth=hashlib.sha256()
    for state in range(1<<width):
        for bits in itertools.product((0,1),repeat=len(input_names)):
            inputs=dict(zip(input_names,bits));values={node:inputs[name] for node,name in primary.items()}
            for node in order:
                args=[((state>>state_ids[r['source']])&1) if r['distance']==1 else values[r['source']] for r in incoming[node]]
                kind=nodes[node]['kind']
                if kind in ('output','wire','buf','fanout'): value=args[0]
                elif kind=='not': value=1-args[0]
                elif kind=='and':value=args[0]&args[1]
                elif kind=='or':value=args[0]|args[1]
                elif kind=='xor':value=args[0]^args[1]
                elif kind in ('maj','majority'):value=int(sum(args)>=2)
                elif kind=='const0':value=0
                elif kind=='const1':value=1
                else: raise ValueError(f'unbound input {node}')
                values[node]=value
            observed=sum(values[node]<<bit for node,bit in state_ids.items())
            expected=reference(state,inputs)
            truth.update(f'{state},{bits},{observed}\n'.encode())
            cases+=1
            if observed!=expected:
                mismatches.append(dict(state=state,inputs=inputs,expected=expected,observed=observed))
    return dict(status='pass' if not mismatches else 'fail',cases=cases,mismatches=len(mismatches),examples=mismatches[:8],nodes=len(nodes),routes=len(routes),feedback_routes=sum(r['distance']==1 for r in routes),truth_sha256=truth.hexdigest(),scope='post-route sampled-state gate semantics and path connectivity; not QCA cell dynamics')

def safe_audit(text,manifest,spec):
    try:return audit(text,manifest,spec)
    except Exception as exc:return dict(status='rejected',reason=str(exc),cases=0)

def mutation_audit(text,manifest,spec):
    mutations=[]
    # Every binary AND/OR and NOT gate is mutated independently.
    for match in re.finditer(r'(?m)^(\d+),\s*([^,]+),\s*(and|or|not),',text):
        kind=match[3];replacement={'and':'or','or':'and','not':'wire'}[kind]
        changed=text[:match.start(3)]+replacement+text[match.end(3):]
        report=safe_audit(changed,manifest,spec)
        mutations.append(dict(kind='gate_function',node=int(match[1]),from_kind=kind,to_kind=replacement,status=report['status'],mismatches=report.get('mismatches',0)))
    # Remove each complete physical path independently.
    for match in re.finditer(r'(?m)^#iteration_distance=\d+\n\(\d+,\d+\):[^\n]+\n?',text):
        changed=text[:match.start()]+text[match.end():]
        report=safe_audit(changed,manifest,spec)
        mutations.append(dict(kind='missing_route',status=report['status'],reason=report.get('reason','')))
    # Flip every feedback distance from one to zero independently.
    for match in re.finditer(r'(?m)^#iteration_distance=1$',text):
        changed=text[:match.start()]+match[0].replace('=1','=0')+text[match.end():]
        report=safe_audit(changed,manifest,spec)
        mutations.append(dict(kind='feedback_distance',status=report['status'],mismatches=report.get('mismatches',0),reason=report.get('reason','')))
    return dict(total=len(mutations),detected=sum(m['status']!='pass' for m in mutations),undetected=sum(m['status']=='pass' for m in mutations),mutations=mutations)

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('layout',type=Path);parser.add_argument('manifest',type=Path);parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    source=ROOT/'tests/benchmarks/run_sequential_rtl_experiments.py'
    spec=importlib.util.spec_from_file_location('native_runner',source);runner=importlib.util.module_from_spec(spec);spec.loader.exec_module(runner)
    manifest=json.loads(args.manifest.read_text());reference=runner.reference_functions()[manifest['source_module']]
    text=args.layout.read_text();report=safe_audit(text,manifest,reference)
    report.update(layout_sha256=digest(args.layout),manifest_sha256=digest(args.manifest),audit_sha256=digest(__file__))
    report['fault_injection']=mutation_audit(text,manifest,reference)
    args.output.parent.mkdir(parents=True,exist_ok=True);args.output.write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps({k:v for k,v in report.items() if k not in ('fault_injection','examples')}))
    raise SystemExit(0 if report['status']=='pass' else 1)
