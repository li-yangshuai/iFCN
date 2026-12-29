// Exact large-circuit packing for the input-prefix subset of 2DDWave-LGD Large.
// Original algorithm for processing an interval in O(log n) range operations.
#include "trial_gpu.h"
#include <cuda_runtime.h>
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <limits>

namespace {
constexpr unsigned full = 0xffffffffu;
constexpr int warp_lanes = 32;
// Keep command execution bounded independently of the total circuit size.
constexpr int chunk = 16384;
constexpr int max_nodes = 1 << 26;

__device__ void fail_slot(long long *score, int reason)
{
    if (threadIdx.x == 0)
        score[0] = -reason;
}

// Each warp packs one candidate. Prior intervals raise the next available
// coordinate everywhere that they intersect the current closed interval [l,r].
// A prior interval intersects [l,r] iff it covers l or starts in [l,r].
//   cover[b] = maximum next coordinate of a prior interval with block b in
//              its canonical dyadic decomposition
//   start[b] = maximum next coordinate of a prior interval starting inside b
// Query cover along the path containing l, and start on the canonical blocks
// of [l,r]. A level has at most two such blocks. The warp handles the levels
// simultaneously. Insertion updates the same sets of blocks in reverse roles.
template<int axis>
__global__ void scan(int n, int inputs, int height, int begin, int stop,
                     const int *degree, const int *slots, int *all_x,
                     int *storage, long long *scores)
{
    const int lane = threadIdx.x;
    const int id = blockIdx.x;
    long long *score = scores + 3u * id;
    if (score[0] < 0) return;
    const int *src = slots + std::size_t(id) * 8 * n;
    const int *order = src + axis * 4 * n;
    const int *other = src + (1 - axis) * 4 * n;
    int *x = all_x + std::size_t(id) * n;
    const int pitch = 2 << height;
    int *cover = storage + std::size_t(id) * pitch * 2;
    int *start = cover + pitch;
    const int level = min(lane, height);
    const int offset = 1 << (height - level);
    const int tail_mask = (1 << level) - 1;
    int extent = 0;
    long long wire = 0;
    for (int base = begin; base < stop; base += warp_lanes) {
        const int i = base + lane;
        const bool live = i < stop;
        const int v = live ? order[i] : 0;
        if (__any_sync(full, v < 0 || v >= n))
            return fail_slot(score, 1);
        int low = order[2*n + v], high = order[3*n + v];
        if (__any_sync(full, live && (order[n+v] != i || low < 0 || low >= n ||
                high < 0 || high >= n || (v < inputs) != (i < inputs) ||
                (i < inputs && other[inputs-1-i] != v) ||
                degree[v] < -2 || degree[v] > 2)))
            return fail_slot(score, 2);
        const int lo = !live ? 0 : (axis ? x[low] : other[n + low]);
        const int hi = !live ? 0 : (axis ? x[high] : other[n + high]);
        if (__any_sync(full, lo < 0 || lo > hi || hi >= n))
            return fail_slot(score, 3);
        int position = 0;
        #pragma unroll 1
        for (int j = 0; j < min(stop - base, warp_lanes); ++j) {
            const int l = __shfl_sync(full, lo, j);
            const int r = __shfl_sync(full, hi, j);
            const int point = offset + (l >> level);
            const int a = (l + tail_mask) >> level;
            const int b = (r + 1) >> level;
            const bool left = lane <= height && a < b && (a & 1);
            const bool right = lane <= height && a < b && (b & 1);
            const int old = lane <= height ? start[point] : 0;
            int val = lane <= height ? cover[point] : 0;
            if (left) val = max(val, start[offset + a]);
            if (right) val = max(val, start[offset + b - 1]);
            int h = __reduce_max_sync(full, val);
            // With a strict prefix, the first t inputs occupy 0..t-1.
            // No predecessor can raise their next coordinate above t.
            // Reversed input orders already give a common launch wave.
            if (h > base + j) return fail_slot(score, 4);
            if (base + j < inputs) h = base + j;
            if (lane == j) position = h;
            extent = max(extent, h + 1);
            __syncwarp();
            if (lane <= height && old <= h) start[point] = h + 1;
            // A previously stored interval at the same canonical block
            // necessarily overlaps the current one, so its height is smaller.
            if (left) cover[offset + a] = h + 1;
            if (right) cover[offset + b - 1] = h + 1;
            __syncwarp();
        }
        if (live) {
            if (axis == 0) x[v] = position;
            wire += static_cast<long long>(degree[v]) * position;
        }
    }
    for (int shift = 16; shift; shift >>= 1)
        wire += __shfl_down_sync(full, wire, shift);
    if (lane == 0) {
        if (score[axis] < extent) score[axis] = extent;
        score[2] += wire;
    }
}

struct Buffers {
    int *all = nullptr;
    ~Buffers() { if (all) cudaFree(all); }
};

int error(cudaError_t status, const char *what)
{
    std::fprintf(stderr,"IFCN_GIANT_CUDA %s: %s\n",what,cudaGetErrorString(status));
    return 3;
}
#define GPU(call) do { cudaError_t status_ = (call); if (status_ != cudaSuccess) return error(status_, #call); } while (false)
}

extern "C" int trial_gpu(int n, int inputs, int count, const int *degree,
                         const int *slots, long long *scores)
{
    if (!degree || !slots || !scores || inputs < 1 || inputs >= n ||
        n > max_nodes || count <= 0) return 1;
    int dev;
    cudaDeviceProp prop{};
    GPU(cudaGetDevice(&dev));
    GPU(cudaGetDeviceProperties(&prop,dev));
    if (prop.major < 8 || prop.warpSize != warp_lanes) {
        std::fprintf(stderr, "IFCN_GIANT_CUDA requires sm_80+ with 32-lane warps\n");
        return 3;
    }
    int height = 0;
    while ((1 << height) < n) ++height;
    std::size_t tree = std::size_t(4) << height;
    const std::size_t slot = std::size_t(8) * n;
    const std::size_t words = slot + n + tree + 6;
    std::size_t available,total;
    GPU(cudaMemGetInfo(&available, &total));
    const std::size_t reserve = std::size_t(96) << 20;
    const std::size_t fixed = std::size_t(n) + 1;
    if (available < reserve + sizeof(int) * (fixed + words)) {
        std::fprintf(stderr,"IFCN_GIANT_CUDA insufficient free device memory\n");
        return 3;
    }
    int group = static_cast<int>(std::min<std::size_t>({std::size_t(count), 64,
                    ((available-reserve)/sizeof(int)-fixed)/words}));
    Buffers buf;
    GPU(cudaMalloc(&buf.all, sizeof(int) * (fixed + group * words)));
    // Starting at the base keeps all long long scores naturally aligned.
    long long *out = reinterpret_cast<long long*>(buf.all);
    int *weights = buf.all + 6 * group;
    int *s = weights + n;
    int *x = s + slot * group;
    int *tmp = x + std::size_t(n) * group;
    GPU(cudaMemcpy(weights,degree,sizeof(int)*n,cudaMemcpyHostToDevice));
    std::fprintf(stderr, "IFCN_GPU_NAME %s\n", prop.name);
    for (int first = 0; first < count;) {
        const int batch = std::min(group,count - first);
        GPU(cudaMemcpy(s,slots + first * slot,sizeof(int)*batch*slot,cudaMemcpyHostToDevice));
        GPU(cudaMemset(out,0,sizeof(long long)*3*batch));
        for (int axis = 0; axis < 2; ++axis) {
            GPU(cudaMemset(tmp,0,sizeof(int)*tree*batch));
            for (int begin = 0; begin < n; begin += chunk) {
                const int stop = std::min(n,begin+chunk);
                if (axis == 0)
                    scan<0><<<batch,warp_lanes>>>(n,inputs,height,begin,stop,weights,s,x,tmp,out);
                else
                    scan<1><<<batch,warp_lanes>>>(n,inputs,height,begin,stop,weights,s,x,tmp,out);
                GPU(cudaGetLastError());
            }
        }
        GPU(cudaMemcpy(scores+std::size_t(first)*3,out,sizeof(long long)*3*batch,cudaMemcpyDeviceToHost));
        for (int j = 0; j < batch; ++j) {
            const long long *q = scores + std::size_t(first+j)*3;
            if (q[0] < 1 || q[1] < 1 || q[0] > n || q[1] > n || q[2] < 0) {
                std::fprintf(stderr,"IFCN_GIANT_CUDA rejected slot %d (%lld,%lld,%lld)\n",
                             first+j,q[0],q[1],q[2]);
                return 2;
            }
        }
        first += batch;
    }
    return 0;
}
