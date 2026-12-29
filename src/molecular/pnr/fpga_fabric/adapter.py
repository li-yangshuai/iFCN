"""Local Qt bridge for the MolFCN library. Only JSON data crosses the process boundary."""
import json
from pathlib import Path
from random import Random
from types import SimpleNamespace

from .molecular_pnr import compile_molecular
from .physical_array import configuration, crossing_counts
from .pnr_rtl import input_column, lut_columns, read_rtl, sample_words


def netlist(request):
    if request.get('yosys'):
        # A fixed filename keeps the source path out of the synthesis script.
        capacity = request.get('lanes', 32)
        source = Path('circuit.sv' if request.get('system_verilog') else 'circuit.v')
        design = read_rtl(source, top=None, max_inputs=capacity, max_outputs=capacity,
                          exhaustive_up_to=10)
        if 'validation_words' not in design:
            design['validation_words'] = list(range(1 << len(design['inputs'])))
        return design
    names = request['inputs'].copy()
    inputs = names.copy()
    outputs = request['outputs']
    used = set(names + outputs)
    luts = []
    index = 0
    for a, b, truth in request['gates']:
        while f'L{index}' in used:
            index += 1
        name = f'L{index}'
        index += 1
        luts.append(dict(id=name, net=name, inputs=[names[a], names[b]], truth=truth))
        names.append(name)
    sinks = [names[i] if i >= 0 else str(-1-i) for i in request['sinks']]
    design = dict(inputs=inputs, outputs=dict(zip(outputs, sinks, strict=True)), luts=luts)
    # This is the library's internal LUT/route audit. The editor additionally
    # checks both decoded switches and timed tiles against the original RTL.
    n = len(inputs)
    words = list(range(1 << n)) if n <= 10 else sample_words(n)
    columns = [input_column(words, k) for k in range(n)]
    design.update(validation_words=words, golden=lut_columns(design, columns, (1 << len(words))-1))
    return design


def pin_orders(design):
    """Preserve declaration order when possible. No benchmark-specific pin swaps."""
    pins = design['inputs']
    yield design
    if len(pins) < 2:
        return
    rng = Random(0x1fc032)
    order = list(range(len(pins)))
    seen = {tuple(order)}
    # First try exchanging one pin, then assignments requiring more than one swap.
    for trial in range(40):
        if trial < min(8, len(pins)-1):
            order = list(range(len(pins)))
            order[trial], order[-1] = order[-1], order[trial]
        else:
            rng.shuffle(order)
        if tuple(order) in seen:
            continue
        seen.add(tuple(order))
        if any(a in pins and b in pins and a != b and
               order.index(pins.index(a)) % 4 == order.index(pins.index(b)) % 4
               for a, b in (g['inputs'] for g in design['luts'])):
            continue
        words = [sum(((w >> old) & 1) << new for new, old in enumerate(order))
                 for w in design['validation_words']]
        yield dict(design, inputs=[pins[i] for i in order], validation_words=words)


def route_array32(design, mode):
    if len(design['luts']) > 32:
        raise ValueError('The design exceeds the 32 LUTs in this array.')
    # An explicit ordering enables VNS for small arrays as well as large ones.
    candidates = (design,) if mode == 'fixed_order' else pin_orders(design)
    for attempt, mapped in enumerate(candidates):
        report = compile_molecular(mapped, lanes=32, banks=4, mapping_mode=mode,
                                   search_budget=12000, global_ordering='vns',
                                   final_refinement='vns', refinement_seed=0)
        status = report['status']
        if status == 'routed':
            break
        if status in ('depth_exceeded', 'bank_capacity', 'port_capacity') or attempt >= 7:
            break
    if status != 'routed':
        reasons = {'depth_exceeded': 'The logic needs more than four LUT levels.',
                   'bank_capacity': 'No schedule fits eight LUTs per bank, including relays.'}
        raise ValueError(reasons.get(status, report.get('reason') or 'MolFCN routing failed: ' + status))
    return report


def compile_design(request):
    report = route_array32(netlist(request), request['mode'])
    pins = request['controls']
    array = SimpleNamespace(variant='tapped', pins=SimpleNamespace(
        inputs=[SimpleNamespace(name=n) for n in pins]))
    config = configuration(array, report)
    word = sum(config['settings'][k] << i for i, k in enumerate(pins))
    metrics = report['metrics']
    busy, simultaneous = crossing_counts(report)
    return dict(bits=f'{word:0304x}', inputs=config['inputs'], outputs=config['outputs'],
                luts=metrics['logic_luts'], constants=metrics['constant_luts'],
                relays=metrics['relay_luts'], switches=metrics['used_switches'],
                crossings=busy, simultaneous=simultaneous)


def dispatch(request):
    if request['action'] == 'compile':
        return compile_design(request)
    if request['action'] == 'plan':
        from .temporal_mapping import plan_temporal
        lanes = request['lanes']
        if lanes not in (32, 2048):
            raise ValueError('Unknown planning target.')
        design = netlist(request)
        if not design['luts']:
            raise ValueError('Multipass planning requires at least one logic gate.')
        return plan_temporal(design, lanes=lanes, banks=4 if lanes == 32 else 74,
                             resident=True, placement=True)
    if request['action'] == 'remap':
        from . import remap
        return remap.run(request['name'])
    if request['action'] == 'experiment':
        from . import experiments
        name = request['name']
        return experiments.run(name, request['batch']) if name else {'cases': experiments.cases()}
    raise ValueError('Unknown MolFCN request.')


def main():
    try:
        result = dispatch(json.loads(Path('request.json').read_bytes()))
    except Exception as exc:
        result = {'error': str(exc) or type(exc).__name__}
    print(json.dumps(result, separators=(',', ':')))


if __name__ == '__main__':
    main()
