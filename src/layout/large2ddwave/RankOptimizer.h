#pragma once

// Desktop solver model and the operations shared by both search modes.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iosfwd>
#include <random>
#include <tuple>
#include <utility>
#include <vector>

namespace ifcn::large2ddwave {

using std::max;
using std::min;
using std::swap;
using std::vector;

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

enum class Objective { Legacy, Initial, Area, Cross, Balance, Anneal };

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
    void readSeed(std::istream &input);
    void buildPortGroups();
    void readSchedules(std::istream &input);
    void initializeRanks();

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
    void recountOpenSegments();

    // Legal moves update the inverse orders, crossings and rank length together.
    void flip(int group);
    void pass(int axis, int u, int v, int direction);
    void exchange(int axis, int position);
    void move(const Move &change, bool undo);
    std::pair<int, int> insertionRange(int a, int v, bool inputPrefix) const;
    bool propose(Move &change, int v, int bits, bool inputPrefix);
    void undo(const vector<Move> &changes);

    // Legacy annealing and adaptive conflict repair.
    static constexpr int maxIterations = 4200000;
    vector<int> visited, moving;
    int stamp = 0;
    int endpoint(int source);
    bool collect(int axis, int v, int target, bool left);
    bool shift(int axis, bool permute, vector<Move> &changes);
    void optimizeOrder();
    void repair(unsigned seed);
    void optimizePacking();
    void optimizeLegacy();

    // Scratch space reused across all trial packings.
    Axes low, high, location;
    vector<int> wall, launchOrder, sorted, offsets;
    void allocatePacking();
    void prepareIntervals();
    double pack(double wireWeight = 0.24, double crossingWeight = 0.67);

    // Three-stage SA operates on ranks and evaluates packed coordinates per batch.
    void scanBlock(int axis, int position, int width);
    void sweepPorts();
    void sweepRanks(unsigned seed, int rounds);
    int annealStage(int stage);
    void optimizeAnnealing();
    void compactTracks();
    using CrossingCost = std::tuple<int, int, int>; // crossings, area, packed wire length
    CrossingCost packedCost();
    CrossingCost compactCost() const;

    // Explicit objectives retain compact layouts independently of the live ranks.
    using AreaCost = std::tuple<int, int, int>; // area, crossings, packed wire length
    struct Layout {
        int area, crossings, wire;
        Axes coordinates;
        vector<int> ports;
        CrossingCost cost() const { return {crossings, area, wire}; }
    };
    struct Candidates;
    AreaCost evaluate(Candidates &candidates);
    void searchOrders(Candidates &candidates, const AreaCost &baseline);
    Layout selectLayout(Candidates &candidates, int baselineWire);
    void rankSweep(int radius);
    void refineCrossings(int stageCap, int outputCap, int budget, Layout &winner);
    void optimizeObjective();
#ifdef IFCN_LARGE_CUDA
    static constexpr int batchCapacity = 64;
    int *deviceSlots = nullptr;
    struct DeviceSeed {
        State ranks;
        int cap;
    };
    void refineOnDevice(vector<DeviceSeed> &starts, Layout &incumbent);
#endif
};

} // namespace ifcn::large2ddwave
