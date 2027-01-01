#pragma once

// Turn rank permutations into non-overlapping tracks with synchronized inputs.
#include "RankOptimizer.h"

#include <numeric>
#include <stdexcept>

namespace ifcn::large2ddwave {

inline void Optimizer::allocatePacking()
{
    for (int a : {0, 1}) {
        low[a].resize(n);
        high[a].resize(n);
        location[a].resize(n);
    }
    wall.resize(2 * n);
    launchOrder.resize(inputs);
    if (objective != Objective::Legacy) {
        sorted.resize(n);
        offsets.resize(2 * n);
    }
}

// The packing wall holds nonnegative next-free track numbers. Reducing
// values directly allows vectorization without tracking an argmax iterator.
inline int nextTrack(vector<int>::const_iterator first, vector<int>::const_iterator last)
{
    int pos = 0;
    for (; first != last; ++first)
        pos = max(pos, *first);
    return pos;
}

// Pack overlapping runs on separate tracks. Each vertex owns an interval
// along each axis, extended by the incoming and outgoing arcs using that track.
inline void Optimizer::prepareIntervals()
{
    for (int a : {0, 1}) {
        std::iota(low[a].begin(), low[a].end(), 0);
        std::iota(high[a].begin(), high[a].end(), 0);
    }
    for (int i = 0; i < m; ++i) {
        int p = state.axis[i];
        low[p][arcs[i].target] = arcs[i].source;
        high[1 - p][arcs[i].source] = arcs[i].target;
    }
}

inline double Optimizer::pack(double wireWeight, double crossingWeight)
{
    prepareIntervals();
    for (int a : {0, 1}) {
        const auto &y = state.rank[1 - a];
        std::fill_n(wall.begin(), n, 0);
        int previous = -1, k = 0;
        for (int v : state.order[a]) {
            auto begin = wall.begin() + y[low[a][v]];
            auto end = wall.begin() + y[high[a][v]] + 1;
            int pos = nextTrack(begin, end);
            if (v < inputs) {
                pos = max(previous + 1, pos);
                previous = pos;
                if (a == 0)
                    launchOrder[k] = v;
                else if (launchOrder[inputs - 1 - k] != v)
                    throw std::logic_error("packing lost reverse input order");
                ++k;
            }
            location[a][v] = pos;
            // The second pass only consumes primary-input coordinates.
            if (objective != Objective::Legacy && k == inputs)
                break;
            std::fill(begin, end, pos + 1);
        }
    }

    // Synchronize every PI on one wavefront. Compacting columns can force
    // additional row spacing. Fall back to uncompressed ranks on the last try.
    for (int attempt = 0; attempt <= 4; ++attempt) {
        if (attempt == 4)
            location = state.rank;
        int launch = 0;
        for (int j = 1; j < inputs; ++j) {
            int v = launchOrder[j], u = launchOrder[j - 1];
            int dx = location[0][v] - location[0][u];
            int dy = location[1][u] - location[1][v];
            location[0][u] = launch;
            launch += max(dx, dy);
        }
        location[0][launchOrder.back()] = launch;
        for (int i = 0; i < inputs; ++i)
            location[1][i] = launch - location[0][i];

        bool redo = false;
        int wire = 0, area = 1;
        for (int a : {0, 1}) {
            const auto &y = a ? location[0] : state.rank[1];
            auto &x = location[a];
            std::fill(wall.begin(), wall.end(), 0);
            int gap = 0, extent = 0;
            for (int v : state.order[a]) {
                int l = y[low[a][v]], r = y[high[a][v]];
                if (l < 0 || l > r || r >= 2 * n)
                    throw std::logic_error("invalid track interval");
                auto begin = wall.begin() + l, end = wall.begin() + r + 1;
                int pos = nextTrack(begin, end);
                if (v < inputs) {
                    if (x[v] + gap < pos) {
                        gap = pos - x[v];
                        redo = true;
                    }
                    pos = x[v] + gap;
                }
                if (pos < 0 || pos >= 2 * n)
                    throw std::logic_error("track packing overflow");
                x[v] = pos;
                extent = max(extent, pos + 1);
                wire += pos * nodes[v].balance();
                std::fill(begin, end, pos + 1);
            }
            area *= extent;
        }
        if (!redo)
            return std::fma(crossingWeight, state.crossings, std::fma(wireWeight, wire, area));
    }
    throw std::logic_error("input synchronization failed");
}

// Match large_wave_plan.compact before scoring. Stable counting sort keeps
// tied coordinates in node order. Input coordinates remain fixed.
inline void Optimizer::compactTracks()
{
    for (int pass = 0; pass < 12; ++pass) {
        bool changed = false;
        for (int a : {0, 1}) {
            auto &x = location[a];
            const auto &y = location[1 - a];
            std::fill(offsets.begin(), offsets.end(), 0);
            for (int t : x)
                ++offsets[t];
            std::partial_sum(offsets.begin(), offsets.end(), offsets.begin());
            for (int v = n - 1; v >= 0; --v)
                sorted[--offsets[x[v]]] = v;
            std::fill(wall.begin(), wall.end(), 0);
            for (int v : sorted) {
                int l = y[low[a][v]], r = y[high[a][v]];
                if (l > r)
                    throw std::logic_error("backward track");
                auto begin = wall.begin() + l, end = wall.begin() + r + 1;
                int pos = nextTrack(begin, end);
                if (pos > x[v])
                    throw std::logic_error("overlapping tracks");
                if (v >= inputs && pos < x[v]) {
                    x[v] = pos;
                    changed = true;
                }
                std::fill(begin, end, x[v] + 1);
            }
        }
        if (!changed)
            break;
    }
}

inline Optimizer::CrossingCost Optimizer::packedCost()
{
    pack();
    compactTracks();
    return compactCost();
}

inline Optimizer::CrossingCost Optimizer::compactCost() const
{
    int area = 1, wire = 0;
    for (const auto &coord : location) {
        area *= 1 + *std::max_element(coord.begin(), coord.end());
        for (int v = 0; v < n; ++v)
            wire += coord[v] * nodes[v].balance();
    }
    return {state.crossings, area, wire};
}

} // namespace ifcn::large2ddwave
