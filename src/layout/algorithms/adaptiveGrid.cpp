#include "adaptiveGrid.h"
#include "clockTrackSeed.h"
#include "genetic.h"
#include <chrono>
#include <tuple>

namespace fcngraph {
namespace {
using Clock = std::chrono::steady_clock;

struct Trial {
    position size;
    position offset;
};

auto cost(const CombinationalLayoutMetrics& metrics, std::size_t crossings) {
    return std::make_tuple(metrics.area, metrics.physicalCells, crossings, metrics.routeLength);
}

position origin(const AdaptiveGridResult& best) {
    position result{best.width, best.height};
    const auto include = [&](position p) {
        result.first = std::min(result.first, p.first);
        result.second = std::min(result.second, p.second);
    };
    for (const auto& node : best.nodes) include(node.second);
    for (const auto& route : best.routes) for (auto point : route.second) include(point);
    return result;
}

// Translate the previous layout, preserving the local template. Move only clipped
// gates to a nearby free tile. A* reroutes this seed and normal validation applies.
auto compactSeed(Parse& parse, const AdaptiveGridResult& best, const Trial& trial) {
    std::map<unsigned, position> seed;
    const auto [x0, y0] = origin(best);
    const auto [w, h] = trial.size;
    std::set<position> occupied;
    for (const auto& [node, point] : best.nodes) {
        position p{point.first - x0, point.second - y0};
        if (p.first < w && p.second < h) {
            seed[node] = p;
            occupied.insert(p);
        }
    }
    for (const auto& [node, point] : best.nodes) {
        if (seed.count(node)) continue;
        if (parse.getNodeType(node) == "input") return decltype(seed){};
        unsigned distance = best.width + best.height;
        for (unsigned x = 0; x < w; ++x) for (unsigned y = 0; y < h; ++y) {
            const auto delta = std::abs(int(point.first - x0) - int(x)) +
                               std::abs(int(point.second - y0) - int(y));
            if (unsigned(delta) < distance && !occupied.count({x, y})) {
                distance = delta;
                seed[node] = {x, y};
            }
        }
        occupied.insert(seed.at(node));
    }
    return seed;
}

// Probe different translations before allocating a larger board. For 2DDWave
// a common phase-1 launch diagonal must leave depth steps to the far corner.
std::vector<position> alignments(CLOCK_SCHEME scheme, position size, unsigned inputs, unsigned depth) {
    const auto [w, h] = size;
    std::vector<position> offsets;
    if (scheme == CLOCK_SCHEME::TDD) {
        if (std::min(w, h) < inputs) return {};
        for (unsigned sum = inputs - 1; sum < inputs + 3 && sum + depth <= w + h - 2; ++sum)
            if (sum + inputs <= w + h - 1) offsets.emplace_back((4 - sum % 4) % 4, 0);
        return offsets;
    }
    // USE repeats after a simultaneous diagonal shift of (2,2).
    const auto& pattern = scheme == CLOCK_SCHEME::USE ? use_pattern : res_pattern;
    for (unsigned y = 0; y < (scheme == CLOCK_SCHEME::USE ? 2u : 4u); ++y)
        for (unsigned x = 0; x < 4; ++x) {
            std::uint64_t sites = 0;
            for (unsigned j = 0; j < 4; ++j) for (unsigned i = 0; i < 4; ++i)
                if (pattern[(y + j) % 4][(x + i) % 4].value == 1)
                    sites += std::uint64_t((w + 3 - i) / 4) * ((h + 3 - j) / 4);
            if (sites >= inputs) offsets.emplace_back(x, y);
        }
    return offsets;
}
}

AdaptiveGridResult searchAdaptiveGrid(Parse& parse, CLOCK_SCHEME scheme,
                                      const AdaptiveGridOptions& options,
                                      const GridProgress& progress) {
    if (!std::isfinite(options.budgetSeconds) || options.budgetSeconds <= 0 ||
        options.population < 2 || !options.generations ||
        !(options.crossover >= 0 && options.crossover <= 1) ||
        !(options.mutation >= 0 && options.mutation <= 1))
        throw std::invalid_argument("Invalid adaptive grid search limits");
    const auto start = Clock::now();
    const auto elapsed = [&] { return std::chrono::duration<double>(Clock::now() - start).count(); };
    const unsigned nodes = parse.getEffectiveNodes().size();
    const unsigned edges = parse.getEffectiveEdges().size();
    unsigned inputs = 0, widest = 0;
    for (auto node : parse.getEffectiveNodes()) inputs += parse.getNodeType(node) == "input";
    for (const auto& layer : parse.getlayerNodeDivVec()) widest = std::max(widest, unsigned(layer.size()));
    if (!nodes || !inputs || !edges || !widest)
        throw std::invalid_argument("Automatic sizing needs a connected, layered circuit with inputs");
    const unsigned depth = parse.getlayerNodeDivVec().size() - 1;
    AdaptiveGridResult best;
    const auto done = [&] {
        // Validation of an in-flight candidate may finish after the deadline.
        // Retain its legal layout, but report the overrun even in first-result mode.
        if (elapsed() >= options.budgetSeconds) best.timedOut = true;
        return best.timedOut || (options.firstFeasible && best.valid);
    };

    Trial promising{};
    unsigned mostRouted = 0;
    bool widen = widest >= depth;
    std::set<std::pair<position, position>> visited;
    std::vector<Trial> deferred;
    const double denseBudget = std::min(0.4, options.budgetSeconds / 6);
    bool triedTracks = false;
    const auto needTracks = [&] { return !triedTracks && !best.valid && elapsed() >= denseBudget; };
    const auto attempt = [&](Trial trial, bool refine, bool warm, const ClockTrackSeed* seed = nullptr) {
        const auto [w, h] = trial.size;
        const auto [x, y] = trial.offset;
        if (done() || !isGeneticGridSizeAllowed(w, h)) return;
        if (!visited.emplace(trial.size, trial.offset).second && !refine && !warm && !seed) return;
        if (progress) progress(best.attempts + 1, trial.size, trial.offset, best.metrics.area);
        ++best.attempts;
        GridChessboard board(scheme, {0, 0}, trial.size, trial.offset);
        auto router = Astar::forGeneticLayout(board);
        // Keep exploration cheap; spend the full requested limits on good seeds.
        GeneticAlgorithm ga(parse, board, router,
                            refine ? options.generations : std::min(4u, options.generations),
                            refine ? options.population : std::min(20u, options.population),
                            options.crossover, options.mutation);
        if (seed) ga.setInitialPlacement(seed->nodes, seed->routes);
        else if (warm && refine) ga.setInitialPlacement(best.nodes, best.routes);
        else if (warm) ga.setInitialPlacement(compactSeed(parse, best, trial));
        const unsigned before = best.improvements;
        const double until = elapsed() + options.budgetSeconds / (refine ? 4 : 48);
        std::uint64_t stagnant = 0;
        router.setCancellationCallback([&] { return done() || elapsed() >= until; });
        ga.setStopCallback([&] {
            return done() || elapsed() >= until || (!refine && before != best.improvements)
                   || (best.valid && stagnant >= 3ull * options.population);
        });
        ga.setEvaluationCallback([&](Individual& candidate) {
            ++stagnant;
            if (!candidate.is_synced || !candidate.metrics.valid) {
                if (best.valid || !candidate.is_placed) return;
                unsigned routed = 0, dx = 0, dy = 0;
                for (const auto& [edge, path] : candidate.routes) {
                    if (!path.empty()) { ++routed; continue; }
                    const auto from = candidate.nodeindex_pos.at(edge.first);
                    const auto to = candidate.nodeindex_pos.at(edge.second);
                    dx += std::abs(int(to.first) - int(from.first));
                    dy += std::abs(int(to.second) - int(from.second));
                }
                if (routed > mostRouted || promising.size.first == 0) {
                    mostRouted = routed;
                    promising = trial;
                    if (dx != dy) widen = dx > dy;
                }
                return;
            }
            if (best.valid && candidate.metrics.area > best.metrics.area) return;
            candidate.caculate_crossover_value();
            const auto crossings = candidate.cross_nodes_pos.size();
            if (best.valid && cost(candidate.metrics, crossings) >= cost(best.metrics, best.crossings)) return;
            stagnant = 0;
            ++best.improvements;
            best.valid = true;
            best.width = w; best.height = h;
            best.offsetX = x; best.offsetY = y;
            best.nodes = candidate.nodeindex_pos;
            best.routes = candidate.routes;
            best.metrics = candidate.metrics;
            best.crossings = crossings;
            best.fitness = candidate.getfitness();
        });
        ga.gaRun();
    };

    const auto probe = [&](unsigned w, unsigned h, bool shrink) {
        // The dense scratch grid and its routing adjacency are both O(w*h).
        // Do not materialize unbounded squares for long chains or wide buses.
        if (done() || std::uint64_t(w) * h <= nodes || !isGeneticGridSizeAllowed(w, h)) return;
        const auto offsets = alignments(scheme, {w,h}, inputs, depth);
        const unsigned before = best.improvements;
        if (shrink) {
            const auto [left, top] = origin(best);
            unsigned x = (best.offsetX + left) % 4, y = (best.offsetY + top) % 4;
            if (scheme == CLOCK_SCHEME::TDD) { x = (x + y) % 4; y = 0; }
            if (scheme == CLOCK_SCHEME::USE && y >= 2) { x = (x + 2) % 4; y -= 2; }
            if (std::find(offsets.begin(), offsets.end(), position{x,y}) != offsets.end())
                attempt({{w,h}, {x,y}}, false, true);
        }
        unsigned probes = 0;
        for (auto offset : offsets) {
            if (done() || needTracks() || before != best.improvements) break;
            // Leave time for different shapes even on the 16-alignment RES pattern.
            if (!shrink && probes++ >= 4) deferred.push_back({{w,h}, offset});
            else attempt({{w,h}, offset}, false, false);
        }
    };

    // Explore compact rectangles, then expand toward the unrouted spans.
    const auto target = std::max(nodes + edges, 4 * inputs);
    unsigned w = std::max(2u, unsigned(std::sqrt(target)));
    unsigned h = (target + w - 1) / w;
    if (scheme == CLOCK_SCHEME::TDD) {
        w = std::max(w, inputs);
        h = std::max(h, inputs);
        while (w + h < depth + inputs + 1) (w < h ? w : h)++;
    }
    const unsigned side = std::max(unsigned(std::ceil(2 * std::sqrt(nodes))), inputs + depth + 4);
    const unsigned reference = std::max(8u, (side + 3) / 4 * 4);
    // Keep the original dense search for cheap cases. Bound the time spent
    // without a solution, then refine the routed seed on smaller boards.
    const auto tryTracks = [&] {
        triedTracks = true;
        const auto trials = std::min(options.population, 64u) * std::min(options.generations, 8u);
        auto seed = makeClockTrackSeed(parse, scheme, trials, done);
        if (!seed.nodes.empty()) attempt({seed.size, seed.offset}, false, false, &seed);
    };
    // Larger grids make each random placement expensive even before routing.
    if (target > 256 && !done()) tryTracks();
    for (unsigned step = 0; step < 5 && !done(); ++step) {
        if (needTracks()) tryTracks();
        if (best.valid && std::uint64_t(w) * h >= best.metrics.area) break;
        probe(w, h, false);
        if (w != h && (!best.valid || std::uint64_t(w) * h < best.metrics.area)) probe(h, w, false);
        auto& grow = widen ? w : h;
        grow += std::max(1u, grow / 3);
        widen = !widen;
    }
    if (!best.valid && !done()) probe(reference, reference, false);
    if (!best.valid && !triedTracks && !done()) tryTracks();
    if (!best.valid && !done() && promising.size.first) attempt(promising, true, false);
    for (auto trial : deferred) {
        if (best.valid || done()) break;
        attempt(trial, false, false);
    }
    if (!best.valid && !done() && promising.size.first) attempt(promising, true, false);
    if (!best.attempts && !done())
        throw std::runtime_error("Automatic grid exceeds the supported search size. Try manual dimensions.");
    if (best.valid && !done())
        attempt({{best.width, best.height}, {best.offsetX, best.offsetY}}, true, true);

    // A failed random probe is never a proof of infeasibility. Retry both
    // axes and retain the last validated geometry even at the deadline.
    for (unsigned pass = 0; pass < 8 && best.valid && !done(); ++pass) {
        const auto area = best.metrics.area;
        if (best.metrics.width > 1) probe(best.metrics.width - 1, best.metrics.height, true);
        if (best.metrics.height > 1) probe(best.metrics.width, best.metrics.height - 1, true);
        if (area == best.metrics.area) break;
    }
    return best;
}
}
