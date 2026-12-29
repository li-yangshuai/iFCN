// CPU-only checks for the sparse paper implementation. This target does not
// require the GUI, a Python parser or a CUDA device.
#include "layout/large2ddwave/sparse/SparseSearch.h"

#include <climits>
#include <sstream>
#include <stdexcept>

using namespace ifcn::topowave;
using namespace ifcn::topowave::sparse;

static void check(bool condition, const char *message)
{
    if (!condition)
        throw std::logic_error(message);
}

static void checkIntervals()
{
    Wall wall(11);
    std::vector<int> dense(11);
    for (auto [left, right] : {std::pair{1, 8}, {4, 9}, {3, 5}, {0, 0}, {8, 10}}) {
        const int height = wall.get(left, right) + 1;
        wall.raise(left, right, height);
        std::fill(dense.begin() + left, dense.begin() + right + 1, height);
        for (int l = 0; l < 11; ++l)
            for (int r = l; r < 11; ++r)
                check(wall.get(l, r) == *std::max_element(dense.begin() + l, dense.begin() + r + 1),
                      "sparse interval query differs from a row scan");
    }
    wall.reset();
    check(wall.get(0, 10) == 0, "wall reset");
}

// Count strict intersections by testing every ordered pair of wire segments.
static long long crossings(const Circuit &g, const Candidate &c, const Orders &xy)
{
    const auto &x = xy[0], &y = xy[1];
    long long count = 0;
    for (int i = 0; i < int(g.arcs.size()); ++i) {
        const auto [u, v] = g.arcs[i];
        const int col = x[c.ports[i] ? u : v];
        for (int j = 0; j < int(g.arcs.size()); ++j) {
            const auto [p, q] = g.arcs[j];
            const int row = y[c.ports[j] ? q : p];
            if (x[p] < col && col < x[q] && y[u] < row && row < y[v])
                ++count;
        }
    }
    return count;
}

int main()
{
    checkIntervals();
    std::istringstream input("7 3 8\n0 2\n1 1\n2 0\n3 3\n4 4\n5 5\n6 6\n"
                             "0 3 0\n1 3 1\n1 4 0\n2 4 1\n3 5 0\n4 5 1\n3 6 1\n4 6 0\n");
    const auto g = readSeed(input);
    const auto orders = waveOrders(g.n, g.inputs, g.arcs);
    const Starts starts{g.initial, orders[0], orders[1], orders[2]};
    const Batch batch(g, starts);
    std::vector<Metrics> layouts(candidateCount);
    Scores scores;
    Engine engine(g);
    bool hasCrossings = false;
    for (int k = 0; k < candidateCount; ++k) {
        const auto &c = batch.candidates[k];
        const auto packed = engine.pack(c);
        scores.insert(scores.end(), {packed.w, packed.h, packed.L});
        const auto before = crossings(g, c, engine.xy);
        const auto final = engine.compact(c);
        layouts[k] = final;
        check(final.C == before && final.C == crossings(g, c, engine.xy), "crossing mismatch");
        check(final.area() <= packed.area(), "area grew during compaction");
        hasCrossings |= final.C > 0;
    }
    check(hasCrossings, "test needs a nonzero crossing count");
    const auto active = screenCandidates(scores, false);
    for (int i = 0; i < candidateCount; i += variantsPerStart)
        for (int v : {0, 1, 8, 9})
            check(active[i + v], "missing original-port candidate");
    const int base = chooseLayout(layouts, active, variantsPerStart, false, false, LLONG_MAX);
    const auto cap = layouts[base].area();
    const int best = chooseLayout(layouts, active, variantsPerStart, true, true, cap);
    check(layouts[best].area() <= cap && layouts[best].C <= layouts[base].C,
          "balanced selection exceeds reference");
}
