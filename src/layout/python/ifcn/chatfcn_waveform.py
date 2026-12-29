"""Named-terminal, slow-input Bistable checks for ChatFCN research runs."""

import csv
import math
import re


SAMPLES_PER_CYCLE = 128
CHECK_CYCLES = 3
THRESHOLD = 0.5


def minimum_hold_cycles(output_epochs, phase_count=4):
    """Reserve the last CHECK_CYCLES complete cycles after all outputs arrive."""
    last_epoch = max(output_epochs)
    return (last_epoch + phase_count - 1) // phase_count + CHECK_CYCLES


def device_ports(qca, source):
    """Permit a renamed output only through a pure wire alias in the source."""
    pins = {"INPUT": {}, "OUTPUT": {}}
    cells = qca.read_text(encoding="utf-8").split("[TYPE:QCADCell]")[1:]
    for cell in cells:
        data = cell.partition("[#TYPE:QCADCell]")[0]
        fields = dict(line.split("=", 1) for line in data.splitlines() if "=" in line)
        role = fields.get("cell_function", "").removeprefix("QCAD_CELL_")
        if role not in pins:
            continue
        name, phase = fields.get("psz"), fields.get("cell_options.clock")
        if not name or name in pins[role] or phase not in ("0", "1", "2", "3"):
            raise ValueError("Invalid, unnamed or duplicate QCA terminal")
        pins[role][name] = int(phase)
    if set(pins["INPUT"]) != set(source["input_ports"]):
        raise ValueError("QCA input labels do not match Verilog")
    outputs = {}
    for port in source["output_ports"]:
        name = port
        while name not in pins["OUTPUT"] and name in source["pure_aliases"]:
            name = source["pure_aliases"][name]  # cycles rejected by the frontend
        if name not in pins["OUTPUT"] or name in outputs:
            raise ValueError(f"Cannot match QCA output to {port}")
        outputs[name] = (port, pins["OUTPUT"][name])
    if set(outputs) != set(pins["OUTPUT"]):
        raise ValueError("Unmatched QCA output")
    return len(cells), outputs


def read_traces(path, count, labels):
    traces = {}
    data = path.read_text(encoding="utf-8")
    declared = re.search(r"^number_samples=(\d+)$", data, re.M)
    if not declared or int(declared[1]) != count:
        raise ValueError("Bistable sample count does not match the stimulus")
    for raw in data.split("[TRACE]")[1:]:
        block, end, _ = raw.partition("[#TRACE]")
        label = re.search(r"^data_labels=(.+)$", block, re.M)
        values = re.search(r"\[TRACE_DATA\](.*?)\[#TRACE_DATA\]", block, re.S)
        if not end or not label or not values or label[1] in traces:
            raise ValueError("Incomplete or duplicate waveform trace")
        samples = list(map(float, values[1].split()))
        if len(samples) != count or not all(map(math.isfinite, samples)):
            raise ValueError("Missing or non-finite waveform samples")
        traces[label[1]] = samples
    if set(traces) != labels:
        raise ValueError("Waveform labels do not match mapped terminals and four clocks")
    return traces


def check_waveform(path, source, outputs, vectors, hold_cycles):
    """Check every hold sample in the last three cycles, never just a final bit."""
    size = SAMPLES_PER_CYCLE * hold_cycles
    labels = set(source["input_ports"]) | set(outputs) | {f"Clock {i}" for i in range(4)}
    traces = read_traces(path, size * len(vectors), labels)
    limits = {p: min(traces[f"Clock {p}"]) for p in range(4)}
    for p, low in limits.items():
        if not 0 < low < max(traces[f"Clock {p}"]):
            raise ValueError(f"Missing switching clock {p}")
    groups, faults = [], []
    checked = 0
    for index, bits in enumerate(vectors):
        begin, end = index * size, (index + 1) * size
        for pin, bit in zip(source["input_ports"], bits):
            if any(value != 2 * bit - 1 for value in traces[pin][begin:end]):
                raise ValueError(f"Actual stimulus differs from input vector for {pin}")
        expected = dict(zip(source["output_ports"], source["truth_table"][index]))
        group = {"inputs": "".join(map(str, bits)), "status": "passed"}
        for label, (port, phase) in outputs.items():
            clock, signal = traces[f"Clock {phase}"], traces[label]
            for start in range(end - CHECK_CYCLES * SAMPLES_PER_CYCLE, end, SAMPLES_PER_CYCLE):
                indices = [j for j in range(start, start + SAMPLES_PER_CYCLE)
                           if clock[j] <= limits[phase] * (1 + 1e-6)]
                if not indices:
                    raise ValueError(f"No hold samples for {port}")
                checked += len(indices)
                for j in indices:
                    value = signal[j]
                    if abs(value) < THRESHOLD:
                        status = "indeterminate"
                    elif (value > 0) != bool(expected[port]):
                        status = "mismatch"
                    else:
                        continue
                    if group["status"] != "mismatch":
                        group["status"] = status
                    if (faults and faults[-1]["end"] == j - 1 and faults[-1]["status"] == status
                            and faults[-1]["output"] == port and faults[-1]["inputs"] == group["inputs"]):
                        faults[-1]["end"] = j
                    else:
                        faults.append({"inputs": group["inputs"], "output": port,
                                       "expected": expected[port], "polarization": value,
                                       "phase": phase, "start": j, "end": j, "status": status})
        groups.append(group)
    status = "passed"
    if faults:
        status = "mismatch" if any(f["status"] == "mismatch" for f in faults) else "indeterminate"
    return {"status": status, "passed_vectors": sum(g["status"] == "passed" for g in groups),
            "vectors": len(groups), "groups": groups, "hold_samples_checked": checked,
            "counterexamples": faults, "threshold": THRESHOLD, "check_cycles": CHECK_CYCLES}


def energy_preview(path, cycles):
    """Read a common one-vector-per-cycle preview, without claiming convergence."""
    data = path.read_text(encoding="utf-8")
    fields = dict(line.split("=", 1) for line in data.splitlines() if "=" in line)
    values = data.split("[PER_CYCLE]", 1)[1].split("[#PER_CYCLE]", 1)[0].strip()
    bath = [float(row["E_bath_eV"]) for row in csv.DictReader(values.splitlines())]
    mean, period = float(fields["average_bath_eV"]), float(fields["clock_period_s"])
    if (fields["available"] != "TRUE" or int(fields["cycle_count"]) != len(bath)
            or len(bath) != cycles or period != 1e-11 or float(fields["time_step_s"]) != 2e-16
            or not all(math.isfinite(v) and v >= 0 for v in [*bath, mean])
            or not math.isclose(sum(bath) / cycles, mean, rel_tol=2e-5)):
        raise ValueError("Incomplete or invalid bath energy preview")
    return {"average_bath_eV": mean, "mean_bath_W": mean * 1.602176634e-19 / period,
            "clock_period_s": period, "time_step_s": 2e-16, "cycles": cycles,
            "time_step_convergence": "not_tested"}
