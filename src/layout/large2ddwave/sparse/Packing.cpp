#include "SparseSearch.h"
#include "ActiveSegments.h"

#include <algorithm>
#include <numeric>
#include <stdexcept>

namespace ifcn::topowave::sparse {

using std::fill;
using std::logic_error;
using std::max;
using std::max_element;
using std::partial_sum;

// A closed interval stores the next free track. Each write only raises values,
// so the maximum over touched subtrees and the lazy bounds of their ancestors
// suffice. No tree node per tile, no per-unit wire walks.
Wall::Wall(int size) : n(size)
{
    while (N < n)
        N *= 2;
    top.resize(2 * N);
    cover.resize(2 * N);
}

void Wall::reset()
{
    fill(top.begin(), top.end(), 0);
    fill(cover.begin(), cover.end(), 0);
}

int Wall::get(int l, int r) const
{
    if (l < 0 || l > r || r >= n)
        throw logic_error("interval");
    int a = l + N, b = r + N, t = 0;
    for (int x = a, y = b; x <= y; x /= 2, y /= 2) {
        if (x & 1)
            t = max(t, top[x++]);
        if (!(y & 1))
            t = max(t, top[y--]);
    }
    for (a /= 2, b /= 2; a; a /= 2, b /= 2)
        t = max({t, cover[a], cover[b]});
    return t;
}

void Wall::raise(int l, int r, int h)
{
    int a = l + N, b = r + N;
    for (int x = a, y = b; x <= y; x /= 2, y /= 2) {
        if (x & 1) {
            top[x] = cover[x] = h;
            ++x;
        }
        if (!(y & 1)) {
            top[y] = cover[y] = h;
            --y;
        }
    }
    for (a /= 2, b /= 2; a; a /= 2, b /= 2) {
        top[a] = max(top[a], h);
        top[b] = max(top[b], h);
    }
}

Engine::Engine(const Circuit &g) : graph(g), wall(g.n), order(g.n), off(g.n)
{
    for (auto &x : xy)
        x.resize(graph.n);
}

void Engine::sortAxis(int a)
{
    fill(off.begin(), off.end(), 0);
    for (int x : xy[a])
        ++off[x];
    partial_sum(off.begin(), off.end(), off.begin());
    for (int v = graph.n - 1; v >= 0; --v)
        order[--off[xy[a][v]]] = v;
}

Metrics Engine::measure() const
{
    Metrics t;
    t.w = 1 + *max_element(xy[0].begin(), xy[0].end());
    t.h = 1 + *max_element(xy[1].begin(), xy[1].end());
    for (int v = 0; v < graph.n; ++v)
        t.L += static_cast<long long>(graph.degree[v]) * (xy[0][v] + xy[1][v]);
    return t;
}

Metrics Engine::pack(const Candidate &s)
{
    for (int a : {0, 1}) {
        wall.reset();
        auto o = s.field(a, Candidate::Order), lo = s.field(a, Candidate::Low), hi = s.field(a, Candidate::High);
        auto other = a ? xy[0].data() : s.field(1, Candidate::Rank);
        for (int i = 0; i < graph.n; ++i) {
            int v = o[i], l = other[lo[v]], r = other[hi[v]], pos = wall.get(l, r);
            if (pos > i)
                throw logic_error("overflow");
            if (v < graph.inputs)
                pos = i;
            xy[a][v] = pos;
            wall.raise(l, r, pos + 1);
        }
    }
    return measure();
}

Metrics Engine::compact(const Candidate &s)
{
    for (int pass = 0; pass < 12; ++pass) {
        bool changed = false;
        for (int a : {0, 1}) {
            sortAxis(a);
            wall.reset();
            auto &x = xy[a], &y = xy[1 - a];
            auto lo = s.field(a, Candidate::Low), hi = s.field(a, Candidate::High);
            for (int v : order) {
                int l = y[lo[v]], r = y[hi[v]], pos = wall.get(l, r);
                if (pos > x[v])
                    throw logic_error("overlap");
                if (v >= graph.inputs && pos != x[v]) {
                    x[v] = pos;
                    changed = true;
                }
                wall.raise(l, r, x[v] + 1);
            }
        }
        if (!changed)
            break;
    }
    Metrics metrics = measure();
    metrics.C = countCrossings(s);
    return metrics;
}

// Group nodes of equal x. Remove ending wires, count strict intersections,
// then insert starting wires so bends and gates never contribute to C.
long long Engine::countCrossings(const Candidate &s)
{
    sortAxis(0);
    const auto &x = xy[0], &y = xy[1];
    ActiveSegments active(graph.n);
    auto add = [&](int i, int d) { active.add(y[graph.anchor(s.ports, i, 1)], d); };
    long long crossings = 0;
    for (int l = 0, h; l < graph.n; l = h) {
        h = l + 1;
        while (h < graph.n && x[order[l]] == x[order[h]])
            ++h;
        for (int k = l; k < h; ++k)
            for (int i : graph.nodes[order[k]])
                if (graph.arcs[i].target == order[k])
                    add(i, -1);
        for (int k = l; k < h; ++k) {
            for (int i : graph.nodes[order[k]]) {
                if (graph.anchor(s.ports, i, 0) != order[k])
                    continue;
                const auto [u, v] = graph.arcs[i];
                if (x[u] >= x[v] || y[u] >= y[v])
                    throw logic_error("non-monotone");
                crossings += active.inside(y[u], y[v]);
            }
        }
        for (int k = l; k < h; ++k)
            for (int i : graph.nodes[order[k]])
                if (graph.arcs[i].source == order[k])
                    add(i, 1);
    }
    return crossings;
}

} // namespace ifcn::topowave::sparse
