"""Independent geometry checks and paired summary. No per-tile data structures."""

import bisect, collections


def check_lines(lines, sites):
    # Every endpoint is a node or bend. Any endpoint on a different
    # segment's open interior is an illegal gate/bend contact.
    blocked = collections.defaultdict(list)
    for a, b in sites:
        blocked[a].append(b)
    for coords in blocked.values():
        coords.sort()
    end = {}
    for fixed, l, r in sorted(lines):
        assert l < r and end.get(fixed, -1) <= l, ("collinear collision", fixed, l, r)
        end[fixed] = r
        coords = blocked[fixed]
        assert bisect.bisect_right(coords, l) == bisect.bisect_left(coords, r), (
            "blocked",
            fixed,
            l,
            r,
        )


def sweep(horizontal, vertical, height):
    # Sweep left-to-right. Remove closed ends, query open vertical spans,
    # then add new horizontal starts. Fenwick tree indexes active rows.
    events = [(r, 0, y, 0) for y, l, r in horizontal]
    events.extend((x, 1, a, b) for x, a, b in vertical)
    events.extend((l, 2, y, 0) for y, l, r in horizontal)
    bit = [0] * (height + 1)

    def prefix(idx):
        count = 0
        while idx:
            count += bit[idx]
            idx -= idx & -idx
        return count

    total = 0
    for x, op, y, b in sorted(events):
        if op == 1:
            total += prefix(b) - prefix(y + 1)
        else:
            i = y + 1
            while i <= height:
                bit[i] += op - 1
                i += i & -i
    assert prefix(height) == 0
    return total


def geometry(meta, xy, edges, axes):
    n, m, p = meta["n"], meta["m"], meta["inputs"]
    assert len(xy) == n == len(set(xy)) and len(edges) == m == len(set(edges)) == len(axes)
    assert min(x for x, y in xy) == min(y for x, y in xy) == 0
    assert len({sum(coord) for coord in xy[:p]}) == 1
    assert meta["outputs"] and all(0 <= v < n for v in meta["outputs"])
    assert set(v for u, v in edges) == set(range(p, n))
    w, h = max(x for x, y in xy) + 1, max(y for x, y in xy) + 1
    occupied = set(xy)
    ports = set()
    hl = []
    vl = []
    L = 0
    for (u, v), d in zip(edges, axes, strict=True):
        assert 0 <= u < n and p <= v < n and d in (0, 1)
        x, y = xy[u]
        a, b = xy[v]
        assert x < a and y < b
        for port in [("out", u, d), ("in", v, 1 - d)]:
            assert port not in ports
            ports.add(port)
        if meta["types"][u].lower() in ("and", "or", "maj", "majority"):
            assert ("out", u, 1 - d) not in ports
        bend = (a, y) if d == 0 else (x, b)
        assert bend not in occupied
        occupied.add(bend)
        hl.append((bend[1], x, a))
        vl.append((bend[0], y, b))
        L += a - x + b - y
    check_lines(hl, ((y, x) for x, y in occupied))
    check_lines(vl, occupied)
    C = sweep(hl, vl, h)
    cp = 1 + max(sum(xy[v]) for v in meta["outputs"]) - sum(xy[0])
    return dict(width=w, height=h, area=w * h, crossings=C, wire_length=L, critical_path=cp)
