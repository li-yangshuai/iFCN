from pathlib import Path
import hashlib, json, csv, zlib, base64, numpy as np

here = Path(__file__).resolve().parent
D = here.parent / "results" / "hyp"
I = here.parent / "inputs" / "hyp"
row = next(
    r
    for r in csv.DictReader((D / "selected.csv").open())
    if r["device"] == "gpu" and r["objective"] == "area"
)
out = D / (row["id"] + ".layout")
meta = json.loads((I / "meta.json").read_text())
n, m = meta["n"], meta["m"]
raw = np.fromstring(out.read_bytes(), dtype=np.uint32, sep=" ")
seed = np.fromstring((I / "seed.txt").read_bytes(), dtype=np.uint32, sep=" ")
x, y = raw[: 2 * n].reshape(-1, 2).T
axes = raw[2 * n :]
u, v, _ = seed[3 + 2 * n :].reshape(-1, 3).T
assert (
    len(axes) == len(u) == m
    and axes.max() <= 1
    and x.max() + 1 == int(row["width"])
    and y.max() + 1 == int(row["height"])
)
assert int((x[v] - x[u] + y[v] - y[u]).sum()) == int(row["wire_length"])
t = sorted(set(meta["types"]))
types = np.array([t.index(a) for a in meta["types"]], np.uint8)
for j in meta["outputs"]:
    types[j] |= 128
idx = np.array(meta["ids"], np.uint32)
assert len(idx) == n
data = (
    b"".join(a.astype("<u4", copy=False).tobytes() for a in [x, y, u, v | (axes << 31), idx])
    + types.tobytes()
)
payload = base64.b64encode(zlib.compress(data, 4)).decode()
info = {
    **row,
    "n": n,
    "m": m,
    "kinds": t,
    "sha": hashlib.sha256(out.read_bytes()).hexdigest(),
    "source": meta["source_sha256"],
}
print(info, len(payload), flush=True)
if (here / "template.html").exists():
    html = (
        (here / "template.html")
        .read_text()
        .replace("%%INFO%%", json.dumps(info))
        .replace("%%DATA%%", payload)
    )
    (here / "hyp.html").write_text(html)
