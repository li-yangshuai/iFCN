# GPU trial packing for large 2DDWave candidates

Run `./build.sh` with the local CUDA toolkit, then link `trial_gpu.o -lcudart` after the caller's object files. The entry point in [trial_gpu.h](../../../../src/layout/large2ddwave/sparse/trial_gpu.h) consumes the same eight arrays per candidate as the iFCN CUDA packing routine. Its output is three signed 64-bit integers per candidate. The caller must use 64-bit multiplication for area. A nonzero exit code invalidates the entire result.

The two orders must be valid topological permutations. Primary inputs must occupy the prefix of each, with the second prefix reversed relative to the first. The first input then has coordinate zero, and each successive input has coordinate equal to its order index since no previous interval can raise it above that index. Inputs are already aligned on one wave. This makes the two passes equivalent to `Optimizer::pack()` in this setting.

A previous closed interval intersects the current interval [l,r] if and only if it covers l or starts in [l,r]. The kernel keeps maxima of the next free coordinate in two trees.

* The first stores each interval on its maximal dyadic blocks. The query reads the path containing l.
* The second stores the start point on the path to the root. The query reads the maximal dyadic blocks of [l,r].

Each level has at most two canonical blocks. Each warp handles one candidate and its lanes process tree levels in parallel. Each kernel processes at most 16,384 nodes per candidate. The work per candidate is O(n log n) and device memory is O(n). For n nodes and P the next power of two at least n, the device allocation for B candidates is 4 times (n + 1 + B times (9n + 4P + 6)) bytes. Large batches are split automatically.

Only the two trial packing scans and wire length computation take place in this routine. Candidate generation, crossing counts, final compaction, routing validation and any claim of optimality are outside its scope. It requires a CUDA device of compute capability 8.0 or higher and has no CPU fallback.

## Verification

Run `./build.sh --test`. The test harness compares width, height and Manhattan wire length against a simple independent wall scan on 129 small random candidates. It also checks 16 synthetic candidates with known exact answers, including two families at n = 580667 and 64-bit wire lengths. These are synthetic checks, not benchmark results.
