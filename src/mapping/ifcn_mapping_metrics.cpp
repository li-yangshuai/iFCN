#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include <mapping/mapping.h>
#include <mapping/io/ifcnTilePhases.h>
#include <mapping/io/ifcnMappingMetadata.h>

namespace {

using fcngraph::Mapping;
using fcngraph::MappingMode;
using fcngraph::IfcnMappingModeResolver;
using fcngraph::position;

using NodeInfo = fcngraph::IfcnObservationNode;

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::cerr << "usage: ifcn_mapping_metrics <layout.ifcn> "
                     "[--no-io-contraction] [--timing]\n";
        return 2;
    }

    bool contractIoPorts = true;
    bool printTiming = false;
    for (int index = 2; index < argc; ++index) {
        const std::string option(argv[index]);
        if (option == "--no-io-contraction") {
            contractIoPorts = false;
        } else if (option == "--timing") {
            printTiming = true;
        } else {
            std::cerr << "unknown option: " << option << '\n';
            return 2;
        }
    }

    std::ifstream input(argv[1]);
    if (!input) {
        std::cerr << "cannot open " << argv[1] << "\n";
        return 3;
    }

    try {
    std::map<int, NodeInfo> nodes;
    std::map<std::pair<int, int>, std::vector<position>> routes;
    std::map<std::pair<int, int>, unsigned int> iterationDistances;
    std::set<std::pair<int, int>> routesWithExplicitDistance;
    std::optional<unsigned int> pendingIterationDistance;
    IfcnMappingModeResolver mappingModeResolver;
    std::string line;
    std::string section;
    fcngraph::IfcnLargeWaveMetadata largeWave;
    std::map<position, int> phases;
    fcngraph::IfcnTilePhases tilePhases(phases);
    std::map<std::tuple<unsigned, unsigned, int>, int> physicalPhases;
    bool exactPhysicalTrace = false;
    fcngraph::IfcnPrimaryOutputMetadata primaryOutputs;

    const std::regex mappingModePattern(
        R"(^\s*#\s*mapping\s+mode\s*:\s*(.*?)\s*$)",
        std::regex::icase);
    const std::regex mappingModeKeyPattern(
        R"(^\s*#\s*mapping\s+mode\b.*$)", std::regex::icase);
    const std::regex flowPattern(
        R"(^\s*#\s*flow\s*:\s*(.*?)\s*$)", std::regex::icase);
    const std::regex iterationDistancePattern(
        R"(^\s*#\s*iteration(?:_|\s+)distance\s*(?:=|:)\s*(\d+)\s*$)",
        std::regex::icase);
    const std::regex iterationDistanceKeyPattern(
        R"(^\s*#\s*iteration(?:_|\s+)distance\b.*$)",
        std::regex::icase);

    const auto rejectDanglingDistance = [&]() {
        if (pendingIterationDistance.has_value()) {
            throw std::runtime_error(
                "iteration_distance is not followed by a route in the paths section");
        }
    };

    while (fcngraph::readIfcnLine(input, line)) {
        largeWave.observeLine(line, section);
        if (largeWave.enabled && tilePhases.readHeader(line)) continue;
        if (largeWave.enabled && (tilePhases.readPhysical(line, section, largeWave, physicalPhases) ||
                                  tilePhases.toggle(line, section))) {
            rejectDanglingDistance();
            continue;
        }
        if (tilePhases.readTrace(line, exactPhysicalTrace)) continue;
        if (primaryOutputs.observeLine(line)) {
            if (!section.empty())
                throw std::runtime_error("IFCN primary output declaration must precede data sections");
            continue;
        }
        std::smatch metadataMatch;
        if (std::regex_match(line, metadataMatch, mappingModePattern)) {
            mappingModeResolver.observeModeValue(metadataMatch[1].str());
            continue;
        }
        if (std::regex_match(line, mappingModeKeyPattern)) {
            throw std::runtime_error("malformed IFCN mapping mode declaration");
        }
        if (std::regex_match(line, metadataMatch, flowPattern)) {
            mappingModeResolver.observeFlowValue(metadataMatch[1].str());
            continue;
        }
        if (std::regex_match(line, iterationDistanceKeyPattern)) {
            if (section != "paths") {
                throw std::runtime_error(
                    "iteration_distance is only valid inside the paths section");
            }
            if (!std::regex_match(line, metadataMatch, iterationDistancePattern)) {
                throw std::runtime_error("malformed IFCN iteration_distance declaration");
            }
            if (pendingIterationDistance.has_value()) {
                throw std::runtime_error(
                    "duplicate iteration_distance before one route");
            }
            const unsigned long long parsedDistance =
                std::stoull(metadataMatch[1].str());
            if (parsedDistance > std::numeric_limits<unsigned int>::max()) {
                throw std::runtime_error("IFCN iteration_distance is out of range");
            }
            pendingIterationDistance = static_cast<unsigned int>(parsedDistance);
            continue;
        }
        if (line.rfind("#nodes info", 0) == 0) {
            rejectDanglingDistance();
            section = (section == "nodes") ? "" : "nodes";
            continue;
        }
        if (line.rfind("#paths info", 0) == 0) {
            rejectDanglingDistance();
            section = (section == "paths") ? "" : "paths";
            continue;
        }

        if (line.front() == '#') continue;
        if (section == "phase") {
            tilePhases.readLine(line, largeWave);
        } else if (section == "nodes") {
            auto [id, node] = fcngraph::IfcnGeometryLine(line).node();
            if (!nodes.emplace(id, std::move(node)).second)
                throw std::runtime_error("duplicate IFCN node " + std::to_string(id));
        } else if (section == "paths") {
            std::vector<position> path;
            const auto routeKey = fcngraph::IfcnGeometryLine(line).route(
                [&](position tile) { path.push_back(tile); });
            if (routes.find(routeKey) != routes.end()) {
                throw std::runtime_error(
                    "duplicate IFCN route " + std::to_string(routeKey.first) +
                    "->" + std::to_string(routeKey.second));
            }
            const unsigned int iterationDistance =
                pendingIterationDistance.value_or(0);
            routes.emplace(routeKey, std::move(path));
            iterationDistances.emplace(routeKey, iterationDistance);
            mappingModeResolver.observeIterationDistance(iterationDistance);
            if (pendingIterationDistance.has_value()) {
                routesWithExplicitDistance.insert(routeKey);
            }
            pendingIterationDistance.reset();
        }
    }
    rejectDanglingDistance();
    largeWave.finish(section);
    if (largeWave.enabled) {
        tilePhases.finish(section, largeWave);
        if (exactPhysicalTrace && physicalPhases.empty())
            throw std::runtime_error("layer_aware_xyz physical phase trace requires a physical phase map");
        tilePhases.validate(nodes, routes, largeWave, true, false);
    }

    const fcngraph::IfcnMappingModeResolution modeResolution =
        mappingModeResolver.resolve();
    const MappingMode mappingMode = modeResolution.mode;
    if (modeResolution.explicitMode &&
        mappingMode == MappingMode::Sequential &&
        routesWithExplicitDistance.size() != routes.size()) {
        throw std::runtime_error(
            "sequential IFCN requires iteration_distance before every route");
    }

    Mapping mapping;
    std::vector<std::vector<position>> routePaths;
    std::vector<unsigned int> routeIterationDistances;
    routePaths.reserve(routes.size());
    routeIterationDistances.reserve(routes.size());
    auto nodeLinks = fcngraph::ifcnNodeLinks(nodes, routes, largeWave, primaryOutputs);
    for (auto &route : routes) {
        routePaths.push_back(std::move(route.second));
        routeIterationDistances.push_back(iterationDistances.at(route.first));
    }

    mapping.node_mapping(nodeLinks, mappingMode);
    const auto report = [&](std::size_t cellCount, std::size_t crossCount, double ioContractionSeconds) {
        if (cellCount == 0) throw std::runtime_error("IFCN layout mapped to zero cells");
        std::cout << cellCount << ' ' << crossCount;
        if (printTiming) {
            std::cout << ' ' << std::fixed << std::setprecision(9) << ioContractionSeconds;
        }
        std::cout << '\n';
        return 0;
    };
    if (largeWave.enabled && physicalPhases.empty() && !contractIoPorts && mappingMode == MappingMode::Combinational) {
        if (const auto metrics = mapping.singleBendMetrics(routePaths))
            return report(metrics->cells, metrics->crossings, 0.0);
    }
    mapping.mapRoutes(routePaths, mappingMode, routeIterationDistances);
    std::string crossoverError;
    if (!mapping.validate_crossovers(&crossoverError)) {
        std::cerr << "invalid crossover mapping: " << crossoverError << '\n';
        return 4;
    }
    // A cell count is not a valid result when routes disconnect or different
    // sources share a physical site, including in combinational mode.
    std::size_t cellCount;
    double ioContractionSeconds = 0.0;
    const auto &crossCellsByPath = mapping.crossline_list;
    std::size_t crossCount = 0;
    for (const auto &route : crossCellsByPath) crossCount += route.second.size();
    if (!contractIoPorts && physicalPhases.empty()) {
        cellCount = mapping.physicalCellCount(routePaths, mappingMode);
    } else {
        auto physicalSites = mapping.physicalCellSites(routePaths, mappingMode);
        // Explicit physical maps refer to the sites before optional I/O contraction.
        if (!physicalPhases.empty()) {
            for (const auto &site : physicalSites)
                if (!physicalPhases.count({site.xy.first, site.xy.second, site.layer}))
                    throw std::runtime_error("IFCN physical phase map is missing mapped cell");
            if (exactPhysicalTrace && physicalPhases.size() != physicalSites.size())
                throw std::runtime_error("layer_aware_xyz physical phase trace contains extra site");
        }
        if (!contractIoPorts) return report(physicalSites.size(), crossCount, 0.0);
        auto routeCellsByPath = mapping.deviatemapping_list;
        const auto contractionStart = std::chrono::steady_clock::now();
        mapping.contract_io_ports(nodeLinks, routeCellsByPath);
        const auto contractionEnd = std::chrono::steady_clock::now();
        ioContractionSeconds =
            std::chrono::duration<double>(contractionEnd - contractionStart).count();
        const auto &nodeCellsByType = mapping.nodecell_list;
        // Count the same retained layer sites as the QCA exporter.
        std::set<position> retained;
        for (const auto &bucket : nodeCellsByType) {
            retained.insert(bucket.second.begin(), bucket.second.end());
        }
        for (const auto &routes : {routeCellsByPath, crossCellsByPath}) {
            for (const auto &route : routes) {
                for (const auto &segment : route.second) {
                    retained.insert(segment.begin(), segment.end());
                }
            }
        }
        for (auto site = physicalSites.begin(); site != physicalSites.end();) {
            if (retained.count(site->xy) == 0) site = physicalSites.erase(site);
            else ++site;
        }
        cellCount = physicalSites.size();
    }
    return report(cellCount, crossCount, ioContractionSeconds);
    } catch (const std::exception &error) {
        std::cerr << "invalid IFCN mapping input: " << error.what() << '\n';
        return 5;
    }
}
