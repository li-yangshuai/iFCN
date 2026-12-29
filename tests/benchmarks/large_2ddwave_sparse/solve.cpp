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

// Benchmark driver. --cpu-reference evaluates just the four original
// starts. The default runs the complete 64-candidate CPU/CUDA comparison.
int main(int argc, char **argv) try
{
    if (argc != 4 && argc != 5)
        return 2;
    const bool cpuOnly = argc == 5 && string(argv[4]) == "--cpu-reference";
    if (argc == 5 && !cpuOnly)
        return 2;
    const auto total = Clock::now();
    ifstream f(argv[1]), bin(argv[2], ios::binary);
    const Circuit graph = readSeed(f);
    const auto starts = readStarts(bin, graph);
    const int variants = cpuOnly ? 1 : variantsPerStart;
    const int B = startCount * variants;
    const string dir = string(argv[3]) + "/";
    const Batch batch(graph, starts, cpuOnly);
    const auto &s = batch.candidates;
    const double init = elapsed(total);
    Scores score(3 * B);
    const auto gpuStart = Clock::now();
    if (!cpuOnly && trial_gpu(graph.n, graph.inputs, B, graph.degree.data(),
                              batch.slots.data(), score.data()))
        throw logic_error("GPU failure");
    const double gpu = cpuOnly ? 0 : elapsed(gpuStart);
    const auto screen = Clock::now();
    const auto active = screenCandidates(score, cpuOnly);
    vector<Metrics> final(B);
    vector<Orders> loc(B);
    auto run = [&](int k) {
        Engine e(graph);
        auto t = e.pack(s[k]);
        if (!cpuOnly && (t.w != score[3 * k] || t.h != score[3 * k + 1] || t.L != score[3 * k + 2]))
            throw logic_error("CPU/GPU mismatch");
        if (active[k]) {
            final[k] = e.compact(s[k]);
            loc[k] = move(e.xy);
        }
    };
#pragma omp parallel for schedule(dynamic)
    for (int k = 0; k < B; ++k)
        if (active[k])
            run(k);
    double compact = elapsed(screen);
    auto audit = Clock::now();
#pragma omp parallel for schedule(dynamic)
    for (int k = 0; k < B; ++k)
        if (!active[k])
            run(k);
    double verify = elapsed(audit);
    ofstream csv(dir + "candidates.csv"), res(dir + "selected.csv");
    csv.exceptions(ios::failbit | ios::badbit);
    res.exceptions(ios::failbit | ios::badbit);
    csv << "id,order,variant,gpu_width,gpu_height,gpu_wire,match,compact,width,height,area,wire_"
           "length,crossings,sweep_delta\n";
    res << "device,objective,id,width,height,area,wire_length,crossings,area_cap\n";
    const char *names[] = {"ALAP", "adaptive_low", "adaptive_high", "opposed"};
    for (int k = 0; k < B; ++k) {
        auto t = final[k];
        if (cpuOnly)
            continue;
        csv << k << "," << names[k / variants] << "," << k % variants << "," << score[3 * k] << ","
            << score[3 * k + 1] << "," << score[3 * k + 2] << ",1," << active[k] << ",";
        if (active[k])
            csv << t.w << "," << t.h << "," << t.area() << "," << t.L << "," << t.C;
        else
            csv << ",,,,";
        csv << "," << s[k].sweepDelta << "\n";
        if (k % variants < 8 && k % 2 && active[k - 1] && active[k] &&
            t.C - final[k - 1].C != s[k].sweepDelta)
            throw logic_error("rank vs compact crossing delta");
    }
    auto choice = [&](bool hybrid, bool cross, long long cap) {
        return chooseLayout(final, active, variants, hybrid, cross, cap);
    };
    const long long cap = final[choice(false, false, LLONG_MAX)].area();
    set<int> saved;
    for (bool hybrid : {false, true})
        if (!hybrid || !cpuOnly)
            for (string obj : {"area", "cross", "balance"}) {
                int k = choice(hybrid, obj != "area", obj == "balance" ? cap : LLONG_MAX);
                auto t = final[k];
                res << (hybrid ? "gpu" : "cpu") << "," << obj << "," << (cpuOnly ? k * variantsPerStart : k) << ","
                    << t.w << "," << t.h << "," << t.area() << "," << t.L << "," << t.C << ","
                    << (obj == "balance" ? to_string(cap) : "") << "\n";
                if (saved.insert(k).second) {
                    ofstream out(dir + to_string(cpuOnly ? k * variantsPerStart : k) + ".layout");
                    out.exceptions(ios::badbit | ios::failbit);
                    for (int v = 0; v < graph.n; ++v)
                        out << loc[k][0][v] << " " << loc[k][1][v] << "\n";
                    for (auto d : s[k].ports)
                        out << int(d) << "\n";
                }
            }
    cerr << fixed << setprecision(6) << "n=" << graph.n << " m=" << graph.arcs.size() << " trial=" << (cpuOnly ? 0 : B)
         << " compact=" << accumulate(active.begin(), active.end(), 0) << " prepare_s=" << init
         << " gpu_s=" << gpu << " compact_s=" << compact << " replay_inactive_s=" << verify
         << " solver_s=" << elapsed(total) << "\n";
    return 0;
}
catch (const exception &e)
{
    cerr << "solve: " << e.what() << '\n';
    return 1;
}
