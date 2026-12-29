#pragma once

// Maintain crossing counts and topological rank permutations during search.
#include "RankOptimizer.h"

#include <numeric>
#include <stdexcept>

namespace ifcn::large2ddwave {

inline void Optimizer::record(int u, int v, int delta)
{
    state.crossings += delta;
    if (u == v || multiplicity.empty())
        return;
    if (u > v)
        swap(u, v);
    int id = pairId(u, v);
    auto &count = multiplicity[id];
    if (delta < 0 && count == 0)
        throw std::logic_error("inconsistent crossing update");
    bool repeated = count > (delta < 0 ? 1 : 0);
    if (!penalty.empty()) {
        if (delta > 0 && count == 1) {
            conflictIndex[id] = static_cast<int>(conflicts.size());
            conflicts.emplace_back(u, v);
        } else if (delta < 0 && count == 2) {
            int pos = conflictIndex[id];
            auto last = conflicts.back();
            conflictIndex[pairId(last.first, last.second)] = pos;
            conflicts[pos] = last;
            conflicts.pop_back();
        }
        if (repeated)
            surcharge += penalty[id] * delta;
    }
    if (repeated)
        state.excess += delta;
    count = static_cast<std::uint8_t>(count + delta);
}

inline int Optimizer::anchor(int i, int a) const
{
    return state.axis[i] == a ? arcs[i].target : arcs[i].source;
}

inline bool Optimizer::crosses(int i, int j) const
{
    const auto &x = state.rank[0], &y = state.rank[1];
    int col = x[anchor(i, 0)], row = y[anchor(j, 1)];
    return x[arcs[j].source] < col && col < x[arcs[j].target] &&
           y[arcs[i].source] < row && row < y[arcs[i].target];
}

// Independent full recount at stage boundaries guards the incremental moves.
inline void Optimizer::recount(bool verify)
{
    const int total = state.crossings, excess = state.excess, length = state.length;
    state.crossings = state.excess = state.length = 0;
    surcharge = 0;
    conflicts.clear();
    std::fill(multiplicity.begin(), multiplicity.end(), 0);
    for (int i = 0; i < m; ++i) {
        for (const auto &rank : state.rank) {
            int distance = rank[arcs[i].target] - rank[arcs[i].source];
            if (distance <= 0)
                throw std::logic_error("non-monotone route");
            state.length += distance;
        }
        for (int j = 0; j < m; ++j)
            if (crosses(i, j))
                record(arcs[i].source, arcs[j].source, 1);
    }
    if (verify && (total != state.crossings || excess != state.excess || length != state.length))
        throw std::logic_error("rank search crossing or length mismatch");
}

// Sweep columns, removing horizontal endpoints before each query and adding
// starts afterwards. This also works when packing puts several nodes on one
// track. Only strict interior intersections of straight runs count.
inline void Optimizer::recountOpenSegments()
{
    const auto &x = state.rank[0], &y = state.rank[1];
    vector<int> order(n), tree(2 * n + 1);
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](int u, int v) { return x[u] < x[v]; });
    auto update = [&](int edge, int delta) {
        for (int k = y[anchor(edge, 1)] + 1; k <= 2 * n; k += k & -k)
            tree[k] += delta;
    };
    auto below = [&](int row) {
        int count = 0;
        for (int k = row; k > 0; k -= k & -k)
            count += tree[k];
        return count;
    };
    state.crossings = state.length = 0;
    for (int start = 0; start < n;) {
        int end = start + 1;
        while (end < n && x[order[start]] == x[order[end]])
            ++end;
        for (int k = start; k < end; ++k)
            for (int edge : nodes[order[k]].in)
                update(edge, -1);
        for (int k = start; k < end; ++k) {
            int v = order[k];
            for (int edge : nodes[v].all) {
                if (anchor(edge, 0) != v)
                    continue;
                const auto &arc = arcs[edge];
                int u = arc.source, w = arc.target;
                if (x[u] >= x[w] || y[u] >= y[w])
                    throw std::logic_error("non-monotone packed route");
                state.crossings += below(y[w]) - below(y[u] + 1);
                state.length += x[w] - x[u] + y[w] - y[u];
            }
        }
        for (int k = start; k < end; ++k)
            for (int edge : nodes[order[k]].out)
                update(edge, 1);
        start = end;
    }
}

inline void Optimizer::flip(int group)
{
    // A large coupled component may cover nearly all edges. An open-segment
    // sweep avoids a quadratic move when source-pair tracking is disabled.
    if (objective != Objective::Legacy && groups[group].size() > 16) {
        for (int i : groups[group])
            state.axis[i] ^= 1;
        recountOpenSegments();
        return;
    }
    auto update = [&](int delta) {
        for (int i : groups[group]) {
            for (int j = 0; j < m; ++j) {
                if (arcs[j].group == group && j >= i)
                    continue;
                if (crosses(i, j))
                    record(arcs[i].source, arcs[j].source, delta);
                if (crosses(j, i))
                    record(arcs[i].source, arcs[j].source, delta);
            }
        }
    };
    update(-1);
    for (int i : groups[group])
        state.axis[i] ^= 1;
    update(1);
}

// When adjacent ranks swap, only the segments anchored at one rank
// passing the incident endpoints at the other can change intersections.
inline void Optimizer::pass(int a, int u, int v, int direction)
{
    const auto &y = state.rank[1 - a];
    for (int i : nodes[u].all) {
        if (anchor(i, a) != u)
            continue;
        int lowY = y[arcs[i].source], highY = y[arcs[i].target];
        for (int j : nodes[v].all) {
            int pos = y[anchor(j, 1 - a)];
            if (lowY < pos && pos < highY)
                record(arcs[i].source, arcs[j].source, arcs[j].source == v ? direction : -direction);
        }
    }
}

inline void Optimizer::exchange(int a, int j)
{
    auto &order = state.order[a];
    int u = order[j], v = order[j + 1];
    pass(a, u, v, 1);
    pass(a, v, u, -1);
    state.length += nodes[u].balance() - nodes[v].balance();
    swap(state.rank[a][u], state.rank[a][v]);
    swap(order[j], order[j + 1]);
}

inline void Optimizer::move(const Move &change, bool reverse)
{
    if (change.group >= 0) {
        flip(change.group);
        return;
    }
    int from = change.from, to = change.to;
    if (reverse)
        swap(from, to);
    for (int i = from; i < to; ++i)
        exchange(change.axis, i);
    for (int i = from; i > to; --i)
        exchange(change.axis, i - 1);
}

inline void Optimizer::undo(const vector<Move> &changes)
{
    for (auto it = changes.rbegin(); it != changes.rend(); ++it)
        move(*it, true);
}

// In the first stage the input block is a prefix of both permutations.
// Later stages can interleave non-input ranks while preserving input order.
inline std::pair<int, int> Optimizer::insertionRange(int a, int v, bool inputPrefix) const
{
    const auto &rank = state.rank[a], &order = state.order[a];
    int from = rank[v], first = 0, last = n - 1;
    if (inputPrefix && v < inputs) {
        last = inputs - 1;
    } else {
        first = inputPrefix ? inputs : 0;
        for (int i : nodes[v].in)
            first = max(first, rank[arcs[i].source] + 1);
        for (int i : nodes[v].out)
            last = min(last, rank[arcs[i].target] - 1);
        if (v < inputs) {
            for (int i = from - 1; i >= 0; --i) {
                if (order[i] < inputs) {
                    first = i + 1;
                    break;
                }
            }
            for (int i = from + 1; i <= last; ++i) {
                if (order[i] < inputs) {
                    last = i - 1;
                    break;
                }
            }
        }
    }
    return {first, last};
}

inline bool Optimizer::propose(Move &change, int v, int bits, bool inputPrefix)
{
    auto [first, last] = insertionRange(change.axis, v, inputPrefix);
    int from = state.rank[change.axis][v];
    int limit = 1 << pick(bits);
    first = max(first, from - limit);
    last = min(last, from + limit);
    if (first == last)
        return false;
    if (first > from || last < from)
        throw std::logic_error("invalid topological insertion range");
    int to = first + pick(last - first);
    change.from = from;
    change.to = to >= from ? to + 1 : to;
    return true;
}

} // namespace ifcn::large2ddwave
