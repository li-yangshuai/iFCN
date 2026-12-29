"""Extract a full gate layout by benchmark name and objective. Requires Python 3.11+."""
import argparse, csv, hashlib, tempfile
from pathlib import Path
from zipfile import ZipFile
from check import restore

base = Path(__file__).resolve().parent
ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument('case', help='Suite and stem, e.g. EPFL/hyp or ISCAS85/c17')
ap.add_argument('objective', choices=['area','cross','balance'])
ap.add_argument('destination',type=Path,help='Choose .route for compact, .ifcn for explicit paths')
ap.add_argument('--method', choices=['recommended','reference4','hybrid64'],default='recommended')
ap.add_argument('--max-points',type=int,default=5000000)
args=ap.parse_args()
output=args.destination
if output.exists() or output.suffix not in ('.route','.ifcn'):
    ap.error('Choose a fresh .route or .ifcn path')
def match():
    recommended=args.method=='recommended'
    with (base/('recommended.csv' if recommended else 'layouts.csv')).open(encoding='utf-8-sig') as f:
        for row in csv.DictReader(f):
            if row['case']==args.case and row['objective']==args.objective and (recommended or row['method']==args.method):
                return row
    ap.error('No matching result. Use --method hybrid64 or reference4 for a cut sample.')
row=match()
name=row.get('route') or row['archive_path']
if row.get('origin')=='previous':
    archives=[base.parent/'ifcn_cuda_all_benchmarks'/'layouts.zip']
else:
    archives=sorted((base/'archives').glob('*.zip'))
for archive in archives:
    with ZipFile(archive) as z:
        if name not in z.namelist():continue
        body=z.read(name)
        if hashlib.sha256(body).hexdigest()!=row['route_sha256']:
            raise ValueError('Route SHA-256 mismatch')
        output.parent.mkdir(parents=True,exist_ok=True)
        if output.suffix=='.route':
            with output.open('xb') as f:f.write(body)
        else:
            with tempfile.TemporaryDirectory() as wd:
                p=Path(wd)/'layout.route'
                p.write_bytes(body)
                restore(p,output,args.max_points)
        print(archive.name,name,output)
        break
else:raise FileNotFoundError(name)
