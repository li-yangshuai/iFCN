"""Repeat the 2048-lane digital experiments with the archived MolFCN designs.

Adapted from inspect_layout.py, replay.py and temporal_mapping._transfer_cost.
Single-pass files have physical switch settings for both placements. Multipass
files have partition logic and program bindings only. No board captures or
external tools are used. Batch size affects traffic, not the test vectors.
"""

from collections import Counter
from functools import cache
import gzip
import json
from operator import and_, or_, xor
from pathlib import Path
from random import Random
import re

from .pnr_rtl import input_column


_ISCAS = "c432 c499 c880 c1355 c1908 c2670 c3540 c5315 c6288 c7552".split()
_EPFL = "adder arbiter bar cavlc ctrl dec i2c int2float priority router".split()
_MULTI = "sin sqrt div hyp log2 max multiplier square voter".split()
_DATA = Path(__file__).resolve().with_name("experiments")
FRAMES, SEED = 4096, 20261213
OPS = {"&": and_, "|": or_, "^": xor}
ROWS, SITES, STAGES = 74, 512, 11
LANES = 4 * SITES
STRIDES = tuple(LANES >> (k + 1) for k in range(STAGES))
# Each of the first ten switches takes 8 cycles plus one for its incoming
# link. All used links into switch 11 must take 32 cycles. A LUT and its
# input link add 18 cycles. Egress instead has one link to the output.
NETWORK = 10 * (8 + 1) + 8 + 32
READ = ROWS * (NETWORK + 18) + NETWORK + 1
PADDED = frozenset(i for i in range(SITES)
                   if (i & 0x155).bit_count() % 2 == (i & 0x0AA).bit_count() % 2 == 0)
IMAGE = (ROWS + 1) * STAGES * LANES + 4 * ROWS * SITES


def cases():
    """The first 20 benchmarks fit a single pass. The last nine need multiple passes."""
    return _ISCAS + _EPFL + _MULTI


def require(condition, message):
    if not condition:
        raise ValueError(message)


def unique_keys(pairs):
    result = dict(pairs)
    require(len(result) == len(pairs), "duplicate JSON key")
    return result


def named(value):
    return isinstance(value, str) and bool(value) and value.isprintable()


@cache
def crossing_masks():
    """A pair crosses if its order differs between adjacent switch columns.

    The two ports on the switch with low lane i are ordered i, i+stride.
    For each lane, XOR the two sets of ports preceding it to find the
    inverted pairs. Only active, distinct signals are subsequently counted.
    """
    orders = []
    for step in STRIDES:
        before = [0] * LANES
        seen = 0
        for low in range(LANES):
            if low & step:
                continue
            for lane in (low, low + step):
                before[lane] = seen
                seen |= 1 << lane
        orders.append(before)
    return [[a ^ b for a, b in zip(left, right)] for left, right in zip(orders, orders[1:])]


def demands(luts, outputs):
    """Both physical copies of A are routed whenever A is bound."""
    pins = dict(enumerate(outputs.values()))
    for site, _, _, a, b, _ in luts:
        if a is not None:
            pins[4 * site] = pins[4 * site + 1] = a
        if b is not None:
            pins[4 * site + 2] = b
    return pins


def trace(row, planes, loads):
    """Work backwards from sinks, merging broadcasts at their driving port."""
    used = crossings = 0
    masks = crossing_masks()
    for k in reversed(range(STAGES)):
        step, plane = STRIDES[k], planes[k]
        incoming, by_net, devices = {}, {}, set()
        seen = 0
        for lane, net in loads.items():
            low = lane & ~step
            devices.add(low)
            source = low + step * ((plane >> lane) & 1)
            if incoming.setdefault(source, net) != net:
                raise ValueError(f"row {row}, stage {k+1}, input {source} carries conflicting signals")
            if k == STAGES - 1:
                if row < ROWS and source % 4 in (0, 3) and source // 4 not in PADDED:
                    raise ValueError(f"row {row}, lane {source} uses an unpadded 16-cycle link")
            else:
                same = by_net.get(net, 0)
                crossings += (masks[k][lane] & (seen ^ same)).bit_count()
                by_net[net] = same | (1 << lane)
                seen |= 1 << lane
        used += len(devices)
        loads = incoming
    return loads, used, crossings


def check_luts(row, luts, defined, counts):
    sites = {}
    for site, role, net, a, b, truth in luts:
        where = f"row {row}, site {site}"
        require(type(site) is int and 0 <= site < SITES and site not in sites, f"{where}: invalid or occupied")
        require(named(net) and all(pin is None or named(pin) for pin in (a, b)), f"{where}: invalid net")
        require(type(truth) is int and 0 <= truth < 16, f"{where}: invalid INIT")
        require(a is not None or not ((truth ^ (truth >> 1)) & 5), f"{where}: A is disconnected")
        require(b is not None or not ((truth ^ (truth >> 2)) & 3), f"{where}: B is disconnected")
        if role == "logic":
            require(net not in defined, f"{where}: multiple drivers for {net}")
            defined.add(net)
        elif role == "relay":
            require((net == a and truth == 10) or (net == b and truth == 12), f"{where}: invalid relay")
        else:
            require(role == "constant" and (net, truth) in (("0", 0), ("1", 15)), f"{where}: invalid LUT")
        counts[role + "_luts"] += 1
        sites[site] = net
    return sites


def audit(doc):
    inputs, outputs, rows = doc["inputs"], doc["outputs"], doc["rows"]
    require(named(doc["name"]), "invalid circuit name")
    require(isinstance(inputs, list) and len(inputs) <= LANES and all(map(named, inputs))
            and len(set(inputs)) == len(inputs), "invalid or duplicate input pins")
    require(isinstance(outputs, dict) and 0 < len(outputs) <= LANES and all(map(named, outputs))
            and all(map(named, outputs.values())), "invalid output pins")
    require(len(rows) == ROWS + 1 and not rows[-1]["luts"], "expected 74 LUT rows and one egress network")
    drivers, defined = dict(enumerate(inputs)), set(inputs)
    counts = Counter(read_cycle=READ, logic_luts=0, relay_luts=0, constant_luts=0)
    stats = []
    for r, row in enumerate(rows):
        require(len(row["switches"]) == STAGES and
                all(re.fullmatch(r"[0-9a-fA-F]{512}", p) for p in row["switches"]),
                f"row {r}: expected 11 switch planes of 2,048 bits")
        planes = [int(hexword, 16) for hexword in row["switches"]]
        sites = check_luts(r, row["luts"], defined, counts)
        loads = demands(row["luts"], outputs if r == ROWS else {})
        prior, used, crossings = trace(r, planes, loads)
        for lane, net in prior.items():
            if drivers.get(lane) != net:
                raise ValueError(f"row {r}, lane {lane}: expected {net}, found {drivers.get(lane)}")
        stats.append(dict(switches=used, crossings=crossings))
        counts["used_switches"] += used
        counts["stage_link_crossings"] += crossings
        drivers = sites
    for key, value in counts.items():
        recorded = doc["metrics"].get(key)
        require(type(recorded) is int and recorded == value, f"{key}: recorded {recorded}, decoded {value}")
    return counts, stats


def reference(record, inputs, mask):
    """Evaluate the original scalar RTL independently of mapped LUTs.

    The archived reference is the topologically ordered sequence of binary
    assign operations in the benchmark. Wire aliases are inlined. ID 0 is
    false, then come the inputs and the result of each operation. A negative
    ID denotes the complement of its bitwise inverse. ISCAS85 numeric names
    were normalized to iscas_n<number> before checking the RTL SHA-256.
    """
    graph = record["reference"]
    values = [0, *inputs.values()]
    # Keep only live vectors. The largest reference (hyp) has 214,335 gates.
    remaining = [0] * (len(values) + len(graph["gates"]))
    for _, a, b in graph["gates"]:
        remaining[a if a >= 0 else ~a] += 1
        remaining[b if b >= 0 else ~b] += 1
    for out in graph["outputs"]:
        remaining[out if out >= 0 else ~out] += 1

    def read(pin):
        index = pin if pin >= 0 else ~pin
        value = values[index]
        remaining[index] -= 1
        if not remaining[index]:
            values[index] = None
        return value if pin >= 0 else value ^ mask

    for op, a, b in graph["gates"]:
        values.append(OPS[op](read(a), read(b)))
    return {p: read(pin) for p, pin in zip(record["outputs"], graph["outputs"], strict=True)}


def lookup(a, b, truth, mask):
    # INIT bit (a + 2*b) selects the output.
    branches = (0, a ^ mask, a, mask)
    return (branches[truth & 3] & ~b) | (branches[truth >> 2] & b)


def single(record, method, inputs, mask):
    """Trace a destination backwards through all eleven actual switch planes."""
    drivers = dict(enumerate(inputs[k] for k in record["inputs"]))
    rows = record[method]["rows"]
    require(len(rows) == ROWS + 1, "incomplete row list")
    for r, row in enumerate(rows):
        planes = [int(s, 16) for s in row["switches"]]
        stages = tuple(zip(STRIDES, planes, strict=True))[::-1]

        def read(lane):
            for step, plane in stages:
                lane = (lane & ~step) | (((plane >> lane) & 1) * step)
            return drivers[lane]

        if r == ROWS:
            return {net: read(i) for i, net in enumerate(record["outputs"])}
        next_row = {}
        for site, _, net, x, y, truth in row["luts"]:
            pin = 4 * site
            a = 0 if x is None else read(pin)
            if x is not None:
                require(a == read(pin + 1), f"{net} has inconsistent A inputs")
            b = 0 if y is None else read(pin + 2)
            next_row[site] = lookup(a, b, truth, mask)
        drivers = next_row


def kernel(part, pins, mask):
    values = dict(zip(part["inputs"], pins))
    values.update({"0": 0, "1": mask})
    for net, a, b, truth in part["luts"]:
        require(net not in values and 0 <= truth < 16, f"invalid LUT {net}")
        values[net] = lookup(values[a], values[b], truth, mask)
    return [values[o] for o in part["outputs"]]


def multipass(record, inputs, mask):
    """Compare each cut with its reused template and the selected packed outputs."""
    state = {**inputs, "0": 0, "1": mask}
    parts = record["passes"]
    i = io = 0
    for program in record["programs"]:
        require(program["start"] == i < program["stop"] <= len(parts), "non-contiguous passes")
        batch = parts[i:program["stop"]]
        ids = list(dict.fromkeys(p["template"] for p in batch))
        require(program["inputs"] == max(len(parts[j]["inputs"]) for j in ids), "wrong input width")
        width, offsets = 0, {}
        for j in ids:
            offsets[j] = width
            width += len(parts[j]["outputs"])
        require(width == program["outputs"], "wrong output width")
        for part in batch:
            tid = part["template"]
            require(0 <= tid <= i and parts[tid]["template"] == tid, "bad template")
            require(part["packed"] == program["start"] and part["output_offset"] == offsets[tid],
                    f"bad program binding at pass {i}")
            pins = [state[v] for v in part["inputs"]]
            require(len(pins) == len(parts[tid]["inputs"]), "wrong template arity")
            result = kernel(part, pins, mask)
            require(result == kernel(parts[tid], pins, mask), f"reuse mismatch at pass {i}")
            pins.extend([0] * (program["inputs"] - len(pins)))
            bus = [v for j in ids for v in kernel(parts[j], pins, mask)]
            k = part["output_offset"]
            require(result == bus[k:k + len(result)], f"packed mismatch at pass {i}")
            io += len(pins) + len(bus)
            for net, value in zip(part["outputs"], result, strict=True):
                require(net not in state, f"duplicate output {net}")
                state[net] = value
            i += 1
    require(len(parts) == i and io == record["packed_io_bits"], "incomplete schedule")
    return {pin: state[net] for pin, net in record["outputs"].items()}


def _compare(label, result, gold):
    for pin, expected in gold.items():
        diff = expected ^ result[pin]
        if diff:
            frame = (diff & -diff).bit_length() - 1
            raise ValueError(f"{label} differs from RTL at {pin}, frame {frame}")


def _placement(record, method, inputs, mask, gold):
    doc = dict(name=record["name"], inputs=record["inputs"], outputs=record["outputs"], **record[method])
    metrics, rows = audit(doc)
    _compare(method, single(record, method, inputs, mask), gold)
    return dict(logic_luts=metrics["logic_luts"], relay_luts=metrics["relay_luts"],
                constant_luts=metrics["constant_luts"], switches=metrics["used_switches"],
                crossings=metrics["stage_link_crossings"], rows=rows)


def _transfer_cost(record, batch):
    """Compare reuse and packing with one initial load and all assigned pins."""
    parts, groups = record["passes"], record["programs"]
    tags = [p["template"] for p in parts]
    transitions = sum(a != b for a, b in zip(tags, tags[1:]))
    base = sum(len(p["inputs"]) + len(p["outputs"]) for p in parts)
    full = sum((g["stop"] - g["start"]) * (g["inputs"] + g["outputs"]) for g in groups)
    require(full == record["packed_io_bits"], "incorrect full-port transfer width")

    def cost(configs, changes, bits):
        return dict(configs=configs, changes=changes, io_bits=bits,
                    total_bits=(changes + 1) * IMAGE + batch * bits)

    reuse = cost(len(set(tags)), transitions, base)
    pack = cost(len(groups), len(groups) - 1, full)
    saved = (transitions + 1 - len(groups)) * IMAGE
    extra = full - base
    require(saved == extra == 0 or saved > extra > 0, "invalid packed transfer tradeoff")
    return dict(baseline=reuse, proposed=pack, passes=len(parts), programs=len(groups),
                logic_luts=sum(len(p["luts"]) for p in parts), intervals=groups,
                saved_bits=saved - batch * extra, break_even=(saved - 1) // extra if extra else None)


def run(name: str, batch: int) -> dict:
    """Decode one archived design and check each frame against the RTL logic."""
    if name not in cases():
        raise ValueError(f"Unknown array experiment: {name!r}")
    if type(batch) is not int or not 1 <= batch <= 1_000_000:
        raise ValueError("Batch size must be between 1 and 1,000,000.")
    suite = "ISCAS85" if name in _ISCAS else "EPFL"
    multi = name in _MULTI
    with gzip.open(_DATA / suite / (name + ".json.gz"), "rt", encoding="utf-8") as stream:
        record = json.load(stream, object_pairs_hook=unique_keys)
    require(record["name"] == name, "wrong archived circuit")
    require(re.fullmatch(r"[0-9a-f]{64}", record["rtl_sha256"]), "invalid RTL digest")
    pins = record["inputs"]
    rng = Random(SEED)
    words = [rng.getrandbits(len(pins)) for _ in range(FRAMES)]
    inputs = {p: input_column(words, i) for i, p in enumerate(pins)}
    mask = (1 << FRAMES) - 1
    gold = reference(record, inputs, mask)
    if multi:
        require(record["kind"] == "multipass_schedule", "wrong schedule type")
        _compare("multipass", multipass(record, inputs, mask), gold)
        stats = _transfer_cost(record, batch)
    else:
        base = _placement(record, "baseline", inputs, mask, gold)
        best = _placement(record, "proposed", inputs, mask, gold)
        saved = base["crossings"] - best["crossings"]
        stats = dict(baseline=base, proposed=best, read_cycle=READ,
                     saved_crossings=saved, saved_percent=100 * saved / base["crossings"])
    return dict(name=name, suite=suite, mode="multi" if multi else "single",
                inputs=len(pins), outputs=len(gold), frames=FRAMES, seed=SEED, mismatches=0,
                batch=batch, image_bits=IMAGE, rtl_sha256=record["rtl_sha256"], **stats)
