# Sparse QCA template counter

The implementation counts the occupied layer sites implied by the
combinational iFCN 5×5 templates before optional I/O shortening. It uses
the gate types, original IDs, coordinates, endpoints and first directions.
It neither emits a device layout nor runs physical verification or
simulation. A result on a new layout is a structural count under this
model. It still needs separate gate-level validation.

## Interface

From the experiment root, use Python 3 and a C++17 compiler. The wrapper
builds the shared library on first use. The count is single-threaded.

```python
from mapper import count, detail

cells = count(meta, xy, edges, axes, crossings)
parts = detail(meta, xy, edges, axes, crossings)
```

Use zero-based indices into `xy` and `meta["types"]`. Supply first-axis bits
per edge, 0 for right and 1 for down. The numeric pairs from `meta["ids"]`
determine native route priority. If IDs are absent, indices serve as IDs.
An optional crossing count is checked against an independent sweep.
Passing `None` derives it directly.

Scope is strictly increasing x and y along each edge, a single bend, separate
launch and arrival ports, and no shared trunks. Each bend and node has a
unique tile, collinear interiors do not overlap, and no node or bend lies
inside another segment. The code rejects violations of those geometry
requirements. Supported nodes are input, output, wire, fanout, AND, OR and
NOT. Three-input majorities, straight-only edges, feedback, arbitrary paths,
shifted wires and contraction of boundary tiles are outside this model.
Coordinates and IDs are signed 32-bit integers. Totals are signed 64-bit.

## Derivation

Let L be the total wire length in tile units, m the edge count, C the number
of strict crossings, and T the sum of all node-template sizes. A route of
length l contains l−1 interior tiles, including its bend. Each contributes
five sites. The nominal input boundary of a two-output inverter is omitted
by the native mapper and is already excluded by counting only interior tiles.

| Template | Sites |
|---|---:|
| Input, output, wire, fanout | 1 + 2 per incident port |
| AND, OR | 9 |
| Terminal inverter | 7 |
| Inverter, one collinear or perpendicular output | 8 or 4 |
| Inverter, two outputs | 10 |

Under these geometry assumptions the native crossover consists of two
centered straight segments. The lower numeric route priority is lifted.
An adjoining straight lifted segment contains both of its nearest two sites,
so the native guard for an isolated end leaves this priority unchanged.
Each continuous lifted run adds two extra layers at each end, four sites
total. A run of k crossings has k−1 adjoining pairs. Let Jx and Jy count
joins along the two axes. The site count is

```text
T + 5 (L − m) + 4 (C − Jx − Jy).
```

To obtain Jx, intersect vertical intervals on columns x and x+1. Every
overlap is a candidate join. A horizontal segment contributes exactly
when both columns lie strictly inside its extent, its row lies strictly
inside the overlap, and its priority precedes both vertical segments.
Jy exchanges axes. Each column contains disjoint intervals, so the
two ordered lists generate only linearly many overlap events. Divide and
conquer on priority, then sweep x with a Fenwick tree of active rows.
Complexity is O((n+m) log²(n+m)) time and O(n+m) memory independent of
layout area, route length, and explicit crossing count. The independent
geometric crossing sweep requires O(m log m) time.

## Reproduction

From the experiment root run

```sh
python3 mapper/verify.py PATH_TO_EARLIER_RAW_RUN
python3 mapper/stress.py
python3 mapper/giant.py results/too_large/*.layout
/usr/bin/time -f 'elapsed_s=%e rss_kib=%M' python3 mapper/giant.py results/hyp/62.layout
```

The reference is `src/mapping/mapping.cpp` in the local iFCN tree,
particularly `node_mapping`, `mapRoutes`, `crossline_mapping` and
`collectPhysicalRoutes`. The command-line helper sorts routes by ID in
`src/mapping/ifcn_mapping_metrics.cpp`. Set IFCN_ROOT for another build.

* `verified.csv` and `verified.json` compare the original export headers
  and their corresponding ok.json records. The verifier recovers node
  coordinates, endpoints and first directions from each raw file and checks
  edge order against the seed. All 1,278 exports across 213 cases matched
  wire length, crossing count and site count. These include 186 exports
  for 31 cut cases. Cuts do not validate complete sequential circuits.
* `stress.json` records 176 synthetic tests compared directly with
  `ifcn_mapping_metrics --no-io-contraction`. These cover all 120 source
  priorities of a 2×3 crossing patch, continuous and interrupted crossings,
  mixed priority and inverter cases. Seven malformed layouts were rejected.
  A sparse edge with 8,500,000,001 sites was checked by arithmetic only.
