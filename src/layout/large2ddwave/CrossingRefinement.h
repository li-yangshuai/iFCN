#pragma once

// Rank sweeps and local descent for the explicit layout objectives.
#include "RankMoves.h"
#include "TrackPacking.h"

#include <numeric>
#include <stdexcept>

namespace ifcn::large2ddwave {

// Form one compound proposal by moving each node within its legal topological
// interval. Adjacent swaps give exact crossing deltas. Rank length only breaks
// ties here, before the caller checks the compact score of the whole proposal.
inline void Optimizer::rankSweep(int radius)
{
    vector<int> visit(n);
    std::iota(visit.begin(), visit.end(), 0);
    for (int a : {0, 1}) {
        for (int i = n - 1; i > 0; --i)
            swap(visit[i], visit[pick(i + 1)]);
        for (int v : visit) {
            const int j = state.rank[a][v];
            auto [first, last] = insertionRange(a, v, false);
            first = max(first, j - radius);
            last = min(last, j + radius);
            if (first == last)
                continue;
            auto score = [&] { return std::make_pair(state.crossings, state.length); };
            auto best = score();
            int pos = j;
            move({a, j, first, -1}, false);
            for (int k = first; k <= last; ++k) {
                if (score() < best) {
                    best = score();
                    pos = k;
                }
                if (k != last)
                    exchange(a, k);
            }
            move({a, last, pos, -1}, false);
        }
    }
    // Bound work when a large port component contains many arcs.
    const int limit = min(2 * m, max(32, 1200000 / m));
    int count = 0, start = pick(static_cast<int>(groups.size()));
    for (int k = 0; k < static_cast<int>(groups.size()) && count < limit; ++k) {
        int g = (start + k) % static_cast<int>(groups.size());
        int before = state.crossings;
        flip(g);
        if (state.crossings >= before)
            flip(g);
        count += static_cast<int>(groups[g].size());
    }
}

// Keep rank permutations throughout the descent. A rejected trial restores
// the ranks and ports; packed coordinates are scratch until the final check.
inline void Optimizer::refineCrossings(int stageCap, int outputCap, int budget, Layout &winner)
{
    auto best = winner.cost();
    auto save = [&] {
        const auto [crossings, area, wire] = best;
        winner = {area, crossings, wire, location, state.axis};
    };
    int packed = 0;
    auto accept = [&] {
        // Crossings depend only on order and ports. A worse count can never
        // improve the feasible incumbent, even with a tighter packing.
        if (state.crossings > std::get<0>(best))
            return false;
        ++packed;
        const auto trial = packedCost();
        if (std::get<1>(trial) > stageCap || trial >= best)
            return false;
        best = trial;
        // For an allowance between milestones the final sweep explores
        // the next milestone, retaining only feasible intermediate layouts.
        if (stageCap > outputCap && std::get<1>(best) <= outputCap)
            save();
        return true;
    };

    rng.seed(42);
    auto shuffle = [&](vector<int> &ids) {
        for (int i = static_cast<int>(ids.size()) - 1; i > 0; --i)
            swap(ids[i], ids[pick(i + 1)]);
    };
    vector<int> ports(groups.size()), visits(n);
    std::iota(ports.begin(), ports.end(), 0);
    std::iota(visits.begin(), visits.end(), 0);
    const vector<int> radii = n >= 4000 ? vector<int>{100, 32, 8, 3}
                                        : vector<int>{160, 64, 24, 8, 4, 24, 6, 2};
    for (int k = 0; k < static_cast<int>(radii.size()) && packed < budget; ++k) {
        // Flipping a coupled group preserves port legality. Only try a
        // packing for port changes which strictly reduce crossings.
        if (k % 3 == 0) {
            shuffle(ports);
            for (int g : ports) {
                if (packed >= budget)
                    break;
                const int before = state.crossings;
                flip(g);
                if (state.crossings >= before || !accept()) {
                    // A port flip preserves ranks and length. This objective
                    // has no pair penalties, so undo needs no second recount.
                    for (int edge : groups[g])
                        state.axis[edge] ^= 1;
                    state.crossings = before;
                }
            }
        }

        // Rank each side of the legal insertion interval by exact crossing
        // deltas. Periodically use rank length to explore ties. At most two
        // candidates per node and axis need an actual track assignment.
        for (int a : {k % 2, 1 - k % 2}) {
            shuffle(visits);
            for (int v : visits) {
                if (packed >= budget)
                    break;
                const int j = state.rank[a][v];
                auto [first, last] = insertionRange(a, v, false);
                first = max(first, j - radii[k]);
                last = min(last, j + radii[k]);
                struct Target {
                    int pos, crossings, length;
                };
                Target choices[2];
                for (int side : {0, 1}) {
                    auto &z = choices[side];
                    z = {j, state.crossings, state.length};
                    const int stop = side ? last : first;
                    for (int p = j; p != stop;) {
                        exchange(a, side ? p : p - 1);
                        p += side ? 1 : -1;
                        if (state.crossings < z.crossings ||
                            (k % 3 == 1 && state.crossings == z.crossings && state.length < z.length))
                            z = {p, state.crossings, state.length};
                    }
                    move({a, stop, j, -1}, false);
                }
                if (std::tie(choices[1].crossings, choices[1].length) <
                    std::tie(choices[0].crossings, choices[0].length))
                    swap(choices[0], choices[1]);
                for (auto z : choices) {
                    if (z.pos == j || packed >= budget)
                        continue;
                    const Move change{a, j, z.pos, -1};
                    move(change, false);
                    if (accept())
                        break;
                    move(change, true);
                }
            }
        }
    }
    recountOpenSegments();
    if (packedCost() != best)
        throw std::logic_error("inconsistent area-constrained refinement");
    if (stageCap <= outputCap)
        save();
}

} // namespace ifcn::large2ddwave
