#include <layout/algorithms/astar.h>
#include <layout/algorithms/individual.h>
#include <mapping/mapping.h>
#include <layout/algorithms/fixedPhaseCodec.h>
#include <parsing/circuitGraph.h>
#include <parsing/parse.h>
#include <layout/grid/grid.h>
#include <layout/sequential/globalPhaseSolver.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace
{

using fcngraph::Astar;
using fcngraph::CircuitGraph;
using fcngraph::GridChessboard;
using fcngraph::Individual;
using fcngraph::Mapping;
using fcngraph::NodeLinkMap;
using fcngraph::Parse;
using fcngraph::PhysicalCellSite;
using fcngraph::position;
using namespace fcngraph::sequential;

using Edge = std::pair<int, int>;
using RouteKey = std::pair<unsigned int, unsigned int>;
using RouteMap = std::map<RouteKey, std::vector<position>>;
using SteadyClock = std::chrono::steady_clock;

struct StateBoundary
{
    std::string dataEvent;
    std::string qEvent;
};

struct PhysicalNetlist
{
    // The value is the logical iteration distance of the physical route.
    std::map<Edge, int> distance;
    std::set<int> removedQNodes;
    std::vector<Edge> feedbackEdges;
    std::size_t fusedSequentialOutputAliases = 0;
};

struct MappedPhysicalLayout
{
    std::vector<Edge> edges;
    std::vector<std::vector<position>> coarseRoutes;
    std::vector<std::vector<PhysicalCellSite>> orderedRoutes;
    fcngraph::RouteCellMap routeCells;
    fcngraph::RouteCellMap crossoverCells;
    std::map<std::string, std::vector<position>> nodeCells;
    std::set<position> uniqueCells;
    std::set<PhysicalCellSite> cellSites;
    std::size_t crossoverSegments = 0;
};

struct MappedFootprintMetrics
{
    unsigned int widthSites = 0;
    unsigned int heightSites = 0;
    double areaSquareMicrometres = 0.0;
};

struct GeometryMetrics
{
    std::uint64_t bboxArea = std::numeric_limits<std::uint64_t>::max();
    std::size_t routeSteps = std::numeric_limits<std::size_t>::max();
    unsigned int maxDimension = std::numeric_limits<unsigned int>::max();
    unsigned int perimeter = std::numeric_limits<unsigned int>::max();
    unsigned int width = 0;
    unsigned int height = 0;
};

struct MappedGeometryMetrics
{
    std::uint64_t footprintAreaSquareNanometres =
        std::numeric_limits<std::uint64_t>::max();
    std::size_t layerCellRecords = std::numeric_limits<std::size_t>::max();
    std::size_t uniqueXySites = std::numeric_limits<std::size_t>::max();
    unsigned int footprintWidthSites = std::numeric_limits<unsigned int>::max();
    unsigned int footprintHeightSites = std::numeric_limits<unsigned int>::max();
    std::size_t crossoverSegments = std::numeric_limits<std::size_t>::max();
};

struct SeamCompactionStats
{
    std::size_t statesExplored = 0;
    std::size_t legalMoves = 0;
    unsigned int rowsRemoved = 0;
    unsigned int columnsRemoved = 0;
    bool optimalityProven = false;
};

struct LocalPlacementSearchStats
{
    std::size_t stateBudget = 0;
    std::size_t seedLimit = 0;
    std::size_t nodeLimit = 0;
    std::size_t nodeCount = 0;
    std::size_t frontierLimit = 0;
    std::size_t inputCandidates = 0;
    std::size_t seedCandidatesExamined = 0;
    std::size_t duplicateSeedCandidates = 0;
    std::size_t seedCandidates = 0;
    std::size_t statesGenerated = 0;
    std::size_t statesAttempted = 0;
    std::size_t duplicateStates = 0;
    std::size_t placementFilterRejected = 0;
    std::size_t routedStates = 0;
    std::size_t candidatesAdded = 0;
    std::size_t candidatesBetterThanInputBest = 0;
    std::size_t maximumFrontier = 0;
    std::size_t statesPruned = 0;
    std::size_t fallbackDistinctCandidates = 0;
    std::size_t fallbackDistinctCandidatesRetained = 0;
    bool fallbackPoolFullyRetained = true;
    bool fallbackBestRetained = true;
    bool skippedNodeLimit = false;
    bool budgetExhausted = false;
};

struct GeometryCandidate
{
    GeometryMetrics metrics;
    MappedGeometryMetrics mappedMetrics;
    std::map<int, position> nodePositions;
    std::map<std::pair<unsigned int, unsigned int>, std::vector<position>> routes;
    std::unordered_map<position, fcngraph::GridCell,
                       fcngraph::PositionHash> gridCells;
    SeamCompactionStats seamCompaction;
};

struct GeometrySelectionStats
{
    std::size_t placementCandidates = 0;
    std::size_t feedbackPlacementSeedsAttempted = 0;
    std::size_t feedbackPlacementSeedsRouted = 0;
    std::size_t qFilteredPlacementCandidates = 0;
    std::size_t legacyPlacementFallbackCandidates = 0;
    std::size_t searchCostCandidates = 0;
    std::size_t routingWindowTemplates = 0;
    std::size_t boundedRoutingAttempts = 0;
    std::size_t unboundedRoutingAttempts = 0;
    std::size_t boundedRoutedCandidates = 0;
    std::size_t unboundedRoutedCandidates = 0;
    std::size_t routedCandidates = 0;
    std::size_t drcValidCandidates = 0;
    std::size_t rawDistinctCandidates = 0;
    std::size_t distinctCandidates = 0;
    std::size_t selectedRank = 0;
    std::size_t compactionMaxStates = 0;
    std::size_t compactionSeedCandidates = 0;
    std::size_t compactionOutputCandidates = 0;
    std::size_t compactionStatesExplored = 0;
    std::size_t compactionLegalMoves = 0;
    std::size_t compactionReducedCandidates = 0;
    std::size_t compactionProvenCandidates = 0;
    bool allRawCandidatesCompacted = false;
    bool allCompactionOptimalityProven = false;
    SeamCompactionStats selectedCompaction;
    LocalPlacementSearchStats localPlacementSearch;
};

enum class ClockingMode
{
    LayoutDriven,
    UseFixed
};

enum class GeometryObjective
{
    Area,
    Cells
};

GeometryObjective activeGeometryObjective = GeometryObjective::Area;

const char *geometryObjectiveName(GeometryObjective objective)
{
    return objective == GeometryObjective::Cells ? "cells" : "area";
}

const char *geometryObjectiveDescription(GeometryObjective objective)
{
    return objective == GeometryObjective::Cells
        ? "mapped_layer_cell_records_footprint_nm2_bbox_area_route_steps_max_dimension_perimeter_unique_xy_crossovers"
        : "mapped_footprint_nm2_layer_cell_records_bbox_area_route_steps_max_dimension_perimeter_unique_xy_crossovers";
}

const char *clockingModeName(ClockingMode mode)
{
    return mode == ClockingMode::UseFixed
        ? "use_fixed"
        : "layout_driven_post_route";
}

struct CommandLine
{
    std::string input;
    std::string output;
    std::string latexOutput;
    std::vector<StateBoundary> states;
    std::vector<int> iiCandidates{4, 8, 12, 16, 20, 24};
    int maxSamePhaseTiles = 4;
    std::uint64_t maxDfsNodes = 5000000;
    std::size_t maxNodes = 0;
    bool inspect = false;
    bool feedbackPlacementSeeds = false;
    bool preserveStateOutputAliases = false;
    unsigned int spacing = 2;
    double routeSearchCost = 80.0;
    std::size_t compactionMaxStates = 256;
    std::size_t compactionSeedLimit = 16;
    std::size_t localSearchMaxStates = 0;
    std::size_t localSearchSeedLimit = 4;
    std::size_t localSearchMaxNodes = 10;
    GeometryObjective geometryObjective = GeometryObjective::Area;
    std::size_t geometryRank = 0;
    std::string clockProblemOutput;
    std::size_t clockProblemRanks = 0;
    std::string phaseSolutionInput;
    bool deferPhase = false;
    int minimumGateAdvance = 0;
    bool alignStateOutputs = false;
    ClockingMode clockingMode = ClockingMode::LayoutDriven;
    unsigned int useOffsetX = 0;
    unsigned int useOffsetY = 0;
    unsigned int useBoardSize = 64;
    std::size_t usePlacementSeeds = 16;
};

std::string usage()
{
    return
        "usage: ifcn_paper_cyclic_pnr <cut-dag.v> <output.ifcn> "
        "--state <D-event>:<Q-event> [--state ...] "
        "[--ii 4,8,12,16,20,24] [--max-same-phase 4] "
        "[--max-dfs-nodes 5000000] [--max-nodes N] [--inspect] [--spacing 2] "
        "[--feedback-placement-seeds] "
        "[--preserve-state-output-aliases] "
        "[--route-search-cost 80] [--tex output.tex] "
        "[--compaction-max-states 256] [--compaction-seeds 16] "
        "[--local-search-states 0] [--local-search-seeds 4] "
        "[--local-search-max-nodes 10] "
        "[--geometry-objective area|cells] "
        "[--geometry-rank 0] "
        "[--clock-problem-out problem.json] "
        "[--clock-problem-ranks 0] "
        "[--phase-solution solution.tsv] [--defer-phase] "
        "[--min-gate-advance 0|1] [--align-state-outputs] "
        "[--clocking free|use] [--use-offset-x 0] [--use-offset-y 0] "
        "[--use-board-size 64] [--use-placement-seeds 16]\n";
}

std::vector<int> parseIntegerList(const std::string &text)
{
    std::vector<int> result;
    std::stringstream stream(text);
    std::string token;
    while (std::getline(stream, token, ','))
    {
        if (token.empty())
        {
            throw std::runtime_error("empty value in integer list: " + text);
        }
        const int value = std::stoi(token);
        if (value <= 0)
        {
            throw std::runtime_error("II values must be positive");
        }
        result.push_back(value);
    }
    if (result.empty())
    {
        throw std::runtime_error("at least one II candidate is required");
    }
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

StateBoundary parseState(const std::string &text)
{
    const auto separator = text.find(':');
    if (separator == std::string::npos || separator == 0 ||
        separator + 1 >= text.size() ||
        text.find(':', separator + 1) != std::string::npos)
    {
        throw std::runtime_error(
            "state boundary must have the form D-event:Q-event: " + text);
    }
    return {text.substr(0, separator), text.substr(separator + 1)};
}

CommandLine parseCommandLine(int argc, char **argv)
{
    if (argc < 5)
    {
        throw std::runtime_error(usage());
    }
    CommandLine command;
    command.input = argv[1];
    command.output = argv[2];
    for (int index = 3; index < argc; ++index)
    {
        const std::string option(argv[index]);
        const auto value = [&](const char *name) -> std::string {
            if (index + 1 >= argc)
            {
                throw std::runtime_error(std::string("missing value for ") + name);
            }
            return argv[++index];
        };
        if (option == "--state")
        {
            command.states.push_back(parseState(value("--state")));
        }
        else if (option == "--ii")
        {
            command.iiCandidates = parseIntegerList(value("--ii"));
        }
        else if (option == "--max-same-phase")
        {
            command.maxSamePhaseTiles = std::stoi(value("--max-same-phase"));
            if (command.maxSamePhaseTiles <= 0 ||
                command.maxSamePhaseTiles > 4)
            {
                throw std::runtime_error(
                    "--max-same-phase must be between 1 and 4 tiles");
            }
        }
        else if (option == "--max-dfs-nodes")
        {
            const std::string raw = value("--max-dfs-nodes");
            std::size_t consumed = 0;
            const unsigned long long parsed = std::stoull(raw, &consumed);
            if (consumed != raw.size() || parsed == 0)
            {
                throw std::runtime_error(
                    "--max-dfs-nodes must be a positive integer");
            }
            command.maxDfsNodes = static_cast<std::uint64_t>(parsed);
        }
        else if (option == "--inspect")
        {
            command.inspect = true;
        }
        else if (option == "--feedback-placement-seeds")
        {
            command.feedbackPlacementSeeds = true;
        }
        else if (option == "--preserve-state-output-aliases")
        {
            command.preserveStateOutputAliases = true;
        }
        else if (option == "--max-nodes")
        {
            const std::string raw = value("--max-nodes");
            std::size_t consumed = 0;
            const unsigned long long parsed = std::stoull(raw, &consumed);
            if (raw.empty() || raw.front() == '-' ||
                consumed != raw.size() || parsed == 0 ||
                parsed > std::numeric_limits<std::size_t>::max())
            {
                throw std::runtime_error("--max-nodes must be a positive integer");
            }
            command.maxNodes = static_cast<std::size_t>(parsed);
        }
        else if (option == "--spacing")
        {
            const int spacing = std::stoi(value("--spacing"));
            if (spacing < 2)
            {
                throw std::runtime_error("--spacing must be at least 2");
            }
            command.spacing = static_cast<unsigned int>(spacing);
        }
        else if (option == "--route-search-cost")
        {
            command.routeSearchCost = std::stod(value("--route-search-cost"));
            if (command.routeSearchCost <= 0.0)
            {
                throw std::runtime_error("--route-search-cost must be positive");
            }
        }
        else if (option == "--compaction-max-states")
        {
            const std::string raw = value("--compaction-max-states");
            std::size_t consumed = 0;
            const unsigned long long parsed = std::stoull(raw, &consumed);
            if (consumed != raw.size() || parsed == 0)
            {
                throw std::runtime_error(
                    "--compaction-max-states must be a positive integer");
            }
            command.compactionMaxStates = static_cast<std::size_t>(parsed);
        }
        else if (option == "--compaction-seeds")
        {
            const std::string raw = value("--compaction-seeds");
            std::size_t consumed = 0;
            const unsigned long long parsed = std::stoull(raw, &consumed);
            if (consumed != raw.size())
            {
                throw std::runtime_error(
                    "--compaction-seeds must be a non-negative integer");
            }
            command.compactionSeedLimit = static_cast<std::size_t>(parsed);
        }
        else if (option == "--local-search-states")
        {
            const std::string raw = value("--local-search-states");
            std::size_t consumed = 0;
            const unsigned long long parsed = std::stoull(raw, &consumed);
            if (raw.empty() || raw.front() == '-' || consumed != raw.size())
            {
                throw std::runtime_error(
                    "--local-search-states must be a non-negative integer");
            }
            command.localSearchMaxStates = static_cast<std::size_t>(parsed);
        }
        else if (option == "--local-search-seeds")
        {
            const std::string raw = value("--local-search-seeds");
            std::size_t consumed = 0;
            const unsigned long long parsed = std::stoull(raw, &consumed);
            if (raw.empty() || raw.front() == '-' || consumed != raw.size())
            {
                throw std::runtime_error(
                    "--local-search-seeds must be a non-negative integer");
            }
            command.localSearchSeedLimit = static_cast<std::size_t>(parsed);
        }
        else if (option == "--local-search-max-nodes")
        {
            const std::string raw = value("--local-search-max-nodes");
            std::size_t consumed = 0;
            const unsigned long long parsed = std::stoull(raw, &consumed);
            if (raw.empty() || raw.front() == '-' || consumed != raw.size() ||
                parsed == 0 || parsed > 32)
            {
                throw std::runtime_error(
                    "--local-search-max-nodes must be in [1,32]");
            }
            command.localSearchMaxNodes = static_cast<std::size_t>(parsed);
        }
        else if (option == "--geometry-objective")
        {
            const std::string objective = value("--geometry-objective");
            if (objective == "area")
            {
                command.geometryObjective = GeometryObjective::Area;
            }
            else if (objective == "cells")
            {
                command.geometryObjective = GeometryObjective::Cells;
            }
            else
            {
                throw std::runtime_error(
                    "--geometry-objective must be area or cells");
            }
        }
        else if (option == "--geometry-rank")
        {
            const std::string raw = value("--geometry-rank");
            std::size_t consumed = 0;
            const unsigned long long parsed = std::stoull(raw, &consumed);
            if (consumed != raw.size())
            {
                throw std::runtime_error(
                    "--geometry-rank must be a non-negative integer");
            }
            command.geometryRank = static_cast<std::size_t>(parsed);
        }
        else if (option == "--tex")
        {
            command.latexOutput = value("--tex");
        }
        else if (option == "--clock-problem-out")
        {
            command.clockProblemOutput = value("--clock-problem-out");
        }
        else if (option == "--clock-problem-ranks")
        {
            const std::string raw = value("--clock-problem-ranks");
            std::size_t consumed = 0;
            const unsigned long long parsed = std::stoull(raw, &consumed);
            if (raw.empty() || raw.front() == '-' || consumed != raw.size())
            {
                throw std::runtime_error("--clock-problem-ranks must be non-negative");
            }
            command.clockProblemRanks = static_cast<std::size_t>(parsed);
        }
        else if (option == "--phase-solution")
        {
            command.phaseSolutionInput = value("--phase-solution");
        }
        else if (option == "--defer-phase")
        {
            command.deferPhase = true;
        }
        else if (option == "--min-gate-advance")
        {
            const std::string raw = value("--min-gate-advance");
            if (raw != "0" && raw != "1")
            {
                throw std::runtime_error(
                    "--min-gate-advance must be 0 or 1");
            }
            command.minimumGateAdvance = raw == "1" ? 1 : 0;
        }
        else if (option == "--align-state-outputs")
        {
            command.alignStateOutputs = true;
        }
        else if (option == "--clocking")
        {
            const std::string mode = value("--clocking");
            if (mode == "free" || mode == "layout-driven")
            {
                command.clockingMode = ClockingMode::LayoutDriven;
            }
            else if (mode == "use")
            {
                command.clockingMode = ClockingMode::UseFixed;
            }
            else
            {
                throw std::runtime_error(
                    "--clocking must be free, layout-driven, or use");
            }
        }
        else if (option == "--use-offset-x" || option == "--use-offset-y")
        {
            const std::string raw = value(option.c_str());
            std::size_t consumed = 0;
            const unsigned long long parsed = std::stoull(raw, &consumed);
            if (raw.empty() || raw.front() == '-' || consumed != raw.size() ||
                parsed > 3)
            {
                throw std::runtime_error(option + " must be in [0,3]");
            }
            if (option == "--use-offset-x")
            {
                command.useOffsetX = static_cast<unsigned int>(parsed);
            }
            else
            {
                command.useOffsetY = static_cast<unsigned int>(parsed);
            }
        }
        else if (option == "--use-board-size")
        {
            const int size = std::stoi(value("--use-board-size"));
            if (size < 8 || size > 256)
            {
                throw std::runtime_error("--use-board-size must be in [8,256]");
            }
            command.useBoardSize = static_cast<unsigned int>(size);
        }
        else if (option == "--use-placement-seeds")
        {
            const std::string raw = value("--use-placement-seeds");
            std::size_t consumed = 0;
            const unsigned long long parsed = std::stoull(raw, &consumed);
            if (raw.empty() || raw.front() == '-' || consumed != raw.size())
            {
                throw std::runtime_error(
                    "--use-placement-seeds must be non-negative");
            }
            command.usePlacementSeeds = static_cast<std::size_t>(parsed);
        }
        else
        {
            throw std::runtime_error("unknown option: " + option + "\n" + usage());
        }
    }
    if (command.states.empty())
    {
        throw std::runtime_error("at least one --state D:Q boundary is required");
    }
    return command;
}

std::vector<std::vector<int>> parseLayers(const Parse &parse)
{
    std::vector<std::vector<int>> layers;
    for (const auto &layer : parse.getlayerNodeDivVec())
    {
        layers.emplace_back(layer.begin(), layer.end());
    }
    return layers;
}

std::vector<std::vector<int>> physicalPlacementLayers(
    const Parse &parse,
    const std::set<int> &excludedNodes)
{
    std::vector<std::vector<int>> layers = parseLayers(parse);
    for (auto &layer : layers)
    {
        layer.erase(
            std::remove_if(layer.begin(), layer.end(),
                           [&](int node) {
                               return excludedNodes.count(node) != 0;
                           }),
            layer.end());
    }
    return layers;
}

std::string layerOrderSignature(
    const std::vector<std::vector<int>> &layers)
{
    std::ostringstream signature;
    for (const auto &layer : layers)
    {
        signature << '[';
        for (const int node : layer)
        {
            signature << node << ',';
        }
        signature << ']';
    }
    return signature.str();
}

std::vector<std::vector<std::vector<int>>> feedbackAwareLayerOrders(
    const std::vector<std::vector<int>> &seed,
    const PhysicalNetlist &netlist)
{
    std::map<int, std::vector<std::pair<int, double>>> adjacency;
    for (const auto &edge : netlist.distance)
    {
        // Feedback endpoints deserve extra pull: they otherwise sit at the
        // opposite ends of a schedule-only layered placement.
        const double weight = edge.second == 1 ? 3.0 : 1.0;
        adjacency[edge.first.first].push_back({edge.first.second, weight});
        adjacency[edge.first.second].push_back({edge.first.first, weight});
    }

    const auto refine = [&](std::vector<std::vector<int>> layers,
                            bool highToLowFirst) {
        for (int pass = 0; pass < 6; ++pass)
        {
            const bool highToLow = (pass % 2 == 0)
                                       ? highToLowFirst
                                       : !highToLowFirst;
            for (std::size_t step = 0; step < layers.size(); ++step)
            {
                const std::size_t layerIndex = highToLow
                    ? layers.size() - step - 1
                    : step;
                auto &layer = layers[layerIndex];
                if (layer.size() < 2)
                {
                    continue;
                }

                std::map<int, double> normalizedPosition;
                for (const auto &positionedLayer : layers)
                {
                    const double divisor = static_cast<double>(
                        std::max<std::size_t>(1, positionedLayer.size()));
                    for (std::size_t index = 0;
                         index < positionedLayer.size(); ++index)
                    {
                        normalizedPosition[positionedLayer[index]] =
                            (static_cast<double>(index) + 0.5) / divisor;
                    }
                }

                const auto barycenter = [&](int node) {
                    double weightedPosition = 0.0;
                    double totalWeight = 0.0;
                    const auto neighbors = adjacency.find(node);
                    if (neighbors != adjacency.end())
                    {
                        for (const auto &neighbor : neighbors->second)
                        {
                            const auto position =
                                normalizedPosition.find(neighbor.first);
                            if (position == normalizedPosition.end())
                            {
                                continue;
                            }
                            weightedPosition += position->second * neighbor.second;
                            totalWeight += neighbor.second;
                        }
                    }
                    return totalWeight == 0.0
                        ? normalizedPosition.at(node)
                        : weightedPosition / totalWeight;
                };
                std::stable_sort(
                    layer.begin(), layer.end(),
                    [&](int left, int right) {
                        const double leftScore = barycenter(left);
                        const double rightScore = barycenter(right);
                        if (leftScore != rightScore)
                        {
                            return leftScore < rightScore;
                        }
                        return left < right;
                    });
            }
        }
        return layers;
    };

    std::vector<std::vector<std::vector<int>>> result;
    std::set<std::string> seen;
    const auto add = [&](std::vector<std::vector<int>> candidate) {
        const std::string signature = layerOrderSignature(candidate);
        if (seen.insert(signature).second)
        {
            result.push_back(std::move(candidate));
        }
    };
    add(seed);
    add(refine(seed, false));
    add(refine(seed, true));

    std::vector<std::vector<int>> mirrored = seed;
    for (auto &layer : mirrored)
    {
        std::reverse(layer.begin(), layer.end());
    }
    add(refine(std::move(mirrored), false));

    // Barycenter sweeps can be trapped by an already locally sorted layer.
    // A bounded adjacent-swap neighborhood exposes alternate port/crossover
    // topologies without factorial permutation growth.
    constexpr std::size_t maxOrderCandidates = 9;
    for (std::size_t layerIndex = 0;
         layerIndex < seed.size() && result.size() < maxOrderCandidates;
         ++layerIndex)
    {
        for (std::size_t index = 0;
             index + 1 < seed[layerIndex].size() &&
             result.size() < maxOrderCandidates;
             ++index)
        {
            auto candidate = seed;
            std::swap(candidate[layerIndex][index],
                      candidate[layerIndex][index + 1]);
            add(std::move(candidate));
        }
    }
    return result;
}

PhysicalNetlist makePhysicalNetlist(
    Parse &parse,
    const std::vector<StateBoundary> &states)
{
    std::map<int, int> qToD;
    std::set<int> dataNodes;
    PhysicalNetlist result;
    for (const auto &state : states)
    {
        const int data = parse.getVertexIndex(state.dataEvent);
        const int q = parse.getVertexIndex(state.qEvent);
        if (data < 0)
        {
            throw std::runtime_error(
                "state D event is absent from cut DAG: " + state.dataEvent);
        }
        if (q < 0)
        {
            throw std::runtime_error(
                "state Q event is absent from cut DAG: " + state.qEvent);
        }
        if (data == q)
        {
            throw std::runtime_error("state D and Q events must be distinct");
        }
        if (!qToD.emplace(q, data).second)
        {
            throw std::runtime_error(
                "duplicate Q event in state boundaries: " + state.qEvent);
        }
        dataNodes.insert(data);
        result.removedQNodes.insert(q);
    }

    for (const int data : dataNodes)
    {
        if (result.removedQNodes.count(data) != 0)
        {
            throw std::runtime_error(
                "a state D event is also used as another state Q event: " +
                parse.getNodeName(data));
        }
    }

    std::map<int, std::size_t> replacedFanouts;
    for (const auto &raw : parse.getEffectiveEdges())
    {
        const Edge edge{raw.first, raw.second};
        if (result.removedQNodes.count(edge.second) != 0)
        {
            throw std::runtime_error(
                "cut DAG unexpectedly contains an incoming edge to Q pseudo input");
        }
        const auto sourceState = qToD.find(edge.first);
        if (sourceState != qToD.end())
        {
            const Edge feedback{sourceState->second, edge.second};
            if (feedback.first == feedback.second)
            {
                throw std::runtime_error(
                    "physical feedback restoration creates a self-loop at " +
                    parse.getNodeName(feedback.first));
            }
            const auto [position, inserted] = result.distance.emplace(feedback, 1);
            if (!inserted)
            {
                throw std::runtime_error(
                    "physical feedback edge collides with another net: " +
                    parse.getNodeName(feedback.first) + " -> " +
                    parse.getNodeName(feedback.second));
            }
            result.feedbackEdges.push_back(feedback);
            ++replacedFanouts[edge.first];
            continue;
        }
        if (!result.distance.emplace(edge, 0).second)
        {
            throw std::runtime_error("duplicate effective edge in cut DAG");
        }
    }

    for (const auto &state : qToD)
    {
        if (replacedFanouts[state.first] == 0)
        {
            throw std::runtime_error(
                "Q pseudo input has no fanout to replace: " +
                parse.getNodeName(state.first));
        }
    }
    if (result.feedbackEdges.empty())
    {
        throw std::runtime_error("no physical feedback edge was constructed");
    }
    return result;
}

std::set<std::string> primaryOutputNames(Parse &parse)
{
    std::set<std::string> result;
    for (const unsigned int output : parse.getOutputNodesIndex())
    {
        result.insert(parse.getNodeName(static_cast<int>(output)));
    }
    return result;
}

struct SequentialParseSelection
{
    std::unique_ptr<Parse> parse;
    std::size_t fusedOutputAliases = 0;
};

SequentialParseSelection selectSequentialParse(
    const std::string &input,
    const std::vector<StateBoundary> &states,
    bool preserveStateOutputAliases = false)
{
    auto preserved = std::make_unique<Parse>();
    preserved->parseVerilog(
        input, ifcn::verilog::OutputBoundaryMode::PreserveSequential);

    // Retaining the existing single-input D observation boundary separates
    // its restored feedback fanout from the logic gate's fixed-polarity port.
    // Names and state distances remain unchanged; this only disables the
    // optional graph-equivalent output-alias contraction below.
    if (preserveStateOutputAliases)
    {
        return SequentialParseSelection{std::move(preserved), 0};
    }

    auto combined = std::make_unique<Parse>();
    combined->parseVerilog(
        input, ifcn::verilog::OutputBoundaryMode::Combinational);

    // PreserveSequential is the correctness fallback.  The combinational
    // lowering is selected only when its complete graph is exactly the
    // preserved graph with one single-input output alias folded into its
    // unique driver for one or more D boundaries.  This keeps the logical D
    // name (and primary-output identity) on the physical gate.
    std::map<std::string, std::size_t> dataBoundaryUse;
    for (const StateBoundary &state : states)
    {
        ++dataBoundaryUse[state.dataEvent];
    }

    std::map<std::string, std::string> driverToData;
    std::set<std::string> fusedData;
    bool safe = preserved->getVec_inputNodeName() ==
                    combined->getVec_inputNodeName() &&
                primaryOutputNames(*preserved) ==
                    primaryOutputNames(*combined);
    const std::set<std::string> preservedOutputs =
        primaryOutputNames(*preserved);
    const std::set<std::string> combinedOutputs =
        primaryOutputNames(*combined);
    const auto &preservedAliases =
        preserved->getvec_redundancyNodeNodeName();

    for (const StateBoundary &state : states)
    {
        if (!safe)
        {
            break;
        }
        const int data = preserved->getVertexIndex(state.dataEvent);
        const int combinedData = combined->getVertexIndex(state.dataEvent);
        const int q = preserved->getVertexIndex(state.qEvent);
        if (data < 0 || combinedData < 0 || q < 0 ||
            combined->getVertexIndex(state.qEvent) < 0 ||
            dataBoundaryUse[state.dataEvent] != 1 ||
            preservedOutputs.count(state.dataEvent) == 0 ||
            combinedOutputs.count(state.dataEvent) == 0 ||
            preservedAliases.count(state.dataEvent) == 0)
        {
            continue;
        }

        const auto &fanins = preserved->getFaninsIndex(
            static_cast<unsigned int>(data));
        const auto &fanouts = preserved->getFanoutsIndex(
            static_cast<unsigned int>(data));
        if (fanins.size() != 1 || !fanouts.empty())
        {
            continue;
        }
        const int driver = static_cast<int>(fanins.front());
        const std::string driverName = preserved->getNodeName(driver);
        const auto &driverFanouts = preserved->getFanoutsIndex(
            static_cast<unsigned int>(driver));
        if (driver == data || driver == q || driverFanouts.size() != 1 ||
            static_cast<int>(driverFanouts.front()) != data ||
            preservedOutputs.count(driverName) != 0 ||
            dataBoundaryUse.count(driverName) != 0 ||
            !driverToData.emplace(driverName, state.dataEvent).second)
        {
            safe = false;
            break;
        }
        fusedData.insert(state.dataEvent);
    }

    if (safe && !fusedData.empty())
    {
        std::map<std::string, std::string> expectedNodes;
        std::set<std::pair<std::string, std::string>> expectedEdges;
        const auto canonicalName = [&](const std::string &name) {
            const auto found = driverToData.find(name);
            return found == driverToData.end() ? name : found->second;
        };
        for (int node = 0; node < preserved->getm_numVertices(); ++node)
        {
            const std::string name = preserved->getNodeName(node);
            if (driverToData.count(name) != 0)
            {
                continue;
            }
            std::string type = preserved->getNodeType(node);
            if (fusedData.count(name) != 0)
            {
                const auto driver = std::find_if(
                    driverToData.begin(), driverToData.end(),
                    [&](const auto &entry) { return entry.second == name; });
                type = preserved->getNodeType(
                    preserved->getVertexIndex(driver->first));
            }
            expectedNodes.emplace(name, type);
        }
        for (const Edge &edge : preserved->getEffectiveEdges())
        {
            const std::string source = canonicalName(
                preserved->getNodeName(edge.first));
            const std::string sink = canonicalName(
                preserved->getNodeName(edge.second));
            if (source != sink &&
                !expectedEdges.emplace(source, sink).second)
            {
                safe = false;
                break;
            }
        }

        std::map<std::string, std::string> actualNodes;
        std::set<std::pair<std::string, std::string>> actualEdges;
        for (int node = 0; safe && node < combined->getm_numVertices(); ++node)
        {
            actualNodes.emplace(combined->getNodeName(node),
                                combined->getNodeType(node));
        }
        for (const Edge &edge : combined->getEffectiveEdges())
        {
            if (!actualEdges.emplace(combined->getNodeName(edge.first),
                                     combined->getNodeName(edge.second)).second)
            {
                safe = false;
                break;
            }
        }
        safe = safe && expectedNodes == actualNodes &&
               expectedEdges == actualEdges;
    }
    else
    {
        safe = false;
    }

    if (safe)
    {
        try
        {
            (void)makePhysicalNetlist(*combined, states);
        }
        catch (const std::exception &)
        {
            safe = false;
        }
    }
    if (safe)
    {
        return SequentialParseSelection{
            std::move(combined), fusedData.size()};
    }
    return SequentialParseSelection{std::move(preserved), 0};
}

bool hasDirectedCycle(const PhysicalNetlist &netlist,
                      const std::map<int, position> &nodes)
{
    std::map<int, std::vector<int>> adjacency;
    for (const auto &node : nodes)
    {
        adjacency[node.first];
    }
    for (const auto &net : netlist.distance)
    {
        adjacency[net.first.first].push_back(net.first.second);
    }
    std::map<int, int> color;
    const auto visit = [&](const auto &self, int node) -> bool {
        color[node] = 1;
        for (const int sink : adjacency[node])
        {
            if (color[sink] == 1)
            {
                return true;
            }
            if (color[sink] == 0 && self(self, sink))
            {
                return true;
            }
        }
        color[node] = 2;
        return false;
    };
    for (const auto &node : adjacency)
    {
        if (color[node.first] == 0 && visit(visit, node.first))
        {
            return true;
        }
    }
    return false;
}

std::uint64_t manhattan(const position &left, const position &right)
{
    const auto distance = [](unsigned int a, unsigned int b) {
        return a >= b ? static_cast<std::uint64_t>(a - b)
                      : static_cast<std::uint64_t>(b - a);
    };
    return distance(left.first, right.first) +
           distance(left.second, right.second);
}

GeometryMetrics geometryMetrics(
    const std::map<int, position> &nodePositions,
    const std::map<std::pair<unsigned int, unsigned int>,
                   std::vector<position>> &routes)
{
    GeometryMetrics metrics;
    std::set<position> occupied;
    for (const auto &node : nodePositions)
    {
        occupied.insert(node.second);
    }
    metrics.routeSteps = 0;
    for (const auto &route : routes)
    {
        occupied.insert(route.second.begin(), route.second.end());
        metrics.routeSteps += route.second.empty() ? 0 : route.second.size() - 1;
    }
    if (occupied.empty())
    {
        metrics.bboxArea = 0;
        metrics.maxDimension = 0;
        metrics.perimeter = 0;
        return metrics;
    }
    unsigned int minX = occupied.begin()->first;
    unsigned int maxX = minX;
    unsigned int minY = occupied.begin()->second;
    unsigned int maxY = minY;
    for (const auto &site : occupied)
    {
        minX = std::min(minX, site.first);
        maxX = std::max(maxX, site.first);
        minY = std::min(minY, site.second);
        maxY = std::max(maxY, site.second);
    }
    metrics.width = maxX - minX + 1;
    metrics.height = maxY - minY + 1;
    metrics.bboxArea = static_cast<std::uint64_t>(metrics.width) * metrics.height;
    metrics.maxDimension = std::max(metrics.width, metrics.height);
    metrics.perimeter = metrics.width + metrics.height;
    return metrics;
}

GeometryMetrics geometryMetrics(const CircuitGraph &graph)
{
    return geometryMetrics(graph.nodeIndex_pos, graph.routes);
}

bool betterGeometry(const GeometryMetrics &candidate,
                    const GeometryMetrics &incumbent)
{
    // Area is the primary physical objective. Route length is secondary;
    // aspect-ratio and perimeter break ties without weakening feasibility.
    return std::tie(candidate.bboxArea, candidate.routeSteps,
                    candidate.maxDimension, candidate.perimeter) <
           std::tie(incumbent.bboxArea, incumbent.routeSteps,
                    incumbent.maxDimension, incumbent.perimeter);
}

bool betterCandidateForObjective(const GeometryCandidate &candidate,
                                 const GeometryCandidate &incumbent,
                                 GeometryObjective objective)
{
    // Compare the actual layer-aware QCA mapping before coarse tile geometry.
    // Integer nm^2 exactly represents the 18-nm cell / 20-nm pitch footprint
    // model and avoids floating-point ordering differences.
    if (objective == GeometryObjective::Cells)
    {
        return std::tie(
                   candidate.mappedMetrics.layerCellRecords,
                   candidate.mappedMetrics.footprintAreaSquareNanometres,
                   candidate.metrics.bboxArea,
                   candidate.metrics.routeSteps,
                   candidate.metrics.maxDimension,
                   candidate.metrics.perimeter,
                   candidate.mappedMetrics.uniqueXySites,
                   candidate.mappedMetrics.crossoverSegments) <
               std::tie(
                   incumbent.mappedMetrics.layerCellRecords,
                   incumbent.mappedMetrics.footprintAreaSquareNanometres,
                   incumbent.metrics.bboxArea,
                   incumbent.metrics.routeSteps,
                   incumbent.metrics.maxDimension,
                   incumbent.metrics.perimeter,
                   incumbent.mappedMetrics.uniqueXySites,
                   incumbent.mappedMetrics.crossoverSegments);
    }
    return std::tie(
               candidate.mappedMetrics.footprintAreaSquareNanometres,
               candidate.mappedMetrics.layerCellRecords,
               candidate.metrics.bboxArea,
               candidate.metrics.routeSteps,
               candidate.metrics.maxDimension,
               candidate.metrics.perimeter,
               candidate.mappedMetrics.uniqueXySites,
               candidate.mappedMetrics.crossoverSegments) <
           std::tie(
               incumbent.mappedMetrics.footprintAreaSquareNanometres,
               incumbent.mappedMetrics.layerCellRecords,
               incumbent.metrics.bboxArea,
               incumbent.metrics.routeSteps,
               incumbent.metrics.maxDimension,
               incumbent.metrics.perimeter,
               incumbent.mappedMetrics.uniqueXySites,
               incumbent.mappedMetrics.crossoverSegments);
}

bool betterCandidate(const GeometryCandidate &candidate,
                     const GeometryCandidate &incumbent)
{
    return betterCandidateForObjective(
        candidate, incumbent, activeGeometryObjective);
}

std::size_t validateAndCountMappedCells(Parse &parse,
                                        const CircuitGraph &graph,
                                        const PhysicalNetlist &netlist,
                                        std::size_t *crossoverSegments = nullptr);
std::size_t validateAndCountMappedCells(
    Parse &parse,
    const std::map<int, position> &nodePositions,
    const RouteMap &routes,
    const PhysicalNetlist &netlist,
    std::size_t *crossoverSegments = nullptr);
bool validateCyclicGeometry(
    Parse &parse,
    const PhysicalNetlist &netlist,
    const std::map<int, position> &nodePositions,
    const RouteMap &routes,
    std::string *error,
    MappedGeometryMetrics *mappedMetrics = nullptr);

struct RoutingWindow
{
    position minimum{0, 0};
    position maximum{0, 0};
};

std::vector<RoutingWindow> compactRoutingWindows(
    const std::map<int, position> &nodePositions)
{
    if (nodePositions.empty())
    {
        return {};
    }

    unsigned int minX = nodePositions.begin()->second.first;
    unsigned int maxX = minX;
    unsigned int minY = nodePositions.begin()->second.second;
    unsigned int maxY = minY;
    for (const auto &node : nodePositions)
    {
        minX = std::min(minX, node.second.first);
        maxX = std::max(maxX, node.second.first);
        minY = std::min(minY, node.second.second);
        maxY = std::max(maxY, node.second.second);
    }

    std::vector<RoutingWindow> windows;
    std::set<std::tuple<unsigned int, unsigned int,
                        unsigned int, unsigned int>> seen;
    const auto addWindow = [&](unsigned int left,
                               unsigned int right,
                               unsigned int top,
                               unsigned int bottom) {
        const unsigned int boundedMinX = left > minX ? 0 : minX - left;
        const unsigned int boundedMinY = top > minY ? 0 : minY - top;
        const unsigned int coordinateLimit =
            std::numeric_limits<unsigned int>::max();
        const unsigned int boundedMaxX =
            right > coordinateLimit - maxX ? coordinateLimit : maxX + right;
        const unsigned int boundedMaxY =
            bottom > coordinateLimit - maxY ? coordinateLimit : maxY + bottom;
        const auto signature = std::make_tuple(
            boundedMinX, boundedMinY, boundedMaxX, boundedMaxY);
        if (seen.insert(signature).second)
        {
            windows.push_back(RoutingWindow{
                {boundedMinX, boundedMinY},
                {boundedMaxX, boundedMaxY}});
        }
    };

    // Explore all ways to spend a two-track halo first.  Asymmetric windows
    // matter for feedback corridors: reserving one track only on the side
    // where a loop closes often saves an entire row or column.
    for (unsigned int left = 0; left <= 2; ++left)
    {
        for (unsigned int right = 0; right <= 2; ++right)
        {
            for (unsigned int top = 0; top <= 2; ++top)
            {
                for (unsigned int bottom = 0; bottom <= 2; ++bottom)
                {
                    if (left + right + top + bottom <= 2)
                    {
                        addWindow(left, right, top, bottom);
                    }
                }
            }
        }
    }
    addWindow(1, 1, 1, 1);
    addWindow(2, 2, 2, 2);

    std::stable_sort(
        windows.begin(), windows.end(),
        [](const RoutingWindow &left, const RoutingWindow &right) {
            const auto dimensions = [](const RoutingWindow &window) {
                const std::uint64_t width =
                    static_cast<std::uint64_t>(window.maximum.first) -
                    window.minimum.first + 1;
                const std::uint64_t height =
                    static_cast<std::uint64_t>(window.maximum.second) -
                    window.minimum.second + 1;
                return std::make_tuple(width * height, width + height,
                                       window.minimum, window.maximum);
            };
            return dimensions(left) < dimensions(right);
        });
    return windows;
}

bool validateUsePatternGeometry(
    GridChessboard &board,
    const std::map<int, position> &nodePositions,
    const RouteMap &routes,
    std::string *error)
{
    for (const auto &node : nodePositions)
    {
        if (board.gridMap.find(node.second) == board.gridMap.end())
        {
            if (error != nullptr)
            {
                *error = "node lies outside the bounded USE board";
            }
            return false;
        }
    }
    for (const auto &route : routes)
    {
        for (const position site : route.second)
        {
            if (board.gridMap.find(site) == board.gridMap.end())
            {
                if (error != nullptr)
                {
                    *error = "route site lies outside the initialized bounded USE board";
                }
                return false;
            }
        }
        for (std::size_t index = 1; index < route.second.size(); ++index)
        {
            const position from = route.second[index - 1];
            const position to = route.second[index];
            const auto outgoing = board.getPosssibleDirection(from, true);
            if (std::find(outgoing.begin(), outgoing.end(), to) ==
                outgoing.end())
            {
                if (error != nullptr)
                {
                    *error = "route step violates the USE direction field";
                }
                return false;
            }
            const int fromPhase =
                static_cast<int>(board.getCoorPos_Phase(from.first, from.second)) - 1;
            const int toPhase =
                static_cast<int>(board.getCoorPos_Phase(to.first, to.second)) - 1;
            if ((toPhase + 4 - fromPhase) % 4 != 1)
            {
                if (error != nullptr)
                {
                    *error = "USE route step does not advance one phase";
                }
                return false;
            }
        }
    }
    return true;
}

bool routePhysicalNetlist(
    CircuitGraph &graph,
    Parse &parse,
    GridChessboard &board,
    Astar &router,
    const PhysicalNetlist &netlist,
    ClockingMode clockingMode,
    bool exploreCompactWindows,
    GeometryMetrics *selectedMetrics,
    GeometrySelectionStats *selectionStats,
    std::vector<GeometryCandidate> *geometryCandidates)
{
    std::vector<Edge> baseEdges;
    for (const auto &entry : netlist.distance)
    {
        baseEdges.push_back(entry.first);
    }
    std::map<int, std::size_t> sourceFanout;
    std::map<int, std::size_t> sinkFanin;
    for (const auto &edge : baseEdges)
    {
        ++sourceFanout[edge.first];
        ++sinkFanin[edge.second];
    }
    std::set<position> nodePositions;
    for (const auto &node : graph.nodeIndex_pos)
    {
        nodePositions.insert(node.second);
    }
    const std::vector<RoutingWindow> routingWindows =
        exploreCompactWindows
            ? compactRoutingWindows(graph.nodeIndex_pos)
            : std::vector<RoutingWindow>{};
    if (selectionStats != nullptr)
    {
        selectionStats->routingWindowTemplates = std::max(
            selectionStats->routingWindowTemplates, routingWindows.size());
    }

    const auto prepare = [&]() {
        graph.routes.clear();
        router.reset();
        board.reset();
        for (const auto &node : graph.nodeIndex_pos)
        {
            if (!board.is_placeNode(node.second))
            {
                return false;
            }
            board.placeNode(node.second);
        }
        return true;
    };
    const auto crossesNode = [&](const std::vector<position> &path) {
        if (path.size() <= 2)
        {
            return false;
        }
        for (auto it = std::next(path.begin()); std::next(it) != path.end(); ++it)
        {
            if (nodePositions.count(*it) != 0)
            {
                return true;
            }
        }
        return false;
    };
    std::map<std::pair<unsigned int, unsigned int>, std::vector<position>> bestRoutes;
    GeometryMetrics bestMetrics;
    MappedGeometryMetrics bestMappedMetrics;
    const auto attempt = [&](const std::vector<Edge> &edges,
                             const RoutingWindow *window) {
        if (window != nullptr)
        {
            router.setSearchBounds(window->minimum, window->maximum);
            if (selectionStats != nullptr)
            {
                ++selectionStats->boundedRoutingAttempts;
            }
        }
        else
        {
            router.clearSearchBounds();
            if (selectionStats != nullptr)
            {
                ++selectionStats->unboundedRoutingAttempts;
            }
        }
        if (!prepare())
        {
            return false;
        }
        for (const auto &edge : edges)
        {
            const auto source = graph.nodeIndex_pos.find(edge.first);
            const auto sink = graph.nodeIndex_pos.find(edge.second);
            if (source == graph.nodeIndex_pos.end() ||
                sink == graph.nodeIndex_pos.end())
            {
                return false;
            }
            auto path = router.findPath(
                source->second, sink->second, sourceFanout[edge.first] > 1);
            if (path.size() < 2 || crossesNode(path))
            {
                return false;
            }
            graph.routes.emplace(edge, std::move(path));
        }
        if (graph.routes.size() != netlist.distance.size())
        {
            return false;
        }
        if (selectionStats != nullptr)
        {
            ++selectionStats->routedCandidates;
            if (window != nullptr)
            {
                ++selectionStats->boundedRoutedCandidates;
            }
            else
            {
                ++selectionStats->unboundedRoutedCandidates;
            }
        }
        std::string validationError;
        MappedGeometryMetrics candidateMappedMetrics;
        if (!validateCyclicGeometry(
                parse, netlist, graph.nodeIndex_pos, graph.routes,
                &validationError, &candidateMappedMetrics))
        {
            return false;
        }
        if (clockingMode == ClockingMode::UseFixed &&
            !validateUsePatternGeometry(
                board, graph.nodeIndex_pos, graph.routes, &validationError))
        {
            return false;
        }
        if (selectionStats != nullptr)
        {
            ++selectionStats->drcValidCandidates;
        }
        const GeometryMetrics candidateMetrics = geometryMetrics(graph);
        if (geometryCandidates != nullptr)
        {
            const auto duplicate = std::find_if(
                geometryCandidates->begin(), geometryCandidates->end(),
                [&](const GeometryCandidate &candidate) {
                    return candidate.nodePositions == graph.nodeIndex_pos &&
                           candidate.routes == graph.routes;
                });
            if (duplicate == geometryCandidates->end())
            {
                std::unordered_map<position, fcngraph::GridCell,
                                   fcngraph::PositionHash> occupiedCells;
                occupiedCells.reserve(board.gridMap.size());
                for (const auto &cell : board.gridMap)
                {
                    if (cell.second.get_current_weight() != 0)
                    {
                        fcngraph::GridCell snapshotCell = cell.second;
                        if (clockingMode == ClockingMode::UseFixed)
                        {
                            // GridChessboard::reset clears occupancy and the
                            // cached phase value, but it deliberately leaves
                            // the USE direction map and periodic pattern
                            // intact.  Reattach the authoritative pattern
                            // phase to each occupied snapshot cell so a later
                            // selected candidate cannot inherit metadata from
                            // the final routing attempt.
                            snapshotCell.setPhase(static_cast<int>(
                                board.getCoorPos_Phase(
                                    cell.first.first,
                                    cell.first.second)));
                        }
                        occupiedCells.emplace(cell.first, snapshotCell);
                    }
                }
                geometryCandidates->push_back(GeometryCandidate{
                    candidateMetrics, candidateMappedMetrics,
                    graph.nodeIndex_pos, graph.routes,
                    std::move(occupiedCells)});
            }
        }
        GeometryCandidate candidateKey;
        candidateKey.metrics = candidateMetrics;
        candidateKey.mappedMetrics = candidateMappedMetrics;
        GeometryCandidate bestKey;
        bestKey.metrics = bestMetrics;
        bestKey.mappedMetrics = bestMappedMetrics;
        if (bestRoutes.empty() || betterCandidate(candidateKey, bestKey))
        {
            bestRoutes = graph.routes;
            bestMetrics = candidateMetrics;
            bestMappedMetrics = candidateMappedMetrics;
        }
        return true;
    };

    const auto orderedEdges = [&](int policy) {
        auto edges = baseEdges;
        std::stable_sort(edges.begin(), edges.end(), [&](const Edge &lhs,
                                                         const Edge &rhs) {
            const bool lhsFeedback = netlist.distance.at(lhs) == 1;
            const bool rhsFeedback = netlist.distance.at(rhs) == 1;
            if (policy == 0 && lhsFeedback != rhsFeedback)
            {
                return lhsFeedback;
            }
            if (policy == 4 && lhsFeedback != rhsFeedback)
            {
                // Bhowmik-style regular clocking closes the feedback after
                // the forward cone.  Keep that order as an explicit policy
                // rather than relying on a lucky shuffle.
                return !lhsFeedback;
            }
            if (policy == 1 && sinkFanin[lhs.second] != sinkFanin[rhs.second])
            {
                return sinkFanin[lhs.second] > sinkFanin[rhs.second];
            }
            if (policy == 2 && sourceFanout[lhs.first] != sourceFanout[rhs.first])
            {
                return sourceFanout[lhs.first] > sourceFanout[rhs.first];
            }
            const auto lhsLength = manhattan(
                graph.nodeIndex_pos.at(lhs.first), graph.nodeIndex_pos.at(lhs.second));
            const auto rhsLength = manhattan(
                graph.nodeIndex_pos.at(rhs.first), graph.nodeIndex_pos.at(rhs.second));
            if (lhsLength != rhsLength)
            {
                return policy == 3 ? lhsLength < rhsLength
                                   : lhsLength > rhsLength;
            }
            return lhs < rhs;
        });
        return edges;
    };
    const int routePolicyCount =
        clockingMode == ClockingMode::UseFixed ? 5 : 4;

    // First search inside tight, independently expanded routing windows.  A
    // window is only a candidate generator; the complete unbounded search is
    // retained below, so a feedback loop that genuinely needs an outer
    // corridor never loses routability.
    for (const RoutingWindow &window : routingWindows)
    {
        for (int policy = 0; policy < routePolicyCount; ++policy)
        {
            (void)attempt(orderedEdges(policy), &window);
        }
    }

    std::mt19937 boundedGenerator(0x424f554eu); // "BOUN"
    auto boundedEdges = baseEdges;
    for (int retry = 0; retry < 32 && !routingWindows.empty(); ++retry)
    {
        std::shuffle(boundedEdges.begin(), boundedEdges.end(), boundedGenerator);
        const RoutingWindow &window =
            routingWindows[static_cast<std::size_t>(retry) %
                           routingWindows.size()];
        (void)attempt(boundedEdges, &window);
    }

    // Preserve the original four policies and all 48 seeded shuffles as the
    // completeness fallback instead of relying on one permanently hard box.
    for (int policy = 0; policy < routePolicyCount; ++policy)
    {
        (void)attempt(orderedEdges(policy), nullptr);
    }
    std::mt19937 generator(0x4359434cu); // "CYCL"
    auto edges = baseEdges;
    for (int retry = 0; retry < 48; ++retry)
    {
        std::shuffle(edges.begin(), edges.end(), generator);
        (void)attempt(edges, nullptr);
    }
    router.clearSearchBounds();
    if (bestRoutes.empty())
    {
        return false;
    }
    graph.routes = std::move(bestRoutes);
    if (selectedMetrics != nullptr)
    {
        *selectedMetrics = bestMetrics;
    }
    return true;
}

std::string placementSignature(
    const std::map<int, position> &nodePositions)
{
    std::ostringstream signature;
    for (const auto &node : nodePositions)
    {
        signature << node.first << '@' << node.second.first << ','
                  << node.second.second << ';';
    }
    return signature.str();
}

bool localPlacementCompatible(
    Parse &parse,
    const PhysicalNetlist &netlist,
    GridChessboard &board,
    ClockingMode clockingMode,
    const std::map<int, position> &nodePositions)
{
    std::set<position> occupied;
    for (const auto &node : nodePositions)
    {
        if (!occupied.insert(node.second).second)
        {
            return false;
        }
        if (clockingMode == ClockingMode::UseFixed &&
            board.gridMap.find(node.second) == board.gridMap.end())
        {
            return false;
        }
    }
    if (clockingMode != ClockingMode::UseFixed)
    {
        // The layout-driven flow has no preassigned PI phase.  Its complete
        // PI/event phase contract is solved after routing by the global clock
        // problem, so imposing USE's phase-one launch rule here would reject
        // otherwise valid free-clock placements.
        return true;
    }
    for (const auto &input : parse.getVec_inputNodeName())
    {
        const int identifier = parse.getVertexIndex(input);
        if (netlist.removedQNodes.count(identifier) != 0)
        {
            continue;
        }
        const auto placed = nodePositions.find(identifier);
        if (placed == nodePositions.end() ||
            board.getCoorPos_Phase(
                placed->second.first, placed->second.second) != 1)
        {
            return false;
        }
    }
    return true;
}

struct LocalPlacementState
{
    std::map<int, position> nodePositions;
    std::uint64_t nodeBboxArea = 0;
    std::uint64_t weightedWireLength = 0;
    unsigned int maxDimension = 0;
    unsigned int perimeter = 0;
    std::size_t depth = 0;
    std::size_t seedIndex = 0;
};

LocalPlacementState makeLocalPlacementState(
    std::map<int, position> nodePositions,
    const PhysicalNetlist &netlist,
    std::size_t depth,
    std::size_t seedIndex)
{
    const GeometryMetrics nodeMetrics =
        geometryMetrics(nodePositions, RouteMap{});
    std::uint64_t weightedWireLength = 0;
    for (const auto &net : netlist.distance)
    {
        const auto source = nodePositions.find(net.first.first);
        const auto sink = nodePositions.find(net.first.second);
        if (source == nodePositions.end() || sink == nodePositions.end())
        {
            weightedWireLength =
                std::numeric_limits<std::uint64_t>::max();
            break;
        }
        const std::uint64_t weight = net.second == 1 ? 3u : 1u;
        const std::uint64_t length =
            manhattan(source->second, sink->second);
        if (length >
            (std::numeric_limits<std::uint64_t>::max() -
             weightedWireLength) / weight)
        {
            weightedWireLength =
                std::numeric_limits<std::uint64_t>::max();
            break;
        }
        weightedWireLength += weight * length;
    }
    return LocalPlacementState{
        std::move(nodePositions),
        nodeMetrics.bboxArea,
        weightedWireLength,
        nodeMetrics.maxDimension,
        nodeMetrics.perimeter,
        depth,
        seedIndex};
}

bool betterLocalPlacementState(
    const LocalPlacementState &left,
    const LocalPlacementState &right)
{
    return std::tie(left.nodeBboxArea,
                    left.weightedWireLength,
                    left.maxDimension,
                    left.perimeter,
                    left.depth,
                    left.seedIndex,
                    left.nodePositions) <
           std::tie(right.nodeBboxArea,
                    right.weightedWireLength,
                    right.maxDimension,
                    right.perimeter,
                    right.depth,
                    right.seedIndex,
                    right.nodePositions);
}

std::string geometrySignature(const GeometryCandidate &candidate);

std::set<position> localRelocationTargets(
    const std::map<int, position> &nodePositions,
    const PhysicalNetlist &netlist,
    ClockingMode clockingMode,
    const GridChessboard &board)
{
    std::set<position> targets;
    if (nodePositions.empty())
    {
        return targets;
    }
    unsigned int minX = nodePositions.begin()->second.first;
    unsigned int maxX = minX;
    unsigned int minY = nodePositions.begin()->second.second;
    unsigned int maxY = minY;
    std::uint64_t sumX = 0;
    std::uint64_t sumY = 0;
    for (const auto &node : nodePositions)
    {
        minX = std::min(minX, node.second.first);
        maxX = std::max(maxX, node.second.first);
        minY = std::min(minY, node.second.second);
        maxY = std::max(maxY, node.second.second);
        sumX += node.second.first;
        sumY += node.second.second;
    }
    const auto admissible = [&](const position &site) {
        return clockingMode != ClockingMode::UseFixed ||
               board.gridMap.find(site) != board.gridMap.end();
    };
    const auto add = [&](const position &site) {
        if (admissible(site))
        {
            targets.insert(site);
        }
    };

    // Enumerate the current node box and one-track halo when it is small.  D
    // and SR fall in this range, so a gate can jump directly across an empty
    // schedule-induced gap instead of requiring many accepted intermediate
    // placements.
    const unsigned int haloMinX = minX == 0 ? 0 : minX - 1;
    const unsigned int haloMinY = minY == 0 ? 0 : minY - 1;
    const unsigned int haloMaxX =
        maxX == std::numeric_limits<unsigned int>::max() ? maxX : maxX + 1;
    const unsigned int haloMaxY =
        maxY == std::numeric_limits<unsigned int>::max() ? maxY : maxY + 1;
    const std::uint64_t haloArea =
        (static_cast<std::uint64_t>(haloMaxX) - haloMinX + 1) *
        (static_cast<std::uint64_t>(haloMaxY) - haloMinY + 1);
    if (haloArea <= 256)
    {
        for (unsigned int x = haloMinX;; ++x)
        {
            for (unsigned int y = haloMinY;; ++y)
            {
                add({x, y});
                if (y == haloMaxY)
                {
                    break;
                }
            }
            if (x == haloMaxX)
            {
                break;
            }
        }
    }

    // Add compact sites around the placement centroid even when the original
    // box is large.  This is the bounded compact-box component of the search.
    const unsigned int centerX = static_cast<unsigned int>(
        sumX / nodePositions.size());
    const unsigned int centerY = static_cast<unsigned int>(
        sumY / nodePositions.size());
    const unsigned int radius = std::min<unsigned int>(
        5, std::max<unsigned int>(
               2, static_cast<unsigned int>(nodePositions.size() / 2)));
    const unsigned int compactMinX =
        centerX > radius ? centerX - radius : 0;
    const unsigned int compactMinY =
        centerY > radius ? centerY - radius : 0;
    const unsigned int compactMaxX =
        centerX > std::numeric_limits<unsigned int>::max() - radius
            ? std::numeric_limits<unsigned int>::max()
            : centerX + radius;
    const unsigned int compactMaxY =
        centerY > std::numeric_limits<unsigned int>::max() - radius
            ? std::numeric_limits<unsigned int>::max()
            : centerY + radius;
    for (unsigned int x = compactMinX;; ++x)
    {
        for (unsigned int y = compactMinY;; ++y)
        {
            add({x, y});
            if (y == compactMaxY)
            {
                break;
            }
        }
        if (x == compactMaxX)
        {
            break;
        }
    }

    // Connected-node neighborhoods focus moves on short physical-netlist
    // closures.  Feedback endpoints receive the same candidate sites; their
    // larger weight is applied by the queue ordering above.
    for (const auto &net : netlist.distance)
    {
        for (const int endpoint : {net.first.first, net.first.second})
        {
            const auto placed = nodePositions.find(endpoint);
            if (placed == nodePositions.end())
            {
                continue;
            }
            for (unsigned int delta = 1; delta <= 3; ++delta)
            {
                const position site = placed->second;
                if (site.first >= delta)
                {
                    add({site.first - delta, site.second});
                }
                if (site.second >= delta)
                {
                    add({site.first, site.second - delta});
                }
                if (site.first <=
                    std::numeric_limits<unsigned int>::max() - delta)
                {
                    add({site.first + delta, site.second});
                }
                if (site.second <=
                    std::numeric_limits<unsigned int>::max() - delta)
                {
                    add({site.first, site.second + delta});
                }
            }
        }
    }
    return targets;
}

void augmentWithLocalPlacementSearch(
    Parse &parse,
    const PhysicalNetlist &netlist,
    GridChessboard &board,
    Astar &router,
    ClockingMode clockingMode,
    std::size_t maxStates,
    std::size_t seedLimit,
    std::size_t maxNodes,
    std::vector<GeometryCandidate> *candidates,
    GeometrySelectionStats *selectionStats)
{
    if (candidates == nullptr || selectionStats == nullptr)
    {
        return;
    }
    LocalPlacementSearchStats &stats =
        selectionStats->localPlacementSearch;
    stats.stateBudget = maxStates;
    stats.seedLimit = seedLimit;
    stats.nodeLimit = maxNodes;
    stats.inputCandidates = candidates->size();
    std::set<std::string> fallbackSignatures;
    for (const GeometryCandidate &candidate : *candidates)
    {
        fallbackSignatures.insert(geometrySignature(candidate));
    }
    stats.fallbackDistinctCandidates = fallbackSignatures.size();
    stats.fallbackDistinctCandidatesRetained = fallbackSignatures.size();
    stats.fallbackPoolFullyRetained = true;
    std::string fallbackBestSignature;
    if (!candidates->empty())
    {
        const auto best = std::min_element(
            candidates->begin(), candidates->end(),
            [](const GeometryCandidate &left,
               const GeometryCandidate &right) {
                if (betterCandidate(left, right))
                {
                    return true;
                }
                if (betterCandidate(right, left))
                {
                    return false;
                }
                return std::tie(left.nodePositions, left.routes) <
                       std::tie(right.nodePositions, right.routes);
            });
        fallbackBestSignature = geometrySignature(*best);
    }
    stats.fallbackBestRetained = true;
    stats.nodeCount = candidates->empty()
        ? 0
        : candidates->front().nodePositions.size();
    constexpr std::size_t maximumFrontier = 8192;
    const std::size_t scaledFrontier =
        maxStates > maximumFrontier / 16
            ? maximumFrontier
            : maxStates * 16;
    stats.frontierLimit = std::min(
        maximumFrontier,
        std::max<std::size_t>(256, scaledFrontier));
    if (maxStates == 0 || seedLimit == 0 || candidates->empty())
    {
        return;
    }
    if (stats.nodeCount > maxNodes)
    {
        stats.skippedNodeLimit = true;
        return;
    }

    std::vector<std::size_t> rankedIndices(candidates->size());
    for (std::size_t index = 0; index < candidates->size(); ++index)
    {
        rankedIndices[index] = index;
    }
    std::stable_sort(
        rankedIndices.begin(), rankedIndices.end(),
        [&](std::size_t left, std::size_t right) {
            if (betterCandidate((*candidates)[left], (*candidates)[right]))
            {
                return true;
            }
            if (betterCandidate((*candidates)[right], (*candidates)[left]))
            {
                return false;
            }
            return std::tie((*candidates)[left].nodePositions,
                            (*candidates)[left].routes) <
                   std::tie((*candidates)[right].nodePositions,
                            (*candidates)[right].routes);
        });
    // Route order and routing window variations often produce many candidates
    // for one placement.  Seed diversity is defined by node coordinates, not
    // route identity, so those variants cannot consume the local-search seed
    // budget before another physical placement is considered.
    std::vector<std::size_t> seedIndices;
    std::set<std::string> seedPlacements;
    for (const std::size_t index : rankedIndices)
    {
        ++stats.seedCandidatesExamined;
        const std::string signature = placementSignature(
            (*candidates)[index].nodePositions);
        if (!seedPlacements.insert(signature).second)
        {
            ++stats.duplicateSeedCandidates;
            continue;
        }
        seedIndices.push_back(index);
        if (seedIndices.size() == seedLimit)
        {
            break;
        }
    }
    stats.seedCandidates = seedIndices.size();
    const GeometryCandidate inputBest = (*candidates)[seedIndices.front()];

    constexpr std::size_t maximumDepth = 3;
    std::vector<LocalPlacementState> frontier;
    std::set<std::string> seen;
    for (std::size_t seedSlot = 0;
         seedSlot < seedIndices.size(); ++seedSlot)
    {
        const std::size_t index = seedIndices[seedSlot];
        const auto &positions = (*candidates)[index].nodePositions;
        if (!seen.insert(placementSignature(positions)).second)
        {
            ++stats.duplicateStates;
            continue;
        }
        frontier.push_back(makeLocalPlacementState(
            positions, netlist, 0, seedSlot));
    }
    stats.maximumFrontier = frontier.size();

    const auto enqueueChildren =
        [&](const LocalPlacementState &parent) {
            if (parent.depth >= maximumDepth)
            {
                return;
            }
            std::set<position> occupied;
            for (const auto &node : parent.nodePositions)
            {
                occupied.insert(node.second);
            }
            const std::set<position> targets = localRelocationTargets(
                parent.nodePositions, netlist, clockingMode, board);
            for (const auto &node : parent.nodePositions)
            {
                for (const position &target : targets)
                {
                    if (target == node.second ||
                        occupied.count(target) != 0)
                    {
                        continue;
                    }
                    auto moved = parent.nodePositions;
                    moved[node.first] = target;
                    if (!localPlacementCompatible(
                            parse, netlist, board, clockingMode, moved))
                    {
                        ++stats.placementFilterRejected;
                        continue;
                    }
                    const std::string signature =
                        placementSignature(moved);
                    if (!seen.insert(signature).second)
                    {
                        ++stats.duplicateStates;
                        continue;
                    }
                    frontier.push_back(makeLocalPlacementState(
                        std::move(moved), netlist, parent.depth + 1,
                        parent.seedIndex));
                    ++stats.statesGenerated;
                }
            }
            for (auto left = parent.nodePositions.begin();
                 left != parent.nodePositions.end(); ++left)
            {
                for (auto right = std::next(left);
                     right != parent.nodePositions.end(); ++right)
                {
                    auto swapped = parent.nodePositions;
                    std::swap(swapped[left->first], swapped[right->first]);
                    if (!localPlacementCompatible(
                            parse, netlist, board, clockingMode, swapped))
                    {
                        ++stats.placementFilterRejected;
                        continue;
                    }
                    const std::string signature =
                        placementSignature(swapped);
                    if (!seen.insert(signature).second)
                    {
                        ++stats.duplicateStates;
                        continue;
                    }
                    frontier.push_back(makeLocalPlacementState(
                        std::move(swapped), netlist, parent.depth + 1,
                        parent.seedIndex));
                    ++stats.statesGenerated;
                }
            }
            if (frontier.size() > stats.frontierLimit)
            {
                std::stable_sort(
                    frontier.begin(), frontier.end(),
                    [](const LocalPlacementState &left,
                       const LocalPlacementState &right) {
                        return betterLocalPlacementState(left, right);
                    });
                const std::size_t quotaPerSeed =
                    (stats.frontierLimit + seedIndices.size() - 1) /
                    seedIndices.size();
                std::vector<std::size_t> retainedPerSeed(
                    seedIndices.size(), 0);
                std::vector<LocalPlacementState> retained;
                retained.reserve(stats.frontierLimit);
                for (LocalPlacementState &state : frontier)
                {
                    if (retained.size() == stats.frontierLimit)
                    {
                        break;
                    }
                    if (state.seedIndex >= retainedPerSeed.size() ||
                        retainedPerSeed[state.seedIndex] >= quotaPerSeed)
                    {
                        continue;
                    }
                    ++retainedPerSeed[state.seedIndex];
                    retained.push_back(std::move(state));
                }
                stats.statesPruned +=
                    frontier.size() - retained.size();
                frontier = std::move(retained);
            }
            stats.maximumFrontier =
                std::max(stats.maximumFrontier, frontier.size());
        };

    // Seed placements were already fully routed by the original flow.  Expand
    // them once, then spend the finite budget only on genuinely new placement
    // states.
    const std::vector<LocalPlacementState> seeds = frontier;
    frontier.clear();
    for (const LocalPlacementState &seed : seeds)
    {
        enqueueChildren(seed);
    }

    std::size_t nextSeedSlot = 0;
    while (!frontier.empty() && stats.statesAttempted < maxStates)
    {
        auto best = frontier.end();
        for (auto candidate = frontier.begin();
             candidate != frontier.end(); ++candidate)
        {
            if (candidate->seedIndex != nextSeedSlot)
            {
                continue;
            }
            if (best == frontier.end() ||
                betterLocalPlacementState(*candidate, *best))
            {
                best = candidate;
            }
        }
        if (best == frontier.end())
        {
            best = std::min_element(
                frontier.begin(), frontier.end(),
                [](const LocalPlacementState &left,
                   const LocalPlacementState &right) {
                    return betterLocalPlacementState(left, right);
                });
        }
        nextSeedSlot = (nextSeedSlot + 1) % seedIndices.size();
        LocalPlacementState current = std::move(*best);
        frontier.erase(best);
        ++stats.statesAttempted;

        if (!localPlacementCompatible(
                parse, netlist, board, clockingMode,
                current.nodePositions))
        {
            ++stats.placementFilterRejected;
            continue;
        }

        CircuitGraph graph(parse, "", board, router);
        graph.nodeIndex_pos = current.nodePositions;
        const std::size_t candidatesBefore = candidates->size();
        GeometryMetrics selectedMetrics;
        if (routePhysicalNetlist(
                graph, parse, board, router, netlist, clockingMode,
                true, &selectedMetrics, selectionStats, candidates))
        {
            ++stats.routedStates;
        }
        const std::size_t candidatesAfter = candidates->size();
        stats.candidatesAdded += candidatesAfter - candidatesBefore;
        for (std::size_t index = candidatesBefore;
             index < candidatesAfter; ++index)
        {
            if (betterCandidate((*candidates)[index], inputBest))
            {
                ++stats.candidatesBetterThanInputBest;
            }
        }
        enqueueChildren(current);
    }
    stats.budgetExhausted =
        stats.statesAttempted == maxStates && !frontier.empty();

    std::set<std::string> outputSignatures;
    for (const GeometryCandidate &candidate : *candidates)
    {
        outputSignatures.insert(geometrySignature(candidate));
    }
    stats.fallbackDistinctCandidatesRetained =
        static_cast<std::size_t>(std::count_if(
            fallbackSignatures.begin(), fallbackSignatures.end(),
            [&](const std::string &signature) {
                return outputSignatures.count(signature) != 0;
            }));
    stats.fallbackPoolFullyRetained =
        stats.fallbackDistinctCandidatesRetained ==
        stats.fallbackDistinctCandidates;
    stats.fallbackBestRetained = fallbackBestSignature.empty() ||
        outputSignatures.count(fallbackBestSignature) != 0;
    if (!stats.fallbackPoolFullyRetained || !stats.fallbackBestRetained)
    {
        throw std::runtime_error(
            "local placement search discarded a fallback geometry");
    }
}

std::string routeId(const Edge &edge)
{
    return "net." + std::to_string(edge.first) + "." +
           std::to_string(edge.second);
}

std::string tileResourceId(const position &tile)
{
    return "tile." + std::to_string(tile.first) + "." +
           std::to_string(tile.second);
}

GlobalClockProblem buildTileClockProblem(
    Parse &parse,
    const CircuitGraph &graph,
    const PhysicalNetlist &netlist,
    const std::vector<StateBoundary> &states,
    const std::vector<int> &iiCandidates,
    int maxSamePhaseTiles,
    std::uint64_t maxDfsNodes,
    int minimumGateAdvance,
    bool alignStateOutputs,
    GridChessboard *fixedClockBoard = nullptr)
{
    GlobalClockProblem problem;
    problem.phaseCount = 4;
    problem.maxConsecutiveSamePhaseCells = maxSamePhaseTiles;
    problem.iiCandidates = iiCandidates;
    problem.maxDfsNodes = maxDfsNodes;

    for (const auto &node : graph.nodeIndex_pos)
    {
        problem.events.push_back(parse.getNodeName(node.first));
    }

    std::set<position> routedTiles;
    for (const auto &route : graph.routes)
    {
        routedTiles.insert(route.second.begin(), route.second.end());
    }
    for (const position &tile : routedTiles)
    {
        ClockResourceSpec resource{
            tileResourceId(tile),
            ClockResourceSharing::PhaseSharedIndependentEpochs};
        if (fixedClockBoard != nullptr)
        {
            resource.fixedPhase = static_cast<int>(
                fixedClockBoard->getCoorPos_Phase(tile.first, tile.second)) - 1;
        }
        problem.clockResources.push_back(std::move(resource));
    }

    // A tile is the clocking resource.  Same-source fanout occurrences on an
    // identical tile carry the same token/epoch.  A crossing from another
    // source shares only the tile's modulo phase.
    std::map<std::pair<int, position>, std::string> trunkEpochVariables;
    std::size_t nextTrunkVariable = 0;
    std::size_t routeIndex = 0;
    for (const auto &route : graph.routes)
    {
        const Edge edge{static_cast<int>(route.first.first),
                        static_cast<int>(route.first.second)};
        const int distance = netlist.distance.at(edge);
        const std::string id = routeId(edge);
        std::vector<std::string> occurrenceIds;
        occurrenceIds.reserve(route.second.size());
        for (std::size_t index = 0; index < route.second.size(); ++index)
        {
            const position tile = route.second[index];
            const std::string occurrence =
                "tile.route." + std::to_string(routeIndex) + ".occ." +
                std::to_string(index);
            std::string epochVariable;
            if (index == 0)
            {
                epochVariable = "tile.event." + parse.getNodeName(edge.first);
            }
            else if (index + 1 == route.second.size() && distance == 0)
            {
                epochVariable = "tile.event." + parse.getNodeName(edge.second);
            }
            else if (index + 1 == route.second.size())
            {
                epochVariable =
                    "tile.route." + std::to_string(routeIndex) +
                    ".next_sink.epoch";
            }
            else
            {
                const auto key = std::make_pair(edge.first, tile);
                const auto found = trunkEpochVariables.find(key);
                if (found != trunkEpochVariables.end())
                {
                    epochVariable = found->second;
                }
                else
                {
                    epochVariable =
                        "tile.trunk." +
                        std::to_string(nextTrunkVariable++) + ".epoch";
                    trunkEpochVariables.emplace(key, epochVariable);
                }
            }
            problem.occurrences.push_back(RouteOccurrenceSpec{
                occurrence, tileResourceId(tile), std::move(epochVariable)});
            occurrenceIds.push_back(occurrence);
        }
        const std::string sinkType = parse.getNodeType(edge.second);
        const bool sinkIsGate = sinkType != "wire" &&
                                sinkType != "input" &&
                                sinkType != "output";
        problem.routes.push_back(FixedRouteSpec{
            id,
            parse.getNodeName(edge.first),
            parse.getNodeName(edge.second),
            distance,
            std::move(occurrenceIds),
            sinkIsGate ? minimumGateAdvance : 0});
        ++routeIndex;
    }

    if (alignStateOutputs && states.size() > 1)
    {
        const std::set<std::string> events(problem.events.begin(),
                                           problem.events.end());
        const std::string &reference = states.front().dataEvent;
        if (events.count(reference) == 0)
        {
            throw std::runtime_error(
                "state D event is absent from physical clock problem: " +
                reference);
        }
        std::set<std::string> aligned{reference};
        std::size_t arcIndex = 0;
        for (std::size_t index = 1; index < states.size(); ++index)
        {
            const std::string &dataEvent = states[index].dataEvent;
            if (events.count(dataEvent) == 0)
            {
                throw std::runtime_error(
                    "state D event is absent from physical clock problem: " +
                    dataEvent);
            }
            if (!aligned.insert(dataEvent).second)
            {
                continue;
            }
            problem.timingArcs.push_back(ExactTimingArcSpec{
                "state-output-alignment." + std::to_string(arcIndex++),
                reference,
                dataEvent,
                0,
                0});
        }
    }

    std::set<std::string> removedQNames;
    for (const int q : netlist.removedQNodes)
    {
        removedQNames.insert(parse.getNodeName(q));
    }
    for (const auto &input : parse.getVec_inputNodeName())
    {
        if (removedQNames.count(input) == 0)
        {
            problem.anchors.push_back(EpochAnchorSpec{input, 0});
        }
    }
    // Each autonomous timing component needs its own absolute origin.
    // A single global fallback anchor leaves disconnected register banks
    // under-specified and is correctly rejected by validateSolution.
    std::map<std::string, std::vector<std::string>> neighbours;
    for (const auto &event : problem.events)
    {
        neighbours[event];
    }
    for (const auto &route : problem.routes)
    {
        neighbours[route.sourceEvent].push_back(route.sinkEvent);
        neighbours[route.sinkEvent].push_back(route.sourceEvent);
    }
    for (const auto &arc : problem.timingArcs)
    {
        neighbours[arc.sourceEvent].push_back(arc.sinkEvent);
        neighbours[arc.sinkEvent].push_back(arc.sourceEvent);
    }
    std::set<std::string> anchored;
    for (const auto &anchor : problem.anchors)
    {
        anchored.insert(anchor.event);
    }
    std::set<std::string> visited;
    for (const auto &node : graph.nodeIndex_pos)
    {
        const std::string start = parse.getNodeName(node.first);
        if (!visited.insert(start).second)
        {
            continue;
        }
        std::vector<std::string> component{start};
        bool hasAnchor = false;
        for (std::size_t index = 0; index < component.size(); ++index)
        {
            const std::string current = component[index];
            hasAnchor = hasAnchor || anchored.count(current) != 0;
            for (const auto &next : neighbours.at(current))
            {
                if (visited.insert(next).second)
                {
                    component.push_back(next);
                }
            }
        }
        if (!hasAnchor)
        {
            int epoch = 0;
            if (fixedClockBoard != nullptr)
            {
                const position site = graph.nodeIndex_pos.at(node.first);
                epoch = static_cast<int>(fixedClockBoard->getCoorPos_Phase(
                    site.first, site.second)) - 1;
            }
            problem.anchors.push_back(EpochAnchorSpec{start, epoch});
        }
    }
    return problem;
}

std::map<position, int> tilePhaseMap(
    const GlobalClockSolution &solution)
{
    std::map<position, int> phases;
    constexpr char prefix[] = "tile.";
    for (const auto &[resource, phase] : solution.clockResourcePhase)
    {
        if (resource.rfind(prefix, 0) != 0)
        {
            throw std::runtime_error(
                "unexpected tile clock resource id: " + resource);
        }
        const std::size_t separator =
            resource.find('.', sizeof(prefix) - 1);
        if (separator == std::string::npos ||
            resource.find('.', separator + 1) != std::string::npos)
        {
            throw std::runtime_error(
                "malformed tile clock resource id: " + resource);
        }
        const unsigned long x = std::stoul(resource.substr(
            sizeof(prefix) - 1,
            separator - (sizeof(prefix) - 1)));
        const unsigned long y = std::stoul(resource.substr(separator + 1));
        phases.emplace(position{static_cast<unsigned int>(x),
                                static_cast<unsigned int>(y)},
                       phase);
    }
    return phases;
}

std::size_t measureMaxSamePhaseTileRun(
    const GlobalClockProblem &problem,
    const GlobalClockSolution &solution)
{
    std::map<std::string, const RouteOccurrenceSpec *> occurrenceById;
    for (const auto &occurrence : problem.occurrences)
    {
        occurrenceById.emplace(occurrence.id, &occurrence);
    }
    std::size_t globalMaximum = 0;
    for (const auto &route : problem.routes)
    {
        std::size_t current = 0;
        int previous = 0;
        bool hasPrevious = false;
        for (const auto &occurrenceId : route.occurrences)
        {
            const auto occurrence = occurrenceById.find(occurrenceId);
            if (occurrence == occurrenceById.end())
            {
                throw std::runtime_error(
                    "tile route references an unknown occurrence");
            }
            const int phase = solution.clockResourcePhase.at(
                occurrence->second->clockResource);
            current = hasPrevious && phase == previous ? current + 1 : 1;
            globalMaximum = std::max(globalMaximum, current);
            previous = phase;
            hasPrevious = true;
        }
    }
    return globalMaximum;
}

MappedPhysicalLayout buildMappedPhysicalLayout(
    Parse &parse,
    const std::map<int, position> &nodePositions,
    const RouteMap &routes,
    const PhysicalNetlist &netlist)
{
    MappedPhysicalLayout result;
    NodeLinkMap nodeLinks;
    for (const auto &node : nodePositions)
    {
        nodeLinks.try_emplace(
            std::make_pair(node.second, parse.getNodeType(node.first)),
            std::make_pair(std::vector<position>{}, std::vector<position>{}));
    }

    std::vector<std::vector<position>> routePaths;
    std::vector<unsigned int> routeIterationDistances;
    for (const auto &route : routes)
    {
        if (route.second.size() < 2)
        {
            throw std::runtime_error("P&R emitted a route shorter than two cells");
        }
        const int source = static_cast<int>(route.first.first);
        const int sink = static_cast<int>(route.first.second);
        const position sourcePosition = nodePositions.at(source);
        const position sinkPosition = nodePositions.at(sink);
        nodeLinks[{sourcePosition, parse.getNodeType(source)}].second.push_back(
            route.second[1]);
        nodeLinks[{sinkPosition, parse.getNodeType(sink)}].first.push_back(
            route.second[route.second.size() - 2]);
        routePaths.push_back(route.second);
        result.edges.push_back({source, sink});
        const int iterationDistance = netlist.distance.at({source, sink});
        if (iterationDistance < 0)
        {
            throw std::runtime_error("negative iteration distance in physical netlist");
        }
        routeIterationDistances.push_back(
            static_cast<unsigned int>(iterationDistance));
    }
    for (auto &node : nodeLinks)
    {
        for (auto *ports : {&node.second.first, &node.second.second})
        {
            std::sort(ports->begin(), ports->end());
            ports->erase(std::unique(ports->begin(), ports->end()), ports->end());
        }
    }

    Mapping mapping;
    mapping.node_mapping(nodeLinks, fcngraph::MappingMode::Sequential);
    const auto routeCells = mapping.mapping_line(
        routePaths,
        fcngraph::MappingMode::Sequential,
        routeIterationDistances);
    std::string error;
    if (!mapping.validate_crossovers(&error))
    {
        throw std::runtime_error("QCA Mapping DRC failed: " + error);
    }
    result.coarseRoutes = routePaths;
    result.orderedRoutes = mapping.orderedLayerAwarePhysicalRoutes(routePaths);
    result.routeCells = routeCells;
    result.crossoverCells = mapping.crossline_list;
    result.nodeCells = mapping.nodecell_list;
    result.cellSites = mapping.physicalCellSites(routePaths);
    for (const auto &route : result.crossoverCells)
    {
        result.crossoverSegments += route.second.size();
    }
    for (const auto &type : mapping.nodecell_list)
    {
        result.uniqueCells.insert(type.second.begin(), type.second.end());
    }
    for (const auto &route : routeCells)
    {
        for (const auto &segment : route.second)
        {
            result.uniqueCells.insert(segment.begin(), segment.end());
        }
    }
    for (const auto &route : mapping.crossline_list)
    {
        for (const auto &segment : route.second)
        {
            result.uniqueCells.insert(segment.begin(), segment.end());
        }
    }
    for (const PhysicalCellSite &site : result.cellSites)
    {
        result.uniqueCells.insert(site.xy);
    }
    return result;
}

MappedFootprintMetrics mappedFootprintMetrics(
    const std::set<PhysicalCellSite> &sites)
{
    MappedFootprintMetrics result;
    if (sites.empty())
    {
        return result;
    }
    unsigned int minX = sites.begin()->xy.first;
    unsigned int maxX = minX;
    unsigned int minY = sites.begin()->xy.second;
    unsigned int maxY = minY;
    for (const PhysicalCellSite &site : sites)
    {
        minX = std::min(minX, site.xy.first);
        maxX = std::max(maxX, site.xy.first);
        minY = std::min(minY, site.xy.second);
        maxY = std::max(maxY, site.xy.second);
    }
    result.widthSites = maxX - minX + 1;
    result.heightSites = maxY - minY + 1;
    // QCADesigner default geometry used by the device experiments: 18-nm
    // square cells placed on a 20-nm centre pitch.  This is the enclosing
    // signal-cell footprint; clock-electrode area is outside this model.
    constexpr double cellMicrometres = 0.018;
    constexpr double pitchMicrometres = 0.020;
    const double width = cellMicrometres +
        static_cast<double>(result.widthSites - 1) * pitchMicrometres;
    const double height = cellMicrometres +
        static_cast<double>(result.heightSites - 1) * pitchMicrometres;
    result.areaSquareMicrometres = width * height;
    return result;
}

MappedGeometryMetrics mappedGeometryMetrics(
    const MappedPhysicalLayout &mapped)
{
    MappedGeometryMetrics result;
    const MappedFootprintMetrics footprint =
        mappedFootprintMetrics(mapped.cellSites);
    result.footprintWidthSites = footprint.widthSites;
    result.footprintHeightSites = footprint.heightSites;
    result.layerCellRecords = mapped.cellSites.size();
    result.uniqueXySites = mapped.uniqueCells.size();
    result.crossoverSegments = mapped.crossoverSegments;
    if (footprint.widthSites == 0 || footprint.heightSites == 0)
    {
        result.footprintAreaSquareNanometres = 0;
    }
    else
    {
        const std::uint64_t widthNanometres =
            18u + static_cast<std::uint64_t>(footprint.widthSites - 1) * 20u;
        const std::uint64_t heightNanometres =
            18u + static_cast<std::uint64_t>(footprint.heightSites - 1) * 20u;
        result.footprintAreaSquareNanometres =
            widthNanometres * heightNanometres;
    }
    return result;
}

std::size_t validateAndCountMappedCells(
    Parse &parse,
    const std::map<int, position> &nodePositions,
    const RouteMap &routes,
    const PhysicalNetlist &netlist,
    std::size_t *crossoverSegments)
{
    const MappedPhysicalLayout mapped = buildMappedPhysicalLayout(
        parse, nodePositions, routes, netlist);
    if (crossoverSegments != nullptr)
    {
        *crossoverSegments = mapped.crossoverSegments;
    }
    return mapped.uniqueCells.size();
}

std::size_t validateAndCountMappedCells(Parse &parse,
                                        const CircuitGraph &graph,
                                        const PhysicalNetlist &netlist,
                                        std::size_t *crossoverSegments)
{
    return validateAndCountMappedCells(
        parse,
        graph.nodeIndex_pos,
        graph.routes,
        netlist,
        crossoverSegments);
}

enum class RouteOrientation
{
    Horizontal,
    Vertical,
    Bend
};

RouteOrientation routeOrientationAt(
    const std::vector<position> &path, std::size_t index)
{
    const position before = path[index - 1];
    const position after = path[index + 1];
    if (before.second == after.second)
    {
        return RouteOrientation::Horizontal;
    }
    if (before.first == after.first)
    {
        return RouteOrientation::Vertical;
    }
    return RouteOrientation::Bend;
}

bool validateCyclicGeometry(
    Parse &parse,
    const PhysicalNetlist &netlist,
    const std::map<int, position> &nodePositions,
    const RouteMap &routes,
    std::string *error,
    MappedGeometryMetrics *mappedMetrics)
{
    const auto fail = [&](const std::string &message) {
        if (error != nullptr)
        {
            *error = message;
        }
        return false;
    };

    if (routes.size() != netlist.distance.size())
    {
        return fail("route set does not match the physical netlist size");
    }
    for (const auto &net : netlist.distance)
    {
        if (net.first.first < 0 || net.first.second < 0)
        {
            return fail("physical netlist contains a negative node index");
        }
        const RouteKey key{
            static_cast<unsigned int>(net.first.first),
            static_cast<unsigned int>(net.first.second)};
        if (routes.count(key) == 0)
        {
            return fail("physical route is missing from the candidate");
        }
    }

    std::set<position> nodeSites;
    for (const auto &node : nodePositions)
    {
        if (!nodeSites.insert(node.second).second)
        {
            return fail("two gates occupy the same coordinate");
        }
    }

    std::map<int, std::vector<const std::vector<position> *>> sourcePaths;
    std::set<std::pair<int, position>> sinkPorts;
    std::map<position,
             std::map<int, std::set<RouteOrientation>>> interiorUse;
    std::map<std::pair<position, position>, std::set<int>> segmentSources;
    for (const auto &route : routes)
    {
        const Edge edge{static_cast<int>(route.first.first),
                        static_cast<int>(route.first.second)};
        if (netlist.distance.count(edge) == 0)
        {
            return fail("candidate contains a route outside the physical netlist");
        }
        const auto source = nodePositions.find(edge.first);
        const auto sink = nodePositions.find(edge.second);
        if (source == nodePositions.end() || sink == nodePositions.end())
        {
            return fail("route endpoint gate is absent from placement");
        }
        const auto &path = route.second;
        if (path.size() < 2)
        {
            return fail("route contains fewer than two coordinates");
        }
        if (path.front() != source->second || path.back() != sink->second)
        {
            return fail("route endpoints do not match gate coordinates");
        }
        std::set<position> pathSites;
        for (std::size_t index = 0; index < path.size(); ++index)
        {
            if (!pathSites.insert(path[index]).second)
            {
                return fail("route self-intersects or repeats a coordinate");
            }
            if (index != 0 && manhattan(path[index - 1], path[index]) != 1)
            {
                return fail("route is not unit Manhattan connected");
            }
            if (index != 0)
            {
                const std::pair<position, position> segment =
                    path[index - 1] < path[index]
                        ? std::make_pair(path[index - 1], path[index])
                        : std::make_pair(path[index], path[index - 1]);
                segmentSources[segment].insert(edge.first);
            }
            if (index != 0 && index + 1 != path.size() &&
                nodeSites.count(path[index]) != 0)
            {
                return fail("route passes through an interior gate");
            }
            if (index != 0 && index + 1 != path.size())
            {
                interiorUse[path[index]][edge.first].insert(
                    routeOrientationAt(path, index));
            }
        }
        if (!sinkPorts.emplace(edge.second, path[path.size() - 2]).second)
        {
            return fail("two nets enter a sink through the same port coordinate");
        }
        sourcePaths[edge.first].push_back(&path);
    }

    for (const auto &segment : segmentSources)
    {
        if (segment.second.size() > 1)
        {
            return fail("different source trees share a grid segment");
        }
    }

    // A routed fanout may share only its source-rooted prefix.  Once two
    // branches split, allowing them to meet again would short distinct sink
    // paths and invalidate the physical fanout tree.
    for (const auto &fanout : sourcePaths)
    {
        const auto &paths = fanout.second;
        for (std::size_t leftIndex = 0; leftIndex < paths.size(); ++leftIndex)
        {
            for (std::size_t rightIndex = leftIndex + 1;
                 rightIndex < paths.size(); ++rightIndex)
            {
                const auto &left = *paths[leftIndex];
                const auto &right = *paths[rightIndex];
                std::size_t commonPrefix = 0;
                while (commonPrefix < left.size() &&
                       commonPrefix < right.size() &&
                       left[commonPrefix] == right[commonPrefix])
                {
                    ++commonPrefix;
                }
                if (commonPrefix == 0)
                {
                    return fail("same-source routes do not share their source");
                }
                std::set<position> leftTail(
                    left.begin() + static_cast<std::ptrdiff_t>(commonPrefix),
                    left.end());
                for (auto it = right.begin() +
                               static_cast<std::ptrdiff_t>(commonPrefix);
                     it != right.end(); ++it)
                {
                    if (leftTail.count(*it) != 0)
                    {
                        return fail("fanout branches split and reconverge");
                    }
                }
            }
        }
    }

    std::map<std::pair<int, int>, std::size_t> sourcePairCrossings;
    for (const auto &site : interiorUse)
    {
        if (site.second.size() <= 1)
        {
            continue;
        }
        if (site.second.size() != 2)
        {
            return fail("more than two source trees share one wire coordinate");
        }
        auto first = site.second.begin();
        auto second = std::next(first);
        if (first->second.size() != 1 || second->second.size() != 1)
        {
            return fail("a fanout junction overlaps another source tree");
        }
        const RouteOrientation firstOrientation = *first->second.begin();
        const RouteOrientation secondOrientation = *second->second.begin();
        if (firstOrientation == RouteOrientation::Bend ||
            secondOrientation == RouteOrientation::Bend ||
            firstOrientation == secondOrientation)
        {
            return fail("inter-source overlap is not a straight H/V crossover");
        }
        const std::pair<int, int> sourcePair{
            std::min(first->first, second->first),
            std::max(first->first, second->first)};
        if (++sourcePairCrossings[sourcePair] > 1)
        {
            return fail("two source trees cross at more than one coordinate");
        }
    }

    try
    {
        const MappedPhysicalLayout mapped = buildMappedPhysicalLayout(
            parse, nodePositions, routes, netlist);
        if (mappedMetrics != nullptr)
        {
            *mappedMetrics = mappedGeometryMetrics(mapped);
        }
    }
    catch (const std::exception &mappingError)
    {
        return fail(mappingError.what());
    }
    if (error != nullptr)
    {
        error->clear();
    }
    return true;
}

std::string geometrySignature(const GeometryCandidate &candidate)
{
    std::ostringstream signature;
    for (const auto &node : candidate.nodePositions)
    {
        signature << 'N' << node.first << '@' << node.second.first << ','
                  << node.second.second << ';';
    }
    for (const auto &route : candidate.routes)
    {
        signature << 'R' << route.first.first << '>' << route.first.second
                  << ':';
        for (const position &site : route.second)
        {
            signature << site.first << ',' << site.second << '/';
        }
        signature << ';';
    }
    return signature.str();
}

struct GeometryBounds
{
    unsigned int minX = 0;
    unsigned int maxX = 0;
    unsigned int minY = 0;
    unsigned int maxY = 0;
    bool initialized = false;
};

GeometryBounds geometryBounds(const GeometryCandidate &candidate)
{
    GeometryBounds bounds;
    const auto observe = [&](const position &site) {
        if (!bounds.initialized)
        {
            bounds.minX = bounds.maxX = site.first;
            bounds.minY = bounds.maxY = site.second;
            bounds.initialized = true;
            return;
        }
        bounds.minX = std::min(bounds.minX, site.first);
        bounds.maxX = std::max(bounds.maxX, site.first);
        bounds.minY = std::min(bounds.minY, site.second);
        bounds.maxY = std::max(bounds.maxY, site.second);
    };
    for (const auto &node : candidate.nodePositions)
    {
        observe(node.second);
    }
    for (const auto &route : candidate.routes)
    {
        for (const position &site : route.second)
        {
            observe(site);
        }
    }
    return bounds;
}

position contractCoordinate(position site, bool xAxis, unsigned int cut)
{
    if (xAxis && site.first > cut)
    {
        --site.first;
    }
    if (!xAxis && site.second > cut)
    {
        --site.second;
    }
    return site;
}

GeometryCandidate contractSeam(
    const GeometryCandidate &candidate, bool xAxis, unsigned int cut)
{
    GeometryCandidate contracted;
    for (const auto &node : candidate.nodePositions)
    {
        contracted.nodePositions.emplace(
            node.first, contractCoordinate(node.second, xAxis, cut));
    }
    for (const auto &route : candidate.routes)
    {
        std::vector<position> path;
        path.reserve(route.second.size());
        for (const position &site : route.second)
        {
            const position transformed =
                contractCoordinate(site, xAxis, cut);
            if (path.empty() || path.back() != transformed)
            {
                path.push_back(transformed);
            }
        }
        contracted.routes.emplace(route.first, std::move(path));
    }
    contracted.metrics = geometryMetrics(
        contracted.nodePositions, contracted.routes);
    return contracted;
}

std::unordered_map<position, fcngraph::GridCell,
                   fcngraph::PositionHash>
rebuildGridSnapshot(const GeometryCandidate &candidate)
{
    std::unordered_map<position, fcngraph::GridCell,
                       fcngraph::PositionHash> snapshot;
    std::set<position> nodeSites;
    for (const auto &node : candidate.nodePositions)
    {
        nodeSites.insert(node.second);
        snapshot[node.second].put_node();
    }
    for (const auto &route : candidate.routes)
    {
        for (const position &site : route.second)
        {
            if (nodeSites.count(site) == 0 &&
                snapshot[site].get_current_weight() == 0)
            {
                snapshot[site].put_wire();
            }
        }
    }
    return snapshot;
}

struct SeamCompactionResult
{
    GeometryCandidate best;
    std::vector<GeometryCandidate> improvingCandidates;
    SeamCompactionStats stats;
};

SeamCompactionResult exactSeamCompact(
    Parse &parse,
    const PhysicalNetlist &netlist,
    const GeometryCandidate &seed,
    std::size_t maxStates)
{
    SeamCompactionResult result;
    result.best = seed;
    std::string validationError;
    if (!validateCyclicGeometry(
            parse, netlist, seed.nodePositions, seed.routes,
            &validationError))
    {
        return result;
    }

    GeometryCandidate root = seed;
    root.gridCells.clear();
    root.seamCompaction = {};
    std::deque<GeometryCandidate> frontier;
    frontier.push_back(std::move(root));
    std::set<std::string> seen;
    seen.insert(geometrySignature(seed));

    while (!frontier.empty() && result.stats.statesExplored < maxStates)
    {
        GeometryCandidate current = std::move(frontier.front());
        frontier.pop_front();
        ++result.stats.statesExplored;
        const GeometryBounds bounds = geometryBounds(current);
        if (!bounds.initialized)
        {
            continue;
        }

        const auto exploreAxis = [&](bool xAxis,
                                     unsigned int minimum,
                                     unsigned int maximum) {
            for (unsigned int cut = minimum; cut < maximum; ++cut)
            {
                GeometryCandidate child = contractSeam(current, xAxis, cut);
                const std::string signature = geometrySignature(child);
                if (!seen.insert(signature).second)
                {
                    continue;
                }
                std::string childError;
                MappedGeometryMetrics childMappedMetrics;
                if (!validateCyclicGeometry(
                        parse, netlist, child.nodePositions, child.routes,
                        &childError, &childMappedMetrics))
                {
                    continue;
                }
                child.mappedMetrics = childMappedMetrics;
                ++result.stats.legalMoves;
                // Phase/II closure is evaluated after geometry enumeration.
                // Retain every legal child that strictly improves this seed,
                // including non-record candidates that may close more easily
                // than the current geometry optimum.
                if (betterCandidate(child, seed))
                {
                    result.improvingCandidates.push_back(child);
                }
                if (betterCandidate(child, result.best))
                {
                    result.best = child;
                }
                frontier.push_back(std::move(child));
            }
        };
        exploreAxis(true, bounds.minX, bounds.maxX);
        exploreAxis(false, bounds.minY, bounds.maxY);
    }

    result.stats.optimalityProven = frontier.empty();
    result.stats.columnsRemoved =
        seed.metrics.width - result.best.metrics.width;
    result.stats.rowsRemoved =
        seed.metrics.height - result.best.metrics.height;
    result.best.gridCells = rebuildGridSnapshot(result.best);
    result.best.seamCompaction = result.stats;
    return result;
}

void augmentWithSeamCompaction(
    Parse &parse,
    const PhysicalNetlist &netlist,
    std::size_t maxStates,
    std::size_t seedLimit,
    std::vector<GeometryCandidate> *candidates,
    GeometrySelectionStats *selectionStats)
{
    if (candidates == nullptr || selectionStats == nullptr)
    {
        return;
    }
    selectionStats->rawDistinctCandidates = candidates->size();
    selectionStats->compactionMaxStates = maxStates;
    if (candidates->empty())
    {
        selectionStats->compactionOutputCandidates = 0;
        selectionStats->allCompactionOptimalityProven = false;
        return;
    }

    const std::vector<GeometryCandidate> rawCandidates = *candidates;
    std::vector<std::size_t> seedIndices;
    seedIndices.reserve(rawCandidates.size());
    for (std::size_t index = 0; index < rawCandidates.size(); ++index)
    {
        seedIndices.push_back(index);
    }
    std::stable_sort(
        seedIndices.begin(), seedIndices.end(),
        [&](std::size_t left, std::size_t right) {
            if (betterCandidate(rawCandidates[left], rawCandidates[right]))
            {
                return true;
            }
            if (betterCandidate(rawCandidates[right], rawCandidates[left]))
            {
                return false;
            }
            return std::tie(rawCandidates[left].nodePositions,
                            rawCandidates[left].routes) <
                   std::tie(rawCandidates[right].nodePositions,
                            rawCandidates[right].routes);
        });
    if (seedIndices.size() > seedLimit)
    {
        seedIndices.resize(seedLimit);
    }
    selectionStats->compactionSeedCandidates = seedIndices.size();
    selectionStats->allRawCandidatesCompacted =
        seedIndices.size() == rawCandidates.size();

    std::vector<GeometryCandidate> augmented = rawCandidates;
    std::map<std::string, std::size_t> signatureIndex;
    for (std::size_t index = 0; index < augmented.size(); ++index)
    {
        signatureIndex.emplace(geometrySignature(augmented[index]), index);
    }

    for (const std::size_t index : seedIndices)
    {
        SeamCompactionResult compacted = exactSeamCompact(
            parse, netlist, rawCandidates[index], maxStates);
        selectionStats->compactionStatesExplored +=
            compacted.stats.statesExplored;
        selectionStats->compactionLegalMoves += compacted.stats.legalMoves;
        if (compacted.stats.optimalityProven)
        {
            ++selectionStats->compactionProvenCandidates;
        }

        const bool reduced = betterCandidate(
            compacted.best, rawCandidates[index]);
        if (!reduced)
        {
            augmented[index].seamCompaction = compacted.stats;
            continue;
        }
        ++selectionStats->compactionReducedCandidates;
        const std::string bestSignature = geometrySignature(compacted.best);
        for (GeometryCandidate &improvement : compacted.improvingCandidates)
        {
            SeamCompactionStats candidateStats = compacted.stats;
            candidateStats.columnsRemoved =
                rawCandidates[index].metrics.width - improvement.metrics.width;
            candidateStats.rowsRemoved =
                rawCandidates[index].metrics.height - improvement.metrics.height;
            const std::string signature = geometrySignature(improvement);
            candidateStats.optimalityProven =
                compacted.stats.optimalityProven &&
                signature == bestSignature;
            improvement.seamCompaction = candidateStats;
            improvement.gridCells = rebuildGridSnapshot(improvement);

            const auto existing = signatureIndex.find(signature);
            if (existing == signatureIndex.end())
            {
                const std::size_t newIndex = augmented.size();
                augmented.push_back(std::move(improvement));
                signatureIndex.emplace(signature, newIndex);
            }
            else if (candidateStats.optimalityProven)
            {
                augmented[existing->second].seamCompaction = candidateStats;
            }
        }
    }

    selectionStats->allCompactionOptimalityProven =
        !seedIndices.empty() &&
        selectionStats->compactionProvenCandidates == seedIndices.size();
    *candidates = std::move(augmented);
    selectionStats->compactionOutputCandidates = candidates->size();
}

std::string jsonEscape(const std::string &value)
{
    std::ostringstream result;
    for (const char character : value)
    {
        if (character == '\\' || character == '"')
        {
            result << '\\';
        }
        result << character;
    }
    return result.str();
}

void writeClockProblemJson(const std::string &path,
                           const GlobalClockProblem &problem)
{
    if (path.empty())
    {
        return;
    }
    const std::filesystem::path outputPath(path);
    if (!outputPath.parent_path().empty())
    {
        std::filesystem::create_directories(outputPath.parent_path());
    }
    std::ofstream output(path);
    if (!output)
    {
        throw std::runtime_error("cannot write clock problem: " + path);
    }
    const auto quoted = [](const std::string &text) {
        return "\"" + jsonEscape(text) + "\"";
    };
    const auto writeStringArray = [&](const auto &values) {
        output << '[';
        for (std::size_t index = 0; index < values.size(); ++index)
        {
            if (index != 0)
            {
                output << ',';
            }
            output << quoted(values[index]);
        }
        output << ']';
    };
    output << "{\n  \"schema\": \"ifcn.global-clock-problem.v1\",\n"
           << "  \"occurrence_granularity\": \"tile\",\n"
           << "  \"phase_count\": " << problem.phaseCount << ",\n"
           << "  \"max_consecutive_same_phase_occurrences\": "
           << problem.maxConsecutiveSamePhaseCells << ",\n"
           << "  \"ii_candidates\": [";
    for (std::size_t index = 0; index < problem.iiCandidates.size(); ++index)
    {
        if (index != 0)
        {
            output << ',';
        }
        output << problem.iiCandidates[index];
    }
    output << "],\n  \"events\": ";
    writeStringArray(problem.events);
    output << ",\n  \"clock_resources\": [\n";
    for (std::size_t index = 0; index < problem.clockResources.size(); ++index)
    {
        const auto &resource = problem.clockResources[index];
        output << "    {\"id\": " << quoted(resource.id)
               << ", \"sharing\": \""
               << (resource.sharing == ClockResourceSharing::ExclusiveOrAliased
                       ? "exclusive_or_aliased"
                       : "phase_shared_independent_epochs")
               << "\"";
        if (resource.fixedPhase.has_value())
        {
            output << ", \"fixed_phase\": " << resource.fixedPhase.value();
        }
        output << '}'
               << (index + 1 == problem.clockResources.size() ? "\n" : ",\n");
    }
    output << "  ],\n  \"occurrences\": [\n";
    for (std::size_t index = 0; index < problem.occurrences.size(); ++index)
    {
        const auto &occurrence = problem.occurrences[index];
        output << "    {\"id\": " << quoted(occurrence.id)
               << ", \"clock_resource\": " << quoted(occurrence.clockResource)
               << ", \"epoch_variable\": " << quoted(occurrence.epochVariable)
               << "}" << (index + 1 == problem.occurrences.size() ? "\n" : ",\n");
    }
    output << "  ],\n  \"routes\": [\n";
    for (std::size_t index = 0; index < problem.routes.size(); ++index)
    {
        const auto &route = problem.routes[index];
        output << "    {\"id\": " << quoted(route.id)
               << ", \"source_event\": " << quoted(route.sourceEvent)
               << ", \"sink_event\": " << quoted(route.sinkEvent)
               << ", \"iteration_distance\": " << route.iterationDistance
               << ", \"minimum_advance\": " << route.minimumAdvance
               << ", \"occurrences\": ";
        writeStringArray(route.occurrences);
        output << '}' << (index + 1 == problem.routes.size() ? "\n" : ",\n");
    }
    output << "  ],\n  \"timing_arcs\": [\n";
    for (std::size_t index = 0; index < problem.timingArcs.size(); ++index)
    {
        const auto &arc = problem.timingArcs[index];
        output << "    {\"id\": " << quoted(arc.id)
               << ", \"source_event\": " << quoted(arc.sourceEvent)
               << ", \"sink_event\": " << quoted(arc.sinkEvent)
               << ", \"iteration_distance\": " << arc.iterationDistance
               << ", \"latency_epochs\": " << arc.latencyEpochs << '}'
               << (index + 1 == problem.timingArcs.size() ? "\n" : ",\n");
    }
    output << "  ],\n  \"anchors\": [\n";
    for (std::size_t index = 0; index < problem.anchors.size(); ++index)
    {
        const auto &anchor = problem.anchors[index];
        output << "    {\"event\": " << quoted(anchor.event)
               << ", \"epoch\": " << anchor.epoch << '}'
               << (index + 1 == problem.anchors.size() ? "\n" : ",\n");
    }
    output << "  ]\n}\n";
    if (!output)
    {
        throw std::runtime_error("failed while writing clock problem: " + path);
    }
}

GlobalClockSolution readClockSolution(const std::string &path)
{
    std::ifstream input(path);
    if (!input)
    {
        throw std::runtime_error("cannot read external phase solution: " + path);
    }
    GlobalClockSolution solution;
    bool header = false;
    bool sat = false;
    bool statusSeen = false;
    bool phaseCountSeen = false;
    bool initiationIntervalSeen = false;
    std::string line;
    std::size_t lineNumber = 0;
    while (std::getline(input, line))
    {
        ++lineNumber;
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        std::vector<std::string> fields;
        std::stringstream stream(line);
        std::string field;
        while (std::getline(stream, field, '\t'))
        {
            fields.push_back(field);
        }
        if (!header)
        {
            if (fields.size() != 1 ||
                fields[0] != "ifcn.global-clock-solution.v1")
            {
                throw std::runtime_error("external phase solution has an invalid header");
            }
            header = true;
            continue;
        }
        const auto integer = [&](std::size_t index) -> std::int64_t {
            if (index >= fields.size())
            {
                throw std::runtime_error("missing field in external phase solution at line " +
                                         std::to_string(lineNumber));
            }
            std::size_t consumed = 0;
            const auto value = std::stoll(fields[index], &consumed);
            if (consumed != fields[index].size())
            {
                throw std::runtime_error("invalid integer in external phase solution at line " +
                                         std::to_string(lineNumber));
            }
            return value;
        };
        const auto boundedInteger = [&](std::size_t index) -> int {
            const auto parsed = integer(index);
            if (parsed < std::numeric_limits<int>::min() ||
                parsed > std::numeric_limits<int>::max())
            {
                throw std::runtime_error(
                    "integer is outside the int range in external phase solution at line " +
                    std::to_string(lineNumber));
            }
            return static_cast<int>(parsed);
        };
        if (fields.size() == 2 && fields[0] == "status")
        {
            if (statusSeen || fields[1] != "SAT")
            {
                throw std::runtime_error(
                    "external phase solution must contain exactly one SAT status");
            }
            statusSeen = true;
            sat = true;
        }
        else if (fields.size() == 2 && fields[0] == "phase_count")
        {
            if (phaseCountSeen)
            {
                throw std::runtime_error(
                    "duplicate phase_count in external phase solution");
            }
            phaseCountSeen = true;
            solution.phaseCount = boundedInteger(1);
        }
        else if (fields.size() == 2 && fields[0] == "ii")
        {
            if (initiationIntervalSeen)
            {
                throw std::runtime_error("duplicate ii in external phase solution");
            }
            initiationIntervalSeen = true;
            solution.initiationInterval = boundedInteger(1);
        }
        else if (fields.size() == 3 && fields[0] == "event")
        {
            if (!solution.eventEpoch.emplace(fields[1], integer(2)).second)
            {
                throw std::runtime_error(
                    "duplicate event in external phase solution at line " +
                    std::to_string(lineNumber));
            }
        }
        else if (fields.size() == 3 && fields[0] == "occurrence")
        {
            if (!solution.occurrenceEpoch.emplace(fields[1], integer(2)).second)
            {
                throw std::runtime_error(
                    "duplicate occurrence in external phase solution at line " +
                    std::to_string(lineNumber));
            }
        }
        else if (fields.size() == 3 && fields[0] == "resource")
        {
            if (!solution.clockResourcePhase.emplace(
                    fields[1], boundedInteger(2)).second)
            {
                throw std::runtime_error(
                    "duplicate resource in external phase solution at line " +
                    std::to_string(lineNumber));
            }
        }
        else
        {
            throw std::runtime_error("invalid external phase solution record at line " +
                                     std::to_string(lineNumber));
        }
    }
    if (!header || !statusSeen || !sat || !phaseCountSeen ||
        !initiationIntervalSeen)
    {
        throw std::runtime_error(
            "external phase solution is missing required SAT metadata");
    }
    return solution;
}

void writeLayout(const std::string &path,
                 Parse &parse,
                 const CircuitGraph &graph,
                 const PhysicalNetlist &netlist,
                 const std::map<position, int> &phases,
                 const GlobalClockSolution &solution,
                 ClockingMode clockingMode,
                 unsigned int useOffsetX,
                 unsigned int useOffsetY,
                 std::size_t mappedCells,
                 std::size_t mappedLayerCellRecords,
                 const MappedFootprintMetrics &mappedFootprint,
                 std::size_t crossoverSegments,
                 int maxSamePhaseTiles,
                 std::size_t maxObservedSamePhaseTileRun,
                 int minimumGateAdvance,
                 bool alignStateOutputs,
                 std::size_t stateOutputAlignmentArcs,
                 const GlobalClockSolveStats &solveStats,
                 const std::string &phaseBackend,
                 double frontendSeconds,
                 double geometrySeconds,
                 double phaseSeconds,
                 double mappingSeconds,
                 double totalSeconds,
                 const GeometrySelectionStats &geometrySelection)
{
    const std::filesystem::path outputPath(path);
    if (!outputPath.parent_path().empty())
    {
        std::filesystem::create_directories(outputPath.parent_path());
    }
    std::ofstream output(path);
    if (!output)
    {
        throw std::runtime_error("cannot write IFCN layout: " + path);
    }
    std::vector<int> primaryOutputs;
    for (const unsigned int outputNode : parse.getOutputNodesIndex())
    {
        const int node = static_cast<int>(outputNode);
        if (graph.nodeIndex_pos.count(node) != 0)
        {
            primaryOutputs.push_back(node);
        }
    }
    if (primaryOutputs.empty())
    {
        throw std::runtime_error(
            "cyclic layout has no placed primary-output observation node");
    }
    output << "#circuit name: " << parse.get_moduleName() << "\n"
           << "#mapping mode: sequential\n"
           << "#clocking mode: " << clockingModeName(clockingMode) << "\n"
           << "#geometry objective: "
           << geometryObjectiveName(activeGeometryObjective) << "\n"
           << "#primary output nodes: ";
    for (std::size_t index = 0; index < primaryOutputs.size(); ++index)
    {
        if (index != 0)
        {
            output << ',';
        }
        output << primaryOutputs[index];
    }
    output << "\n"
           << "#sequential output aliases fused: "
           << netlist.fusedSequentialOutputAliases << "\n";
    if (clockingMode == ClockingMode::UseFixed)
    {
        output << "#fixed clock template: USE\n"
               << "#USE pattern offset: (" << useOffsetX << ','
               << useOffsetY << ")\n";
    }
    output
           << "#flow: sampled-state physical-feedback P&R experiment v0\n"
           << "#status: physical feedback retained; state device uncharacterized\n"
           << "#phase validation: passed\n"
           << "#state boundaries: " << netlist.removedQNodes.size() << "\n"
           << "#phase count: 4\n"
           << "#phase granularity: tile\n"
           << "#tile phase drc scope: ordered_route_tiles\n"
           << "#max same phase tiles: " << maxSamePhaseTiles << "\n"
           << "#minimum gate advance epochs: " << minimumGateAdvance << "\n"
           << "#state outputs aligned: "
           << (alignStateOutputs ? "true" : "false") << "\n"
           << "#state output alignment arcs: "
           << stateOutputAlignmentArcs << "\n"
           << "#observed max same phase tile run: "
           << maxObservedSamePhaseTileRun << "\n"
           << "#initiation interval epochs: "
           << solution.initiationInterval << "\n"
           << "#mapped unique xy sites: " << mappedCells << "\n"
           << "#mapped qca cells: " << mappedLayerCellRecords << "\n"
           << "#mapped layer cell records: "
           << mappedLayerCellRecords << "\n"
           << "#mapped signal-cell footprint: "
           << mappedFootprint.widthSites << 'x'
           << mappedFootprint.heightSites << " sites, "
           << mappedFootprint.areaSquareMicrometres << " um^2\n";
    for (const auto &edge : netlist.feedbackEdges)
    {
        output << "#physical feedback route: "
               << parse.getNodeName(edge.first) << "(t) -> "
               << parse.getNodeName(edge.second)
               << "(t+1), distance=1\n";
    }
    output << "\n#nodes info\n"
           << "### nodeIndex, nodeName, nodeType, nodePosition ###\n";
    for (const auto &node : graph.nodeIndex_pos)
    {
        output << node.first << ", " << parse.getNodeName(node.first) << ", "
               << parse.getNodeType(node.first) << ", ("
               << node.second.first << ',' << node.second.second << ");\n";
    }
    output << "#nodes info\n\n#paths info\n"
           << "### {node1, node2} : path ###\n";
    for (const auto &route : graph.routes)
    {
        const Edge edge{static_cast<int>(route.first.first),
                        static_cast<int>(route.first.second)};
        output << "#iteration_distance=" << netlist.distance.at(edge) << "\n"
               << '(' << edge.first << ',' << edge.second << "): ";
        for (std::size_t index = 0; index < route.second.size(); ++index)
        {
            if (index != 0)
            {
                output << ',';
            }
            output << '(' << route.second[index].first << ','
                   << route.second[index].second << ')';
        }
        output << ";\n";
    }
    output << "#paths info\n\n#phase map\n"
           << "### authoritative clock tile (x,y) : zero-based phase ###\n"
           << "### every mapped QCA cell in this tile inherits the same phase ###\n";
    // The global solution has already been checked for coverage of every
    // routed tile. Only the fixed USE mode assigns a repeating background.
    std::optional<std::string> periodic;
    if (clockingMode == ClockingMode::UseFixed)
    {
        periodic = fcngraph::phase_codec::encodeFixedClockTemplate(
            phases, fcngraph::CLOCK_SCHEME::USE, 4, {useOffsetX, useOffsetY});
    }
    if (periodic)
    {
        output << *periodic;
    }
    else
    {
        output << "#phase codec: phase_count=4, block_size=4, "
                  "encoding=packed_hex_2bit_row_major\n";
        for (const auto &tile : fcngraph::phase_codec::encodePhaseMapToTiles(phases, 4, 4))
        {
            output << "tile(" << tile.tileX << ',' << tile.tileY << "):0x"
                   << tile.hex << ";\n";
        }
    }
    output << "#phase map\n";
    if (!output)
    {
        throw std::runtime_error("failed while writing IFCN layout: " + path);
    }

    std::ofstream report(path + ".json");
    if (!report)
    {
        throw std::runtime_error("cannot write cyclic P&R report");
    }
    std::set<position> occupiedSites;
    std::size_t routeSteps = 0;
    for (const auto &node : graph.nodeIndex_pos)
    {
        occupiedSites.insert(node.second);
    }
    for (const auto &route : graph.routes)
    {
        occupiedSites.insert(route.second.begin(), route.second.end());
        routeSteps += route.second.empty() ? 0 : route.second.size() - 1;
    }
    unsigned int width = 0;
    unsigned int height = 0;
    if (!occupiedSites.empty())
    {
        auto minX = occupiedSites.begin()->first;
        auto maxX = minX;
        auto minY = occupiedSites.begin()->second;
        auto maxY = minY;
        for (const auto &site : occupiedSites)
        {
            minX = std::min(minX, site.first);
            maxX = std::max(maxX, site.first);
            minY = std::min(minY, site.second);
            maxY = std::max(maxY, site.second);
        }
        width = maxX - minX + 1;
        height = maxY - minY + 1;
    }
    report << std::fixed << std::setprecision(9)
           << "{\n"
           << "  \"schema\": \"ifcn.paper-cyclic-pnr-report.v0\",\n"
           << "  \"module\": \"" << jsonEscape(parse.get_moduleName())
           << "\",\n"
           << "  \"mapping_mode\": \"sequential\",\n"
           << "  \"geometry_objective\": \""
           << geometryObjectiveName(activeGeometryObjective) << "\",\n"
           << "  \"clocking_mode\": \""
           << clockingModeName(clockingMode) << "\",\n"
           << "  \"fixed_clock_template\": ";
    if (clockingMode == ClockingMode::UseFixed)
    {
        report << "\"USE\",\n"
               << "  \"use_pattern_offset\": {\"x\": " << useOffsetX
               << ", \"y\": " << useOffsetY << "},\n"
               << "  \"fixed_direction_drc\": \"pass\",\n"
               << "  \"fixed_phase_drc\": \"pass\",\n";
    }
    else
    {
        report << "null,\n"
               << "  \"use_pattern_offset\": null,\n"
               << "  \"fixed_direction_drc\": \"not_applicable\",\n"
               << "  \"fixed_phase_drc\": \"not_applicable\",\n";
    }
    report
           << "  \"phase_granularity\": \"tile\",\n"
           << "  \"tile_phase_drc_scope\": \"ordered_route_tiles\",\n"
           << "  \"tile_clock_resources\": "
           << solution.clockResourcePhase.size() << ",\n"
           << "  \"max_same_phase_tiles\": " << maxSamePhaseTiles << ",\n"
           << "  \"max_observed_same_phase_tile_run\": "
           << maxObservedSamePhaseTileRun << ",\n"
           << "  \"minimum_gate_advance\": "
           << minimumGateAdvance << ",\n"
           << "  \"align_state_outputs\": "
           << (alignStateOutputs ? "true" : "false") << ",\n"
           << "  \"state_output_alignment_arcs\": "
           << stateOutputAlignmentArcs << ",\n"
           << "  \"tile_phase_drc\": true,\n"
           << "  \"status\": \"success_physical_feedback_uncharacterized_state\",\n"
           << "  \"initiation_interval\": "
           << solution.initiationInterval << ",\n"
           << "  \"nodes\": " << graph.nodeIndex_pos.size() << ",\n"
           << "  \"routes\": " << graph.routes.size() << ",\n"
           << "  \"route_steps\": " << routeSteps << ",\n"
           << "  \"unique_clock_sites\": " << occupiedSites.size() << ",\n"
           << "  \"bbox_width\": " << width << ",\n"
           << "  \"bbox_height\": " << height << ",\n"
           << "  \"bbox_area\": "
           << static_cast<std::uint64_t>(width) * height << ",\n"
           << "  \"feedback_routes\": "
           << netlist.feedbackEdges.size() << ",\n"
           << "  \"sequential_output_aliases_fused\": "
           << netlist.fusedSequentialOutputAliases << ",\n"
           << "  \"sequential_output_alias_policy\": \"exact_graph_equivalent_combinational_fold_with_preserve_fallback\",\n"
           << "  \"q_pseudo_nodes_removed\": "
           << netlist.removedQNodes.size() << ",\n"
           << "  \"directed_cycle_present\": true,\n"
           << "  \"mapped_unique_xy_sites\": " << mappedCells << ",\n"
           << "  \"mapped_qca_cells\": " << mappedLayerCellRecords << ",\n"
           << "  \"mapped_layer_cell_records\": "
           << mappedLayerCellRecords << ",\n"
           << "  \"mapped_footprint_width_sites\": "
           << mappedFootprint.widthSites << ",\n"
           << "  \"mapped_footprint_height_sites\": "
           << mappedFootprint.heightSites << ",\n"
           << "  \"mapped_signal_cell_area_um2\": "
           << mappedFootprint.areaSquareMicrometres << ",\n"
           << "  \"mapped_area_model\": \"18nm_cell_20nm_pitch_enclosing_xy_no_clock_electrodes\",\n"
           << "  \"crossover_segments\": " << crossoverSegments << ",\n"
           << "  \"mapping_drc\": true,\n"
           << "  \"geometry_optimization\": {\"objective_mode\": \""
           << geometryObjectiveName(activeGeometryObjective)
           << "\", \"objective\": \""
           << geometryObjectiveDescription(activeGeometryObjective)
           << "\", "
              "\"selected_mapped_footprint_nm2\": "
           << (mappedFootprint.widthSites == 0 ||
                       mappedFootprint.heightSites == 0
                   ? 0
                   : (18u + static_cast<std::uint64_t>(
                                   mappedFootprint.widthSites - 1) * 20u) *
                         (18u + static_cast<std::uint64_t>(
                                   mappedFootprint.heightSites - 1) * 20u))
           << ", \"selected_mapped_layer_cell_records\": "
           << mappedLayerCellRecords
           << ", \"selected_mapped_unique_xy_sites\": "
           << mappedCells
           << ", \"selected_mapped_crossover_segments\": "
           << crossoverSegments << ", "
              "\"placement_candidates\": "
           << geometrySelection.placementCandidates
           << ", \"feedback_placement_seeds_attempted\": "
           << geometrySelection.feedbackPlacementSeedsAttempted
           << ", \"feedback_placement_seeds_routed\": "
           << geometrySelection.feedbackPlacementSeedsRouted
           << ", \"q_filtered_placement_candidates\": "
           << geometrySelection.qFilteredPlacementCandidates
           << ", \"legacy_placement_fallback_candidates\": "
           << geometrySelection.legacyPlacementFallbackCandidates
           << ", \"search_cost_candidates\": "
           << geometrySelection.searchCostCandidates
           << ", \"routing_window_templates\": "
           << geometrySelection.routingWindowTemplates
           << ", \"bounded_routing_attempts\": "
           << geometrySelection.boundedRoutingAttempts
           << ", \"unbounded_routing_attempts\": "
           << geometrySelection.unboundedRoutingAttempts
           << ", \"bounded_routed_candidates\": "
           << geometrySelection.boundedRoutedCandidates
           << ", \"unbounded_routed_candidates\": "
           << geometrySelection.unboundedRoutedCandidates
           << ", \"routed_candidates\": "
           << geometrySelection.routedCandidates
           << ", \"drc_valid_candidates\": "
           << geometrySelection.drcValidCandidates
           << ", \"raw_distinct_candidates\": "
           << geometrySelection.rawDistinctCandidates
           << ", \"compaction_seed_candidates\": "
           << geometrySelection.compactionSeedCandidates
           << ", \"compaction_output_candidates\": "
           << geometrySelection.compactionOutputCandidates
           << ", \"distinct_candidates\": "
           << geometrySelection.distinctCandidates
           << ", \"selected_rank\": "
           << geometrySelection.selectedRank
           << ", \"local_search_model\": "
              "\"physical_netlist_best_first_move_swap_full_reroute\""
           << ", \"local_search_seed_policy\": "
              "\"top_mapped_distinct_node_placements\""
           << ", \"local_search_queue_policy\": "
              "\"per_seed_best_first_round_robin\""
           << ", \"local_search_enabled\": "
           << (geometrySelection.localPlacementSearch.stateBudget != 0 &&
                       geometrySelection.localPlacementSearch.seedLimit != 0
                   ? "true" : "false")
           << ", \"local_search_state_budget\": "
           << geometrySelection.localPlacementSearch.stateBudget
           << ", \"local_search_seed_limit\": "
           << geometrySelection.localPlacementSearch.seedLimit
           << ", \"local_search_node_limit\": "
           << geometrySelection.localPlacementSearch.nodeLimit
           << ", \"local_search_node_count\": "
           << geometrySelection.localPlacementSearch.nodeCount
           << ", \"local_search_frontier_limit\": "
           << geometrySelection.localPlacementSearch.frontierLimit
           << ", \"local_search_input_candidates\": "
           << geometrySelection.localPlacementSearch.inputCandidates
           << ", \"local_search_seed_candidates_examined\": "
           << geometrySelection.localPlacementSearch.seedCandidatesExamined
           << ", \"local_search_duplicate_seed_candidates\": "
           << geometrySelection.localPlacementSearch.duplicateSeedCandidates
           << ", \"local_search_seed_candidates\": "
           << geometrySelection.localPlacementSearch.seedCandidates
           << ", \"local_search_states_generated\": "
           << geometrySelection.localPlacementSearch.statesGenerated
           << ", \"local_search_states_attempted\": "
           << geometrySelection.localPlacementSearch.statesAttempted
           << ", \"local_search_duplicate_states\": "
           << geometrySelection.localPlacementSearch.duplicateStates
           << ", \"local_search_placement_filter_rejected\": "
           << geometrySelection.localPlacementSearch.placementFilterRejected
           << ", \"local_search_routed_states\": "
           << geometrySelection.localPlacementSearch.routedStates
           << ", \"local_search_candidates_added\": "
           << geometrySelection.localPlacementSearch.candidatesAdded
           << ", \"local_search_candidates_better_than_input_best\": "
           << geometrySelection.localPlacementSearch
                  .candidatesBetterThanInputBest
           << ", \"local_search_maximum_frontier\": "
           << geometrySelection.localPlacementSearch.maximumFrontier
           << ", \"local_search_states_pruned\": "
           << geometrySelection.localPlacementSearch.statesPruned
           << ", \"local_search_fallback_distinct_candidates\": "
           << geometrySelection.localPlacementSearch
                  .fallbackDistinctCandidates
           << ", \"local_search_fallback_distinct_candidates_retained\": "
           << geometrySelection.localPlacementSearch
                  .fallbackDistinctCandidatesRetained
           << ", \"local_search_fallback_pool_fully_retained\": "
           << (geometrySelection.localPlacementSearch
                           .fallbackPoolFullyRetained
                   ? "true" : "false")
           << ", \"local_search_fallback_best_retained\": "
           << (geometrySelection.localPlacementSearch.fallbackBestRetained
                   ? "true" : "false")
           << ", \"local_search_maximum_depth\": 3"
           << ", \"local_search_skipped_node_limit\": "
           << (geometrySelection.localPlacementSearch.skippedNodeLimit
                   ? "true" : "false")
           << ", \"local_search_budget_exhausted\": "
           << (geometrySelection.localPlacementSearch.budgetExhausted
                   ? "true" : "false")
           << ", \"compaction_model\": "
              "\"monotone_unit_cut_contraction\""
           << ", \"compaction_candidate_retention\": "
              "\"all_legal_strict_seed_improvements\""
           << ", \"compaction_seed_policy\": "
              "\"top_mapped_objective_lexicographic_geometry\""
           << ", \"all_raw_candidates_compacted\": "
           << (geometrySelection.allRawCandidatesCompacted
                   ? "true" : "false")
           << ", \"compaction_max_states_per_candidate\": "
           << geometrySelection.compactionMaxStates
           << ", \"compaction_states_explored\": "
           << geometrySelection.compactionStatesExplored
           << ", \"compaction_legal_moves\": "
           << geometrySelection.compactionLegalMoves
           << ", \"compaction_reduced_candidates\": "
           << geometrySelection.compactionReducedCandidates
           << ", \"compaction_proven_candidates\": "
           << geometrySelection.compactionProvenCandidates
           << ", \"all_compaction_optimality_proven\": "
           << (geometrySelection.allCompactionOptimalityProven
                   ? "true" : "false")
           << ", \"selected_seam_optimality_proven\": "
           << (geometrySelection.selectedCompaction.optimalityProven
                   ? "true" : "false")
           << ", \"selected_rows_removed\": "
           << geometrySelection.selectedCompaction.rowsRemoved
           << ", \"selected_columns_removed\": "
           << geometrySelection.selectedCompaction.columnsRemoved
           << ", \"selected_compaction_states\": "
           << geometrySelection.selectedCompaction.statesExplored
           << ", \"optimization_stage_order\": "
              "\"route_enumeration_then_seam_compaction_then_local_move_swap_full_reroute\""
           << ", \"optimality_scope\": "
           << (geometrySelection.localPlacementSearch.statesAttempted != 0
                   ? (geometrySelection.allRawCandidatesCompacted
                          ? "\"enumerated_routes_plus_monotone_seam_contractions_plus_bounded_local_node_move_swap_full_reroute\""
                          : "\"enumerated_routes_plus_top_ranked_monotone_seam_contractions_plus_bounded_local_node_move_swap_full_reroute\"")
                   : (geometrySelection.allRawCandidatesCompacted
                          ? "\"enumerated_routes_plus_monotone_seam_contractions\""
                          : "\"top_ranked_enumerated_routes_plus_monotone_seam_contractions\""))
           << ", \"global_pnr_optimality_claimed\": false},\n"
           << "  \"phase_backend\": \"" << jsonEscape(phaseBackend)
           << "\",\n"
           << "  \"phase_solver\": {\"dfs_nodes\": "
           << solveStats.dfsNodes << ", \"decisions\": "
           << solveStats.decisions << ", \"forced_edges\": "
           << solveStats.forcedEdges << ", \"conflicts\": "
           << solveStats.conflicts << ", \"ii_candidates_tried\": "
           << solveStats.iiCandidatesTried << "},\n"
           << "  \"runtime_seconds\": {\"frontend\": " << frontendSeconds
           << ", \"geometry\": " << geometrySeconds
           << ", \"phase\": " << phaseSeconds
           << ", \"mapping\": " << mappingSeconds
           << ", \"total_before_io\": " << totalSeconds << "},\n"
           << "  \"physical_state_signoff\": \"not_characterized\"\n"
           << "}\n";
}

const char *statusName(GlobalClockSolveStatus status)
{
    switch (status)
    {
    case GlobalClockSolveStatus::Sat:
        return "SAT";
    case GlobalClockSolveStatus::Unsat:
        return "UNSAT";
    case GlobalClockSolveStatus::Limit:
        return "LIMIT";
    case GlobalClockSolveStatus::InvalidInput:
        return "INVALID_INPUT";
    }
    return "UNKNOWN";
}

} // namespace

int main(int argc, char **argv)
{
    try
    {
        const auto totalStart = SteadyClock::now();
        const CommandLine command = parseCommandLine(argc, argv);
        activeGeometryObjective = command.geometryObjective;
        SequentialParseSelection parseSelection = selectSequentialParse(
            command.input, command.states, command.preserveStateOutputAliases);
        Parse &parse = *parseSelection.parse;
        if (parse.getm_numVertices() == 0)
        {
            throw std::runtime_error("legacy DAG parser produced an empty graph");
        }
        parse.prepareQcaFanout();
        parse.caculateSameLayerNodeRoutePair();
        PhysicalNetlist netlist = makePhysicalNetlist(parse, command.states);
        netlist.fusedSequentialOutputAliases =
            parseSelection.fusedOutputAliases;
        const auto frontendStop = SteadyClock::now();

        // Count the exact layer-derived placement domain.  effectiveNodes is
        // populated only by optional buffer elimination, which this flow does
        // not run, so it cannot be used as a physical graph inventory here.
        std::set<int> physicalNodeIdentifiers;
        for (const auto &layer : physicalPlacementLayers(
                 parse, netlist.removedQNodes))
        {
            physicalNodeIdentifiers.insert(layer.begin(), layer.end());
        }
        const std::size_t physicalNodes = physicalNodeIdentifiers.size();
        const bool withinNodeLimit = command.maxNodes == 0 ||
            physicalNodes <= command.maxNodes;
        if (command.inspect)
        {
            std::cout << "{\"nodes\":" << physicalNodes
                      << ",\"edges\":" << netlist.distance.size()
                      << ",\"state_bits\":" << command.states.size()
                      << ",\"feedback_edges\":" << netlist.feedbackEdges.size()
                      << ",\"removed_q_nodes\":" << netlist.removedQNodes.size()
                      << ",\"within_node_limit\":"
                      << (withinNodeLimit ? "true" : "false") << "}\n";
            return withinNodeLimit ? 0 : 2;
        }
        if (!withinNodeLimit)
        {
            throw std::runtime_error(
                "physical sequential graph exceeds --max-nodes: " +
                std::to_string(physicalNodes) + " > " +
                std::to_string(command.maxNodes));
        }

        std::unique_ptr<GridChessboard> board;
        if (command.clockingMode == ClockingMode::UseFixed)
        {
            board = std::make_unique<GridChessboard>(
                fcngraph::CLOCK_SCHEME::USE,
                position{0, 0},
                position{command.useBoardSize, command.useBoardSize});
            board->setPatternOffset(command.useOffsetX, command.useOffsetY);
        }
        else
        {
            board = std::make_unique<GridChessboard>();
        }
        Astar router(*board,
                     command.clockingMode == ClockingMode::UseFixed,
                     command.routeSearchCost);
        router.setAllowInterSourceWireOverlap(false);
        CircuitGraph graph(parse, command.input, *board, router);
        // Q pseudo-inputs exist only to cut the schedule DAG.  Excluding them
        // before layer centering prevents removed state ports from reserving
        // ghost columns in the physical placement.
        const auto physicalLayers = physicalPlacementLayers(
            parse, netlist.removedQNodes);
        const auto physicalLayerOrders = feedbackAwareLayerOrders(
            physicalLayers, netlist);
        const auto legacyLayers = parseLayers(parse);

        bool routed = false;
        GeometryMetrics bestGeometry;
        GeometrySelectionStats geometrySelection;
        std::vector<GeometryCandidate> geometryCandidates;
        std::vector<double> routeSearchCosts{command.routeSearchCost};
        if (command.routeSearchCost < 120.0)
        {
            routeSearchCosts.push_back(120.0);
        }
        geometrySelection.searchCostCandidates = routeSearchCosts.size();
        const auto usePlacementIsCompatible = [&]() {
            if (command.clockingMode != ClockingMode::UseFixed)
            {
                return true;
            }
            for (const auto &node : graph.nodeIndex_pos)
            {
                if (board->gridMap.find(node.second) == board->gridMap.end())
                {
                    return false;
                }
            }
            for (const auto &input : parse.getVec_inputNodeName())
            {
                const int identifier = parse.getVertexIndex(input);
                if (netlist.removedQNodes.count(identifier) != 0)
                {
                    continue;
                }
                const auto placed = graph.nodeIndex_pos.find(identifier);
                if (placed == graph.nodeIndex_pos.end() ||
                    board->getCoorPos_Phase(
                        placed->second.first, placed->second.second) != 1)
                {
                    return false;
                }
            }
            return true;
        };
        // Unit-spacing seeds are legal on the coarse grid and expose compact
        // topologies that cannot be reached by projecting an already routed
        // even-spacing layout.  Keep the previous isotropic ladder as the
        // congestion/routability fallback.
        std::vector<std::pair<unsigned int, unsigned int>> legacySpacings;
        for (const unsigned int spacing :
             {command.spacing, command.spacing + 2, command.spacing + 4,
              command.spacing + 6})
        {
            legacySpacings.emplace_back(spacing, spacing);
        }
        std::vector<std::pair<unsigned int, unsigned int>> compactSpacings;
        const auto addCompactSpacing =
            [&](const std::pair<unsigned int, unsigned int> &spacing) {
                if (std::find(compactSpacings.begin(), compactSpacings.end(),
                              spacing) == compactSpacings.end())
                {
                    compactSpacings.push_back(spacing);
                }
            };
        addCompactSpacing({command.spacing, command.spacing});
        std::vector<std::pair<unsigned int, unsigned int>>
            compactSeedSpacings;
        const auto addCompactSeedSpacing =
            [&](const std::pair<unsigned int, unsigned int> &spacing) {
                if (std::find(compactSeedSpacings.begin(),
                              compactSeedSpacings.end(), spacing) ==
                    compactSeedSpacings.end())
                {
                    compactSeedSpacings.push_back(spacing);
                }
            };
        addCompactSeedSpacing({1, 1});
        addCompactSeedSpacing({1, command.spacing});
        addCompactSeedSpacing({command.spacing, 1});
        addCompactSeedSpacing({command.spacing, command.spacing});
        const std::vector<double> compactSearchCosts{
            command.routeSearchCost};

        struct PlacementFamily
        {
            const std::vector<std::vector<int>> *layers = nullptr;
            const std::vector<std::pair<unsigned int, unsigned int>> *spacings =
                nullptr;
            const std::vector<double> *searchCosts = nullptr;
            bool qFiltered = false;
            bool exploreCompactWindows = false;
        };
        std::vector<PlacementFamily> placementFamilies;
        placementFamilies.reserve(physicalLayerOrders.size() + 2);
        for (std::size_t index = 0;
             index < physicalLayerOrders.size(); ++index)
        {
            if (index == 0)
            {
                // Tight windows are most useful for unit/anisotropic seeds.
                // Running the complete window ladder again for every loose
                // spacing/search-cost pair only duplicates seam candidates
                // and becomes expensive on difficult routing instances.
                placementFamilies.push_back(PlacementFamily{
                    &physicalLayerOrders[index], &compactSeedSpacings,
                    &compactSearchCosts, true, true});
                placementFamilies.push_back(PlacementFamily{
                    &physicalLayerOrders[index], &legacySpacings,
                    &routeSearchCosts, true, false});
            }
            else
            {
                placementFamilies.push_back(PlacementFamily{
                    &physicalLayerOrders[index], &compactSpacings,
                    &compactSearchCosts, true, true});
            }
        }
        // Retain the old Q-inclusive centering and unbounded routing as a
        // regression-safe fallback.  Filtering ghost slots changes layer
        // offsets and is not guaranteed to dominate every topology.
        placementFamilies.push_back(PlacementFamily{
            &legacyLayers, &legacySpacings, &routeSearchCosts, false, false});

        // A regular USE field needs launch-compatible placements.  Reuse the
        // deterministic fixed-clock reachability seed from the production
        // regular flow, then route the restored cyclic PhysicalNetlist below;
        // the seed itself never substitutes the cut feedback graph.
        if (command.clockingMode == ClockingMode::UseFixed)
        {
            Individual seed(parse, *board, router,
                            std::map<unsigned int, position>{});
            for (std::size_t variation = 0;
                 variation < command.usePlacementSeeds; ++variation)
            {
                if (!seed.placeClockReachableNodes(variation))
                {
                    continue;
                }
                graph.nodeIndex_pos.clear();
                for (const auto &node : seed.nodeindex_pos)
                {
                    const int identifier = static_cast<int>(node.first);
                    if (netlist.removedQNodes.count(identifier) == 0)
                    {
                        graph.nodeIndex_pos.emplace(identifier, node.second);
                    }
                }
                if (!hasDirectedCycle(netlist, graph.nodeIndex_pos) ||
                    !usePlacementIsCompatible())
                {
                    continue;
                }
                for (const double searchCost : routeSearchCosts)
                {
                    ++geometrySelection.placementCandidates;
                    ++geometrySelection.qFilteredPlacementCandidates;
                    router.setMaxSearchCost(searchCost);
                    GeometryMetrics candidateGeometry;
                    if (routePhysicalNetlist(
                            graph, parse, *board, router, netlist,
                            command.clockingMode, true,
                            &candidateGeometry, &geometrySelection,
                            &geometryCandidates))
                    {
                        if (!routed || betterGeometry(
                                candidateGeometry, bestGeometry))
                        {
                            routed = true;
                            bestGeometry = candidateGeometry;
                        }
                    }
                }
            }
        }

        for (const PlacementFamily &family : placementFamilies)
        {
            for (const auto &spacing : *family.spacings)
            {
                for (const double searchCost : *family.searchCosts)
                {
                    ++geometrySelection.placementCandidates;
                    if (family.qFiltered)
                    {
                        ++geometrySelection.qFilteredPlacementCandidates;
                    }
                    else
                    {
                        ++geometrySelection.legacyPlacementFallbackCandidates;
                    }
                    router.setMaxSearchCost(searchCost);
                    graph.sortNodesByFixedLayerOrder(
                        *family.layers, spacing.first, spacing.second);
                    for (const int q : netlist.removedQNodes)
                    {
                        graph.nodeIndex_pos.erase(q);
                    }
                    if (!usePlacementIsCompatible())
                    {
                        continue;
                    }
                    if (!hasDirectedCycle(netlist, graph.nodeIndex_pos))
                    {
                        throw std::runtime_error(
                            "physical feedback transformation did not create a directed cycle");
                    }
                    GeometryMetrics candidateGeometry;
                    if (routePhysicalNetlist(
                            graph, parse, *board, router, netlist,
                            command.clockingMode,
                            family.exploreCompactWindows,
                            &candidateGeometry, &geometrySelection,
                            &geometryCandidates))
                    {
                        if (!routed || betterGeometry(
                                candidateGeometry, bestGeometry))
                        {
                            routed = true;
                            bestGeometry = candidateGeometry;
                        }
                    }
                }
            }
        }
        // Optional physical-feedback seeds change the layer axis itself.
        // Layer-internal barycenters cannot bring the D endpoint back toward
        // the former Q-side cone.  Folding the axis gives that feedback a
        // short outer corridor; transposition also changes physical gate-port
        // accessibility.  Every seed uses the same restored physical netlist
        // and the same routing/mapping/clock checks as the default candidates.
        if (command.feedbackPlacementSeeds)
        {
            std::size_t maximumLayerWidth = 0;
            for (const auto &layer : physicalLayers)
            {
                maximumLayerWidth = std::max(maximumLayerWidth, layer.size());
            }
            const std::size_t halfLayers = (physicalLayers.size() + 1) / 2;
            for (const unsigned int seedSpacing : {2u, 3u, 4u})
            {
                for (int family = 0; family < 3; ++family)
                {
                    graph.nodeIndex_pos.clear();
                    for (std::size_t layer = 0; layer < physicalLayers.size(); ++layer)
                    {
                        const bool secondColumn = family != 0 && layer >= halfLayers;
                        const std::size_t row = secondColumn
                            ? physicalLayers.size() - layer - 1 : layer;
                        for (std::size_t index = 0; index < physicalLayers[layer].size(); ++index)
                        {
                            unsigned int x = 4 + static_cast<unsigned int>(
                                index + (secondColumn ? maximumLayerWidth + 2 : 0)) * seedSpacing;
                            unsigned int y = 4 + static_cast<unsigned int>(row) * seedSpacing;
                            if (family == 0 || family == 2)
                            {
                                std::swap(x, y);
                            }
                            graph.nodeIndex_pos.emplace(physicalLayers[layer][index], position{x, y});
                        }
                    }
                    if (graph.nodeIndex_pos.size() != physicalNodes ||
                        !usePlacementIsCompatible())
                    {
                        continue;
                    }
                    ++geometrySelection.placementCandidates;
                    ++geometrySelection.feedbackPlacementSeedsAttempted;
                    router.setMaxSearchCost(command.routeSearchCost);
                    GeometryMetrics candidateGeometry;
                    if (routePhysicalNetlist(
                            graph, parse, *board, router, netlist,
                            command.clockingMode, true, &candidateGeometry,
                            &geometrySelection, &geometryCandidates))
                    {
                        ++geometrySelection.feedbackPlacementSeedsRouted;
                        if (!routed || betterGeometry(candidateGeometry, bestGeometry))
                        {
                            routed = true;
                            bestGeometry = candidateGeometry;
                        }
                    }
                }
            }
        }
        if (!routed)
        {
            throw std::runtime_error(
                "cyclic placement/routing failed; placements=" +
                std::to_string(geometrySelection.placementCandidates) +
                " fully_routed=" + std::to_string(geometrySelection.routedCandidates) +
                " mapping_valid=" + std::to_string(geometrySelection.drcValidCandidates) +
                " feedback_seeds=" + std::to_string(geometrySelection.feedbackPlacementSeedsAttempted));
        }
        // Close the original route-enumeration pool under seam compaction
        // before adding local-search candidates.  This freezes the legacy
        // compacted pool as an explicit fallback: local candidates cannot
        // consume its compaction seed quota, and no second compaction pass
        // changes the interpretation of the reported budget.
        augmentWithSeamCompaction(
            parse, netlist, command.compactionMaxStates,
            command.clockingMode == ClockingMode::UseFixed
                ? 0
                : command.compactionSeedLimit,
            &geometryCandidates, &geometrySelection);
        // Refine complete physical placements rather than the cut-DAG layer
        // order. Every trial tears down all routes and reroutes the restored
        // PhysicalNetlist. The same state/seed budgets apply to layout-driven
        // and fixed-USE modes when enabled.
        augmentWithLocalPlacementSearch(
            parse, netlist, *board, router, command.clockingMode,
            command.localSearchMaxStates, command.localSearchSeedLimit,
            command.localSearchMaxNodes,
            &geometryCandidates, &geometrySelection);
        std::sort(geometryCandidates.begin(), geometryCandidates.end(),
                  [](const GeometryCandidate &left,
                     const GeometryCandidate &right) {
                      if (betterCandidate(left, right))
                      {
                          return true;
                      }
                      if (betterCandidate(right, left))
                      {
                          return false;
                      }
                      return std::tie(left.nodePositions, left.routes) <
                             std::tie(right.nodePositions, right.routes);
                  });
        geometrySelection.distinctCandidates = geometryCandidates.size();
        geometrySelection.selectedRank = command.geometryRank;
        if (command.geometryRank >= geometryCandidates.size())
        {
            throw std::runtime_error(
                "--geometry-rank " + std::to_string(command.geometryRank) +
                " is unavailable; only " +
                std::to_string(geometryCandidates.size()) +
                " distinct DRC-valid candidates were found");
        }
        const GeometryCandidate &selected = geometryCandidates[command.geometryRank];
        bestGeometry = selected.metrics;
        geometrySelection.selectedCompaction = selected.seamCompaction;
        graph.nodeIndex_pos = selected.nodePositions;
        graph.routes = selected.routes;
        // Routing mutates the shared chessboard for every explored candidate.
        // Restore the exact board snapshot belonging to the selected geometry;
        // otherwise phase assignment and native TikZ export observe the last
        // attempted route instead of the ranked winner.
        board->gridMap = selected.gridCells;
        router.reset();

        const auto geometryStop = SteadyClock::now();
        const MappedPhysicalLayout mappedLayout = buildMappedPhysicalLayout(
            parse, graph.nodeIndex_pos, graph.routes, netlist);
        const MappedFootprintMetrics mappedFootprint =
            mappedFootprintMetrics(mappedLayout.cellSites);
        GridChessboard *fixedClockBoard =
            command.clockingMode == ClockingMode::UseFixed
                ? board.get()
                : nullptr;
        const GlobalClockProblem problem = buildTileClockProblem(
            parse, graph, netlist, command.states, command.iiCandidates,
            command.maxSamePhaseTiles, command.maxDfsNodes,
            command.minimumGateAdvance, command.alignStateOutputs,
            fixedClockBoard);
        const auto mappingPreparationStop = SteadyClock::now();
        writeClockProblemJson(command.clockProblemOutput, problem);
        // Export the deterministic ranked problems from this one geometry
        // search. This changes neither candidate order nor constraints, and
        // avoids rerunning P&R for every external-solver fallback attempt.
        if (command.clockProblemRanks > 0)
        {
            if (command.clockProblemOutput.empty() || !command.deferPhase)
            {
                throw std::runtime_error(
                    "--clock-problem-ranks requires --clock-problem-out and --defer-phase");
            }
            const std::size_t count = std::min(
                command.clockProblemRanks, geometryCandidates.size());
            for (std::size_t rank = 0; rank < count; ++rank)
            {
                graph.nodeIndex_pos = geometryCandidates[rank].nodePositions;
                graph.routes = geometryCandidates[rank].routes;
                const GlobalClockProblem rankedProblem = buildTileClockProblem(
                    parse, graph, netlist, command.states,
                    command.iiCandidates,
                    command.maxSamePhaseTiles, command.maxDfsNodes,
                    command.minimumGateAdvance,
                    command.alignStateOutputs,
                    fixedClockBoard);
                writeClockProblemJson(
                    command.clockProblemOutput + ".rank-" +
                        std::to_string(rank) + ".json", rankedProblem);
            }
            graph.nodeIndex_pos = selected.nodePositions;
            graph.routes = selected.routes;
        }
        if (command.deferPhase)
        {
            if (command.clockProblemOutput.empty())
            {
                throw std::runtime_error("--defer-phase requires --clock-problem-out");
            }
            std::cout << "paper_cyclic_pnr=geometry_ready"
                      << " module=" << parse.get_moduleName()
                      << " clocking="
                      << clockingModeName(command.clockingMode)
                      << " geometry_objective="
                      << geometryObjectiveName(command.geometryObjective)
                      << " nodes=" << graph.nodeIndex_pos.size()
                      << " routes=" << graph.routes.size()
                      << " feedback_routes=" << netlist.feedbackEdges.size()
                      << " geometry_rank=" << command.geometryRank
                      << " geometry_candidates=" << geometryCandidates.size()
                      << " feedback_seeds_attempted="
                      << geometrySelection.feedbackPlacementSeedsAttempted
                      << " feedback_seeds_routed="
                      << geometrySelection.feedbackPlacementSeedsRouted
                      << " local_search_states_attempted="
                      << geometrySelection.localPlacementSearch.statesAttempted
                      << " local_search_routed_states="
                      << geometrySelection.localPlacementSearch.routedStates
                      << " local_search_candidates_added="
                      << geometrySelection.localPlacementSearch.candidatesAdded
                      << " minimum_gate_advance="
                      << command.minimumGateAdvance
                      << " align_state_outputs="
                      << (command.alignStateOutputs ? "true" : "false")
                      << " state_output_alignment_arcs="
                      << problem.timingArcs.size()
                      << " bbox=" << bestGeometry.width << 'x'
                      << bestGeometry.height
                      << " seam_rows_removed="
                      << geometrySelection.selectedCompaction.rowsRemoved
                      << " seam_columns_removed="
                      << geometrySelection.selectedCompaction.columnsRemoved
                      << " seam_optimality_proven="
                      << (geometrySelection.selectedCompaction.optimalityProven
                              ? "true" : "false")
                      << " clock_problem=" << command.clockProblemOutput << '\n';
            return 0;
        }
        GlobalClockSolveStats solveStats;
        std::string phaseBackend;
        GlobalClockSolution solution;
        if (!command.phaseSolutionInput.empty())
        {
            solution = readClockSolution(command.phaseSolutionInput);
            phaseBackend = "external_z3";
        }
        else
        {
            const GlobalClockSolveResult solve = GlobalPhaseSolver(problem).solve();
            solveStats = solve.stats;
            if (solve.status != GlobalClockSolveStatus::Sat ||
                !solve.solution.has_value())
            {
                throw std::runtime_error(
                    std::string("global cyclic phase/epoch solve ") +
                    statusName(solve.status) + ": " + solve.message +
                    " (dfs_nodes=" + std::to_string(solve.stats.dfsNodes) +
                    ", decisions=" + std::to_string(solve.stats.decisions) +
                    ", conflicts=" + std::to_string(solve.stats.conflicts) +
                    ", ii_tried=" +
                    std::to_string(solve.stats.iiCandidatesTried) + ")");
            }
            solution = solve.solution.value();
            phaseBackend = "bounded_reference_dfs";
        }
        std::string validationError;
        if (!GlobalPhaseSolver::validateSolution(
                problem, solution, &validationError))
        {
            throw std::runtime_error(
                "global cyclic phase/epoch validation failed: " + validationError);
        }
        const auto phaseStop = SteadyClock::now();

        const std::size_t maxObservedSamePhaseTileRun =
            measureMaxSamePhaseTileRun(problem, solution);
        if (maxObservedSamePhaseTileRun >
            static_cast<std::size_t>(command.maxSamePhaseTiles))
        {
            throw std::runtime_error(
                "tile phase validation exceeded the configured same-phase run");
        }
        const auto phases = tilePhaseMap(solution);
        for (const auto &phase : phases)
        {
            board->gridMap[phase.first].setPhase(phase.second + 1);
        }
        const std::size_t crossoverSegments = mappedLayout.crossoverSegments;
        const std::size_t mappedCells = mappedLayout.uniqueCells.size();
        const auto mappingStop = SteadyClock::now();
        const auto seconds = [](const auto &start, const auto &stop) {
            return std::chrono::duration<double>(stop - start).count();
        };
        writeLayout(command.output, parse, graph, netlist, phases,
                    solution, command.clockingMode,
                    command.useOffsetX, command.useOffsetY,
                    mappedCells, mappedLayout.cellSites.size(),
                    mappedFootprint,
                    crossoverSegments, command.maxSamePhaseTiles,
                    maxObservedSamePhaseTileRun,
                    command.minimumGateAdvance,
                    command.alignStateOutputs,
                    problem.timingArcs.size(),
                    solveStats, phaseBackend,
                    seconds(totalStart, frontendStop),
                    seconds(frontendStop, geometryStop),
                    seconds(mappingPreparationStop, phaseStop),
                    seconds(geometryStop, mappingPreparationStop) +
                        seconds(phaseStop, mappingStop),
                    seconds(totalStart, mappingStop), geometrySelection);

        if (!command.latexOutput.empty())
        {
            const std::filesystem::path latexPath(command.latexOutput);
            if (!latexPath.parent_path().empty())
            {
                std::filesystem::create_directories(latexPath.parent_path());
            }
            // Keep the repository's established node/route style.  The new
            // flow supplies only the transformed node set, coordinates,
            // closed-loop paths, and solved phases.
            graph.printLaTex(command.latexOutput);
        }

        std::cout << "paper_cyclic_pnr=success"
                  << " module=" << parse.get_moduleName()
                  << " clocking=" << clockingModeName(command.clockingMode)
                  << " geometry_objective="
                  << geometryObjectiveName(command.geometryObjective)
                  << " nodes=" << graph.nodeIndex_pos.size()
                  << " routes=" << graph.routes.size()
                  << " feedback_routes=" << netlist.feedbackEdges.size()
                  << " q_pseudo_nodes=0"
                  << " directed_cycle=true"
                  << " II=" << solution.initiationInterval
                  << " phase_backend=" << phaseBackend
                  << " phase_granularity=tile"
                  << " max_same_phase_tile_run="
                  << maxObservedSamePhaseTileRun
                  << " minimum_gate_advance="
                  << command.minimumGateAdvance
                  << " align_state_outputs="
                  << (command.alignStateOutputs ? "true" : "false")
                  << " state_output_alignment_arcs="
                  << problem.timingArcs.size()
                  << " bbox=" << bestGeometry.width << 'x'
                  << bestGeometry.height
                  << " route_steps=" << bestGeometry.routeSteps
                  << " compact_candidates="
                  << geometryCandidates.size()
                  << " local_search_states_attempted="
                  << geometrySelection.localPlacementSearch.statesAttempted
                  << " local_search_routed_states="
                  << geometrySelection.localPlacementSearch.routedStates
                  << " local_search_candidates_added="
                  << geometrySelection.localPlacementSearch.candidatesAdded
                  << " geometry_rank=" << command.geometryRank
                  << " seam_rows_removed="
                  << geometrySelection.selectedCompaction.rowsRemoved
                  << " seam_columns_removed="
                  << geometrySelection.selectedCompaction.columnsRemoved
                  << " seam_optimality_proven="
                  << (geometrySelection.selectedCompaction.optimalityProven
                          ? "true" : "false")
                  << " mapped_qca_cells=" << mappedLayout.cellSites.size()
                  << " mapped_signal_area_um2="
                  << mappedFootprint.areaSquareMicrometres
                  << " crossover_segments=" << crossoverSegments
                  << " output=" << command.output;
        if (!command.latexOutput.empty())
        {
            std::cout << " tex=" << command.latexOutput;
        }
        std::cout << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "ifcn_paper_cyclic_pnr failed: " << error.what() << '\n';
        return 1;
    }
}
