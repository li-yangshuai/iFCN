#include "SparseSearch.h"

#include <stdexcept>

namespace ifcn::topowave::sparse {

void Incident::add(int edge)
{
    if (count == int(edges.size()))
        throw std::invalid_argument("vertex degree exceeds four");
    edges[count++] = edge;
}

// Edges sharing an input port pair or an output port pair must flip together.
// Traversal in input order makes the group ID stable across all four starts.
static void groupPorts(Circuit &g)
{
    g.component.assign(g.arcs.size(), -1);
    for (int k = 0; k < int(g.arcs.size()); ++k) {
        if (g.component[k] >= 0)
            continue;
        std::vector<int> stack{k};
        g.component[k] = k;
        while (!stack.empty()) {
            const int i = stack.back();
            stack.pop_back();
            const auto [u, v] = g.arcs[i];
            for (int node : {u, v}) {
                for (int j : g.nodes[node]) {
                    if (g.component[j] < 0 && (g.arcs[j].source == u || g.arcs[j].target == v)) {
                        g.component[j] = k;
                        stack.push_back(j);
                    }
                }
            }
        }
    }
}

static void checkOrder(const Circuit &g, const Orders &orders)
{
    std::vector<int> rank(g.n);
    for (const auto &axis : orders) {
        std::fill(rank.begin(), rank.end(), -1);
        for (int j = 0; j < g.n; ++j) {
            const int v = axis[j];
            if (v < 0 || v >= g.n || rank[v] != -1)
                throw std::invalid_argument("invalid order permutation");
            if ((v < g.inputs) != (j < g.inputs))
                throw std::invalid_argument("primary inputs must come first");
            rank[v] = j;
        }
        for (const auto &edge : g.arcs)
            if (rank[edge.source] >= rank[edge.target])
                throw std::invalid_argument("non-topological order");
    }
    for (int i = 0; i < g.inputs; ++i)
        if (orders[0][i] != orders[1][g.inputs - 1 - i])
            throw std::invalid_argument("primary input orders must be opposite");
}

Circuit readSeed(std::istream &input)
{
    Circuit g{};
    int m;
    if (!(input >> g.n >> g.inputs >> m) || g.n < 2 || g.n > maxNodes ||
        g.inputs < 1 || g.inputs >= g.n || m < 1 || m > 2 * g.n)
        throw std::invalid_argument("invalid sparse seed dimensions");
    for (auto &axis : g.initial)
        axis.assign(g.n, -1);
    for (int v = 0; v < g.n; ++v) {
        for (auto &axis : g.initial) {
            int rank;
            if (!(input >> rank) || rank < 0 || rank >= g.n || axis[rank] != -1)
                throw std::invalid_argument("invalid seed rank");
            axis[rank] = v;
        }
    }
    g.nodes.resize(g.n);
    g.degree.assign(g.n, 0);
    g.arcs.resize(m);
    g.ports.resize(m);
    std::vector<unsigned> used(g.n);
    for (int i = 0; i < m; ++i) {
        int u, v, d;
        if (!(input >> u >> v >> d) || u < 0 || u >= g.n || v < g.inputs ||
            v >= g.n || (d != 0 && d != 1))
            throw std::invalid_argument("invalid seed edge");
        // Bits 0/1 are output directions, bits 2/3 input directions.
        if ((used[u] & (1u << d)) || (used[v] & (4u << d)))
            throw std::invalid_argument("conflicting port directions");
        used[u] |= 1u << d;
        used[v] |= 4u << d;
        g.arcs[i] = {u, v};
        g.ports[i] = d;
        g.nodes[u].add(i);
        g.nodes[v].add(i);
        --g.degree[u];
        ++g.degree[v];
    }
    checkOrder(g, g.initial);
    groupPorts(g);
    return g;
}

Starts readStarts(std::istream &binary, const Circuit &graph)
{
    Starts starts;
    for (auto &seed : starts) {
        for (auto &axis : seed) {
            axis.resize(graph.n);
            if (!binary.read(reinterpret_cast<char *>(axis.data()), graph.n * sizeof(int)))
                throw std::invalid_argument("truncated binary order file");
        }
        checkOrder(graph, seed);
    }
    if (starts.front() != graph.initial)
        throw std::invalid_argument("ALAP start does not match seed");
    return starts;
}

} // namespace ifcn::topowave::sparse
