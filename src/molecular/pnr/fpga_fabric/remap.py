"""Run a fresh strip-constrained VNS trial from a saved 2048-lane baseline.

The initial conditions differ from MolFCN placement_ablation.py, which ran
both policies from the same pre-strip placement. Here the first result is
the archived baseline. Its actual LUT sites and pin bindings seed the new
trial. No archived proposed placement is consulted.
"""

import gzip
import json
from random import Random
import re

from . import experiments as ex
from .molecular_legalize import fit_strips
from .molecular_pnr import _architecture
from .molecular_switch import load_switch


BUDGET, SEARCH_SEED = 12000, 0


def _restore(record, words, gold):
    """Recover jobs in bank order, retaining the baseline's physical orientation."""
    gates, banks = [], []
    for row in record['baseline']['rows'][:-1]:
        placements = []
        for site, role, net, a, b, truth in row['luts']:
            placements.append(dict(site=site, role=role, net=net, inputs=[a, b], truth=truth))
            if role == 'logic':
                # Disconnected pins have no influence on the decoded truth
                # table, as checked by the baseline audit before this step.
                gates.append(dict(id=net, net=net, inputs=[a or '0', b or '0'], truth=truth))
        banks.append(dict(placements=placements))
    design = dict(inputs=record['inputs'], outputs=record['outputs'], luts=gates,
                  validation_words=words, golden=gold)
    source = dict(architecture=_architecture(load_switch(), ex.LANES, ex.ROWS, 1, {}),
                  input_order=design['inputs'], output_order=list(design['outputs']),
                  banks=banks, placement=dict(schedule='archived baseline'))
    return source, design


def _encode(report):
    """Pack both physical selector bits for every switch for a separate audit."""
    rows = []
    for bank in [*report['banks'], report['egress']]:
        planes = []
        for stride, cells in zip(ex.STRIDES, bank['switches'], strict=True):
            plane = 0
            for cell in cells:
                low, word = cell['low'], cell['word']
                if word:
                    plane |= ((word & 1) << low) | ((word >> 1) << (low + stride))
            planes.append(f'{plane:0512x}')
        luts = [(p['site'], p['role'], p['net'], *p['inputs'], p['truth'])
                for p in bank.get('placements', ())]
        rows.append(dict(luts=luts, switches=planes))
    # fit_strips uses uniform links. The independent physical trace checks
    # every consumed outer leg against the frozen mask before accepting READ.
    return dict(metrics=dict(report['metrics'], read_cycle=ex.READ), rows=rows)


def _route(record, words, gold):
    source, design = _restore(record, words, gold)
    strips = [ex.PADDED] * ex.ROWS + [frozenset(range(ex.SITES))]
    result = fit_strips(source, design, strips, budget=BUDGET, max_blockers=4,
                        local_repair=True, crossing_guide=True, seed=SEARCH_SEED, compact=True)
    ex.require(result is not None, 'No feasible placement on the frozen strip mask.')
    audit = result['placement']['physical_vns']
    ex.require(audit['candidate_checks'] <= BUDGET, 'Remap exceeded the candidate budget.')
    ex.require(result['verification']['frames'] == ex.FRAMES, 'Incomplete logic replay.')
    trial = dict(origin='archived_baseline', policy='both', seed=SEARCH_SEED, budget=BUDGET,
                 checks=audit['candidate_checks'], moves=audit['accepted_moves'],
                 changed_sites=result['placement']['repair']['changed_sites'])
    return _encode(result), trial


def run(name):
    """Return single-pass experiment statistics after physical and RTL replay."""
    if name not in ex._ISCAS and name not in ex._EPFL:
        raise ValueError(f'Expected a single-pass array experiment, got {name!r}')
    suite = 'ISCAS85' if name in ex._ISCAS else 'EPFL'
    with gzip.open(ex._DATA / suite / (name + '.json.gz'), 'rt', encoding='utf-8') as stream:
        record = json.load(stream, object_pairs_hook=ex.unique_keys)
    record.pop('proposed', None)
    ex.require(record['name'] == name, 'Wrong archived circuit.')
    ex.require(re.fullmatch(r'[0-9a-f]{64}', record['rtl_sha256']), 'Invalid RTL digest.')
    pins = record['inputs']
    rng = Random(ex.SEED)
    words = [rng.getrandbits(len(pins)) for _ in range(ex.FRAMES)]
    inputs = {p: ex.input_column(words, i) for i, p in enumerate(pins)}
    mask = (1 << ex.FRAMES) - 1
    gold = ex.reference(record, inputs, mask)
    del record['reference']
    base = ex._placement(record, 'baseline', inputs, mask, gold)
    record['proposed'], trial = _route(record, words, gold)
    proposed = ex._placement(record, 'proposed', inputs, mask, gold)
    saved = base['crossings'] - proposed['crossings']
    return dict(name=name, suite=suite, mode='single', remap=trial, inputs=len(pins), outputs=len(gold),
                frames=ex.FRAMES, seed=ex.SEED, mismatches=0, batch=ex.FRAMES,
                image_bits=ex.IMAGE, rtl_sha256=record['rtl_sha256'], read_cycle=ex.READ,
                baseline=base, proposed=proposed, saved_crossings=saved,
                saved_percent=100 * saved / base['crossings'] if base['crossings'] else 0)
