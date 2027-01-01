#pragma once

#include "RankMoves.h"
#include "TrackPacking.h"
#include "WaveOrders.h"

#include <iostream>

namespace ifcn::large2ddwave {

// Move a contiguous block through the legal positions within 512 ranks.
// Each adjacent exchange updates only the affected crossings and rank length.
inline void Optimizer::scanBlock(int a, int pos, int width)
{
    const auto &rank = state.rank[a], &order = state.order[a];
    int first = max(0, pos - 512), last = min(n - width, pos + 512);
    bool hasInput = false;
    for (int j = pos; j < pos + width; ++j) {
        const int v = order[j];
        hasInput |= v < inputs;
        for (int i : nodes[v].in) {
            const int pred = rank[arcs[i].source];
            if (pred < pos)
                first = max(first, pred + 1);
        }
        for (int i : nodes[v].out) {
            const int succ = rank[arcs[i].target];
            if (succ >= pos + width)
                last = min(last, succ - width);
        }
    }
    if (hasInput) {
        for (int j = pos - 1; j >= first; --j)
            if (order[j] < inputs) {
                first = j + 1;
                break;
            }
        for (int j = pos + width; j < last + width; ++j)
            if (order[j] < inputs) {
                last = j - width;
                break;
            }
    }
    if (first >= last)
        return;
    auto slide = [&](int from, int to) {
        if (width == 1) {
            move({a, from, to, -1}, false);
            return;
        }
        for (int j = from; j < to; ++j)
            move({a, j + width, j, -1}, false);
        for (int j = from; j > to; --j)
            move({a, j - 1, j - 1 + width, -1}, false);
    };
    auto cost = [&] { return std::fma(0.002, state.length, state.crossings); };
    int best = pos;
    double low = cost();
    if (pick(2) == 0)
        swap(first, last);
    const int step = first < last ? 1 : -1;
    slide(pos, first);
    for (int j = first;; j += step) {
        if (cost() < low) {
            low = cost();
            best = j;
        }
        if (j == last)
            break;
        slide(j, j + step);
    }
    slide(last, best);
}

// Test each coupled port group once. Cache the segments during this sweep
// since the ranks remain fixed. Pairs internal to a group are counted once.
inline void Optimizer::sweepPorts()
{
    struct Route {
        int left, right, top, bottom, x, y;
        void reverse()
        {
            x = left + right - x;
            y = top + bottom - y;
        }
        int count(const Route &r) const
        {
            return (r.left < x && x < r.right && top < r.y && r.y < bottom)
                   + (left < r.x && r.x < right && r.top < y && y < r.bottom);
        }
    };
    vector<Route> routes(m);
    const auto &x = state.rank[0], &y = state.rank[1];
    for (int i = 0; i < m; ++i) {
        const auto &arc = arcs[i];
        routes[i] = {x[arc.source], x[arc.target], y[arc.source], y[arc.target],
                     x[anchor(i, 0)], y[anchor(i, 1)]};
    }
    vector<int> order(groups.size());
    std::iota(order.begin(), order.end(), 0);
    std::shuffle(order.begin(), order.end(), rng);
    for (int g : order) {
        int delta = 0;
        for (int i : groups[g]) {
            const auto &before = routes[i];
            auto after = before;
            after.reverse();
            for (int j = 0; j < m; ++j) {
                auto b = routes[j];
                if (before.left >= b.right || before.right <= b.left ||
                    before.top >= b.bottom || before.bottom <= b.top ||
                    (arcs[j].group == g && j >= i))
                    continue;
                delta -= before.count(b);
                if (arcs[j].group == g)
                    b.reverse();
                delta += after.count(b);
            }
        }
        if (delta <= 0) {
            state.crossings += delta;
            for (int i : groups[g]) {
                state.axis[i] ^= 1;
                routes[i].reverse();
            }
        }
    }
}

inline void Optimizer::sweepRanks(unsigned seed, int rounds)
{
    rng.seed(seed);
    vector<int> visit(n);
    for (int round = 0; round < rounds; ++round) {
        for (int width = 1; width <= (round == 0 ? 1 : 8); width *= 2) {
            std::iota(visit.begin(), visit.end(), 0);
            for (int a : {0, 1}) {
                std::shuffle(visit.begin(), visit.end(), rng);
                for (int j = 0; j < n / width; ++j) {
                    int pos = state.rank[a][visit[j]];
                    if (pos + width <= n)
                        scanBlock(a, pos, width);
                }
            }
        }
        if (round % 4 == 0)
            sweepPorts();
    }
}

inline int Optimizer::annealStage(int stage)
{
    struct Schedule {
        unsigned seed;
        int batches, moves;
        double temperature, wireWeight, crossingWeight;
    };
    static constexpr Schedule schedule[] = {
        {812, 14000, 24, 600, 0.24, 2}, {813, 14000, 10, 320, 0.24, 2},
        {814, 10000,  6, 180, 0.10, 1}
    };
    const auto &s = schedule[stage];
    rng.seed(s.seed);
    auto cost = [&] { return pack(s.wireWeight, s.crossingWeight); };
    double current = cost(), minimum = current;
    State best = state;
    vector<Move> changes;
    for (int k = 1; k <= s.batches; ++k) {
        const int trials = 1 + static_cast<int>(s.moves * (1.0 - 0.85 * k / s.batches));
        changes.clear();
        for (int i = 0; i < trials; ++i) {
            Move change{pick(2), 0, 0, -1};
            if (pick(1000) < 10) {
                change.group = pick(static_cast<int>(groups.size()));
            } else {
                int v = inputs + pick(n - inputs);
                if (pick(10) == 0)
                    v = pick(inputs);
                if (!propose(change, v, 8, false))
                    continue;
            }
            move(change, false);
            changes.push_back(change);
        }
        if (changes.empty())
            continue;
        const double candidate = cost();
        const double temperature = s.temperature * std::exp(-5.0 * k / s.batches);
        if (candidate <= current || uniform() < std::exp((current - candidate) / temperature)) {
            current = candidate;
            if (candidate < minimum) {
                minimum = candidate;
                best = state;
            }
        } else {
            undo(changes);
        }
    }
    state = std::move(best);
    const int crossings = state.crossings, length = state.length;
    recountOpenSegments();
    if (state.crossings != crossings || state.length != length || cost() != minimum)
        throw std::logic_error("inconsistent SA checkpoint");
    return std::get<1>(compactCost());
}

inline void Optimizer::optimizeAnnealing()
{
    allocatePacking();
    const auto ports = state.axis;
    State winner;
    // Stage 3 changes the weights, so compare checkpoints with one fixed
    // criterion. Widen before cubing the tile area to avoid integer overflow.
    long double lowest = 0;
    int selectedStart = 0, selectedStage = 0;
    auto consider = [&](int start, int stage) {
        const long double area = annealStage(stage);
        const long double score = area * area * area * max(state.crossings, 1);
        if (winner.axis.empty() || score < lowest) {
            lowest = score;
            winner = state;
            selectedStart = start;
            selectedStage = stage;
        }
    };
    int start = 0;
    for (const auto &order : ifcn::topowave::waveOrders(n, inputs, arcs)) {
        state.axis = ports;
        state.order = order;
        for (int a : {0, 1})
            for (int i = 0; i < n; ++i)
                state.rank[a][order[a][i]] = i;
        recountOpenSegments();
        sweepRanks(48, 12);
        sweepRanks(42, 14);
        consider(++start, 0);
    }
    state = winner;
    consider(selectedStart, 1);
    consider(selectedStart, 2);
    state = std::move(winner);
    pack();
    // Python applies the same final fixed-input compaction as other objectives.
    std::cerr << "IFCN_SA " << selectedStart << ' ' << selectedStage + 1 << '\n';
}

} // namespace ifcn::large2ddwave
