#include <layout/algorithms/adaptiveGrid.h>
#include <layout/algorithms/genetic.h>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <chrono>
#include <fstream>
#include <iostream>
#include <set>
#include <cmath>
#include <limits>

// Test/benchmark adapter for the same production GA used by the GUI.
// Randomness intentionally follows the production API; successful geometry is
// not deterministic across invocations, and callers must independently validate.
int main(int argc, char** argv) {
    using namespace fcngraph;
    if (argc == 2 && std::string(argv[1]) == "--help") {
        std::cout << "Usage: heuristic_layout_driver USE|RES|2DDWave source.v candidate.json [options]\n"
                     "Production GA: 32 generations, population 64, crossover 0.9, mutation 0.5.\n"
                     "Options: --generations N --population N --grid-width N --grid-height N\n"
                     "         --crossover P --mutation P --stop-after-first\n"
                     "         --auto-grid [--budget SECONDS] (default 60, excludes manual dimensions)\n"
                     "The caller owns the hard timeout and independent validation.\n";
        return 0;
    }
    if (argc < 4) {
        std::cerr << "Expected scheme, Verilog input, and JSON output; use --help.\n";
        return 2;
    }
    try {
    unsigned requestedWidth = 0, requestedHeight = 0;
    AdaptiveGridOptions options;
    options.generations = 32;
    options.population = 64;
    options.crossover = .9;
    options.mutation = .5;
    bool autoGrid = false, budgetSpecified = false;
    for (int index = 4; index < argc; ++index) {
        const std::string option(argv[index]);
        if (option == "--stop-after-first") { options.firstFeasible = true; continue; }
        if (option == "--auto-grid") { autoGrid = true; continue; }
        if (++index >= argc) throw std::invalid_argument("Missing value for " + option);
        const std::string value(argv[index]);
        std::size_t consumed = 0;
        if (option == "--budget") {
            options.budgetSeconds = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(options.budgetSeconds) || options.budgetSeconds <= 0)
                throw std::invalid_argument("Expected a positive finite budget in seconds");
            budgetSpecified = true;
        } else if (option == "--crossover" || option == "--mutation") {
            const double rate = std::stod(value, &consumed);
            if (consumed != value.size() || !std::isfinite(rate) || rate < 0 || rate > 1)
                throw std::invalid_argument("Probability must be in [0,1]: " + option);
            (option == "--crossover" ? options.crossover : options.mutation) = rate;
        } else if (option == "--generations" || option == "--population" ||
                   option == "--grid-width" || option == "--grid-height") {
            const auto number = std::stoull(value, &consumed);
            if (value.empty() || value.front() == '-' || consumed != value.size() || !number ||
                number > static_cast<unsigned>(std::numeric_limits<int>::max()))
                throw std::invalid_argument("Expected a positive integer: " + option);
            if (option == "--generations") options.generations = number;
            else if (option == "--population") options.population = number;
            else if (option == "--grid-width") requestedWidth = number;
            else requestedHeight = number;
        } else throw std::invalid_argument("Unknown option: " + option);
    }
    if (options.population < 2) throw std::invalid_argument("Population must be at least two");
    if (autoGrid && (requestedWidth || requestedHeight))
        throw std::invalid_argument("--auto-grid cannot be combined with --grid-width or --grid-height");
    if (!autoGrid && budgetSpecified) throw std::invalid_argument("--budget requires --auto-grid");
    const std::string scheme = argv[1];
    const auto clock = scheme == "USE" ? CLOCK_SCHEME::USE :
                       scheme == "RES" ? CLOCK_SCHEME::RES : CLOCK_SCHEME::TDD;
    if (scheme != "USE" && scheme != "RES" && scheme != "2DDWave") return 2;
    Parse parse;
    parse.parseVerilog(argv[2], ifcn::verilog::OutputBoundaryMode::Combinational, false);
    parse.optimizeAIOG_DRC(2, 2, 2, 2, 2, 2);
    parse.optimizeBufferNode();
    parse.caculateSameLayerNodeRoutePair();
    const unsigned nodesCount = parse.getEffectiveNodes().size();
    if (!nodesCount || !parse.get_input_num()) throw std::runtime_error("Empty or unsupported circuit");
    std::map<unsigned, unsigned> depths;
    for (const auto node : parse.getEffectiveNodes()) depths[node] = 0;
    for (unsigned iteration = 0; iteration < nodesCount; ++iteration) {
        bool changed = false;
        for (const auto edge : parse.getEffectiveEdges()) {
            const unsigned depth = depths[edge.first] + 1;
            if (depths[edge.second] < depth) { depths[edge.second] = depth; changed = true; }
        }
        if (!changed) break;
    }
    unsigned maxDepth = 0; for (const auto& node : depths) maxDepth = std::max(maxDepth, node.second);
    const unsigned inputsCount = parse.get_input_num();
    AdaptiveGridResult layout;
    using Clock = std::chrono::steady_clock;
    double seconds;
    if (autoGrid) {
        const auto start = Clock::now();
        layout = searchAdaptiveGrid(parse, clock, options);
        seconds = std::chrono::duration<double>(Clock::now() - start).count();
    } else {
        const unsigned targetSide = std::max(unsigned(std::ceil(std::sqrt(4.0 * nodesCount))), inputsCount + maxDepth + 4);
        const unsigned side = std::max(8u, ((targetSide + 3) / 4) * 4);
        layout.width = requestedWidth ? requestedWidth : side;
        layout.height = requestedHeight ? requestedHeight : side;
        if (!isGeneticGridSizeAllowed(layout.width, layout.height))
            throw std::invalid_argument("GA grid exceeds the limit of " +
                                        std::to_string(maxGeneticGridTiles) + " tiles");
        layout.attempts = 1;
        GridChessboard board(clock, {0, 0}, {layout.width, layout.height});
        auto router = Astar::forGeneticLayout(board);
        GeneticAlgorithm algorithm(parse, board, router, options.generations, options.population,
                                   options.crossover, options.mutation);
        struct FirstLegalLayout {};
        algorithm.setFitnessCallback([&](double fitness) {
            std::cerr << "Legal incumbent " << ++layout.improvements << ", fitness=" << fitness << '\n';
            // Manual mode retains the benchmark's generation-level early exit.
            if (options.firstFeasible) throw FirstLegalLayout{};
        });
        const auto start = Clock::now();
        try { layout.valid = algorithm.gaRun(); }
        catch (const FirstLegalLayout&) { layout.valid = !algorithm.best_individuals.empty(); }
        seconds = std::chrono::duration<double>(Clock::now() - start).count();
        if (layout.valid) {
            const auto& best = algorithm.best_individuals.back();
            layout.nodes = best.nodeindex_pos;
            layout.routes = best.routes;
            layout.metrics = best.metrics;
            layout.crossings = algorithm.getCrossPos().size();
            layout.fitness = best.getfitness();
        }
    }
    const bool success = layout.valid;
    QJsonObject result{{"schema", "ifcn.heuristic_runtime.v1"}, {"scheme", QString::fromStdString(scheme)},
        {"routed", success}, {"native_layout_valid", success}, {"run_time_s", seconds},
        {"grid_width", int(layout.width)}, {"grid_height", int(layout.height)},
        {"auto_grid", autoGrid}, {"attempts", int(layout.attempts)}, {"timed_out", layout.timedOut},
        {"offset_x", int(layout.offsetX)}, {"offset_y", int(layout.offsetY)},
        {"parsed_nodes", int(nodesCount)}, {"topological_depth", int(maxDepth)}, {"parsed_inputs", int(inputsCount)},
        {"preserve_majority", false}, {"generations", int(options.generations)}, {"population", int(options.population)},
        {"crossover_rate", options.crossover}, {"mutation_rate", options.mutation},
        {"legal_incumbents", int(layout.improvements)}, {"stop_after_first", options.firstFeasible},
        {"randomness", "Production std::random_device initialization; no deterministic seed API"}};
    if (autoGrid) result["budget_seconds"] = options.budgetSeconds;
    if (success) {
        // Phase lookup reads the periodic template directly, so export needs
        // no per-tile occupancy or routing data from a second full board.
        GridChessboard board(clock, {0, 0}, {1, 1});
        board.setPatternOffset(layout.offsetX, layout.offsetY);
        QJsonArray jsonNodes, jsonRoutes, jsonEdges, jsonLayers, jsonCells;
        std::set<position> used;
        for (const auto& node : layout.nodes) {
            const auto type = parse.getNodeType(node.first);
            jsonNodes.append(QJsonObject{{"id", int(node.first)}, {"name", QString::fromStdString(parse.getNodeName(node.first))},
                {"type", QString::fromStdString(type)}, {"is_input", type == "input"},
                {"is_output", parse.getOutputNodesIndex().count(node.first) != 0},
                {"x", int(node.second.first)}, {"y", int(node.second.second)}});
            used.insert(node.second);
        }
        for (const auto& route : layout.routes) {
            QJsonArray path;
            for (const auto& point : route.second) { path.append(QJsonArray{int(point.first), int(point.second)}); used.insert(point); }
            jsonRoutes.append(QJsonObject{{"source", int(route.first.first)}, {"target", int(route.first.second)}, {"path", path}});
        }
        for (const auto& edge : parse.getEffectiveEdges()) jsonEdges.append(QJsonArray{int(edge.first), int(edge.second)});
        for (const auto& layer : parse.getlayerNodeDivVec()) {
            QJsonArray value;
            for (const auto node : layer) value.append(node);
            jsonLayers.append(value);
        }
        unsigned minX = layout.width, minY = layout.height;
        for (const auto& point : used) {
            minX = std::min(minX, point.first);
            minY = std::min(minY, point.second);
            jsonCells.append(QJsonObject{{"x", int(point.first)}, {"y", int(point.second)},
                {"phase", int(board.getCoorPos_Phase(point.first, point.second))}});
        }
        result["nodes"] = jsonNodes; result["routes"] = jsonRoutes; result["edges"] = jsonEdges;
        result["layers"] = jsonLayers; result["cells"] = jsonCells;
        result["fitness"] = double(layout.fitness);
        result["used_min_x"] = int(minX); result["used_min_y"] = int(minY);
        result["used_width"] = qint64(layout.metrics.width); result["used_height"] = qint64(layout.metrics.height);
        result["used_area"] = qint64(layout.metrics.area);
        result["occupied_tiles"] = qint64(layout.metrics.occupiedTiles);
        result["physical_cells"] = qint64(layout.metrics.physicalCells);
        result["crossings"] = qint64(layout.crossings);
        result["route_length"] = qint64(layout.metrics.routeLength);
    }
    std::ofstream output(argv[3]);
    if (!output) throw std::runtime_error("Cannot open candidate output");
    output << QJsonDocument(result).toJson().constData();
    if (!output) throw std::runtime_error("Cannot write candidate output");
    std::cout << QJsonDocument(result).toJson(QJsonDocument::Compact).constData() << '\n';
    return success ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "Heuristic layout failed: " << error.what() << '\n';
        return 2;
    }
}
