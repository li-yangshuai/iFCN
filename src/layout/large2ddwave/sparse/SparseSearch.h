#pragma once

#include "../WaveOrders.h"

#include <array>
#include <chrono>
#include <istream>
#include <vector>

// Fixed-budget search (Section III-F). The desktop optimizer has a different
// budget and accepts interleaved primary inputs. Only the start orders are shared.
namespace ifcn::topowave::sparse {

constexpr int startCount = 4;
constexpr int variantsPerStart = 16;
constexpr int candidateCount = startCount * variantsPerStart;
constexpr int maxNodes = 1'000'000;

using Starts = std::array<Orders, startCount>;
using Ports = std::vector<unsigned char>;
using Scores = std::vector<long long>; // CUDA triples: width, height, wire length
using Clock = std::chrono::steady_clock;

inline double elapsed(Clock::time_point start)
{
    return std::chrono::duration<double>(Clock::now() - start).count();
}

struct Arc {
    int source, target;
};

struct Incident {
    std::array<int, 4> edges{};
    int count = 0;
    const int *begin() const { return edges.data(); }
    const int *end() const { return begin() + count; }
    void add(int edge);
};

struct Circuit {
    int n, inputs;
    Orders initial;
    std::vector<Arc> arcs;
    std::vector<Incident> nodes;
    std::vector<int> degree;     // incoming minus outgoing
    std::vector<int> component;  // minimum edge ID in each port group
    Ports ports;

    int anchor(const Ports &directions, int edge, int axis) const
    {
        return directions[edge] == axis ? arcs[edge].target : arcs[edge].source;
    }
};

Circuit readSeed(std::istream &input);
Starts readStarts(std::istream &binary, const Circuit &graph);

// A candidate views its own eight contiguous arrays in Batch::slots. The
// on-device packing kernel consumes this exact layout without serialization.
class Candidate {
public:
    enum Field { Order, Rank, Low, High };
    Candidate(const Circuit &circuit, int *storage) : graph(circuit), data(storage) {}
    void build(const Orders &initial, int variant);
    const int *field(int axis, Field f) const { return data + (axis * 4 + f) * graph.n; }

    Ports ports;
    long long sweepDelta = 0;

private:
    const Circuit &graph;
    int *data;
    int *field(int axis, Field f) { return data + (axis * 4 + f) * graph.n; }
    int delta(int axis, int u, int v, int sign) const;
    void sweep(int axis, bool reverse);
    void improvePorts();
};

struct Batch {
    std::vector<int> slots;
    std::vector<Candidate> candidates;
    Batch(const Circuit &graph, const Starts &starts, bool referenceOnly = false);
    Batch(const Batch &) = delete;
    Batch &operator=(const Batch &) = delete;
};

struct Metrics {
    long long w = 0, h = 0, L = 0, C = 0;
    long long area() const { return w * h; }
};

// CPU trial packing and final compaction use the same closed-interval wall.
class Wall {
public:
    explicit Wall(int size);
    void reset();
    int get(int left, int right) const;
    void raise(int left, int right, int next);

private:
    int n, N = 1;
    std::vector<int> top, cover;
};

class Engine {
public:
    explicit Engine(const Circuit &graph);
    Metrics pack(const Candidate &candidate);
    Metrics compact(const Candidate &candidate);
    Orders xy; // Indexed by node ID, unlike Orders used for the permutations.

private:
    const Circuit &graph;
    Wall wall;
    std::vector<int> order, off;
    void sortAxis(int axis);
    Metrics measure() const;
    long long countCrossings(const Candidate &candidate);
};

std::vector<int> screenCandidates(const Scores &scores, bool referenceOnly);
int chooseLayout(const std::vector<Metrics> &layouts, const std::vector<int> &active,
                 int variants, bool includeVariants, bool preferCrossings, long long areaCap);

} // namespace ifcn::topowave::sparse
