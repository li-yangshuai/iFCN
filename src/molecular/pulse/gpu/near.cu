// Build the DB17 near-field CSR in the same spatial order as screen.near_stencil.
#include <cuda_runtime.h>
#include <cub/device/device_scan.cuh>
#include <climits>
#include <cstdio>
#include <stdexcept>
#include "db17.cuh"

namespace {
void check_cuda(cudaError_t status) {
    if (status != cudaSuccess) throw std::runtime_error(cudaGetErrorString(status));
}

template<class T> struct Buffer {
    T *p = nullptr;
    explicit Buffer(size_t count) {
        if (count) check_cuda(cudaMalloc(&p, count * sizeof(T)));
    }
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer() { if (p) cudaFree(p); }
};

__global__ void scatter_ids(int n, const int *idx, int *grid) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i < n) grid[idx[i]] = i + 1;  // zero marks an unoccupied location
}

// Count first, then write into disjoint slices of the scanned offsets. Clip
// each coordinate separately so a neighbor never wraps across a grid edge.
template<bool write>
__global__ void neighbors(int n, int h, int w, int radius, const int *idx,
                          const int *grid, long long *offset, int *ptr,
                          int *cols, double *vals) {
    int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    int y = idx[i] / w, z = idx[i] % w;
    int first_y = max(-radius / 2, -y), last_y = min(radius / 2, h - 1 - y);
    int first_z = max(-radius, -z), last_z = min(radius, w - 1 - z);
    int at = write ? int(offset[i]) : 0;
    for (int dy = first_y; dy <= last_y; ++dy) {
        long long remaining = 1LL * radius * radius - 4LL * dy * dy;
        int base = (y + dy) * w + z;
        for (int dz = first_z; dz <= last_z; ++dz) {
            if ((!dy && !dz) || 1LL * dz * dz > remaining) continue;
            int id = grid[base + dz];
            if (!id) continue;
            if constexpr (write) {
                cols[at] = id - 1;
                vals[at] = db17_kernel(dy, dz).x;
            }
            ++at;
        }
    }
    if constexpr (write) {
        ptr[i + 1] = at;
        if (!i) ptr[0] = 0;
    } else {
        offset[i + 1] = at;
        if (!i) offset[0] = 0;
    }
}
} // namespace

extern "C" int db17_near(int n, int h, int w, int radius, const int *idx,
                         int *ptr, int *cols, double *vals, int capacity) {
    try {
        if (n <= 0 || n == INT_MAX || h <= 0 || w <= 0 || 1LL*h*w > INT_MAX ||
            n > h*w || radius < 0 || capacity < 0 || !idx || !ptr)
            throw std::invalid_argument("invalid dimensions or buffers");
        for (int i = 0; i < n; ++i)
            if (idx[i] < 0 || idx[i] >= h*w || (i && idx[i] <= idx[i - 1]))
                throw std::invalid_argument("invalid or unsorted grid locations");

        constexpr int threads = 256;
        int blocks = 1 + (n - 1) / threads;
        Buffer<int> locations(n), grid(h*w), rows(n + 1);
        Buffer<long long> offsets(n + 1);
        check_cuda(cudaMemcpy(locations.p, idx, n*sizeof(int), cudaMemcpyHostToDevice));
        check_cuda(cudaMemset(grid.p, 0, size_t(h)*w*sizeof(int)));
        scatter_ids<<<blocks, threads>>>(n, locations.p, grid.p);
        check_cuda(cudaGetLastError());
        neighbors<false><<<blocks, threads>>>(n, h, w, radius, locations.p, grid.p,
                                              offsets.p, nullptr, nullptr, nullptr);
        check_cuda(cudaGetLastError());

        // Scan in 64 bits so an oversized CSR cannot wrap into a valid capacity.
        size_t bytes = 0;
        check_cuda(cub::DeviceScan::InclusiveSum(nullptr, bytes, offsets.p, offsets.p, n + 1));
        Buffer<unsigned char> scratch(bytes);
        check_cuda(cub::DeviceScan::InclusiveSum(scratch.p, bytes, offsets.p, offsets.p, n + 1));
        long long nnz;
        check_cuda(cudaMemcpy(&nnz, offsets.p + n, sizeof(nnz), cudaMemcpyDeviceToHost));
        if (nnz < 0 || nnz > capacity || (nnz && (!cols || !vals)))
            throw std::invalid_argument("insufficient CSR output capacity");
        Buffer<int> columns(nnz);
        Buffer<double> weights(nnz);
        neighbors<true><<<blocks, threads>>>(n, h, w, radius, locations.p, grid.p,
                                             offsets.p, rows.p, columns.p, weights.p);
        check_cuda(cudaGetLastError());
        check_cuda(cudaMemcpy(ptr, rows.p, (n + 1)*sizeof(int), cudaMemcpyDeviceToHost));
        if (nnz) {
            check_cuda(cudaMemcpy(cols, columns.p, nnz*sizeof(int), cudaMemcpyDeviceToHost));
            check_cuda(cudaMemcpy(vals, weights.p, nnz*sizeof(double), cudaMemcpyDeviceToHost));
        }
        return 0;
    } catch (const std::invalid_argument &e) {
        std::fprintf(stderr, "DB17 near: %s\n", e.what());
        return -2;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "DB17 near CUDA: %s\n", e.what());
        return -1;
    }
}
