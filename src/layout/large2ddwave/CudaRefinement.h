#pragma once

#ifdef IFCN_LARGE_CUDA
#include "CudaPacking.h"
#include "TrackPacking.h"
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

namespace ifcn::large2ddwave {

// All proposals in a batch leave the same committed state. A warp packs
// each order. Only the best few need full track compaction on the host.
inline void Optimizer::refineOnDevice(vector<DeviceSeed>& starts, Layout& incumbent)
{
    using Clock = std::chrono::steady_clock;
    const char* audit = std::getenv("IFCN_CUDA_VERIFY");
    const bool verify = audit && std::string(audit) == "1";
    const bool areaFirst = objective == Objective::Area;
    const auto key = [areaFirst](int crossings, int area, int wire) -> CrossingCost {
        if (areaFirst)
            return {area, crossings, wire};
        return {crossings, area, wire};
    };
    auto best = key(incumbent.crossings, incumbent.area, incumbent.wire);
    const auto initial = best;
    vector<State> candidates(batchCapacity);
    vector<int> order(batchCapacity);
    int evaluated = 0, batches = 0;
    double deviceSeconds = 0, replaySeconds = 0;
    auto encode = [&](int i) {
        candidates[i] = state;
        const auto start = verify ? Clock::now() : Clock::time_point{};
        prepareIntervals();
        auto out = deviceSlots + size_t(i) * 8 * n;
        for (int a : {0, 1}) {
            for (const auto* field : {&state.order[a], &state.rank[a], &low[a], &high[a]})
                out = std::copy(field->begin(), field->end(), out);
        }
        if (verify)
            deviceSeconds += std::chrono::duration<double>(Clock::now() - start).count();
    };
    auto checkScore = [&](const int* score) {
        int length = 0;
        for (int a : {0, 1}) {
            const auto& coord = location[a];
            if (score[a] != *std::max_element(coord.begin(), coord.end()) + 1)
                throw std::logic_error("CUDA trial extent disagrees with CPU packing");
            for (int v = 0; v < n; ++v)
                length += coord[v] * nodes[v].balance();
        }
        if (score[2] != length)
            throw std::logic_error("CUDA trial wire length disagrees with CPU packing");
    };

    for (size_t stage = 0; stage < starts.size(); ++stage) {
        state = std::move(starts[stage].ranks);
        const int cap = starts[stage].cap;
        rng.seed(2718 + static_cast<unsigned>(stage));
        auto current = packedCost();
        if (areaFirst)
            swap(std::get<0>(current), std::get<1>(current));
        const int rounds = stage == 0 ? 48 : 16;
        for (int round = 0; round < rounds; ++round) {
            int count = 0;
            // The first batch also replays the unmodified solution, even
            // for a graph with no improving move in the sampled window.
            if (round == 0)
                encode(count++);
            const int width = 1 + pick(8);
            for (int j = 0; count < batchCapacity && j < batchCapacity * 2; ++j) {
                Move change{pick(2), 0, 0, -1};
                if (j % 12 == 0)
                    change.group = pick(static_cast<int>(groups.size()));
                else if (!propose(change, pick(n), width, false))
                    continue;
                move(change, false);
                if (areaFirst || state.crossings <= std::get<0>(current))
                    encode(count++);
                move(change, true);
            }
            if (!count)
                continue;
            const auto begin = Clock::now();
            const int* scores = ifcn_cuda::evaluate(count);
            deviceSeconds += std::chrono::duration<double>(Clock::now() - begin).count();
            ++batches;
            evaluated += count;
            State next = state;
            if (verify) {
                // Same states on both devices. Time pack() separately from
                // validation. CUDA time includes staging and both transfers.
                for (int i = 0; i < count; ++i) {
                    swap(state, candidates[i]);
                    const auto replay = Clock::now();
                    pack();
                    replaySeconds += std::chrono::duration<double>(Clock::now() - replay).count();
                    checkScore(scores + 3 * i);
                    swap(state, candidates[i]);
                }
            }
            auto priority = [&](int i) {
                const auto* score = scores + 3 * i;
                const int area = score[0] * score[1];
                return std::make_tuple(area > cap, key(candidates[i].crossings, area, score[2]), i);
            };
            const int shortlist = min(count, 3);
            std::iota(order.begin(), order.begin() + count, 0);
            std::partial_sort(order.begin(), order.begin() + shortlist, order.begin() + count,
                [&](int i, int j) { return priority(i) < priority(j); });
            for (int k = 0; k < shortlist; ++k) {
                int i = order[k];
                state = candidates[i];
                pack();
                checkScore(scores + 3 * i);
                compactTracks();
                const auto [crossings, area, wire] = compactCost();
                const auto score = key(crossings, area, wire);
                if (area > cap || score >= current)
                    continue;
                current = score;
                next = state;
                if (current < best) {
                    best = current;
                    incumbent = {area, crossings, wire, location, state.axis};
                }
            }
            state = std::move(next);
        }
    }
    ifcn_cuda::finish();
    if (verify)
        std::cerr << "IFCN_TRIAL_TIMING " << deviceSeconds << ' ' << replaySeconds << '\n';
    std::cerr << "IFCN_CUDA " << evaluated << ' ' << batches << ' ' << (best < initial) << '\n';
}

} // namespace ifcn::large2ddwave
#endif
