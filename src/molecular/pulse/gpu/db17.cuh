#pragma once
#include <cuda_runtime.h>

// DB17 potential differences in volts per unit charge. The two molecules in
// one SIM(7) site are 10 angstrom apart. Match the orientation in screen.kernels.
// Build with --fmad=false to preserve the subtraction order on both backends.
__device__ inline double2 db17_kernel(int dy, int dz) {
    if (!dy && !dz) return make_double2(0., 0.);
    constexpr double k = 14.380387900781148;
    const double y = 20. * dy, z = 10. * dz, zz = z*z;
    const double a = 1./sqrt((y-10.)*(y-10.) + zz);
    const double b = 1./sqrt((y+10.)*(y+10.) + zz);
    const double r = 1./sqrt(y*y + zz);
    const double p = 2.*r - a - b;
    const double w = a - r - 1./sqrt(25. + (y-5.)*(y-5.) + zz)
                           + 1./sqrt(25. + (y+5.)*(y+5.) + zz);
    return make_double2(p*k, w*k);
}
