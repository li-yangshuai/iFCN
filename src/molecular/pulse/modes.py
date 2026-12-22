"""Local curvature tests on actual contiguous SIM(7) sublayouts."""
import numpy as np
import screen as s

def windows(f,rows=2,sites=2):
    idx,_,ph,lut=f[1][:4]
    y,z=divmod(idx,f[0][2])
    y0,z0=np.indices((rows,sites*2)).reshape(2,-1)
    K=s.kernels(y0[:,None]-y0,z0[:,None]-z0)[0]
    lam,u=np.linalg.eigh(K)
    u=u[:,0]
    d={(yy,zz):i for i,(yy,zz) in enumerate(zip(y,z))}
    j=np.array([[d.get((yy+dy,zz+dz),-1) for dy,dz in zip(y0,z0)]for yy,zz in zip(y[::2],z[::2])])
    j=j[(j.min(1)>=0)&(np.ptp(ph[j],axis=1)==0)]
    return j,-lam[0],u

def packed(f, shapes=((2,2),(2,3),(2,4))):
    # A row references its contiguous group in index and eigenvector arrays.
    groups=[]
    offsets=[0]
    keys=[]
    for rows,sites in shapes:
        ix,lam,u=windows(f,rows,sites)
        for row in ix:
            groups.append(row)
            keys.append((f[1][2][row[0]],lam,u))
            offsets.append(offsets[-1]+len(row))
    return [np.ascontiguousarray(x,dtype=d) for x,d in [
        (offsets,np.int32),
        (np.concatenate(groups) if groups else [],np.int32),
        ([q[1] for q in keys],float),
        (np.concatenate([q[2] for q in keys]) if groups else [],float)]]
