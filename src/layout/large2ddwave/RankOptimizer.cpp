// One-bend 2DDWave routing. Input is a seed DAG with input vertices first:
//   vertex_count input_count edge_count
//   x y                         (one line per vertex)
//   source target first_axis    (one line per arc, 0 = right, 1 = down)
// Without flags, the legacy planner also accepts a trial count and schedules.
// --objective initial|area|cross|balance reads just the seed and never anneals.
// Optional --area-slack N for balance allows 0..100% growth over the area winner.
// Output: packed (x,y) rows and a final row of first axes in input arc order.
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#ifdef IFCN_LARGE_CUDA
#include "CudaPacking.h"
#include <chrono>
#include <cstdlib>
#endif

namespace {
using std::max;
using std::min;
using std::swap;
using std::vector;

constexpr int maxVertices = 8255;
constexpr int maxIterations = 4200000;

struct Arc {
    int source, target;
    int group = -1;
};

// Two input ports and two output ports per tile. Keep the incident list in
// arc order, since insertion order is significant for seeded repair moves.
struct Incident {
    std::array<int, 4> ids{};
    int count = 0;
    const int *begin() const { return ids.data(); }
    const int *end() const { return begin() + count; }
    void add(int i) { ids[count++] = i; }
};

struct Vertex {
    Incident in, out, all;
    int balance() const { return in.count - out.count; }
};

using Axes = std::array<vector<int>, 2>;

struct State {
    Axes rank, order; // inverse permutations for each axis
    vector<int> axis;
    int crossings = 0;
    int excess = 0; // all intersections after the first per distinct source pair
    int length = 0;
};

struct Move {
    int axis, from, to, group;
};

#include "InitialPlanner.h"
#include "WaveOrders.h"

enum class Objective { Legacy, Initial, Area, Cross, Balance };

class Optimizer {
public:
    Optimizer(std::istream &input, Objective mode, int areaSlack);
    void run();
    void write(std::ostream &output) const;

private:
    const Objective objective;
    const int areaSlack;
    int n, inputs, m;
    vector<Vertex> nodes;
    vector<Arc> arcs;
    vector<vector<int>> groups;
    State state;
    std::mt19937 rng;
    int pick(int count) { return static_cast<int>(rng() % count); }
    double uniform() { return std::ldexp(static_cast<double>(rng()), -32); }

    // Triangular storage, indexed by sorted source pairs. Each source has at
    // most two arcs, so a pair has at most eight segment intersections.
    vector<std::uint8_t> multiplicity, penalty;
    vector<int> conflictIndex;
    vector<std::pair<int, int>> conflicts;
    double surcharge = 0;
    static int pairId(int u, int v) { return v * (v - 1) / 2 + u; }
    void record(int u, int v, int delta);
    int anchor(int edge, int axis) const;
    bool crosses(int vertical, int horizontal) const;
    void recount(bool verify);
    void flip(int group);
    void pass(int axis, int u, int v, int direction);
    void exchange(int axis, int position);
    void move(const Move &change, bool undo);
    std::pair<int, int> insertionRange(int a, int v, bool inputPrefix) const;
    bool propose(Move &change, int v, int bits, bool inputPrefix);
    void undo(const vector<Move> &changes);
    void optimizeOrder();

    // Scratch space for adaptive conflict repair.
    vector<int> visited, moving;
    int stamp = 0;
    int endpoint(int source);
    bool collect(int axis, int v, int target, bool left);
    bool shift(int axis, bool permute, vector<Move> &changes);
    void repair(unsigned seed);

    // Scratch space reused across all trial packings.
    Axes low, high, location;
    vector<int> wall, launchOrder;
    void prepareIntervals();
    double pack();
    void allocatePacking();
    void optimizePacking();

    // Explicit objectives share one seed and a set of compacted layouts.
    void recountOpenSegments();
    void compactTracks();
    void rankSweep(int radius);
    using CrossingCost = std::tuple<int, int, int>; // crossings, area, packed wire length
    struct Layout {
        int area, crossings, wire;
        Axes coordinates;
        vector<int> ports;
        CrossingCost cost() const { return {crossings, area, wire}; }
    };
    CrossingCost packedCost();
    CrossingCost compactCost() const;
    void refineCrossings(int stageCap, int outputCap, int budget, Layout &winner);
    void optimizeObjective();
#ifdef IFCN_LARGE_CUDA
    static constexpr int batchCapacity = 64;
    int* deviceSlots = nullptr;
    struct DeviceSeed {
        State ranks;
        int cap;
    };
    void refineOnDevice(vector<DeviceSeed>& starts, Layout& incumbent);
#endif
    vector<int> sorted, offsets;
};

Optimizer::Optimizer(std::istream &input, Objective mode, int areaSlack)
    : objective(mode), areaSlack(areaSlack)
{
    if (!(input >> n >> inputs >> m) || n < 2 || n > maxVertices ||
        inputs < 1 || inputs >= n || m < 1 || m > 2 * n)
        throw std::runtime_error("expected 2..8255 vertices, inputs and arcs");

    nodes.resize(n);
    arcs.resize(m);
    state.axis.resize(m);
    for (auto &r : state.rank)
        r.resize(n);
    auto &x = state.rank[0];
    auto &y = state.rank[1];
    for (int v = 0; v < n; ++v) {
        if (!(input >> x[v] >> y[v]) || x[v] < 0 || y[v] < 0)
            throw std::runtime_error("invalid vertex coordinates at " + std::to_string(v));
    }
    for (int i = 0; i < m; ++i) {
        auto &edge = arcs[i];
        int &p = state.axis[i];
        if (!(input >> edge.source >> edge.target >> p) || edge.source < 0 ||
            edge.source >= n || edge.target < inputs || edge.target >= n || (p != 0 && p != 1))
            throw std::runtime_error("invalid endpoint or axis at arc " + std::to_string(i));
        int u = edge.source, v = edge.target;
        if (x[u] >= x[v] || y[u] >= y[v])
            throw std::runtime_error("seed arc must advance on both axes");
        for (int j : nodes[u].out)
            if (state.axis[j] == p || arcs[j].target == v)
                throw std::runtime_error("duplicate arc or occupied output port");
        for (int j : nodes[v].in)
            if (state.axis[j] == p)
                throw std::runtime_error("occupied input port");
        nodes[u].out.add(i);
        nodes[v].in.add(i);
        nodes[u].all.add(i);
        nodes[v].all.add(i);
    }
    for (int v = inputs; v < n; ++v)
        if (!nodes[v].in.count)
            throw std::runtime_error("non-input vertex has no incoming arc");

    // Port assignments are coupled through common source or common target.
    // Only complete components can switch axes while retaining valid ports.
    for (int i = 0; i < m; ++i) {
        if (arcs[i].group >= 0)
            continue;
        const int group = static_cast<int>(groups.size());
        groups.emplace_back();
        vector<int> stack{i};
        while (!stack.empty()) {
            int j = stack.back();
            stack.pop_back();
            auto &edge = arcs[j];
            if (edge.group >= 0)
                continue;
            edge.group = group;
            groups.back().push_back(j);
            for (int k : nodes[edge.target].in)
                if (k != j)
                    stack.push_back(k);
            for (int k : nodes[edge.source].out)
                if (k != j)
                    stack.push_back(k);
        }
    }

    // A precomputed seed can be optimized on its own. The Verilog backend
    // also supplies topological orders for the initial track search.
    input >> std::ws;
    if (!input.eof()) {
        if (objective != Objective::Legacy)
            throw std::runtime_error("explicit objectives expect a seed without trial schedules");
        int trials;
        if (!(input >> trials) || trials < 1 || trials > 240)
            throw std::runtime_error("invalid number of initial orders");
        for (const auto &coord : state.rank)
            if (*std::max_element(coord.begin(), coord.end()) >= n)
                throw std::runtime_error("initial seed outside track bounds");
        std::cerr << "Planning tracks from " << trials << " initial orders\n";
        InitialPlanner(inputs, arcs, nodes, state.axis).run(input, trials, state.rank, state.axis);
        input >> std::ws;
        if (!input.eof())
            throw std::runtime_error("unexpected trailing data");
    }

    for (int a : {0, 1}) {
        auto &order = state.order[a];
        auto &rank = state.rank[a];
        order.resize(n);
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](int u, int v) {
            if (objective == Objective::Legacy && (u < inputs) != (v < inputs))
                return u < inputs;
            return rank[u] < rank[v];
        });
        int previous = -1;
        for (int v : order) {
            if (v >= inputs)
                continue;
            if (rank[v] == previous)
                throw std::runtime_error("input ranks must be distinct");
            previous = rank[v];
        }
        for (int j = 0; j < n; ++j)
            rank[order[j]] = j;
    }
    int j = n;
    for (int v : state.order[0]) {
        if (v >= inputs)
            continue;
        while (j > 0 && state.order[1][j - 1] >= inputs)
            --j;
        if (j == 0 || state.order[1][--j] != v)
            throw std::runtime_error("inputs must have opposite x and y orders");
    }
    if (objective == Objective::Legacy) {
        multiplicity.resize(n * (n - 1) / 2);
        recount(false);
    } else {
        recountOpenSegments();
    }
}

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
void Optimizer::recount(bool verify)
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

void Optimizer::flip(int group)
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

void Optimizer::move(const Move &change, bool reverse)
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

void Optimizer::undo(const vector<Move> &changes)
{
    for (auto it = changes.rbegin(); it != changes.rend(); ++it)
        move(*it, true);
}

// In the first stage the input block is a prefix of both permutations.
// Later stages can interleave non-input ranks while preserving input order.
std::pair<int, int> Optimizer::insertionRange(int a, int v, bool inputPrefix) const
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

bool Optimizer::propose(Move &change, int v, int bits, bool inputPrefix)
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

void Optimizer::optimizeOrder()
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
int Optimizer::endpoint(int source)
{
    const auto &out = nodes[source].out;
    int j = pick(out.count + 1);
    return j == out.count ? source : arcs[out.ids[j]].target;
}

// Moving one endpoint past another may require moving its blocking
// predecessors/successors with it. Bound the cone and its recursion depth.
bool Optimizer::collect(int a, int v, int target, bool left)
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

bool Optimizer::shift(int a, bool permute, vector<Move> &changes)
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

void Optimizer::repair(unsigned seed)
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
void Optimizer::prepareIntervals()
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

double Optimizer::pack()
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
            return std::fma(0.67, state.crossings, std::fma(0.24, wire, area));
    }
    throw std::logic_error("input synchronization failed");
}

void Optimizer::allocatePacking()
{
    for (int a : {0, 1}) {
        low[a].resize(n);
        high[a].resize(n);
        location[a].resize(n);
    }
    wall.resize(2 * n);
    launchOrder.resize(inputs);
}

void Optimizer::optimizePacking()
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

// Sweep columns, removing horizontal endpoints before each query and adding
// starts afterwards. This also works when packing puts several nodes on one
// track. Only strict interior intersections of straight runs count.
void Optimizer::recountOpenSegments()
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

// Match large_wave_plan.compact before scoring. Stable counting sort keeps
// tied coordinates in node order. Input coordinates remain fixed.
void Optimizer::compactTracks()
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

// Form one compound proposal by moving each node within its legal topological
// interval. Adjacent swaps give exact crossing deltas. Rank length only breaks
// ties here, before the caller checks the compact score of the whole proposal.
void Optimizer::rankSweep(int radius)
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

Optimizer::CrossingCost Optimizer::packedCost()
{
    pack();
    compactTracks();
    return compactCost();
}

Optimizer::CrossingCost Optimizer::compactCost() const
{
    int area = 1, wire = 0;
    for (const auto &coord : location) {
        area *= 1 + *std::max_element(coord.begin(), coord.end());
        for (int v = 0; v < n; ++v)
            wire += coord[v] * nodes[v].balance();
    }
    return {state.crossings, area, wire};
}

// Keep rank permutations throughout the descent. A rejected trial restores
// the ranks and ports; packed coordinates are scratch until the final check.
void Optimizer::refineCrossings(int stageCap, int outputCap, int budget, Layout &winner)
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

#ifdef IFCN_LARGE_CUDA
#include "CudaRefinement.h"
#endif

void Optimizer::optimizeObjective()
{
    allocatePacking();
    sorted.resize(n);
    offsets.resize(2 * n);
    vector<Layout> frontier;
    State areaRanks;
#ifdef IFCN_LARGE_CUDA
    vector<int> degrees(n);
    for (int v = 0; v < n; ++v)
        degrees[v] = nodes[v].balance();
    deviceSlots = ifcn_cuda::initialize(n, inputs, degrees.data(), batchCapacity);
    vector<DeviceSeed> starts;
    CrossingCost bestStart{};
#endif
    std::tuple<int, int, int> bestArea{};
    auto evaluate = [&]() {
        int c, area, wire;
        std::tie(c, area, wire) = packedCost();
        const auto score = std::make_tuple(area, c, wire);
        // Track sharing can merge ranks, so the compact coordinates alone
        // cannot reconstruct a legal order for the second search.
        if (objective == Objective::Balance && (frontier.empty() || score < bestArea)) {
            areaRanks = state;
            bestArea = score;
        }
#ifdef IFCN_LARGE_CUDA
        // Save the inverse permutations before compaction merges ranks.
        if (objective == Objective::Area || objective == Objective::Cross) {
            const auto key = objective == Objective::Area ? score : CrossingCost{c, area, wire};
            if (starts.empty() || key < bestStart) {
                bestStart = key;
                starts.assign(1, DeviceSeed{state, 4 * n * n});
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
    };
    const auto baseline = evaluate();
    if (objective != Objective::Initial) {
        // Compare the preview with two adaptive depth orders and one
        // reverse-priority order. Port assignments are fixed for this race.
        using Score = decltype(evaluate());
        auto key = [](Score score, bool prioritizeCrossings) {
            if (prioritizeCrossings)
                swap(std::get<0>(score), std::get<1>(score));
            return score;
        };
        std::array<State, 2> seeds{state, state};
        std::array<Score, 2> scores{baseline, key(baseline, true)};
        for (const Axes &order : waveOrders(n, inputs, arcs)) {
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
            const auto candidate = evaluate();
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
                auto trial = key(evaluate(), goal == 1);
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
                auto trial = key(evaluate(), goal == 1);
                if (trial < current)
                    current = trial;
                else
                    undo(changes);
            }
        }
    }

    // At most one point on the frontier has any given area or crossing
    // count, since equal objective values were resolved in evaluate().
    auto byArea = [](const Layout &p, const Layout &q) { return p.area < q.area; };
    auto byCross = [](const Layout &p, const Layout &q) { return p.crossings < q.crossings; };
    const auto area = std::min_element(frontier.begin(), frontier.end(), byArea);
    const auto cross = std::min_element(frontier.begin(), frontier.end(), byCross);
    const Layout *selected = objective == Objective::Cross ? &*cross : &*area;
    Layout balanced{};
    if (objective == Objective::Balance) {
        state = std::move(areaRanks);
        auto areaLimit = [&](int percent) {
            return static_cast<int>(std::int64_t(area->area) * (100 + percent) / 100);
        };
        const int cap = areaLimit(areaSlack);
        if (packedCost() != area->cost() || location != area->coordinates || state.axis != area->ports)
            throw std::logic_error("cannot restore the minimum-area candidate");

        // Every allowance starts with the same zero-growth refinement.
        // Fixed milestones give larger allowances the same search prefix,
        // so relaxing the cap cannot discard a better feasible solution.
        const int budget = std::clamp(2000000000 / (40 * n + std::get<2>(baseline)), 1600, 8000);
        balanced = *area;
        refineCrossings(area->area, cap, budget, balanced);
#ifdef IFCN_LARGE_CUDA
        starts.push_back({state, area->area});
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
                    starts.push_back({state, limit});
#endif
            }
            previous = limit;
        }
        selected = &balanced;
        for (const auto &p : frontier)
            if (p.area <= cap && p.cost() < selected->cost())
                selected = &p;
        if (selected->area > cap)
            throw std::logic_error("area allowance exceeded");
        std::cerr << "IFCN_BALANCE " << areaSlack << ' ' << area->area << ' ' << cap << '\n';
    }
#ifdef IFCN_LARGE_CUDA
    Layout deviceResult = *selected;
    refineOnDevice(starts, deviceResult);
    selected = &deviceResult;
#endif
    location = selected->coordinates;
    state.rank = location;
    state.axis = selected->ports;
    recountOpenSegments();
    if (state.crossings != selected->crossings || state.length != selected->wire)
        throw std::logic_error("packed metrics differ from selected layout");
    std::cerr << "Packed area " << selected->area << ", crossings " << selected->crossings
              << ", wire length " << selected->wire << " tiles\n";
}

void Optimizer::run()
{
    if (objective != Objective::Legacy) {
        optimizeObjective();
        return;
    }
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

void Optimizer::write(std::ostream &output) const
{
    for (int v = 0; v < n; ++v)
        output << location[0][v] << ' ' << location[1][v] << '\n';
    for (int i = 0; i < m; ++i)
        output << state.axis[i] << (i + 1 == m ? '\n' : ' ');
}

} // namespace

int main(int argc, char **argv)
{
    try {
        Objective mode = Objective::Legacy;
        constexpr auto usage = "usage: ifcn_large_2ddwave [--objective initial|area|cross|balance "
                               "[--area-slack 0..100]]";
        std::string name;
        int slack = 0;
        bool hasSlack = false;
        for (int i = 1; i < argc; i += 2) {
            if (i + 1 == argc)
                throw std::runtime_error(usage);
            const std::string flag = argv[i], value = argv[i + 1];
            if (flag == "--objective" && mode == Objective::Legacy) {
                name = value;
                if (name == "initial") mode = Objective::Initial;
                else if (name == "area") mode = Objective::Area;
                else if (name == "cross") mode = Objective::Cross;
                else if (name == "balance") mode = Objective::Balance;
                else throw std::runtime_error(usage);
            } else if (flag == "--area-slack" && !hasSlack) {
                const auto end = value.data() + value.size();
                const auto parsed = std::from_chars(value.data(), end, slack);
                if (parsed.ec != std::errc{} || parsed.ptr != end || value.front() == '-' || slack > 100)
                    throw std::runtime_error("--area-slack must be an integer from 0 to 100");
                hasSlack = true;
            } else {
                throw std::runtime_error(usage);
            }
        }
        if (hasSlack && mode != Objective::Balance)
            throw std::runtime_error("--area-slack requires --objective balance");
#ifdef IFCN_LARGE_CUDA
        if (mode == Objective::Initial || mode == Objective::Legacy)
            throw std::runtime_error("CUDA refinement requires area, cross or balance");
#endif
        Optimizer optimizer(std::cin, mode, slack);
        optimizer.run();
        optimizer.write(std::cout);
        if (mode != Objective::Legacy && std::cout)
            std::cerr << "IFCN_OBJECTIVE " << name << '\n';
        return std::cout ? 0 : 1;
    } catch (const std::exception &error) {
        std::cerr << "2DDWave-LGD Large: " << error.what() << '\n';
        return 1;
    }
}
