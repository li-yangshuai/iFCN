"""Vectorize two SCF loops in an isolated copy of SCERPA for GNU Octave.

Targets only upstream revision f2e21800bc2ea3571901d20fae467e22d909a36c.
The solver, layout reader, clocks, convergence checks and file writers remain
SCERPA's. This module supplies a local optimization for the DB17 experiment.
"""
from hashlib import sha256
from pathlib import Path
from tempfile import gettempdir


_HASHES = {
    'solverE.m': '040f87590c06fbc92ec5386c974aeb2e67fc00bfdb9d95c53643859a9fcba223',
    'ChargeBased_CalPotential_DIST.m': '354ec438362bce6ee15df13012576585cfe3b9d0b4e321dcf1b896f4a15b4a97',
    'applyTranschar.m': 'ab48d56efef3dae5f8f4fcfcf8e7371653b533001394db6baf6f1a77bba1aef5',
}

_INIT = """
% MolFCN local Octave vectorization for the all-pairs DB17 test.
if settings.enableActiveRegion || settings.enableInteractionRadiusMode || ...
        settings.enableRefining || ~isequal(molTypeList, 17)
    error('MolFCN acceleration requires DB17 and full interactions without refining');
end
mf_tc = CK.stack(18);
assert(mf_tc.nClk == 2);
mf_lo = mf_tc.data(1).tc;
mf_hi = mf_tc.data(2).tc;
mf_n = stack_mol.num;
% ChargeBased_CalPotential_DIST excludes the source molecule itself.
mf_dist = reshape(DIST_MATRIX, mf_n*mf_n, 8);
mf_dist(1:mf_n+1:end, :) = Inf;
mf_dist = reshape(mf_dist, mf_n, mf_n, 8);
"""

# evaluateDriverEffect uses only driver charges and time-independent positions.
# When the input is held, retain that exact field from the last time step.
_DRIVER = """
        if isequal(driver_values(:, time), driver_values(:, time+1))
            V_driver = pre_driver_effect;
        else
            V_driver = evaluateDriverEffect( stack_driver, stack_mol);
        end
"""

_INITIAL_CHARGE = """
    % Read the original clock-change and initialization results every step.
    mf_atoms = [stack_mol.stack.charge];
    mf_q = reshape([mf_atoms.q], 4, mf_n).';
    mf_clk = (mf_tc.nClk-1)*([stack_mol.stack.clock].' - mf_tc.clkList(1)) ...
              / (mf_tc.clkList(end)-mf_tc.clkList(1)) + 1;
    assert(all(mf_clk >= 1 & mf_clk <= 2));
    mf_weight = mf_clk - 1;
"""

_VOLTAGE = """
        % ChargeBased_CalPotential_DIST, with rows in source molecule order.
        % Preserve the separate dot sums and left-to-right accumulation.
        mf_v1 = mf_q(:,1)./mf_dist(:,:,1) + mf_q(:,2)./mf_dist(:,:,2) + ...
                mf_q(:,3)./mf_dist(:,:,3) + mf_q(:,4)./mf_dist(:,:,4);
        mf_v2 = mf_q(:,1)./mf_dist(:,:,5) + mf_q(:,2)./mf_dist(:,:,6) + ...
                mf_q(:,3)./mf_dist(:,:,7) + mf_q(:,4)./mf_dist(:,:,8);
        mf_sum = cumsum([V_driver+Vext; 14.380387900781148*(mf_v1-mf_v2)], 1);
        Vout = mf_sum(end,:);
"""

_CHARGES = """
        % applyTranschar for the two DB17 clocks and all four charge sites.
        mf_v = min(max(Vout.', mf_tc.Vin(1)), mf_tc.Vin(end));
        mf_f = (mf_tc.nVin-1)*(mf_v-mf_tc.Vin(1))/(mf_tc.Vin(end)-mf_tc.Vin(1))+1;
        mf_i = floor(mf_f);
        mf_j = min(mf_i+1, mf_tc.nVin);
        mf_a = mf_lo(mf_i,:) + (mf_f-mf_i).*(mf_lo(mf_j,:)-mf_lo(mf_i,:));
        mf_b = mf_hi(mf_i,:) + (mf_f-mf_i).*(mf_hi(mf_j,:)-mf_hi(mf_i,:));
        mf_q = mf_a + mf_weight.*(mf_b-mf_a);
        mf_q(mf_clk == 2,:) = mf_b(mf_clk == 2,:);
"""

_SYNC = """
        % No other routine consumes charges between iterations unless
        % intermediate plotting or energy evaluation was requested.
        if convergence_flag || settings.plotIntermediateSteps || settings.energyEval
            mf_cells = num2cell(mf_q.');
            [mf_atoms.q] = mf_cells{:};
            mf_molecules = mat2cell(mf_atoms, 1, 4*ones(1,mf_n));
            [stack_mol.stack.charge] = mf_molecules{:};
        end
"""


_RUN_HASH = 'd72216e37af2c3dbf938e764fcd0bb05552f997a89c24e6eb4c480000bebaaba'

_GRID_INIT = _INIT.split('% ChargeBased')[0] + """
mf_grid = scerpa_grid(stack_mol,mf_tc);
mf_charge = zeros(size(mf_grid.spec));
"""
_GRID_CLOCK = """
    mf_w = zeros(4,1);
    mf_mask = mf_grid.ref>0;
    mf_w(mf_mask) = mf_weight(mf_grid.ref(mf_mask));
    assert(all(abs(mf_w(mf_grid.phase)-mf_weight)<1e-13));
    mf_fixed = (mf_grid.base*mf_w).';
    if time==1, assert(all(mf_q(:)==0)); end
"""
_GRID_VOLTAGE = """
        if time==1 && scfStep==1
            % SCERPA initializes all active molecules to zero charge.
            Vout = V_driver + Vext;
        else
            mf_charge(mf_grid.index) = mf_q(:,1);
            mf_field = real(ifft2(fft2(mf_charge).*mf_grid.spec));
            Vout = V_driver + Vext + mf_fixed + mf_field(mf_grid.index);
        end
"""


def accelerate(work: Path, source: Path, *, lattice=False) -> None:
    """Adapt a disposable copy only. Lattice mode skips the dense distance matrix."""
    work = Path(work).absolute()
    temp = Path(gettempdir()).resolve()
    algorithm = work / 'Algorithm'
    solver = algorithm / 'solverE.m'
    if (temp not in work.parents or work.is_relative_to(source.resolve())
            or solver.resolve() != solver or not solver.is_file() or solver.stat().st_nlink != 1
            or any((p / '.git').exists() for p in solver.parents if p.is_relative_to(temp))):
        raise ValueError('Expected a separate temporary copy of SCERPA')
    for name, digest in _HASHES.items():
        if sha256((algorithm / name).read_bytes()).hexdigest() != digest:
            raise ValueError(f'Unsupported SCERPA revision at {name}')
    # Use literal boundaries in the exact file identified above. Preserve
    # both the upstream header and the complete solver around the hot loops.
    script = solver.read_text(encoding='utf-8')
    a = script.index('%%Time loop')
    b = script.index('        V_driver = evaluateDriverEffect(', a)
    c = script.index('\n', b)
    d = script.index('    %Self-Consistent Field evaluation', c)
    e = script.index('        for jj_mol=evaluationRange', d)
    f = script.index('        newVout_wodamping = Vout;', e)
    g = script.index('        for jj_mol=1:stack_mol.num', f)
    h = script.index('        %convergence evaluation', g)
    i = script.index('        if settings.plotIntermediateSteps == 1', h)
    init, charge, voltage = _INIT, _INITIAL_CHARGE, _VOLTAGE
    if lattice:
        runner = algorithm / 'ScerpaRun.m'
        helper = algorithm / 'scerpa_grid.m'
        if (runner.resolve() != runner or runner.stat().st_nlink != 1 or
                sha256(runner.read_bytes()).hexdigest() != _RUN_HASH or helper.is_symlink()):
            raise ValueError('Unexpected SCERPA runner or unsafe copy')
        with helper.open('x') as out:
            out.write(Path(__file__).with_name('scerpa_grid.m').read_text())
        runner.write_text(runner.read_text().replace(
            'DIST_MATRIX = createDistanceMatrix(stack_mol);', 'DIST_MATRIX = [];').replace(
            'Creating distance matrix...', 'MolFCN FFT: DB17 lattice, no distance matrix'))
        init, charge, voltage = _GRID_INIT, _INITIAL_CHARGE + _GRID_CLOCK, _GRID_VOLTAGE
    optimized = (script[:a] + init + script[a:b] + _DRIVER + script[c:d] +
                 charge + script[d:e] + voltage + script[f:g] +
                 _CHARGES + script[h:i] + _SYNC + script[i:] + '\nclear mf_*\n')
    solver.write_text(optimized, encoding='utf-8')
