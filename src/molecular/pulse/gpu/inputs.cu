// Layout expansion, clock-domain windows and the fixed input potentials
// for the adaptive SIM(7) / DB17 solver. The QLL is validated by the host.
#include "db17.cuh"
#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace {
void check(cudaError_t rc) {
    if (rc != cudaSuccess) throw std::runtime_error(cudaGetErrorString(rc));
}

template<class T> struct Buffer {
    T *p = nullptr;
    explicit Buffer(size_t count) { check(cudaMalloc(&p, count*sizeof(T))); }
    ~Buffer() { if (p) cudaFree(p); }
    Buffer(const Buffer &) = delete;
    Buffer &operator=(const Buffer &) = delete;
    void load(const T *src, size_t n) { check(cudaMemcpy(p,src,n*sizeof(T),cudaMemcpyHostToDevice)); }
    void save(T *dst, size_t n) const { check(cudaMemcpy(dst,p,n*sizeof(T),cudaMemcpyDeviceToHost)); }
};

// One site is a pair of active molecules, including each passive output load.
__global__ void expand(int sites, int w, const int3 *layout, int *idx, int *phase) {
    int s = blockIdx.x*blockDim.x + threadIdx.x;
    if (s >= sites) return;
    int3 site = layout[s];
    idx[2*s] = site.x*w + 2*site.y;
    idx[2*s+1] = idx[2*s] + 1;
    phase[2*s] = phase[2*s+1] = site.z;
}

// For each top-left site find the next row in the sorted, nonperiodic
// lattice. A common phase and consecutive indices are required in BOTH
// rows. Return the lower row start and longest valid prefix (<= 4 sites).
__global__ void windows(int n, int w, const int *idx, const int *phase, int2 *out) {
    int s = blockIdx.x*blockDim.x + threadIdx.x;
    if (s >= n/2) return;
    int i = 2*s, target = idx[i]+w;
    int lo = s+1, hi = n/2;
    while (lo < hi) {
        int mid = (lo+hi)/2;
        if (idx[2*mid] < target) lo = mid+1;
        else hi = mid;
    }
    int j = 2*lo, k = 0;
    for (; k < 4 && j+2*k < n; ++k) {
        if (idx[i+2*k] != idx[i]+2*k || idx[j+2*k] != target+2*k ||
            phase[i+2*k] != phase[i] || phase[j+2*k] != phase[i]) break;
    }
    out[s] = make_int2(j,k);
}

// Each warp owns adjacent targets. Reuse each FP64 coupling across 16 input
// vectors, keeping the CPU's pad order and avoiding an n x pad dense matrix.
constexpr int batch = 16;
__global__ void drive(int n, int w, int pads, int words, const int *idx,
                      const int2 *pos, const double *charge, double *dst) {
    int i = blockIdx.x*blockDim.x + threadIdx.x;
    if (i >= n) return;
    int y = idx[i]/w, z = idx[i]%w;
    for (int first = blockIdx.y*batch; first < words; first += gridDim.y*batch) {
        double sum[batch] = {};
        for (int p = 0; p < pads; ++p) {
            int2 pin = pos[p];
            for (int j = 0; j < 2; ++j) {
                double2 a = db17_kernel(y-pin.x, z-(2*pin.y+j));
                const double *q = charge + (size_t(2)*p+j)*words + first;
                #pragma unroll
                for (int k = 0; k < batch; ++k)
                    if (first+k < words) sum[k] += a.x*q[k]+a.y;
            }
        }
        #pragma unroll
        for (int k = 0; k < batch; ++k)
            if (first+k < words) dst[size_t(first+k)*n+i] = sum[k];
    }
}
} // namespace

extern "C" int db17_inputs(int n, int w, int pads, int words, const int3 *layout,
                           const int2 *pos, const double *charge, int *idx, int *phase,
                           double *drivers, int2 *spans) {
    if (n < 2 || (n&1) || w < 4 || pads < 1 || words < 1) return -2;
    try {
        const int sites = n/2;
        const size_t nq = size_t(2)*pads*words, nv = size_t(n)*words;
        Buffer<int3> grid(sites);
        Buffer<int2> pins(pads), ranges(sites);
        Buffer<double> q(nq), v(nv);
        Buffer<int> ix(n), ph(n);
        grid.load(layout,sites);
        pins.load(pos,pads);
        q.load(charge,nq);
        constexpr int block = 128;
        expand<<<(sites+block-1)/block,block>>>(sites,w,grid.p,ix.p,ph.p);
        check(cudaGetLastError());
        windows<<<(sites+block-1)/block,block>>>(n,w,ix.p,ph.p,ranges.p);
        check(cudaGetLastError());
        dim3 groups((n+block-1)/block,std::min(65535,1+(words-1)/batch));
        drive<<<groups,block>>>(n,w,pads,words,ix.p,pins.p,q.p,v.p);
        check(cudaGetLastError());
        ix.save(idx,n);
        ph.save(phase,n);
        ranges.save(spans,sites);
        v.save(drivers,nv);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr,"DB17 input field: %s\n",e.what());
        return -1;
    }
}
