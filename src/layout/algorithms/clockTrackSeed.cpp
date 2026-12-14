#include "clockTrackSeed.h"
#include "parsing/parse.h"

#include <algorithm>
#include <queue>
#include <random>
#include <tuple>

namespace fcngraph {
namespace {
using Edge = std::pair<unsigned, unsigned>;

struct Net {
    std::vector<unsigned> inputs;
    std::vector<unsigned> sinks;
    unsigned priority = 0;
};

struct Track {
    unsigned end; // Last occupied column, including any vertical crossings.
    bool live;    // A signal with at least one more consumer needs this row.
};

struct Plan {
    std::map<unsigned, position> nodes;
    std::map<Edge, unsigned> taps;
    unsigned width = 0, height = 0, length = 0;

    auto cost() const { return std::make_tuple(width * height, length, width + height); }
};

// Each live net owns a horizontal track. A branch leaves it on a fresh
// vertical track, so an unrelated crossing is always straight on both nets.
// Reuse the lower fanin's row at its last sink, or take a vacant row below it.
Plan place(const std::map<unsigned, Net>& nets, const std::vector<unsigned>& launches,
           unsigned pitch) {
    Plan plan;
    std::vector<Track> rows;
    std::map<unsigned, unsigned> pending, remaining;
    for (const auto& [node, net] : nets) {
        pending[node] = net.inputs.size();
        remaining[node] = net.sinks.size();
    }
    using RankedNode = std::pair<unsigned, unsigned>;
    std::priority_queue<RankedNode, std::vector<RankedNode>, std::greater<RankedNode>> ready;
    const auto release = [&](unsigned node) {
        for (auto sink : nets.at(node).sinks)
            if (--pending[sink] == 0) ready.emplace(nets.at(sink).priority, sink);
    };
    for (unsigned y = 0; y < launches.size(); ++y) {
        const unsigned x = pitch * (launches.size() - 1 - y);
        plan.nodes[launches[y]] = {x, y};
        rows.push_back({x, remaining[launches[y]] > 0});
        release(launches[y]);
    }
    while (!ready.empty()) {
        const unsigned gate = ready.top().second;
        ready.pop();
        auto parents = nets.at(gate).inputs;
        std::sort(parents.begin(), parents.end(), [&](unsigned a, unsigned b) {
            return plan.nodes.at(a).second > plan.nodes.at(b).second;
        });
        unsigned y = plan.nodes.at(parents.front()).second;
        if (remaining[parents.front()] > 1) {
            do { ++y; } while (y < rows.size() && rows[y].live);
            if (y == rows.size()) rows.push_back({0, false});
        }
        unsigned x = rows[y].end;
        for (auto src : parents) {
            const auto [sx, sy] = plan.nodes.at(src);
            if (sy != y) {
                // A primary input can split at launch. Logic gates with
                // multiple sinks branch on a shared eastbound trunk.
                const auto& net = nets.at(src);
                const bool direct = rows[sy].end == sx && remaining[src] == net.sinks.size() &&
                                    (net.inputs.empty() || net.sinks.size() == 1);
                x = rows[sy].end + (direct ? 0 : 1);
                for (unsigned row = sy + 1; row <= y; ++row) x = std::max(x, rows[row].end + 1);
                x = (x + pitch - 1) / pitch * pitch;
                for (unsigned row = sy; row <= y; ++row) rows[row].end = x;
            } else if (parents.size() == 1) {
                ++x;
            }
            plan.taps[{src, gate}] = x;
            if (--remaining[src] == 0) rows[sy].live = false;
        }
        plan.nodes[gate] = {x, y};
        rows[y] = {x, remaining[gate] > 0};
        for (auto src : parents) {
            const auto [sx, sy] = plan.nodes.at(src);
            plan.length += x - sx + pitch * (y - sy);
        }
        release(gate);
    }
    for (const auto& row : rows) plan.width = std::max(plan.width, row.end + 1);
    plan.height = pitch * (rows.size() - 1) + 1;
    return plan;
}
}

ClockTrackSeed makeClockTrackSeed(Parse& parse, CLOCK_SCHEME scheme, unsigned trials,
                                  const std::function<bool()>& stop) {
    // The track plan and its expanded routes can grow quadratically.
    const auto count = parse.getEffectiveNodes().size();
    if (!count || count > 512 || !trials) return {};
    std::map<unsigned, Net> nets;
    std::vector<unsigned> inputs, gates;
    for (auto node : parse.getEffectiveNodes()) {
        nets[node] = {};
        if (parse.getNodeType(node) == "input") inputs.push_back(node);
        else gates.push_back(node);
    }
    if (inputs.empty() || gates.empty()) return {};
    for (auto [src, dst] : parse.getEffectiveEdges()) {
        nets.at(src).sinks.push_back(dst);
        nets.at(dst).inputs.push_back(src);
        if (nets.at(dst).inputs.size() > 2) return {};
    }
    // USE has eastbound even rows and northbound even columns. RES has
    // eastbound even rows and southbound odd columns. Only turns need to
    // be on their intersections. A straight chain can use every tile.
    const unsigned pitch = scheme == CLOCK_SCHEME::TDD ? 1 : 2;
    Plan best;
    auto bestInputs = inputs, bestGates = gates;
    std::mt19937 random(0);
    for (unsigned i = 0; i < trials && !stop(); ++i) {
        // Search inexpensive order permutations before allocating a grid.
        // Gate priorities only break ties between topologically ready nodes.
        if (i == 1) {
            std::reverse(inputs.begin(), inputs.end());
        } else if (i > 1 && i % 4 == 2) {
            std::shuffle(inputs.begin(), inputs.end(), random);
            std::shuffle(gates.begin(), gates.end(), random);
        } else if (i > 1) {
            inputs = bestInputs;
            gates = bestGates;
            auto& order = i % 4 == 3 ? inputs : gates;
            std::swap(order[random() % order.size()], order[random() % order.size()]);
        }
        for (unsigned j = 0; j < gates.size(); ++j) nets.at(gates[j]).priority = j;
        Plan candidate = place(nets, inputs, pitch);
        if (candidate.nodes.size() != count) return {};
        if (best.nodes.empty() || candidate.cost() < best.cost()) {
            best = std::move(candidate);
            bestInputs = inputs;
            bestGates = gates;
        }
    }
    if (best.nodes.empty() || stop()) return {};

    const bool north = scheme == CLOCK_SCHEME::USE;
    ClockTrackSeed seed;
    seed.size = {best.width, best.height};
    if (std::uint64_t(seed.size.first) * seed.size.second > 1024 * 1024) return {};
    for (const auto& [node, p] : best.nodes)
        seed.nodes[node] = {p.first, north ? best.height - 1 - pitch * p.second : pitch * p.second};
    // All primary inputs lie on one launch diagonal in track coordinates.
    const auto [ix, iy] = seed.nodes.at(bestInputs.front());
    const unsigned phaseOneColumn = scheme == CLOCK_SCHEME::RES ? 1 : 0;
    seed.offset.first = (phaseOneColumn + 4 - (ix + iy) % 4) % 4;
    for (const auto& [edge, tap] : best.taps) {
        if (stop()) return {};
        auto [x, y] = seed.nodes.at(edge.first);
        const auto [tx, ty] = seed.nodes.at(edge.second);
        auto& path = seed.routes[edge];
        path.emplace_back(x, y);
        while (x < tap) path.emplace_back(++x, y);
        while (y != ty) path.emplace_back(x, north ? --y : ++y);
        while (x < tx) path.emplace_back(++x, y);
    }
    return seed;
}
}
