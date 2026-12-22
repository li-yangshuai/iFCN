function op = scerpa_grid(mol,tc)
% Isolated DB17 / SIM(7) adapter for SCERPA's quasistatic solver.
% Split Q=(p,w-p,-w,0). At a fixed clock, only p changes during SCF.
% All sums are linear (zero-padded) convolutions, with no radius cutoff.
    atoms = [mol.stack.charge];
    x = reshape([atoms.x], 4, []);
    y = reshape([atoms.y], 4, []);
    z = reshape([atoms.z], 4, []);
    assert(all(all(x == [-5;-5;0;10])) && all(all(y-y(3,:) == [-5;5;0;0])) ...
           && all(all(z == z(3,:))), 'Expected planar, unrotated DB17');
    hi = tc.data(2).tc;
    assert(all(all(tc.data(1).tc == 0)) && all(abs(hi(:,1)+hi(:,2)-1)<1e-13) ...
           && all(hi(:,3)==-1) && all(hi(:,4)==0), 'Unsupported charge law');
    a = (y(3,:)-min(y(3,:)))/20;
    b = (z(3,:)-min(z(3,:)))/10;
    assert(all(a==round(a)) && all(b==round(b)), 'Expected DB17 lattice');
    h = 2*(max(a)+1); w = 2*(max(b)+1);
    op.index = sub2ind([h w], a+1,b+1);
    assert(numel(unique(op.index)) == mol.num);
    % Signed separation is target minus source. Use the unused Nyquist
    % boundaries as zero rows, including for the odd part of the kernel.
    Y = [0:h/2-1, -h/2:-1]'*20;
    Z2 = ([0:w/2-1, -w/2:-1]*10).^2;
    sq = Y.^2 + Z2; sq(1,1) = Inf;
    r = 1./sqrt(sq);
    invPlus = 1./sqrt((Y+10).^2+Z2);
    invMinus = 1./sqrt((Y-10).^2+Z2);
    kp = 14.380387900781148*(2*r - invPlus - invMinus);
    kw = 14.380387900781148*(invMinus-r ...
         -1./sqrt(25+(Y-5).^2+Z2)+1./sqrt(25+(Y+5).^2+Z2));
    kp(1,1) = 0; kw(1,1) = 0;
    % kp is real and even in both dimensions.
    op.spec = real(fft2(kp));
    fixed = fft2(kw);
    op.base = zeros(mol.num,4);
    phase = [mol.stack.phase];
    assert(all(ismember(phase,1:4)), 'Expected four-phase SIM(7) clock');
    op.ref = zeros(4,1);
    for k=1:4
        mask = phase == k;
        if ~any(mask), continue; end
        op.ref(k) = find(mask,1);
        drive = zeros(h,w);
        drive(op.index(mask)) = 1;
        field = real(ifft2(fft2(drive).*fixed));
        op.base(:,k) = field(op.index);
    end
    op.phase = phase;
end
