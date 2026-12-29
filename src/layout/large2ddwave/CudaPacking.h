#pragma once

namespace ifcn_cuda {

// Single evaluator per search process. The caller fills count <= capacity
// slots. Each slot has 8*n ints: X then Y, each containing the order,
// inverse ranks, lower endpoint IDs and upper endpoint IDs (n ints each).
// degree[v] is incoming minus outgoing degree. Both buffers remain owned
// by the evaluator. evaluate() overwrites the previous [width,height,wire]
// triples. The result describes raw track packing, before compaction.
int *initialize(int n, int inputs, const int *degree, int capacity);
const int *evaluate(int count);
void finish();

} // namespace ifcn_cuda
