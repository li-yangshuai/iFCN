#pragma once
/* Each candidate contains two records of n integers per field,
 * [x order, x rank, x low, x high, y order, y rank, y low, y high].
 * All node identifiers in 0..inputs-1 must be the first inputs elements of
 * both orders, in reverse relative order. degree[v] = indegree - outdegree.
 * Returned triples are (width, height, wire in tiles). 0 means success.
 * No CPU solver or emulation path is present. Do not use scores on failure.
 */
#ifdef __cplusplus
extern "C"
#endif
int trial_gpu(int n, int inputs, int count, const int *degree,
              const int *slots, long long *scores);
