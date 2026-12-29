#pragma once

// Compare alternative orders, maintain the Pareto frontier and select a layout.
#include "CrossingRefinement.h"
#include "WaveOrders.h"

#ifdef IFCN_LARGE_CUDA
#include "CudaPacking.h"
#endif

#include <iostream>
#include <stdexcept>

namespace ifcn::large2ddwave {

// The frontier stores compact layouts. Refinement also needs the unmerged
// rank permutations from which its starting layouts were packed.
struct Optimizer::Candidates {
    vector<Layout> frontier;
    State areaRanks;
    AreaCost bestArea{};
#ifdef IFCN_LARGE_CUDA
    vector<DeviceSeed> starts;
    CrossingCost bestStart{};
#endif
};

inline Optimizer::AreaCost Optimizer::evaluate(Candidates &candidates)
{
    auto &frontier = candidates.frontier;
    int c, area, wire;
    std::tie(c, area, wire) = packedCost();
    const auto score = std::make_tuple(area, c, wire);
    if (objective == Objective::Balance && (frontier.empty() || score < candidates.bestArea)) {
        candidates.areaRanks = state;
        candidates.bestArea = score;
    }
#ifdef IFCN_LARGE_CUDA
    if (objective == Objective::Area || objective == Objective::Cross) {
        const auto key = objective == Objective::Area ? score : CrossingCost{c, area, wire};
        if (candidates.starts.empty() || key < candidates.bestStart) {
            candidates.bestStart = key;
            candidates.starts.assign(1, DeviceSeed{state, 4 * n * n});
        }
    }
#endif
    // Store only nondominated compact layouts. At equal (A,C), retain
    // the shortest wire length, then the first encountered layout.
    auto dominates = [](int a, int c, int l, int b, int d, int k) {
        return a <= b && c <= d && (a < b || c < d || l <= k);
    };
    if (std::none_of(frontier.begin(), frontier.end(), [&](const Layout &p) {
            return dominates(p.area, p.crossings, p.wire, area, c, wire);
        })) {
        frontier.erase(std::remove_if(frontier.begin(), frontier.end(), [&](const Layout &p) {
            return dominates(area, c, wire, p.area, p.crossings, p.wire);
        }), frontier.end());
        frontier.push_back({area, c, wire, location, state.axis});
    }
    return score;
}

inline void Optimizer::searchOrders(Candidates &candidates, const AreaCost &baseline)
{
    // Compare the preview with two adaptive depth orders and one
    // reverse-priority order. Port assignments are fixed for this race.
    auto key = [](AreaCost score, bool prioritizeCrossings) {
        if (prioritizeCrossings)
            swap(std::get<0>(score), std::get<1>(score));
        return score;
    };
    std::array<State, 2> seeds{state, state};
    std::array<AreaCost, 2> scores{baseline, key(baseline, true)};
    for (const Axes &order : ifcn::topowave::waveOrders(n, inputs, arcs)) {
        state.order = order;
        for (int a : {0, 1}) {
            if (static_cast<int>(order[a].size()) != n)
                throw std::logic_error("incomplete initial order");
            auto &rank = state.rank[a];
            std::fill(rank.begin(), rank.end(), -1);
            for (int j = 0; j < n; ++j) {
                int v = order[a][j];
                if (v < 0 || v >= n || rank[v] != -1)
                    throw std::logic_error("invalid initial permutation");
                rank[v] = j;
            }
        }
        recountOpenSegments();
        const auto candidate = evaluate(candidates);
        for (int goal : {0, 1}) {
            const auto score = key(candidate, goal == 1);
            if (score < scores[goal]) {
                scores[goal] = score;
                seeds[goal] = state;
            }
        }
    }

    // Scale the trial budget by node count and total traversed wire.
    const int work = n * 40 + std::get<2>(baseline);
    const int budget = std::clamp(85000000 / work, 96, 2800);
    vector<Move> changes;
    for (int goal : {0, 1}) {
        state = std::move(seeds[goal]);
        rng.seed(812 + goal);
        auto current = scores[goal];
        // Score the entire sweep before committing. Independent starts
        // permit an area reduction even if it adds crossings, and vice versa.
        for (int radius : {256, 128, 64, 32}) {
            State previous = state;
            rankSweep(radius);
            auto trial = key(evaluate(candidates), goal == 1);
            if (trial < current)
                current = trial;
            else
                state = std::move(previous);
        }
        for (int i = 0; i < budget; ++i) {
            changes.clear();
            int size = 1 + (i % 3 == 0 ? pick(6) : 0);
            for (int j = 0; j < size; ++j) {
                Move change{pick(2), 0, 0, -1};
                if (j == 0 && i % 5 == 0) {
                    change.group = pick(static_cast<int>(groups.size()));
                } else if (!propose(change, pick(n), 8, false)) {
                    continue;
                }
                move(change, false);
                changes.push_back(change);
            }
            if (changes.empty())
                continue;
            auto trial = key(evaluate(candidates), goal == 1);
            if (trial < current)
                current = trial;
            else
                undo(changes);
        }
    }
}

inline Optimizer::Layout Optimizer::selectLayout(Candidates &candidates, int baselineWire)
{
    auto &frontier = candidates.frontier;
    // At most one point on the frontier has any given area or crossing
    // count, since equal objective values were resolved in evaluate().
    auto byArea = [](const Layout &p, const Layout &q) { return p.area < q.area; };
    auto byCross = [](const Layout &p, const Layout &q) { return p.crossings < q.crossings; };
    if (objective == Objective::Cross)
        return std::move(*std::min_element(frontier.begin(), frontier.end(), byCross));
    const auto area = std::min_element(frontier.begin(), frontier.end(), byArea);
    if (objective != Objective::Balance)
        return std::move(*area);

    state = std::move(candidates.areaRanks);
    auto areaLimit = [&](int percent) {
        return static_cast<int>(std::int64_t(area->area) * (100 + percent) / 100);
    };
    const int cap = areaLimit(areaSlack);
    if (packedCost() != area->cost() || location != area->coordinates || state.axis != area->ports)
        throw std::logic_error("cannot restore the minimum-area candidate");

    // Every allowance starts with the same zero-growth refinement.
    // Fixed milestones give larger allowances the same search prefix,
    // so relaxing the cap cannot discard a better feasible solution.
    const int budget = std::clamp(2000000000 / (40 * n + baselineWire), 1600, 8000);
    Layout balanced = *area;
    refineCrossings(area->area, cap, budget, balanced);
#ifdef IFCN_LARGE_CUDA
    candidates.starts.push_back({state, area->area});
#endif
    int previous = area->area;
    for (int percent : {1, 2, 5, 10, 20, 50, 100}) {
        if (previous >= cap)
            break;
        const int limit = areaLimit(percent);
        if (limit > previous) {
            refineCrossings(limit, cap, budget / 4, balanced);
#ifdef IFCN_LARGE_CUDA
            // Repeat the same completed stages for every looser budget.
            if (limit <= cap)
                candidates.starts.push_back({state, limit});
#endif
        }
        previous = limit;
    }
    auto *selected = &balanced;
    for (auto &p : frontier)
        if (p.area <= cap && p.cost() < selected->cost())
            selected = &p;
    if (selected->area > cap)
        throw std::logic_error("area allowance exceeded");
    std::cerr << "IFCN_BALANCE " << areaSlack << ' ' << area->area << ' ' << cap << '\n';
    return std::move(*selected);
}

inline void Optimizer::optimizeObjective()
{
    allocatePacking();
    Candidates candidates;
#ifdef IFCN_LARGE_CUDA
    vector<int> degrees(n);
    for (int v = 0; v < n; ++v)
        degrees[v] = nodes[v].balance();
    deviceSlots = ifcn_cuda::initialize(n, inputs, degrees.data(), batchCapacity);
#endif
    const auto baseline = evaluate(candidates);
    if (objective != Objective::Initial)
        searchOrders(candidates, baseline);
    auto selected = selectLayout(candidates, std::get<2>(baseline));
#ifdef IFCN_LARGE_CUDA
    refineOnDevice(candidates.starts, selected);
#endif
    location = selected.coordinates;
    state.rank = location;
    state.axis = selected.ports;
    recountOpenSegments();
    if (state.crossings != selected.crossings || state.length != selected.wire)
        throw std::logic_error("packed metrics differ from selected layout");
    std::cerr << "Packed area " << selected.area << ", crossings " << selected.crossings
              << ", wire length " << selected.wire << " tiles\n";
}

} // namespace ifcn::large2ddwave
