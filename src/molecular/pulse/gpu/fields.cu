// Static DB17 fields for screen.prepare, mode 3 or 5. Host arrays are C-order.
#include "db17.cuh"
#include <cufft.h>
#include <climits>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace {
using Complex = cufftDoubleComplex;
constexpr int threads = 256;
int blocks(int n) { return 1 + (n - 1) / threads; }

void check(cudaError_t code, const char *call) {
    if (code != cudaSuccess)
        throw std::runtime_error(std::string(call) + ": " + cudaGetErrorString(code));
}
void check(cufftResult code, const char *call) {
    if (code != CUFFT_SUCCESS)
        throw std::runtime_error(std::string(call) + ": cuFFT " + std::to_string(int(code)));
}
#define CHECK(call) check((call), #call)

template<class T> struct Buffer {
    T *p = nullptr;
    explicit Buffer(size_t n) { CHECK(cudaMalloc(&p, n*sizeof(T))); }
    Buffer(const Buffer &) = delete;
    ~Buffer() { cudaFree(p); }
};
struct Plans {
    cufftHandle forward = 0, reverse = 0;
    ~Plans() {
        if (forward) cufftDestroy(forward);
        if (reverse) cufftDestroy(reverse);
    }
};

// Signed periodic displacements on the zero-padded molecular lattice.
__global__ void kernels(int g, int h, int w, double *kp, double *kw) {
    int i = int(blockIdx.x*blockDim.x + threadIdx.x);
    if (i >= g) return;
    int row = i/w, col = i%w;
    double2 v = db17_kernel(row < h/2 ? row : row-h, col < w/2 ? col : col-w);
    kp[i] = v.x;
    kw[i] = v.y;
}

__global__ void spectrum(int nf, int g, const Complex *ft, double *spec, int *bad) {
    int i = int(blockIdx.x*blockDim.x + threadIdx.x);
    if (i >= nf) return;
    spec[i] = ft[i].x/g;
    if (!isfinite(spec[i])) atomicExch(bad, 1);
}

// Each site contributes two adjacent sources of the same phase. Moving the
// right source's shift into KW lets all four fields share one left-site mask.
// In the tail bounds, exclude each source independently before combining them.
__global__ void pair_kernels(int g, int h, int w, int radius, const double *kp,
                             const double *kw, double *dst, int field) {
    int i = int(blockIdx.x*blockDim.x + threadIdx.x);
    if (i >= g) return;
    int col = i%w, prev = col ? i-1 : i+w-1;
    if (!field) { dst[i] = kw[i]+kw[prev]; return; }
    int row = i/w;
    long long y = row < h/2 ? row : row-h;
    long long z = col < w/2 ? col : col-w;
    long long zprev = z == -w/2 ? w/2-1 : z-1;
    long long limit = 1LL*radius*radius - 4*y*y;
    double l = z*z > limit ? kp[i] : 0.;
    double r = zprev*zprev > limit ? kp[prev] : 0.;
    dst[i] = field == 1 ? fabs(l)+fabs(r) : field == 2 ? fabs(l+r) : fabs(l-r);
}

__global__ void mask(int n, const int *idx, const int *phase, int p, double *grid) {
    int i = int(blockIdx.x*blockDim.x + threadIdx.x);
    if (i < n/2 && phase[2*i] == p) grid[idx[2*i]] = 1.;
}

__global__ void products(int nf, const Complex *fm, const Complex *fields, Complex *dst) {
    int i = int(blockIdx.x*blockDim.x + threadIdx.x);
    if (i >= nf) return;
    Complex a = fm[i];
    for (int k = 0; k < 4; ++k) {
        size_t j = size_t(k)*nf+i;
        Complex b = fields[j];
        dst[j] = {a.x*b.x-a.y*b.y, a.x*b.y+a.y*b.x};
    }
}

__global__ void gather(int n, int g, const int *idx, int p, const double *grid,
                       double *clock, double *tails, int *bad) {
    int i = int(blockIdx.x*blockDim.x + threadIdx.x);
    if (i >= n) return;
    for (int k = 0; k < 4; ++k) {
        double x = grid[size_t(k)*g+idx[i]]/g;  // cuFFT's inverse is unnormalized.
        if (!isfinite(x)) atomicExch(bad, 1);
        if (!k) clock[4*i+p] = x;
        else tails[3*(4*i+p)+k-1] = fmax(0., x)+1.e-14;
    }
}
} // namespace

extern "C" int db17_fields(int n, int h, int w, int radius, const int *idx, const int *phase,
                           double *spec, double *clock, double *tails) {
    try {
        if (!idx || !phase || !spec || !clock || !tails || radius < 0 ||
            n <= 0 || n%2 || n > INT_MAX/12 || h <= 0 || w <= 0 || h%2 || w%2 ||
            h*(w+2LL) > INT_MAX || n > h*w)
            throw std::invalid_argument("invalid array or dimensions");
        const int g = h*w, nf = h*(w/2+1);
        for (int i = 0; i < n; i += 2) {
            if (idx[i] < 0 || idx[i] >= g-1 || idx[i]%w == w-1 ||
                idx[i+1] != idx[i]+1 || (i && idx[i-1] >= idx[i]) ||
                phase[i] < 0 || phase[i] > 3 || phase[i+1] != phase[i])
                throw std::invalid_argument("expected ordered adjacent DB17 phase pairs");
        }

        Buffer<int> ids(n), phases(n), bad(1);
        CHECK(cudaMemcpy(ids.p, idx, n*sizeof(int), cudaMemcpyHostToDevice));
        CHECK(cudaMemcpy(phases.p, phase, n*sizeof(int), cudaMemcpyHostToDevice));
        CHECK(cudaMemset(bad.p, 0, sizeof(int)));
        Buffer<double> grid(4ULL*g), out(16ULL*n);
        Buffer<Complex> ft(nf), fields(4ULL*nf), product(4ULL*nf);
        Plans plans;
        int shape[] = {h,w};
        CHECK(cufftPlan2d(&plans.forward, h, w, CUFFT_D2Z));
        CHECK(cufftPlanMany(&plans.reverse, 2, shape, nullptr, 1, nf,
                            nullptr, 1, g, CUFFT_Z2D, 4));

        // First use the inverse FFT buffer for KP, KW and one real scratch plane.
        double *kp = grid.p, *kw = kp+g, *scratch = kw+g;
        kernels<<<blocks(g),threads>>>(g, h, w, kp, kw);
        CHECK(cudaGetLastError());
        CHECK(cufftExecD2Z(plans.forward, kp, ft.p));
        spectrum<<<blocks(nf),threads>>>(nf, g, ft.p, scratch, bad.p);
        CHECK(cudaGetLastError());
        CHECK(cudaMemcpy(spec, scratch, nf*sizeof(double), cudaMemcpyDeviceToHost));
        for (int k = 0; k < 4; ++k) {
            pair_kernels<<<blocks(g),threads>>>(g, h, w, radius, kp, kw, scratch, k);
            CHECK(cudaGetLastError());
            CHECK(cufftExecD2Z(plans.forward, scratch, fields.p+size_t(k)*nf));
        }
        for (int p = 0; p < 4; ++p) {
            CHECK(cudaMemset(grid.p, 0, g*sizeof(double)));
            mask<<<blocks(n/2),threads>>>(n, ids.p, phases.p, p, grid.p);
            CHECK(cudaGetLastError());
            CHECK(cufftExecD2Z(plans.forward, grid.p, ft.p));
            products<<<blocks(nf),threads>>>(nf, ft.p, fields.p, product.p);
            CHECK(cudaGetLastError());
            CHECK(cufftExecZ2D(plans.reverse, product.p, grid.p));
            gather<<<blocks(n),threads>>>(n, g, ids.p, p, grid.p, out.p, out.p+4*n, bad.p);
            CHECK(cudaGetLastError());
        }
        int failed;
        CHECK(cudaMemcpy(&failed, bad.p, sizeof(int), cudaMemcpyDeviceToHost));
        if (failed) throw std::invalid_argument("nonfinite field");
        CHECK(cudaMemcpy(clock, out.p, 4ULL*n*sizeof(double), cudaMemcpyDeviceToHost));
        CHECK(cudaMemcpy(tails, out.p+4*n, 12ULL*n*sizeof(double), cudaMemcpyDeviceToHost));
        return 0;
    } catch (const std::invalid_argument &e) {
        std::fprintf(stderr, "db17_fields: %s\n", e.what());
        return -2;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "db17_fields: %s\n", e.what());
        return -1;
    }
}
