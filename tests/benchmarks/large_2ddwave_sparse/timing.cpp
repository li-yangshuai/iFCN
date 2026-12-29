// Measure trial packing only. Both backends consume the same Batch.
#include <omp.h>
#include "sparse/SparseSearch.h"
#include "sparse/trial_gpu.h"

#include <algorithm>
#include <climits>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace std;
using namespace ifcn::topowave;
using namespace ifcn::topowave::sparse;

int main(int argc, char **argv) try
{
    if (argc != 2)
        return 2;
    const string name = argv[1];
    ifstream f("inputs/" + name + "/seed.txt"), bin("work/" + name + ".bin", ios::binary);
    const Circuit graph = readSeed(f);
    const auto starts = readStarts(bin, graph);
    omp_set_dynamic(0);
    omp_set_num_threads(8);
    const Batch batch(graph, starts);
    constexpr int B = candidateCount;
    Scores ref(3 * B), score(3 * B);
    auto cpu = [&](int threads, int count) {
        // Allocate the working wall once per thread inside the timing window.
#pragma omp parallel num_threads(threads) if (threads > 1)
        {
            if (omp_get_num_threads() != threads)
                abort();
            Engine e(graph);
#pragma omp for schedule(dynamic, 1)
            for (int k = 0; k < count; k++) {
                const auto t = e.pack(batch.candidates[k]);
                score[3 * k] = t.w;
                score[3 * k + 1] = t.h;
                score[3 * k + 2] = t.L;
            }
        }
    };
    auto gpu = [&] {
        if (trial_gpu(graph.n, graph.inputs, B, graph.degree.data(), batch.slots.data(), score.data()))
            throw logic_error("CUDA failure");
    };
    // Exclude context creation and PTX JIT. Every measured call includes
    // GPU allocation, initialization, both transfers and cudaFree.
    gpu();
    ref = score;
    cpu(1, 1);
    cpu(8, 8);
    array<array<double, 3>, 3> times;
    for (int rep = 0; rep < 3; ++rep) {
        // Rotate timing order to sample all three positions for each method.
        for (int j = 0; j < 3; ++j) {
            const int method = (j + rep) % 3;
            fill(score.begin(), score.end(), -1);
            auto start = Clock::now();
            if (method == 2)
                gpu();
            else
                cpu(method == 0 ? 1 : 8, B);
            times[method][rep] = elapsed(start);
            if (score != ref)
                throw logic_error("CPU/CUDA trial mismatch");
        }
    }
    auto median = [](array<double, 3> a) {
        sort(a.begin(), a.end());
        return a[1];
    };
    double c1 = median(times[0]), c8 = median(times[1]), g = median(times[2]);
    cout << name << ',' << graph.n << ',' << B << ",3," << B << "," << fixed << setprecision(9) << c1 << ',' << c8
         << ',' << g << ',' << c1 / g << ',' << c8 / g;
    for (auto &row : times)
        for (auto t : row)
            cout << ',' << t;
    cout << '\n';
}
catch (const exception &e)
{
    cerr << "timing: " << e.what() << '\n';
    return 1;
}
