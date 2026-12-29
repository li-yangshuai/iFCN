#pragma once

#include "RankOptimizer.h"
#include <istream>
#include <numeric>
#include <stdexcept>

namespace ifcn::large2ddwave {

// Internal to RankOptimizer. Improve a valid ALAP seed by evaluating multiple
// topological schedules before optimizing the two axis orders independently.
class InitialPlanner {
    struct Schedule {
        vector<int> order; // input permutation followed by topologically sorted gates
        vector<std::uint8_t> flipped;
        int firstAxis = 0;
    };
    struct Span {
        int lo, hi;
    };
    struct Metrics {
        int area, length;
        double score() const { return std::fma(0.23, length, area); }
    };

    int n, inputs, groups = 0;
    const vector<Arc> &arcs;
    const vector<int> &firstAxis;
    vector<Span> predecessors;
    std::array<vector<Span>, 2> spans;
    vector<int> sorted, last, head, next;
    vector<Span> deps, occupied;
    std::mt19937 rng{1729};
    int pick(int limit) { return static_cast<int>(rng() % limit); }

    Metrics measure(const Axes &xy) const
    {
        int area = 1, length = 0;
        for (const auto &coord : xy)
            area *= 1 + *std::max_element(coord.begin(), coord.end());
        for (const auto &arc : arcs) {
            for (const auto &coord : xy)
                length += coord[arc.target] - coord[arc.source];
        }
        return {area, length};
    }

    // Stable counting sort. Coordinates are dense and bounded by vertex count.
    void sortBy(const vector<int> &coord)
    {
        std::fill(last.begin(), last.end(), 0);
        for (int x : coord)
            ++last[x];
        std::partial_sum(last.begin(), last.end(), last.begin());
        for (int i = n - 1; i >= 0; --i)
            sorted[--last[coord[i]]] = i;
    }

    // When two runs share a fixed track, preserve the gap from the end
    // of the earlier run to the start of the next. Each vertex starts at
    // most two runs (its own track and the one reached through a bend).
    void sweep(Axes &xy, int axis, const vector<int> &order)
    {
        auto &x = xy[axis];
        const auto &y = xy[1 - axis];
        const auto &along = spans[1 - axis];
        const auto &across = spans[axis];
        std::fill(last.begin(), last.end(), -1);
        std::fill(deps.begin(), deps.end(), Span{-1, -1});
        for (int v : order) {
            int &prev = last[y[v]];
            if (prev >= 0) {
                auto &d = deps[along[v].lo];
                (d.lo < 0 ? d.lo : d.hi) = prev;
            }
            prev = along[v].hi;
        }

        // A linked list per track avoids a dense occupancy matrix per trial.
        std::fill(head.begin(), head.end(), -1);
        auto reserve = [&](int v, int t, Span run) {
            occupied[v] = run;
            next[v] = head[t];
            head[t] = v;
        };
        // Primary inputs keep their original positions even when an
        // internal gate moved ahead of them in a previous sweep.
        for (int v = 0; v < inputs; ++v)
            reserve(v, x[v], {y[across[v].lo], y[across[v].hi]});
        for (int v : order) {
            if (v < inputs)
                continue;
            const Span run{y[across[v].lo], y[across[v].hi]};
            int t = 1 + max(x[predecessors[v].lo], x[predecessors[v].hi]);
            if (deps[v].lo >= 0)
                t = max(t, x[deps[v].lo] + 1);
            if (deps[v].hi >= 0)
                t = max(t, x[deps[v].hi] + 1);
            while (t < n) {
                int i = head[t];
                while (i >= 0 && (occupied[i].lo > run.hi || occupied[i].hi < run.lo))
                    i = next[i];
                if (i < 0)
                    break;
                ++t;
            }
            if (t >= n)
                throw std::logic_error("invalid track index in seed planner");
            x[v] = t;
            reserve(v, t, run);
        }
    }

    Metrics evaluate(const Schedule &schedule, Axes &xy)
    {
        for (int i = 0; i < n; ++i) {
            int v = schedule.order[i];
            xy[0][v] = i;
            xy[1][v] = i < inputs ? inputs - 1 - i : i;
            spans[0][i] = spans[1][i] = {i, i};
        }
        for (int i = 0; i < static_cast<int>(arcs.size()); ++i) {
            const auto &arc = arcs[i];
            int axis = firstAxis[i] ^ schedule.flipped[arc.group];
            spans[axis][arc.target].lo = arc.source;
            spans[1 - axis][arc.source].hi = arc.target;
        }
        for (int pass = 0; pass < 5; ++pass) {
            int axis = schedule.firstAxis ^ (pass & 1);
            if (pass >= 2)
                sortBy(xy[axis]);
            sweep(xy, axis, pass < 2 ? schedule.order : sorted);
        }
        return measure(xy);
    }

    void adjust(Schedule &schedule)
    {
        auto &order = schedule.order;
        if (pick(100) < 32) {
            int group = arcs[pick(static_cast<int>(arcs.size()))].group;
            schedule.flipped[group] ^= 1;
        } else if (pick(9) == 0) {
            int u = pick(inputs), v = pick(inputs);
            swap(order[u], order[v]);
        } else {
            // Move a gate only within the open interval between its parents
            // and children, so no additional topological sort is needed.
            int i = inputs + pick(n - inputs), v = order[i], j = i;
            int limit = pick(5) == 0 ? n : 2 + pick(18);
            auto at = order.begin() + i;
            if (pick(2)) {
                while (j > max(inputs, i - limit)) {
                    int u = order[j - 1];
                    if (u == predecessors[v].lo || u == predecessors[v].hi)
                        break;
                    --j;
                }
                if (i != j)
                    std::rotate(at - 1 - pick(i - j), at, at + 1);
            } else {
                while (j < min(n - 1, i + limit)) {
                    int w = order[j + 1];
                    if (predecessors[w].lo == v || predecessors[w].hi == v)
                        break;
                    ++j;
                }
                if (i != j)
                    std::rotate(at, at + 1, at + 2 + pick(j - i));
            }
        }
    }

    void readOrder(std::istream &input, Schedule &schedule)
    {
        // The wire format lists the internal order first, then the launch order.
        std::fill(last.begin(), last.end(), -1);
        for (int i = 0; i < n; ++i) {
            int j = (inputs + i) % n;
            int &v = schedule.order[j];
            if (!(input >> v) || v < 0 || v >= n || (j < inputs) != (v < inputs) || last[v] >= 0)
                throw std::runtime_error("invalid initial 2DDWave order");
            last[v] = j;
        }
        for (const auto &arc : arcs)
            if (last[arc.source] >= last[arc.target])
                throw std::runtime_error("initial 2DDWave order is not topological");
    }

public:
    InitialPlanner(int inputCount, const vector<Arc> &edges, const vector<Vertex> &nodes,
                   const vector<int> &axes)
        : n(static_cast<int>(nodes.size())), inputs(inputCount), arcs(edges), firstAxis(axes),
          predecessors(n), sorted(n), last(n), head(n), next(n), deps(n), occupied(n)
    {
        for (auto &span : spans)
            span.resize(n);
        for (const auto &arc : arcs)
            groups = max(groups, arc.group + 1);
        for (int v = inputs; v < n; ++v) {
            const auto &in = nodes[v].in;
            predecessors[v] = {arcs[in.ids[0]].source, arcs[in.ids[in.count - 1]].source};
        }
    }

    void run(std::istream &input, int trials, Axes &xy, vector<int> &axes)
    {
        const Metrics baseline = measure(xy);
        Metrics best = baseline;
        Schedule current, candidate{vector<int>(n), vector<std::uint8_t>(groups)};
        Axes trial = xy, result;
        for (int k = 0; k < trials; ++k) {
            readOrder(input, candidate);
            for (auto &flip : candidate.flipped)
                flip = k >= 8 && k % 3 == 2 ? static_cast<std::uint8_t>(pick(2)) : 0;
            for (int first : {0, 1}) {
                candidate.firstAxis = first;
                auto metric = evaluate(candidate, trial);
                if ((k == 0 && first == 0) || metric.score() < best.score()) {
                    current = candidate;
                    result = trial;
                    best = metric;
                }
            }
        }
        auto flips = current.flipped;
        double score = best.score();
        // Scale the search budget down as each full packing becomes costlier.
        int budget = n < 50 ? 7500 :
            static_cast<int>(std::clamp(36000 * std::pow(1200.0 / n, 1.65), 900.0, 125000.0));
        for (int i = 0; i < budget; ++i) {
            candidate = current;
            int moves = 1 + (pick(6) == 0 ? pick(6) : 0);
            while (moves--)
                adjust(candidate);
            auto metric = evaluate(candidate, trial);
            double delta = metric.score() - score;
            double temp = 0.85 * std::sqrt(best.area) * std::exp(-5.0 * i / budget);
            if (delta <= 0 || std::ldexp(static_cast<double>(rng()), -32) < std::exp(-delta / temp)) {
                current = candidate;
                score = metric.score();
                if (score < best.score()) {
                    flips = candidate.flipped;
                    best = metric;
                    result = trial;
                }
            }
        }
        if (best.area < baseline.area || (best.area == baseline.area && best.length <= baseline.length)) {
            xy = std::move(result);
            for (int i = 0; i < static_cast<int>(arcs.size()); ++i)
                axes[i] ^= flips[arcs[i].group];
        }
    }
};

} // namespace ifcn::large2ddwave
