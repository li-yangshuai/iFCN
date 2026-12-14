#pragma once

#include "combinationalValidation.h"
#include <layout/grid/grid.h>
#include <cstdint>
#include <functional>

namespace fcngraph {
class Parse;

// Both manual and automatic GA allocate occupancy and adjacency for every tile.
inline constexpr std::uint64_t maxGeneticGridTiles = 1024 * 1024;
constexpr bool isGeneticGridSizeAllowed(unsigned width, unsigned height) noexcept {
    return width && height && std::uint64_t(width) * height <= maxGeneticGridTiles;
}

struct AdaptiveGridOptions {
    unsigned generations = 100;
    unsigned population = 100;
    double crossover = .9;
    double mutation = .5;
    double budgetSeconds = 60;
    bool firstFeasible = false;
};

// Own the geometry: the board, A* scratch state and population expire after each trial.
struct AdaptiveGridResult {
    bool valid = false;
    bool timedOut = false;
    unsigned attempts = 0;
    unsigned improvements = 0;
    unsigned width = 0, height = 0;
    unsigned offsetX = 0, offsetY = 0;
    std::map<unsigned, position> nodes;
    std::map<std::pair<unsigned, unsigned>, std::vector<position>> routes;
    CombinationalLayoutMetrics metrics;
    std::size_t crossings = 0;
    double fitness = 0;
};

using GridProgress = std::function<void(unsigned attempt, position size, position offset,
                                        std::uint64_t bestArea)>;

// Requires the same optimized, layered combinational netlist as GeneticAlgorithm.
AdaptiveGridResult searchAdaptiveGrid(Parse& parse, CLOCK_SCHEME scheme,
                                      const AdaptiveGridOptions& options,
                                      const GridProgress& progress = {});
}
