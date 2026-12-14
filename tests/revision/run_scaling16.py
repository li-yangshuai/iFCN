#!/usr/bin/env python3
"""Additional predeclared 16-state-bit scaling stress tests (65,536 states)."""
import run_revision_suite as runner
original=runner.references()
for family in ('johnson','ring','togglebank'):
    name=f'{family}16_revision'
    if family=='johnson':reference=lambda q,i:((q<<1)&65535)|(1-((q>>15)&1))
    elif family=='ring':reference=lambda q,i:((q<<1)&65535)|((q>>15)&1)
    else:reference=lambda q,i:q^65535
    original[name]=(16,(),reference)
runner.references=lambda:original
runner.native.reference_functions=runner.references

def input_paths():
    return [runner.ROOT / 'benchmarks/SEQUENTIAL/scaling' / f'{family}16_revision.v'
            for family in ('johnson', 'ring', 'togglebank')]

runner.input_paths = input_paths
if __name__ == '__main__':
    runner.main()
