#include "CudaPacking.h"

#include <cuda_runtime.h>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace ifcn_cuda {
namespace {

constexpr int lanes = 32;
constexpr unsigned warp = 0xffffffffu;
constexpr int maxNodes = 8255;
using Track = unsigned short;
static_assert(2 * maxNodes <= std::numeric_limits<Track>::max());

enum Failure { InvalidOrder = -1, InvalidInterval = -2, Overflow = -3, InputOrder = -4, Alignment = -5 };

__device__ void reject(int *score, Failure reason)
{
    if (threadIdx.x == 0)
        score[0] = reason;
}

// A block is one warp tracing one candidate. Each scan prefetches intervals
// for 32 nodes, then cooperatively reads and raises the wall in rank order.
__global__ void trial(int n, int inputs, const int *degree, const int *slots, int *scores)
{
    const int lane = threadIdx.x;
    const int *data = slots + std::size_t(blockIdx.x) * (8 * n);
    int *score = scores + std::size_t(blockIdx.x) * 3;
    extern __shared__ Track scratch[];
    Track *wall = scratch, *x = wall + 2 * n, *y = x + n;
    Track *launchOrder = y + n, *staged = launchOrder + inputs;

    // Check both permutations and the endpoint IDs before indirect indexing.
    bool valid = true;
    for (int a = 0; a < 2; ++a) {
        const int *order = data + 4 * n * a;
        for (int i = lane; i < n; i += lanes) {
            const int v = order[i];
            valid = valid && v >= 0 && v < n && order[n + v] == i &&
                    order[2 * n + i] >= 0 && order[2 * n + i] < n &&
                    order[3 * n + i] >= 0 && order[3 * n + i] < n;
        }
    }
    if (!__all_sync(warp, valid))
        return reject(score, InvalidOrder);

    int extent[2] = {}, wire = 0;
    bool redo = false;
    // Pair -1 places inputs, then pairs 0..4 reproduce Optimizer::pack().
    for (int stage = -2; stage < 10; ++stage) {
        const int a = (stage + 2) % 2;
        const int *order = data + 4 * n * a;
        const int *otherRank = data + 4 * n * (1 - a) + n;
        Track *pos = a ? y : x;
        if (stage >= 0 && a == 0) {
            if (stage == 8) {
                // Only input coordinates survive into the new X/Y scans.
                for (int i = lane; i < inputs; i += lanes) {
                    const int v = launchOrder[i];
                    x[v] = data[n + v];
                    y[v] = data[5 * n + v];
                }
                __syncwarp();
            }

            // Align all inputs to one diagonal. Save the prefix sums in a
            // separate array until the following batch has read its left gap.
            int launch = 0;
            for (int base = 0; base < inputs; base += lanes) {
                const int i = base + lane;
                int delta = 0;
                if (i > 0 && i < inputs) {
                    const int u = launchOrder[i - 1], v = launchOrder[i];
                    delta = max(int(x[v]) - x[u], int(y[u]) - y[v]);
                }
                for (int offset = 1; offset < lanes; offset *= 2) {
                    const int preceding = __shfl_up_sync(warp, delta, offset);
                    if (lane >= offset)
                        delta += preceding;
                }
                const int next = launch + delta;
                launch = __shfl_sync(warp, next, lanes - 1);
                if (launch >= 2 * n)
                    return reject(score, Overflow);
                if (i < inputs)
                    staged[i] = next;
            }
            __syncwarp();
            for (int i = lane; i < inputs; i += lanes) {
                const int v = launchOrder[i];
                x[v] = staged[i];
                y[v] = launch - staged[i];
            }
            __syncwarp();
            redo = false;
            wire = 0;
        }

        for (int i = lane; i < 2 * n; i += lanes)
            wall[i] = 0;
        __syncwarp();

        int count = 0, previous = -1, gap = 0, highest = 0;
        for (int base = 0; base < n && (stage >= 0 || count < inputs); base += lanes) {
            const int u = base + lane < n ? order[base + lane] : 0;
            const int lower = order[2 * n + u], upper = order[3 * n + u];
            const int left = stage >= 0 && a ? x[lower] : otherRank[lower];
            const int right = stage >= 0 && a ? x[upper] : otherRank[upper];
            if (__any_sync(warp, left < 0 || left > right || right >= 2 * n))
                return reject(score, InvalidInterval);
            const int weight = degree[u];
            int coordinate = 0;
            for (int k = 0; k < min(lanes, n - base); ++k) {
                const int v = __shfl_sync(warp, u, k);
                const int lo = __shfl_sync(warp, left, k);
                const int hi = __shfl_sync(warp, right, k);
                int h = 0;
                for (int j = lo + lane; j <= hi; j += lanes)
                    h = max(h, int(wall[j]));
                h = __reduce_max_sync(warp, h);
                if (v < inputs) {
                    if (stage < 0) {
                        h = max(h, previous + 1);
                        previous = h;
                        if (a == 0 && lane == 0)
                            launchOrder[count] = v;
                        if (a == 1 && launchOrder[inputs - 1 - count] != v)
                            return reject(score, InputOrder);
                        ++count;
                    } else {
                        const int old = pos[v];
                        if (old + gap < h) {
                            gap = h - old;
                            redo = true;
                        }
                        h = old + gap;
                    }
                }
                if (h >= 2 * n)
                    return reject(score, Overflow);
                __syncwarp();
                if (lane == k) {
                    coordinate = h;
                    pos[v] = h;
                }
                highest = max(highest, h);
                for (int j = lo + lane; j <= hi; j += lanes)
                    wall[j] = h + 1;
                __syncwarp();
                if (stage < 0 && count == inputs)
                    break;
            }
            if (stage >= 0 && base + lane < n)
                wire += coordinate * weight;
        }
        extent[a] = highest + 1;
        if (stage >= 0 && a == 1 && !redo)
            break;
    }
    if (redo)
        return reject(score, Alignment);
    const int total = __reduce_add_sync(warp, wire);
    if (lane == 0) {
        score[0] = extent[0];
        score[1] = extent[1];
        score[2] = total;
    }
}

struct Evaluator {
    int n = 0, inputs = 0, capacity = 0, scratch = 0;
    int *slots = nullptr, *scores = nullptr;
    int *deviceSlots = nullptr, *deviceScores = nullptr, *degree = nullptr;
    cudaStream_t stream = nullptr;
} ctx;

// The launcher may choose CPU fallback only for unavailable devices or
// failed initialization (3). Invalid states or failed evaluations are fatal (2).
[[noreturn]] void fail(int status, const char *message)
{
    std::fprintf(stderr, "CUDA track packing: %s\n", message);
    std::exit(status);
}

void check(cudaError_t error, const char *operation, int status = 2)
{
    if (error != cudaSuccess) {
        std::fprintf(stderr, "CUDA track packing: %s: %s (%s)\n", operation,
                     cudaGetErrorString(error), cudaGetErrorName(error));
        std::exit(status);
    }
}

const char *reason(int code)
{
    switch (code) {
    case InvalidOrder: return "invalid permutation or endpoint ID";
    case InvalidInterval: return "invalid track interval";
    case Overflow: return "track packing overflow";
    case InputOrder: return "inputs must have opposite axis orders";
    case Alignment: return "input synchronization failed";
    default: return "missing or invalid score";
    }
}

} // namespace

int *initialize(int n, int inputs, const int *degree, int capacity)
{
    if (ctx.slots || n < 2 || n > maxNodes || inputs < 1 || inputs >= n || !degree ||
        capacity <= 0 || std::size_t(capacity) > std::numeric_limits<std::size_t>::max() / (8 * n * sizeof(int)))
        fail(2, "invalid dimensions or duplicate initialization");
    for (int v = 0; v < n; ++v)
        if (degree[v] < -2 || degree[v] > 2)
            fail(2, "invalid signed node degree");

    int devices = 0;
    check(cudaGetDeviceCount(&devices), "device discovery", 3);
    if (devices == 0)
        fail(3, "no visible CUDA device");
    ctx.scratch = (4 * n + 2 * inputs) * sizeof(Track);
    cudaDeviceProp prop{};
    int chosen = -1;
    for (int id = 0; id < devices; ++id) {
        check(cudaGetDeviceProperties(&prop, id), "device properties", 3);
        if (prop.major >= 8 && prop.warpSize == lanes && capacity <= prop.maxGridSize[0] &&
            std::size_t(ctx.scratch) <= prop.sharedMemPerBlockOptin) {
            chosen = id;
            break;
        }
    }
    if (chosen < 0) {
        std::fprintf(stderr, "CUDA track packing: need compute capability 8.0+, 32-lane warps, "
                     "%d bytes shared memory per block and %d blocks\n", ctx.scratch, capacity);
        std::exit(3);
    }
    check(cudaSetDevice(chosen), "device selection", 3);
    cudaFuncAttributes attr{};
    check(cudaFuncGetAttributes(&attr, trial), "loading packing kernel", 3);
    if (attr.maxThreadsPerBlock < lanes ||
        attr.sharedSizeBytes + ctx.scratch > prop.sharedMemPerBlockOptin)
        fail(3, "packing kernel exceeds the device's block resource limit");
    if (attr.sharedSizeBytes + ctx.scratch > prop.sharedMemPerBlock)
        check(cudaFuncSetAttribute(trial, cudaFuncAttributeMaxDynamicSharedMemorySize, ctx.scratch),
              "enabling extended shared memory", 3);

    ctx.n = n;
    ctx.inputs = inputs;
    ctx.capacity = capacity;
    const auto slotBytes = std::size_t(capacity) * 8 * n * sizeof(int);
    const auto scoreBytes = std::size_t(capacity) * 3 * sizeof(int);
    check(cudaStreamCreateWithFlags(&ctx.stream, cudaStreamNonBlocking), "creating stream", 3);
    check(cudaMallocHost(&ctx.slots, slotBytes), "allocating pinned rank buffer", 3);
    check(cudaMallocHost(&ctx.scores, scoreBytes), "allocating pinned score buffer", 3);
    check(cudaMalloc(&ctx.deviceSlots, slotBytes), "allocating rank buffer", 3);
    check(cudaMalloc(&ctx.deviceScores, scoreBytes), "allocating score buffer", 3);
    check(cudaMalloc(&ctx.degree, n * sizeof(int)), "allocating degrees", 3);
    check(cudaMemcpyAsync(ctx.degree, degree, n * sizeof(int), cudaMemcpyHostToDevice, ctx.stream),
          "copying degrees", 3);
    check(cudaStreamSynchronize(ctx.stream), "initializing evaluator", 3);
    std::fprintf(stderr, "IFCN_GPU_NAME %s\n", prop.name);
    return ctx.slots;
}

const int *evaluate(int count)
{
    if (!ctx.slots || count < 0 || count > ctx.capacity)
        fail(2, "invalid batch size or uninitialized evaluator");
    if (count == 0)
        return ctx.scores;
    const auto scoreBytes = std::size_t(count) * 3 * sizeof(int);
    check(cudaMemcpyAsync(ctx.deviceSlots, ctx.slots, std::size_t(count) * 8 * ctx.n * sizeof(int),
                          cudaMemcpyHostToDevice, ctx.stream), "copying batch");
    check(cudaMemsetAsync(ctx.deviceScores, 0, scoreBytes, ctx.stream), "clearing scores");
    trial<<<count, lanes, ctx.scratch, ctx.stream>>>(ctx.n, ctx.inputs, ctx.degree, ctx.deviceSlots, ctx.deviceScores);
    check(cudaGetLastError(), "launching packing kernel");
    check(cudaMemcpyAsync(ctx.scores, ctx.deviceScores, scoreBytes, cudaMemcpyDeviceToHost, ctx.stream),
          "reading packing scores");
    check(cudaStreamSynchronize(ctx.stream), "executing packing kernel");
    for (int i = 0; i < count; ++i) {
        const int *s = ctx.scores + std::size_t(i) * 3;
        if (s[0] <= 0 || s[1] <= 0 || s[0] > 2 * ctx.n || s[1] > 2 * ctx.n || s[2] < 0) {
            std::fprintf(stderr, "CUDA track packing: candidate %d: %s\n", i, reason(s[0]));
            std::exit(2);
        }
    }
    return ctx.scores;
}

void finish()
{
    if (!ctx.slots)
        return;
    check(cudaFree(ctx.degree), "freeing degrees");
    check(cudaFree(ctx.deviceScores), "freeing score buffer");
    check(cudaFree(ctx.deviceSlots), "freeing rank buffer");
    check(cudaFreeHost(ctx.scores), "freeing pinned score buffer");
    check(cudaFreeHost(ctx.slots), "freeing pinned rank buffer");
    check(cudaStreamDestroy(ctx.stream), "destroying stream");
    ctx = {};
}

} // namespace ifcn_cuda
