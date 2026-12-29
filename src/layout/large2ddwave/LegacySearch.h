#pragma once

// The original planner forbids repeated crossings between a pair of sources.
#include "RankMoves.h"
#include "TrackPacking.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace ifcn::large2ddwave {

inline void Optimizer::optimizeOrder()
{
    rng.seed(42);
    const int budget = n == 13 ? 20000 : min(n * 1700, maxIterations);
    // Explicit fused rounding keeps the seeded trajectory independent of
    // whether the target compiler enables FMA contraction by default.
    auto score = [](const State &s) {
        return std::fma(0.00012, s.length, std::fma(0.006, s.crossings, s.excess));
    };
    State best = state;
    for (int step = 1; step <= budget; ++step) {
        double start = score(state);
        Move change{pick(2), 0, 0, -1};
        if (pick(1000) < 7) {
            change.group = pick(static_cast<int>(groups.size()));
        } else {
            int v = pick(n);
            if (inputs >= 2 && pick(12) == 0)
                v = pick(inputs);
            if (!propose(change, v, 9, true))
                continue;
        }
        Move mirror{1 - change.axis, inputs - 1 - change.from, inputs - 1 - change.to, -1};
        bool paired = change.group < 0 && change.from < inputs;
        move(change, false);
        if (paired)
            move(mirror, false);
        double delta = score(state) - start;
        double temperature = 1.8 * std::exp(-6.0 * step / budget);
        if (delta > 0 && uniform() > std::exp(-delta / temperature)) {
            move(change, true);
            if (paired)
                move(mirror, true);
        } else if (score(state) < score(best)) {
            best = state;
        }
    }
    state = std::move(best);
    recount(true);
}

// Pick one of a source's outgoing endpoints or the source itself.
inline int Optimizer::endpoint(int source)
{
    const auto &out = nodes[source].out;
    int j = pick(out.count + 1);
    return j == out.count ? source : arcs[out.ids[j]].target;
}

// Moving one endpoint past another may require moving its blocking
// predecessors/successors with it. Bound the cone and its recursion depth.
inline bool Optimizer::collect(int a, int v, int target, bool left)
{
    if (v == target || (v < inputs && !moving.empty()) || moving.size() > 52)
        return false;
    if (visited[v] == stamp)
        return true;
    visited[v] = stamp;
    moving.push_back(v);
    const auto &rank = state.rank[a];
    for (int i : (left ? nodes[v].in : nodes[v].out)) {
        int k = left ? arcs[i].source : arcs[i].target;
        bool blocking = left ? rank[k] >= rank[target] : rank[k] <= rank[target];
        if (blocking && !collect(a, k, target, left))
            return false;
    }
    return true;
}

inline bool Optimizer::shift(int a, bool permute, vector<Move> &changes)
{
    auto [v, target] = conflicts[pick(static_cast<int>(conflicts.size()))];
    if (pick(2))
        swap(v, target);
    const auto &rank = state.rank[a];
    if (permute) {
        if (v >= inputs && target < inputs)
            v = target;
        if (v >= inputs || pick(100) < 12)
            v = pick(inputs);
        int skip = 1 << pick(4);
        target = -1;
        for (int i = rank[v] + 1; i < n; ++i) {
            if (state.order[a][i] < inputs) {
                target = state.order[a][i];
                if (--skip == 0)
                    break;
            }
        }
        if (target < 0)
            return false;
    } else {
        v = endpoint(v);
        target = endpoint(target);
        if (v < inputs || v == target)
            return false;
    }
    bool left = rank[v] > rank[target];
    ++stamp;
    moving.clear();
    if (!collect(a, v, target, left))
        return false;
    std::sort(moving.begin(), moving.end(), [&](int i, int j) {
        return left ? rank[i] < rank[j] : rank[i] > rank[j];
    });
    for (int u : moving) {
        changes.push_back({a, rank[u], rank[target], -1});
        move(changes.back(), false);
    }
    if (permute) {
        const auto &other = state.rank[1 - a];
        if (other[v] <= other[target])
            throw std::logic_error("inconsistent input order");
        changes.push_back({1 - a, other[v], other[target], -1});
        move(changes.back(), false);
    }
    return true;
}

inline void Optimizer::repair(unsigned seed)
{
    rng.seed(seed);
    penalty.assign(multiplicity.size(), 0);
    conflictIndex.resize(multiplicity.size());
    visited.resize(n);
    recount(true);
    auto score = [](const State &s) {
        return std::fma(0.0000004, s.length, std::fma(0.00001, s.crossings, s.excess));
    };
    State best = state;
    vector<Move> changes;
    for (int step = 1; step <= maxIterations; ++step) {
        // Increase cost only for persistent conflicts; keep the best result
        // under the original (unpenalized) objective throughout.
        if (step % (maxIterations / 80) == 0 && step * 5 < maxIterations * 4) {
            for (const auto &pair : conflicts) {
                int id = pairId(pair.first, pair.second);
                ++penalty[id];
                surcharge += multiplicity[id] - 1;
            }
        }
        double start = score(state) + surcharge;
        int a = pick(2);
        bool focused = pick(100) < 87 && !conflicts.empty();
        int v;
        if (focused) {
            auto pair = conflicts[pick(static_cast<int>(conflicts.size()))];
            v = endpoint(pick(2) ? pair.first : pair.second);
            if (pick(100) < 45) {
                int depth = 1 + pick(8);
                bool upstream = pick(2) != 0;
                while (depth--) {
                    const auto &near = upstream ? nodes[v].in : nodes[v].out;
                    if (!near.count)
                        break;
                    const auto &edge = arcs[near.ids[pick(near.count)]];
                    v = upstream ? edge.source : edge.target;
                }
            }
        } else {
            v = pick(n);
            if (inputs >= 2 && pick(12) == 0)
                v = pick(inputs);
        }

        changes.clear();
        bool permute = focused && pick(1000) < 13;
        if (permute || (focused && pick(1000) < 26)) {
            if (!shift(a, permute, changes))
                continue;
        } else {
            Move change{a, 0, 0, -1};
            if (pick(1000) < 2) {
                const auto &near = nodes[v].all;
                change.group = focused ? arcs[near.ids[pick(near.count)]].group
                                       : pick(static_cast<int>(groups.size()));
            } else if (!propose(change, v, 10, false)) {
                continue;
            }
            changes.push_back(change);
            move(change, false);
        }
        double delta = score(state) + surcharge - start;
        double temperature = 0.55 * std::exp(-6.0 * step / maxIterations);
        if (delta > 0 && uniform() > std::exp(-delta / temperature)) {
            undo(changes);
        } else if (state.excess < best.excess ||
                   (state.excess == best.excess && score(state) < score(best))) {
            best = state;
            if (!best.excess)
                break;
        }
    }
    state = std::move(best);
    recount(true);
}

inline void Optimizer::optimizePacking()
{
    rng.seed(812);
    allocatePacking();
    State best = state;
    double current = pack(), bestCost = current;
    constexpr int budget = 14000;
    vector<Move> changes;
    for (int step = 1; step <= budget; ++step) {
        // Batch several valid rank moves before paying for a packing pass.
        int trials = 1 + static_cast<int>(24 * (1.0 - 0.85 * step / budget));
        changes.clear();
        for (int t = 0; t < trials; ++t) {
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
            if (state.excess)
                move(change, true);
            else
                changes.push_back(change);
        }
        if (changes.empty())
            continue;
        double candidate = pack();
        double delta = candidate - current;
        double temperature = 600 * std::exp(-5.0 * step / budget);
        if (delta <= 0 || uniform() < std::exp(-delta / temperature)) {
            current = candidate;
            if (current < bestCost) {
                best = state;
                bestCost = current;
            }
        } else {
            undo(changes);
        }
    }
    state = std::move(best);
    recount(true);
    if (state.excess || pack() != bestCost)
        throw std::logic_error("inconsistent packed solution");
    int before = state.crossings;
    state.rank = location;
    recount(false);
    if (state.excess || state.crossings != before)
        throw std::logic_error("packing changed crossing constraints");
}

inline void Optimizer::optimizeLegacy()
{
    std::cerr << "Ordering " << n << " vertices and " << m << " arcs\n";
    optimizeOrder();
    // Rebuild adaptive penalties between passes. Additional passes are
    // needed only if the preceding plan still has duplicate crossings.
    for (unsigned seed : {651u, 652u, 653u, 654u}) {
        if (!state.excess)
            break;
        std::cerr << "Repairing " << state.excess << " excess crossings (pass "
                  << seed - 650 << ")\n";
        repair(seed);
    }
    if (state.excess)
        throw std::runtime_error("search budget exhausted with " + std::to_string(state.excess) +
                                 " excess crossings; no layout emitted");
    penalty.clear();
    std::cerr << "Packing synchronized tracks\n";
    optimizePacking();
}

} // namespace ifcn::large2ddwave
