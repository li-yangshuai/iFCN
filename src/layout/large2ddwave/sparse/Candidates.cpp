#include "SparseSearch.h"
#include "ActiveSegments.h"

#include <cstdint>
#include <numeric>
#include <stdexcept>

namespace ifcn::topowave::sparse {

// Moving u past v changes only tests involving one interval anchored at u
// and a wire incident to v. Evaluate the other orientation separately.
int Candidate::delta(int axis, int u, int v, int sign) const
{
    const auto *rank = field(1 - axis, Rank);
    int change = 0;
    for (int i : graph.nodes[u]) {
        if (graph.anchor(ports, i, axis) != u)
            continue;
        const auto [source, target] = graph.arcs[i];
        for (int j : graph.nodes[v]) {
            const int row = rank[graph.anchor(ports, j, 1 - axis)];
            if (rank[source] < row && row < rank[target])
                change += graph.arcs[j].source == v ? sign : -sign;
        }
    }
    return change;
}

void Candidate::sweep(int axis, bool reverse)
{
    auto *order = field(axis, Order);
    auto *rank = field(axis, Rank);
    for (int k = graph.inputs; k < graph.n - 1; ++k) {
        const int j = reverse ? graph.n - 2 - (k - graph.inputs) : k;
        const int u = order[j], v = order[j + 1];
        bool blocked = false;
        for (int e : graph.nodes[u])
            if (graph.arcs[e].target == v)
                blocked = true;
        if (blocked)
            continue;
        const int d = delta(axis, u, v, 1) + delta(axis, v, u, -1);
        if (d < 0 || (d == 0 && graph.degree[u] < graph.degree[v])) {
            std::swap(order[j], order[j + 1]);
            std::swap(rank[u], rank[v]);
            sweepDelta += d;
        }
    }
}

// Estimate each flip against the current layout. Group gains guide proposals
// only, since simultaneous flips can interact. Engine recounts after packing.
void Candidate::improvePorts()
{
    std::vector<long long> cost(graph.arcs.size());
    for (int a : {0, 1}) {
        ActiveSegments active(graph.n);
        const auto *order = field(a, Order);
        const auto *other = field(1 - a, Rank);
        auto add = [&](int i, int d) { active.add(other[graph.anchor(ports, i, 1 - a)], d); };
        for (int j = 0; j < graph.n; ++j) {
            const int v = order[j];
            for (int i : graph.nodes[v])
                if (graph.arcs[i].target == v)
                    add(i, -1);
            for (int i : graph.nodes[v]) {
                const auto [u, w] = graph.arcs[i];
                const int c = active.inside(other[u], other[w]);
                cost[graph.component[i]] += graph.anchor(ports, i, a) == v ? -c : c;
            }
            for (int i : graph.nodes[v])
                if (graph.arcs[i].source == v)
                    add(i, 1);
        }
    }
    for (int i = 0; i < int(ports.size()); ++i)
        if (cost[graph.component[i]] < 0)
            ports[i] ^= 1;
}

void Candidate::build(const Orders &initial, int variant)
{
    ports = graph.ports;
    sweepDelta = 0;
    for (int a : {0, 1}) {
        auto *order = field(a, Order);
        auto *rank = field(a, Rank);
        std::copy(initial[a].begin(), initial[a].end(), order);
        for (int i = 0; i < graph.n; ++i)
            rank[order[i]] = i;
    }

    // Variant ID: bit 0 enables six sweeps, bits 1-2 choose the port mask,
    // bit 3 enables port adjustment followed by twelve further sweeps.
    const int pattern = (variant >> 1) & 3;
    if (pattern) {
        for (int i = 0; i < int(ports.size()); ++i) {
            std::uint32_t t = std::uint32_t(graph.component[i]) * 2654435761u;
            t ^= t >> 16;
            t *= 2246822519u;
            ports[i] ^= pattern == 1 ? 1 : ((t >> (pattern - 2)) & 1);
        }
    }
    auto sweeps = [&](int count) {
        for (int k = 0; k < count; ++k)
            for (int a : {0, 1})
                sweep(a, k & 1);
    };
    if (variant & 1)
        sweeps(6);
    if (variant & 8) {
        improvePorts();
        sweepDelta = 0;
        sweeps(12);
    }
    for (int a : {0, 1})
        for (Field f : {Low, High})
            std::iota(field(a, f), field(a, f) + graph.n, 0);
    for (int i = 0; i < int(ports.size()); ++i) {
        const auto [u, v] = graph.arcs[i];
        const int d = ports[i];
        int &lo = field(d, Low)[v], &hi = field(1 - d, High)[u];
        if (lo != v || hi != u || field(0, Rank)[u] >= field(0, Rank)[v] ||
            field(1, Rank)[u] >= field(1, Rank)[v])
            throw std::logic_error("topology or port conflict");
        lo = u;
        hi = v;
    }
}

Batch::Batch(const Circuit &graph, const Starts &starts, bool referenceOnly)
{
    const int variants = referenceOnly ? 1 : variantsPerStart;
    const int count = startCount * variants;
    const std::size_t stride = std::size_t(8) * graph.n;
    slots.resize(count * stride);
    candidates.reserve(count);
    for (int k = 0; k < count; ++k)
        candidates.emplace_back(graph, slots.data() + k * stride);
#ifdef _OPENMP
#pragma omp parallel for schedule(dynamic)
#endif
    for (int k = 0; k < count; ++k)
        candidates[k].build(starts[k / variants], k % variants);
}

} // namespace ifcn::topowave::sparse
