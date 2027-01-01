#include "VerilogHandler.h"
#include "LayoutPaths.h"
#include "large2ddwave/WaveProcess.h"
#include "FixedClock.h"
#include "SequentialLayout.h"
#include "ui/widgets/LayoutDialog.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/DesignFile.h"
#include <QFileDialog>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QMessageBox>
#include <QPainter>
#include <QTextStream>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QMetaObject>
#include <QPointer>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThread>
#include <layout/algorithms/fixedPhaseCodec.h>
#include <layout/algorithms/adaptiveGrid.h>
#include <layout/algorithms/irregularLayout.h>
#include <layout/algorithms/multiAgentLayout.h>
#include <algorithm>
#include <cstddef>
#include <QElapsedTimer>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <tuple>
#include <unordered_set>

namespace {
using LayoutBounds = fcngraph::GraphDrawBounds;

struct HeuristicLayoutRequest {
    QString filePath;
    std::string file;
    QString clockSchemeStr;
    fcngraph::CLOCK_SCHEME scheme = fcngraph::CLOCK_SCHEME::USE;
    int width = 0;
    int height = 0;
    bool automaticGrid = true;
    fcngraph::AdaptiveGridOptions limits;
};

struct HeuristicLayoutResult {
    bool success = false;
    QString error;
    QString statusMessage;
    fcngraph::Parse parse;
    std::map<unsigned int, fcngraph::position> nodePositions;
    std::map<std::pair<unsigned int, unsigned int>, std::vector<fcngraph::position>> routes;
    std::map<fcngraph::position, int> posPhase;
    fcngraph::position patternOffset{};
    LayoutBounds usedBounds;
    int inputNum = 0;
    int gateNum = 0;
    int outputNum = 0;
    int wireNum = 0;
    QMap<QString, QString> gridMetadata;
    double elapsedSeconds = 0.0;
};

using HeuristicProgressCallback = std::function<void(const QString &, int, int)>;

std::optional<LayoutBounds> calculateUsedLayoutBounds(
    const std::map<unsigned int, fcngraph::position> &nodePositions,
    const std::map<std::pair<unsigned int, unsigned int>, std::vector<fcngraph::position>> &routes)
{
    bool hasCoord = false;
    unsigned int minX = std::numeric_limits<unsigned int>::max();
    unsigned int minY = std::numeric_limits<unsigned int>::max();
    unsigned int maxX = 0;
    unsigned int maxY = 0;

    auto includeCoord = [&](const fcngraph::position &pos) {
        hasCoord = true;
        minX = std::min(minX, pos.first);
        minY = std::min(minY, pos.second);
        maxX = std::max(maxX, pos.first);
        maxY = std::max(maxY, pos.second);
    };

    for (const auto &entry : nodePositions) {
        includeCoord(entry.second);
    }
    for (const auto &route : routes) {
        for (const fcngraph::position &pos : route.second) {
            includeCoord(pos);
        }
    }

    if (!hasCoord) {
        return std::nullopt;
    }

    LayoutBounds bounds;
    bounds.minX = static_cast<int>(minX);
    bounds.maxX = static_cast<int>(maxX);
    bounds.minY = static_cast<int>(minY);
    bounds.maxY = static_cast<int>(maxY);
    bounds.width = bounds.maxX - bounds.minX + 1;
    bounds.height = bounds.maxY - bounds.minY + 1;
    bounds.area = bounds.width * bounds.height;
    return bounds;
}

using GateRouteKey = std::pair<unsigned int, unsigned int>;

struct GateLevelIfcnLayout {
    std::map<unsigned int, fcngraph::position> nodePositions;
    std::map<GateRouteKey, std::vector<fcngraph::position>> routes;
    std::map<unsigned int, QString> nodeNames;
    std::map<unsigned int, QString> nodeTypes;
    int restoredHiddenNotNodes = 0;
    int skippedHiddenNotRoutes = 0;
};

QString safeParseNodeName(fcngraph::Parse &parse, unsigned int nodeIndex)
{
    QString name;
    try {
        name = QString::fromStdString(parse.getNodeName(static_cast<int>(nodeIndex))).trimmed();
    } catch (...) {
        name.clear();
    }
    if (name.isEmpty()) {
        try {
            name = QString::fromStdString(parse.getVertexName(static_cast<int>(nodeIndex))).trimmed();
        } catch (...) {
            name.clear();
        }
    }
    return name.isEmpty() ? QStringLiteral("node_%1").arg(nodeIndex) : name;
}

QString safeParseNodeType(fcngraph::Parse &parse, unsigned int nodeIndex, const QString &fallbackType)
{
    QString type;
    try {
        type = QString::fromStdString(parse.getNodeType(static_cast<int>(nodeIndex))).trimmed();
    } catch (...) {
        type.clear();
    }
    return type.isEmpty() ? fallbackType : type;
}

QString layoutCoordText(const fcngraph::position &pos)
{
    // Qt uses a downward-positive Y axis, while TikZ uses an upward-positive
    // Y axis. Convert exactly once at the exporter boundary. Nodes, routes,
    // and phase cells all use this helper, so their coordinates stay aligned.
    const int drawY = -static_cast<int>(pos.second);
    return QStringLiteral("(%1,%2)").arg(pos.first).arg(drawY);
}

int layoutPhaseValue(int rawPhase, int phaseCount)
{
    const int cycle = phaseCount > 0 ? std::min(phaseCount, 4) : 4;
    int phase = rawPhase % cycle;
    if (phase < 0) {
        phase += cycle;
    }
    return std::clamp(phase, 0, 3);
}

std::optional<std::size_t> findRoutePositionIndex(
    const std::vector<fcngraph::position> &path,
    const fcngraph::position &pos)
{
    const auto it = std::find(path.begin(), path.end(), pos);
    if (it == path.end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(std::distance(path.begin(), it));
}

bool isInteriorRouteIndex(const std::vector<fcngraph::position> &path, std::size_t index)
{
    return index > 0 && index + 1 < path.size();
}

std::optional<std::size_t> chooseInteriorRouteIndex(
    const std::vector<fcngraph::position> &path,
    const std::set<fcngraph::position> &occupiedPositions)
{
    for (std::size_t index = 1; index + 1 < path.size(); ++index) {
        if (occupiedPositions.find(path[index]) == occupiedPositions.end()) {
            return index;
        }
    }
    return std::nullopt;
}

std::optional<fcngraph::position> chooseSharedInteriorPosition(
    const std::vector<std::vector<fcngraph::position>> &paths,
    const std::set<fcngraph::position> &occupiedPositions)
{
    if (paths.empty() || paths.front().size() < 3) {
        return std::nullopt;
    }

    std::size_t commonCount = paths.front().size();
    for (const auto &path : paths) {
        commonCount = std::min(commonCount, path.size());
    }

    std::size_t index = 0;
    while (index < commonCount) {
        const fcngraph::position &candidate = paths.front()[index];
        bool allSame = true;
        for (const auto &path : paths) {
            if (path[index] != candidate) {
                allSame = false;
                break;
            }
        }
        if (!allSame) {
            break;
        }
        ++index;
    }
    commonCount = index;

    for (std::size_t reverse = commonCount; reverse > 1; --reverse) {
        const std::size_t candidateIndex = reverse - 1;
        bool interiorForAll = true;
        for (const auto &path : paths) {
            if (!isInteriorRouteIndex(path, candidateIndex)) {
                interiorForAll = false;
                break;
            }
        }
        const fcngraph::position &candidate = paths.front()[candidateIndex];
        if (interiorForAll && occupiedPositions.find(candidate) == occupiedPositions.end()) {
            return candidate;
        }
    }
    return std::nullopt;
}

bool splitRouteAtPosition(
    GateLevelIfcnLayout &layout,
    const GateRouteKey &originalKey,
    unsigned int notNodeIndex,
    const fcngraph::position &notPosition)
{
    auto routeIt = layout.routes.find(originalKey);
    if (routeIt == layout.routes.end()) {
        return false;
    }

    const auto splitIndex = findRoutePositionIndex(routeIt->second, notPosition);
    if (!splitIndex.has_value() || !isInteriorRouteIndex(routeIt->second, splitIndex.value())) {
        return false;
    }

    std::vector<fcngraph::position> inputPath;
    std::vector<fcngraph::position> outputPath;
    inputPath.insert(inputPath.end(),
                     routeIt->second.begin(),
                     routeIt->second.begin() + static_cast<std::ptrdiff_t>(splitIndex.value()) + 1);
    outputPath.insert(outputPath.end(),
                      routeIt->second.begin() + static_cast<std::ptrdiff_t>(splitIndex.value()),
                      routeIt->second.end());

    layout.routes.erase(routeIt);
    const GateRouteKey inputKey = {originalKey.first, notNodeIndex};
    if (layout.routes.find(inputKey) == layout.routes.end()) {
        layout.routes[inputKey] = std::move(inputPath);
    }
    layout.routes[{notNodeIndex, originalKey.second}] = std::move(outputPath);
    return true;
}

GateLevelIfcnLayout restoreHiddenNotNodesForIfcn(
    fcngraph::Parse &parse,
    const std::map<unsigned int, fcngraph::position> &nodePositions,
    const std::map<GateRouteKey, std::vector<fcngraph::position>> &routes)
{
    GateLevelIfcnLayout layout;
    layout.nodePositions = nodePositions;
    layout.routes = routes;

    std::set<fcngraph::position> occupiedPositions;
    unsigned int maxNodeIndex = 0;
    for (const auto &entry : layout.nodePositions) {
        maxNodeIndex = std::max(maxNodeIndex, entry.first);
        occupiedPositions.insert(entry.second);
        layout.nodeNames[entry.first] = safeParseNodeName(parse, entry.first);
        layout.nodeTypes[entry.first] = safeParseNodeType(parse, entry.first, QStringLiteral("unknown"));
    }
    for (const auto &entry : parse.hide_not_place_pair) {
        maxNodeIndex = std::max(maxNodeIndex, entry.first);
    }
    unsigned int nextSyntheticIndex = maxNodeIndex + 1;

    auto allocateNotNode = [&](unsigned int preferredIndex,
                               const fcngraph::position &position,
                               const QString &baseName) {
        unsigned int nodeIndex = preferredIndex;
        if (layout.nodePositions.find(nodeIndex) != layout.nodePositions.end()) {
            while (layout.nodePositions.find(nextSyntheticIndex) != layout.nodePositions.end()) {
                ++nextSyntheticIndex;
            }
            nodeIndex = nextSyntheticIndex++;
        }

        layout.nodePositions[nodeIndex] = position;
        layout.nodeNames[nodeIndex] = nodeIndex == preferredIndex
            ? baseName
            : QStringLiteral("%1_copy_%2").arg(baseName).arg(nodeIndex);
        layout.nodeTypes[nodeIndex] = QStringLiteral("not");
        occupiedPositions.insert(position);
        ++layout.restoredHiddenNotNodes;
        return nodeIndex;
    };

    std::map<unsigned int, std::vector<GateRouteKey>> hiddenNotRoutes;
    for (const auto &entry : parse.hide_not_place_pair) {
        hiddenNotRoutes[entry.first].push_back(entry.second);
    }

    for (const auto &group : hiddenNotRoutes) {
        const unsigned int hiddenNotIndex = group.first;
        const QString notName = safeParseNodeName(parse, hiddenNotIndex);

        std::vector<std::pair<GateRouteKey, std::vector<fcngraph::position>>> availableRoutes;
        availableRoutes.reserve(group.second.size());
        for (const GateRouteKey &routeKey : group.second) {
            const auto routeIt = layout.routes.find(routeKey);
            if (routeIt == layout.routes.end() || routeIt->second.size() < 3) {
                ++layout.skippedHiddenNotRoutes;
                continue;
            }
            availableRoutes.push_back({routeKey, routeIt->second});
        }
        if (availableRoutes.empty()) {
            continue;
        }

        std::optional<fcngraph::position> sharedPosition;
        if (availableRoutes.size() > 1) {
            std::vector<std::vector<fcngraph::position>> paths;
            paths.reserve(availableRoutes.size());
            for (const auto &route : availableRoutes) {
                paths.push_back(route.second);
            }
            sharedPosition = chooseSharedInteriorPosition(paths, occupiedPositions);
        }

        if (sharedPosition.has_value()) {
            const unsigned int notNodeIndex = allocateNotNode(hiddenNotIndex, sharedPosition.value(), notName);
            bool restoredAnyRoute = false;
            for (const auto &route : availableRoutes) {
                if (splitRouteAtPosition(layout, route.first, notNodeIndex, sharedPosition.value())) {
                    restoredAnyRoute = true;
                } else {
                    ++layout.skippedHiddenNotRoutes;
                }
            }
            if (!restoredAnyRoute) {
                layout.nodePositions.erase(notNodeIndex);
                layout.nodeNames.erase(notNodeIndex);
                layout.nodeTypes.erase(notNodeIndex);
                occupiedPositions.erase(sharedPosition.value());
                --layout.restoredHiddenNotNodes;
            }
            continue;
        }

        bool firstRestoredRoute = true;
        for (const auto &route : availableRoutes) {
            const auto splitIndex = chooseInteriorRouteIndex(route.second, occupiedPositions);
            if (!splitIndex.has_value()) {
                ++layout.skippedHiddenNotRoutes;
                continue;
            }
            const fcngraph::position notPosition = route.second[splitIndex.value()];
            const unsigned int preferredIndex = firstRestoredRoute ? hiddenNotIndex : nextSyntheticIndex;
            const unsigned int notNodeIndex = allocateNotNode(preferredIndex, notPosition, notName);
            firstRestoredRoute = false;
            if (!splitRouteAtPosition(layout, route.first, notNodeIndex, notPosition)) {
                layout.nodePositions.erase(notNodeIndex);
                layout.nodeNames.erase(notNodeIndex);
                layout.nodeTypes.erase(notNodeIndex);
                occupiedPositions.erase(notPosition);
                --layout.restoredHiddenNotNodes;
                ++layout.skippedHiddenNotRoutes;
            }
        }
    }

    return layout;
}

std::map<fcngraph::position, int> buildClockPhaseMapForBounds(
    fcngraph::GridChessboard &grid,
    const LayoutBounds &bounds)
{
    std::map<fcngraph::position, int> phaseMap;
    if (bounds.width <= 0 || bounds.height <= 0 || bounds.minX < 0 || bounds.minY < 0) {
        return phaseMap;
    }

    for (unsigned long long y = static_cast<unsigned int>(bounds.minY);
         y <= static_cast<unsigned int>(bounds.maxY);
         ++y) {
        for (unsigned long long x = static_cast<unsigned int>(bounds.minX);
             x <= static_cast<unsigned int>(bounds.maxX);
             ++x) {
            const auto ux = static_cast<unsigned int>(x);
            const auto uy = static_cast<unsigned int>(y);
            int phase = static_cast<int>(grid.getCoorPos_Phase(ux, uy)) - 1;
            phase = std::max(0, std::min(3, phase));
            phaseMap[{ux, uy}] = phase;
        }
    }
    return phaseMap;
}

HeuristicLayoutResult runHeuristicLayoutSearch(
    const HeuristicLayoutRequest &request,
    const HeuristicProgressCallback &progress)
{
    HeuristicLayoutResult result;

    if (progress) {
        progress(QObject::tr("Parsing Verilog netlist"), 1, 7);
    }

    fcngraph::Parse parse;
    parse.parseVerilog(request.file, ifcn::verilog::OutputBoundaryMode::Combinational, false);

    if (parse.get_input_num() == 0 || parse.get_output_num() == 0
        || parse.getm_numVertices() < 2 || parse.getm_numEdges() == 0) {
        result.error = QObject::tr("Heuristic P&R requires a nonempty scalar combinational netlist with primary inputs, outputs, and supported Boolean assignments.");
        return result;
    }
    if ((!request.automaticGrid && (request.width <= 0 || request.height <= 0))
        || !request.limits.generations || request.limits.population < 2) {
        result.error = QObject::tr("Heuristic P&R requires positive grid dimensions and generations, and a population of at least two.");
        return result;
    }

    result.inputNum = static_cast<int>(parse.get_input_num());
    result.gateNum = static_cast<int>(parse.getm_numVertices()) - result.inputNum;
    result.outputNum = static_cast<int>(parse.get_output_num());
    result.wireNum = static_cast<int>(parse.getm_numEdges()) - result.outputNum;

    if (progress) {
        progress(QObject::tr("Optimizing circuit graph"), 2, 7);
    }

    parse.prepareQcaFanout();
    parse.optimizeBufferNode();
    // Keep NOT gates explicit for heuristic layouts. Hiding them can collapse
    // a NOT edge to a two-point route, leaving no legal grid point to restore.
    parse.caculateSameLayerNodeRoutePair();

    if (parse.getEffectiveNodes().size() < 2 || parse.getEffectiveEdges().empty()) {
        result.error = QObject::tr("Heuristic P&R parsed no connected gate-level circuit to place and route.");
        return result;
    }

    if (!request.automaticGrid && !fcngraph::isGeneticGridSizeAllowed(request.width, request.height)) {
        result.error = QObject::tr("The grid exceeds the limit of %1 positions. Reduce its dimensions or use automatic sizing.")
            .arg(fcngraph::maxGeneticGridTiles);
        return result;
    }
    const auto availablePositions = static_cast<uint64_t>(request.width)
        * static_cast<uint64_t>(request.height);
    if (!request.automaticGrid && parse.getEffectiveNodes().size() >= availablePositions) {
        result.error = QObject::tr("Heuristic P&R requires more grid positions than circuit nodes so placement and mutation have free space.");
        return result;
    }

    QElapsedTimer timer;
    timer.start();
    fcngraph::position size{unsigned(request.width), unsigned(request.height)};
    fcngraph::position offset{};
    unsigned attempts = 1;
    bool timedOut = false;
    if (request.automaticGrid) {
        auto best = fcngraph::searchAdaptiveGrid(parse, request.scheme, request.limits,
            [&](unsigned trial, fcngraph::position grid, fcngraph::position shift, std::uint64_t area) {
                if (!progress) return;
                QString detail = QObject::tr("%1 · Trial %2 · %3 × %4 · Offset (%5, %6)")
                    .arg(request.clockSchemeStr).arg(trial).arg(grid.first).arg(grid.second)
                    .arg(shift.first).arg(shift.second);
                if (area) detail += QObject::tr(" · Best area %1").arg(area);
                progress(detail, -1, 0);
            });
        if (!best.valid) {
            result.error = best.timedOut
                ? QObject::tr("Time limit reached after %1 trials. Increase the search budget or try another clock scheme.").arg(best.attempts)
                : QObject::tr("No valid %1 layout found in %2 trials. Try a larger population or another clock scheme.")
                      .arg(request.clockSchemeStr).arg(best.attempts);
            return result;
        }
        size = {best.width, best.height};
        offset = {best.offsetX, best.offsetY};
        attempts = best.attempts;
        timedOut = best.timedOut;
        result.nodePositions = std::move(best.nodes);
        result.routes = std::move(best.routes);
    } else {
        if (progress) progress(QObject::tr("Running genetic placement and routing"), -1, 0);
        fcngraph::GridChessboard board(request.scheme, {0, 0}, size);
        auto astar = fcngraph::Astar::forGeneticLayout(board);
        fcngraph::GeneticAlgorithm ga(parse, board, astar, request.limits.generations,
                                      request.limits.population, request.limits.crossover, request.limits.mutation);
        int routedCandidates = 0;
        ga.setFitnessCallback([&](double fitness) {
            if (progress) progress(QObject::tr("Routed candidate %1 · Fitness %2")
                                       .arg(++routedCandidates).arg(fitness, 0, 'f', 3), -1, 0);
        });
        if (!ga.gaRun()) {
            result.error = QObject::tr("No valid layout found on the %1 × %2 grid. Try automatic sizing.")
                               .arg(size.first).arg(size.second);
            return result;
        }
        result.nodePositions = ga.getNodePos();
        result.routes = ga.getRoutes();
    }
    result.elapsedSeconds = timer.elapsed() / 1000.0;

    if (progress) {
        progress(QObject::tr("Cropping clock area to used layout bounds"), 5, 7);
    }

    const auto usedBounds = calculateUsedLayoutBounds(result.nodePositions, result.routes);
    if (!usedBounds.has_value()) {
        result.error = QObject::tr("Heuristic P&R generated no used layout coordinates for .ifcn export.");
        return result;
    }
    result.usedBounds = usedBounds.value();
    // Use the exact translation searched by the router, before normalizing coordinates.
    fcngraph::GridChessboard grid(request.scheme, {0, 0}, {4, 4});
    grid.setPatternOffset(offset.first, offset.second);
    result.posPhase = buildClockPhaseMapForBounds(grid, result.usedBounds);
    result.patternOffset = offset;
    result.gridMetadata = {
        {"grid mode", request.automaticGrid ? "Automatic" : "Manual"},
        {"search grid", QString("%1 x %2").arg(size.first).arg(size.second)},
        {"grid trials", QString::number(attempts)}
    };
    result.statusMessage = QObject::tr("%1 · Search grid %2 × %3 · Used %4 × %5 · Offset (%6, %7) · %8 trials · %9 s")
        .arg(request.clockSchemeStr).arg(size.first).arg(size.second)
        .arg(result.usedBounds.width).arg(result.usedBounds.height).arg(offset.first).arg(offset.second)
        .arg(attempts).arg(result.elapsedSeconds, 0, 'f', 3);
    if (timedOut) result.statusMessage += QObject::tr(" · Best valid layout at time limit");

    result.parse = parse;
    result.success = true;
    return result;
}


bool sceneCoordinates(const fcngraph::position &cellPos, int &xCoord, int &yCoord)
{
    constexpr unsigned int kPitch = 20;
    constexpr unsigned int kOrigin = 200;
    constexpr unsigned int kMaxCellCoord =
        (static_cast<unsigned int>(std::numeric_limits<int>::max()) - kOrigin) / kPitch;

    if (cellPos.first > kMaxCellCoord || cellPos.second > kMaxCellCoord) {
        return false;
    }

    xCoord = static_cast<int>(cellPos.first * kPitch + kOrigin);
    yCoord = static_cast<int>(cellPos.second * kPitch + kOrigin);
    return true;
}

QString projectSourceDir()
{
#ifdef IFCN_PROJECT_SOURCE_DIR
    return QString::fromUtf8(IFCN_PROJECT_SOURCE_DIR);
#else
    return QString();
#endif
}

bool hasNormalGraphDrawScript(const QString &rootPath)
{
    if (rootPath.isEmpty()) {
        return false;
    }
    return QFileInfo(QDir(rootPath).filePath("src/algorithm/main/test_normal_graph_draw.py")).isFile();
}

QString bundledLayoutRoot()
{
    const QString sourceDir = projectSourceDir();
    if (sourceDir.isEmpty()) {
        return QString();
    }
    return QDir(sourceDir).filePath("src/layout/backend");
}

QString findLayoutRoot()
{
    const QString envRoot = QString::fromLocal8Bit(qgetenv("IFCN_LAYOUT_ROOT"));
    if (hasNormalGraphDrawScript(envRoot)) {
        return QDir(envRoot).absolutePath();
    }

    const QString root = bundledLayoutRoot();
    return hasNormalGraphDrawScript(root) ? QDir(root).absolutePath() : QString();
}

QString findLayoutPython(const QString &rootPath)
{
    const QString envPython = QString::fromLocal8Bit(qgetenv("IFCN_LAYOUT_PYTHON"));
    if (!envPython.isEmpty()) {
        return envPython;
    }

    const QStringList candidates = {
        QDir(QCoreApplication::applicationDirPath()).filePath("venv/bin/python"),
        QDir(QCoreApplication::applicationDirPath()).filePath("venv/Scripts/python.exe"),
        QDir(rootPath).filePath("myenv/bin/python"),
        QStandardPaths::findExecutable("python3"),
        QStandardPaths::findExecutable("python")
    };

    for (const QString &candidate : candidates) {
        if (!candidate.isEmpty() && QFileInfo(candidate).isExecutable()) {
            return candidate;
        }
    }
    return QStringLiteral("python3");
}

QString pythonPathSeparator()
{
#ifdef Q_OS_WIN
    return QStringLiteral(";");
#else
    return QStringLiteral(":");
#endif
}

void prependPythonPath(QProcessEnvironment &environment, const QString &path)
{
    if (path.isEmpty()) {
        return;
    }

    const QString existing = environment.value(QStringLiteral("PYTHONPATH"));
    environment.insert(QStringLiteral("PYTHONPATH"),
                       existing.isEmpty() ? path : path + pythonPathSeparator() + existing);
}

QString layoutOutputStem(const QFileInfo &sourceInfo, fcngraph::Parse &parse)
{
    return sourceInfo.completeBaseName().isEmpty()
        ? QString::fromStdString(parse.get_moduleName())
        : sourceInfo.completeBaseName();
}

QString layoutOutputDirPath(const QFileInfo &sourceInfo,
                            const QString &outputStem,
                            const QString &dirSuffix)
{
    const QString suffix = dirSuffix.trimmed();
    const QDir baseDir = layoutOutputBase(sourceInfo);
    return suffix.isEmpty()
        ? baseDir.absolutePath()
        : baseDir.filePath(outputStem + suffix);
}

QString processTail(const QString &text, int maxChars = 6000)
{
    if (text.size() <= maxChars) {
        return text.trimmed();
    }
    return text.right(maxChars).trimmed();
}

QString findIfcnMetricsExecutable()
{
    const QString envPath = QString::fromLocal8Bit(qgetenv("IFCN_MAPPING_METRICS_EXE"));
    if (!envPath.isEmpty() && QFileInfo(envPath).isExecutable()) {
        return envPath;
    }

    const QString sourceDir = projectSourceDir();
    if (sourceDir.isEmpty()) {
        return QString();
    }

    const QStringList candidates = {
        QDir(QCoreApplication::applicationDirPath()).filePath("ifcn_mapping_metrics"),
        QDir(sourceDir).filePath("build/ifcn_mapping_metrics"),
        QDir(sourceDir).filePath("build/src/ifcn_mapping_metrics")
    };
    for (const QString &candidate : candidates) {
        if (QFileInfo(candidate).isExecutable()) {
            return candidate;
        }
    }
    return QString();
}
}

VerilogHandler::VerilogHandler(MainWindow *parent)
    : QObject(parent), mainWindow(parent)
{
    if (parent) {
        connect(parent, &MainWindow::designEdited, this, &VerilogHandler::clearWaveChoices);
        connect(parent, &MainWindow::savedname, this, &VerilogHandler::clearWaveChoices);
    }
}

void VerilogHandler::runLayout(const QString &filePath, const LayoutOptions &options)
{
    if (filePath.isEmpty() || graphSearch || heuristicLayoutRunning || sequentialLayoutRunning
        || largeWaveRunning) return;
    emit layoutInputReady(filePath, false);
    switch (options.method) {
    case LayoutMethod::RegisterCut:
    case LayoutMethod::CyclicFeedback: {
        auto *job = new SequentialLayout(this);
        sequentialLayoutRunning = true;
        connect(job, &SequentialLayout::cutNetlistReady, this,
                [this](const QString &path) { emit layoutInputReady(path, true); });
        connect(job, &SequentialLayout::progress, this, [this](const QString &detail) {
            emit operationProgress(detail, -1, 0);
        });
        connect(job, &SequentialLayout::failed, this, [this, job](const QString &error) {
            job->deleteLater();
            sequentialLayoutRunning = false;
            emit operationFailed(error);
        });
        connect(job, &SequentialLayout::finished, this, [this, job](const QString &path) {
            job->deleteLater();
            emit operationProgress(tr("Mapping sequential layout"), -1, 0);
            const bool mapped = mainWindow->mapIfcnFile(path, false);
            sequentialLayoutRunning = false;
            if (mapped) emit operationFinished(tr("Sequential layout loaded: %1").arg(path));
            else emit operationFailed(tr("Cannot map the sequential layout in %1").arg(path));
        });
        emit operationStarted(LayoutMethods::title(options.method), tr("Reading %1").arg(QFileInfo(filePath).fileName()));
        job->start(filePath, options);
        break;
    }
    case LayoutMethod::Fixed2DDWave:
        runNormalGraphDrawLayoutForFile(filePath, options);
        break;
    case LayoutMethod::Large2DDWave:
        runLarge2DDWave(filePath, QStringLiteral("initial"));
        break;
    case LayoutMethod::Heuristic:
        runHeuristicLayoutForFile(filePath, options);
        break;
    case LayoutMethod::Irregular:
    case LayoutMethod::MultiAgent:
        runGraphRender(filePath, options);
        break;
    }
}

bool VerilogHandler::configureFixedClockProcess(QProcess &process)
{
    const QString rootPath = findLayoutRoot();
    if (rootPath.isEmpty()) return false;
    process.setProgram(findLayoutPython(rootPath));
    process.setWorkingDirectory(rootPath);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    prependPythonPath(environment, QDir(rootPath).filePath("src/algorithm"));
    // Check the staged result once in the backend. The GUI must not rewrite
    // a validated file or launch a second mapping process on its event loop.
    const QString metrics = findIfcnMetricsExecutable();
    if (!metrics.isEmpty()) environment.insert(QStringLiteral("IFCN_MAPPING_METRICS_EXE"), metrics);
    if (environment.value(QStringLiteral("IFCN_GRAPHVIZ_TIMEOUT")).isEmpty()) {
        environment.insert(QStringLiteral("IFCN_GRAPHVIZ_TIMEOUT"), QStringLiteral("60"));
    }
    if (environment.value(QStringLiteral("IFCN_SIFT_TIMEOUT")).isEmpty()) {
        environment.insert(QStringLiteral("IFCN_SIFT_TIMEOUT"), QStringLiteral("20"));
    }
    if (environment.value(QStringLiteral("IFCN_SIFT_EVALUATIONS")).isEmpty()) {
        environment.insert(QStringLiteral("IFCN_SIFT_EVALUATIONS"), QStringLiteral("200000"));
    }
    // Custom CMake builds keep the extension next to the GUI.
    const QString bindings = QCoreApplication::applicationDirPath() + QStringLiteral("/python/lib");
    if (!environment.contains("IFCN_LAYOUT_BINDINGS_DIR") && QDir(bindings).exists())
        environment.insert("IFCN_LAYOUT_BINDINGS_DIR", bindings);
    if (!environment.contains("MPLCONFIGDIR"))
        environment.insert("MPLCONFIGDIR", QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                                           + QStringLiteral("/matplotlib"));
    environment.insert(QStringLiteral("PYTHONDONTWRITEBYTECODE"), QStringLiteral("1"));
    environment.insert(QStringLiteral("MPLBACKEND"), QStringLiteral("Agg"));
    process.setProcessEnvironment(environment);

    return true;
}

namespace {
// Keep the cache key identical to the suffix used by the backend.
QString waveVariant(QString goal, int slack, const QString &device)
{
    if (!VerilogHandler::waveDeviceSelectable(goal)) return goal;
    if (goal == "balance" && slack > 0) goal += "_" + QString::number(slack);
    if (device != "cpu") goal += "_" + device;
    return goal;
}

QByteArray waveFingerprint(const QString &path)
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) return {};
    return hash.result();
}

// Different runs of the same layout have different elapsed times. Bind a
// second digest to the exact bytes covered by the report, omitting only the
// two timing values in the header. Never normalize nodes, routes or phases.
QByteArray waveLayoutFingerprint(const QString &path, const QByteArray &expected)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash full(QCryptographicHash::Sha256), layout(QCryptographicHash::Sha256);
    static const QRegularExpression timing(
        QStringLiteral(R"(^(#(?:mapping and export time|run time): )[0-9]+\.[0-9]{6} s *\r?\n$)"));
    while (!file.atEnd()) {
        const auto line = file.readLine(64 * 1024);
        if (line.isEmpty()) return {};
        full.addData(line);
        const auto match = timing.match(QString::fromLatin1(line));
        layout.addData(match.hasMatch() ? match.captured(1).toLatin1() : line);
        if (line.startsWith("#nodes info")) break;
    }
    while (!file.atEnd()) {
        const auto block = file.read(1024 * 1024);
        if (block.isEmpty()) return {};
        full.addData(block);
        layout.addData(block);
    }
    return full.result() == expected ? layout.result() : QByteArray{};
}

QJsonObject waveReport(const QString &layout)
{
    const QFileInfo file(layout);
    const auto stem = file.completeBaseName();
    QFile report(file.dir().filePath(stem + "_summary.json"));
    // The publisher removes the old report first and installs the new
    // one last. Only wait in the loader thread and only during this gap.
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (report.open(QIODevice::ReadOnly))
            return QJsonDocument::fromJson(report.readAll()).object();
        if (!file.dir().exists("." + stem + ".txn")) break;
        QThread::msleep(5);
    }
    return {};
}
}

void VerilogHandler::cancelLarge2DDWave()
{
    // A closed document can outlive its window, e.g. in a multi-window session.
    if (!largeWaveRunning) return;
    largeWaveRunning = false;
    if (waveProcess) {
        waveProcess->cancel();
        waveProcess->deleteLater();
        waveProcess = nullptr;
    }
    if (waveLoader) {
        waveLoader->requestInterruption();
        waveLoader = nullptr;
    }
    emit operationFailed(tr("Layout canceled."));
}

void VerilogHandler::clearWaveChoices()
{
    ++designRevision;
    if (wave.current.isEmpty()) return;
    wave = {};
    emit waveChoicesChanged();
}

bool VerilogHandler::hasWaveLayout(const QString &goal, int areaSlack, const QString &device) const
{
    const auto it = wave.results.constFind(waveVariant(goal, areaSlack, device));
    return it != wave.results.cend() && !it->path.isEmpty() && QFileInfo(it->path).isFile();
}

QString VerilogHandler::waveDeviceNote() const
{
    return wave.results.value(waveVariant(wave.current, wave.areaSlack, wave.requestedDevice)).note;
}

QString VerilogHandler::waveComparison() const
{
    if (wave.current.isEmpty()) return {};
    const auto base = wave.results.value(QStringLiteral("initial"));
    const auto now = wave.results.value(waveVariant(wave.current, wave.areaSlack, wave.requestedDevice));
    if (wave.current == "initial")
        return tr("CPU · %1 tiles · %2 crossings").arg(base.area).arg(base.crossings);
    const auto change = [](const QString &title, int before, int after) {
        auto line = QStringLiteral("%1  %2 → %3").arg(title).arg(before).arg(after);
        if (before && after != before) {
            const double delta = 100.0 * (after - before) / before;
            line += QStringLiteral("  (%1%2%)").arg(delta > 0 ? QStringLiteral("+") : QString())
                                               .arg(delta, 0, 'f', 1);
        }
        return line;
    };
    const QString device = now.device == "gpu"
        ? tr("GPU evaluated %1 candidates").arg(now.gpuCandidates)
        : tr("CPU evaluation");
    QStringList lines{device};
    if (wave.current == "balance") lines << tr("Balanced (cap +%1%) vs. initial").arg(wave.areaSlack);
    if (wave.current == "sa") lines << tr("Three-stage SA vs. initial");
    lines << change(tr("Area (tiles)"), base.area, now.area)
          << change(tr("Crossings"), base.crossings, now.crossings);
    return lines.join(QLatin1Char('\n'));
}

void VerilogHandler::selectWaveGoal(const QString &goal, int areaSlack, const QString &device)
{
    if (goal != "initial" && goal != "sa" && !waveDeviceSelectable(goal)) return;
    if (areaSlack < 0 || areaSlack > 100 || (goal != "balance" && areaSlack != 0)) return;
    if (device != "auto" && device != "cpu" && device != "gpu") return;
    const auto variant = waveVariant(goal, areaSlack, device);
    if (wave.current.isEmpty() || variant == waveVariant(wave.current, wave.areaSlack, wave.requestedDevice)
        || graphSearch || largeWaveRunning || heuristicLayoutRunning || sequentialLayoutRunning) return;
    if (hasWaveLayout(goal, areaSlack, device)) {
        if (waveFingerprint(wave.source) != wave.fingerprint) {
            emit operationFailed(tr("The input file changed or is missing. Run Place & Route again."));
            return;
        }
        auto session = wave;
        session.current = goal;
        session.requestedDevice = device;
        if (goal == "balance") session.areaSlack = areaSlack;
        largeWaveRunning = true;
        emit operationStarted(LayoutMethods::title(LayoutMethod::Large2DDWave), tr("Loading saved layout"));
        showWaveResult(std::move(session));
    } else {
        runLarge2DDWave(wave.source, goal, areaSlack, device, true);
    }
}

void VerilogHandler::showWaveResult(WaveSession session, std::shared_ptr<QTemporaryDir> scratch)
{
    if (!largeWaveRunning) return;
    const bool fromCache = !scratch;
    const auto revision = designRevision;
    const auto key = waveVariant(session.current, session.areaSlack, session.requestedDevice);
    const auto result = session.results.value(key);
    if (session.results.size() > 1)
        emit layoutInputReady(session.source, false);

    // Reading and validating long routes can take seconds. No worker may
    // modify the live canvas or hold a raw pointer to its window.
    struct Pending {
        GateLevelMapping mapping;
        WaveResult verified;
        QString error;
        QElapsedTimer elapsed;
    };
    auto pending = std::make_shared<Pending>();
    auto *worker = QThread::create([pending, result, session, scratch, gui = thread()] {
        pending->elapsed.start();
        // Concurrent runs can replace the public path before the event loop
        // sees completion. Load this run's bytes and remember the public path.
        const auto input = scratch ? scratch->filePath("result/layout.ifcn") : result.path;
        auto &verified = pending->verified;
        const auto verify = [&](const QJsonObject &saved) {
            verified = result;
            if (scratch) {
                verified.layoutFingerprint = waveLayoutFingerprint(input, result.fingerprint);
                return;
            }
            if (result.layoutFingerprint.isEmpty()) return;
            // A second window may have published the same solution. Its
            // report alone is insufficient to authorize a replacement.
            const QFileInfo file(result.path);
            const auto id = saved.value("run_id").toString();
            const auto digest = QByteArray::fromHex(saved.value("ifcn_sha256").toString().toLatin1());
            const auto requested = waveDeviceSelectable(session.current) ? session.requestedDevice : QStringLiteral("cpu");
            if (!id.isEmpty() && id != result.runId && digest.size() == 32
                && saved.value("algorithm") == "2ddwave_lgd_large"
                && saved.value("layout_legal").toBool() && saved.value("input_sync_ok").toBool()
                && saved.value("area").toInt(-1) == result.area
                && saved.value("crossings").toInt(-1) == result.crossings
                && saved.value("source_sha256").toString().toLatin1() == session.fingerprint.toHex()
                && QFileInfo(saved.value("benchmark").toString()) == QFileInfo(session.source)
                && QFileInfo(saved.value("ifcn").toString()) == file
                && saved.value("objective") == session.current && saved.value("requested_device") == requested
                && saved.value("device") == result.device
                && (session.current != "balance" || saved.value("area_slack_pct").toInt(-1) == session.areaSlack)
                && (digest == result.fingerprint || waveLayoutFingerprint(input, digest) == result.layoutFingerprint)) {
                verified.fingerprint = digest;
                verified.runId = id;
            }
        };
        auto saved = scratch ? QJsonObject{} : waveReport(input);
        for (int attempt = 0; ; ++attempt) {
            verify(saved);
            if (pending->mapping.prepareFile(input, verified.fingerprint)) {
                pending->mapping.currentMappingFilePath = result.path;
                break;
            }
            // Another publication may have replaced the file between
            // reading the report and opening the layout. Retry only for
            // a changed report, before parsing any data into the candidate.
            if (!scratch && attempt < 2 && pending->mapping.currentMappingFilePath.isEmpty()) {
                const auto latest = waveReport(input);
                if (!latest.isEmpty() && latest != saved) {
                    saved = latest;
                    continue;
                }
            }
            pending->error = pending->mapping.preparationError();
            break;
        }
        pending->mapping.moveToThread(gui);
    });
    waveLoader = worker;
    pending->mapping.moveToThread(worker);
    connect(this, &QObject::destroyed, worker, &QThread::requestInterruption);
    connect(qApp, &QCoreApplication::aboutToQuit, worker, [worker] {
        worker->requestInterruption();
        worker->wait();
    });
    connect(worker, &QThread::finished, this, [this, worker, pending, session = std::move(session),
                                             path = result.path, revision, key, fromCache]() mutable {
        if (waveLoader != worker) return; // Canceled, possibly with another load already started.
        waveLoader = nullptr;
        if (revision != designRevision || waveFingerprint(session.source) != session.fingerprint) {
            pending->error = tr("The design changed while loading. Run Place & Route again.");
        } else if (fromCache && !pending->error.isEmpty()) {
            // Keep baseline scores for comparison, but never offer an
            // unreadable or substituted file as a valid solution again.
            wave.results[key].path.clear();
            pending->error = tr("The saved layout could not be verified. Select this goal again to rebuild it.");
        }
        if (!pending->error.isEmpty()) {
            largeWaveRunning = false;
            emit operationFailed(pending->error);
            return;
        }
        auto &candidate = pending->mapping;
        candidate.metadata.insert("load time", QString::number(pending->elapsed.elapsed() / 1000., 'f', 3) + " s");
        const bool mapped = mainWindow->mapIfcnFile(path, false, &candidate);
        largeWaveRunning = false;
        const auto method = LayoutMethods::title(LayoutMethod::Large2DDWave);
        if (!mapped) {
            emit operationFailed(tr("%1 cell mapping failed for %2.").arg(method, path));
            return;
        }
        // Loading a mapping clears the previous choices through savedname.
        // Attach the verified session once the new canvas is installed.
        session.results[key] = pending->verified;
        wave = std::move(session);
        emit waveChoicesChanged();
        emit operationFinished(tr("%1 layout loaded from %2").arg(method, QDir::toNativeSeparators(path)));
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

void VerilogHandler::runLarge2DDWave(const QString &filePath, const QString &goal, int areaSlack,
                                    const QString &devicePreference, bool reuseSession)
{
    // Initial layouts and three-stage SA always run on the CPU. Keep the
    // preferred device for the other goals when switching or reopening layouts.
    const auto device = waveDeviceSelectable(goal) ? devicePreference : QStringLiteral("cpu");
    const auto method = LayoutMethods::title(LayoutMethod::Large2DDWave);
    const QFileInfo source(filePath);
    // Match the backend naming rule. Keep ordinary .v paths stable while
    // distinguishing top.v, top.sv and top.sv.v in the same directory.
    const auto base = source.completeBaseName();
    const bool stripV = source.suffix() == "v" && !base.isEmpty()
                     && !base.endsWith(".v", Qt::CaseInsensitive)
                     && !base.endsWith(".sv", Qt::CaseInsensitive);
    const auto dirName = (stripV ? base : source.fileName()) + QStringLiteral("_large_2ddwave");
    const auto stem = dirName + "_" + waveVariant(goal, areaSlack, device);
    QDir output(layoutOutputBase(source).filePath(dirName));
    const auto fingerprint = waveFingerprint(filePath);
    if (fingerprint.isEmpty() || (reuseSession && fingerprint != wave.fingerprint)) {
        emit operationFailed(tr("The input file changed or is missing. Run Place & Route again."));
        return;
    }
    const auto revision = designRevision;
    if (!ensureLayoutDirectory(output, source)) {
        emit operationFailed(tr("Cannot create layout directory %1.").arg(output.absolutePath()));
        return;
    }
    auto *process = new ifcn::large2ddwave::WaveProcess(output, this);
    if (!process->scratch->isValid()) {
        process->deleteLater();
        emit operationFailed(tr("Cannot create a temporary layout directory in %1.").arg(output.absolutePath()));
        return;
    }
    if (!configureFixedClockProcess(*process)) {
        process->deleteLater();
        emit operationFailed(tr("%1 backend not found. Check IFCN_LAYOUT_ROOT.").arg(method));
        return;
    }
    // The optimizer may run for minutes. Let the event loop service the
    // workspace and tray without polling or recursively processing events.
    QStringList args{"-u", "src/algorithm/main/large_2ddwave.py", "--benchmark", source.absoluteFilePath(),
                     "--output-dir", output.absolutePath(), "--objective", goal,
                     "--gui-work", process->scratch->path(),
                     "--source-sha256", QString::fromLatin1(fingerprint.toHex())};
    if (goal == "balance") args << "--area-slack" << QString::number(areaSlack);
    if (waveDeviceSelectable(goal)) args << "--device" << device;
    process->setArguments(args);
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process, goal] {
        while (process->canReadLine()) {
            const auto line = process->readLine().trimmed();
            if (line == "IFCN_STAGE optimize" && goal == "sa")
                emit operationProgress(tr("Running three-stage simulated annealing on the CPU"), -1, 0);
            else if (line == "IFCN_STAGE optimize")
                emit operationProgress(goal == "initial" ? tr("Building initial layout")
                                                         : tr("Optimizing track order and crossings"), -1, 0);
            else if (line == "IFCN_STAGE validate")
                emit operationProgress(tr("Checking routes and clock timing"), -1, 0);
            else if (line == "IFCN_STAGE map")
                emit operationProgress(tr("Mapping the validated 2DDWave layout"), -1, 0);
        }
    });
    connect(process, &QProcess::errorOccurred, this, [this, process, method](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        waveProcess = nullptr;
        largeWaveRunning = false;
        process->deleteLater();
        emit operationFailed(tr("Cannot start the %1 Python backend with %2.")
                                 .arg(method, QDir::toNativeSeparators(process->program())));
    });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, output, stem, method, goal, areaSlack, device, devicePreference, source, fingerprint, revision, reuseSession](int code, QProcess::ExitStatus status) {
        waveProcess = nullptr;
        process->deleteLater();
        if (status != QProcess::NormalExit || code != 0) {
            largeWaveRunning = false;
            const auto message = processTail(QString::fromLocal8Bit(process->readAllStandardError()));
            emit operationFailed(tr("%1 failed with exit code %2.%3%4")
                                 .arg(method).arg(code).arg(message.isEmpty() ? QString() : QStringLiteral("\n"))
                                 .arg(message));
            return;
        }
        const auto scratch = process->scratch;
        QFile report(scratch->filePath("result/summary.json"));
        QJsonObject result;
        if (report.open(QIODevice::ReadOnly))
            result = QJsonDocument::fromJson(report.readAll()).object();
        const auto path = output.filePath(stem + QStringLiteral(".ifcn"));
        const auto digest = QByteArray::fromHex(result.value("ifcn_sha256").toString().toLatin1());
        if (result.value("run_id").toString() != QFileInfo(scratch->path()).fileName()
            || result.value("source_sha256").toString().toLatin1() != fingerprint.toHex()
            || digest.size() != 32) {
            largeWaveRunning = false;
            emit operationFailed(tr("The result does not match this run or its input. Run Place & Route again."));
            return;
        }
        const int area = result.value("area").toInt();
        const auto actual = result.value("device").toString();
        const int candidates = result.value("gpu_candidates").toInt(-1);
        if (result.value("requested_device").toString() != device ||
            (device != "auto" && actual != device) ||
            !((actual == "cpu" && candidates == 0) || (actual == "gpu" && candidates > 0))) {
            largeWaveRunning = false;
            emit operationFailed(tr("Cannot verify the requested device in %1.").arg(report.fileName()));
            return;
        }
        const int reference = result.value("reference_area").toInt();
        const qint64 limit = qint64(reference) * (100 + areaSlack) / 100;
        const bool invalidBudget = goal == "balance" &&
            (result.value("area_slack_pct").toInt(-1) != areaSlack || reference <= 0 ||
             result.value("area_cap").toInt() != limit || area > limit ||
             (wave.referenceArea && reference != wave.referenceArea));
        const QFileInfo published(result.value("ifcn").toString());
        if (invalidBudget || result.value("algorithm") != QStringLiteral("2ddwave_lgd_large")
            || !result.value("layout_legal").toBool() || !result.value("input_sync_ok").toBool()
            || result.value("objective").toString() != goal || result.value("checks").toArray().size() < 18
            || result.value("area").toInt() <= 0 || result.value("crossings").toInt(-1) < 0
            || QFileInfo(result.value("benchmark").toString()) != source
            || published.fileName() != QFileInfo(path).fileName() || published.absoluteDir() != output) {
            largeWaveRunning = false;
            emit operationFailed(tr("%1 found no legal layout. Check routing and clock conflicts in %2.")
                                 .arg(method, report.fileName()));
            return;
        }
        if (revision != designRevision || fingerprint != waveFingerprint(source.absoluteFilePath())) {
            largeWaveRunning = false;
            emit operationFailed(tr("The design changed. The new layout was saved to %1 without replacing the canvas.")
                                     .arg(QDir::toNativeSeparators(path)));
            return;
        }
        auto session = reuseSession ? wave : WaveSession{};
        session.source = source.absoluteFilePath();
        session.fingerprint = fingerprint;
        session.current = goal;
        session.requestedDevice = devicePreference;
        if (goal == "balance") {
            session.areaSlack = areaSlack;
            session.referenceArea = reference;
        } else if (goal == "area" && actual == "cpu") {
            // Every backend uses the CPU area winner as its reference.
            session.referenceArea = area;
        }
        QString note = result.value("device_note").toString();
        if (actual == "gpu") {
            QStringList details;
            const auto name = result.value("gpu_name").toString();
            if (!name.isEmpty()) details << name;
            if (result.value("gpu_improved").isBool())
                details << (result.value("gpu_improved").toBool()
                    ? tr("GPU refinement improved the CPU result.")
                    : tr("GPU refinement retained the CPU result."));
            note = details.join(QLatin1Char('\n'));
        }
        session.results.insert(waveVariant(goal, areaSlack, device),
                               {path, digest, area, result.value("crossings").toInt(),
                                actual, note, candidates, result.value("run_id").toString(), {}});
        emit operationProgress(tr("Loading and checking layout"), -1, 0);
        showWaveResult(std::move(session), scratch);
    });
    waveProcess = process;
    largeWaveRunning = true;
    emit operationStarted(method, tr("Planning %1 on synchronized 2DDWave tracks").arg(source.fileName()));
    if (waveProcess == process) process->start();
}

void VerilogHandler::runNormalGraphDrawLayoutForFile(const QString &filePath,
                                                      const LayoutOptions &options)
{
    const QString method = LayoutMethods::title(options.method);
    QProcess process;
    if (!configureFixedClockProcess(process)) {
        emit operationFailed(tr("%1 backend not found. Check IFCN_LAYOUT_ROOT.").arg(method));
        return;
    }
    const QString rootPath = process.workingDirectory();
    const QFileInfo sourceInfo(filePath);
    const QDir sourceDir = layoutOutputBase(sourceInfo);
    const QString outputStem = sourceInfo.completeBaseName() + QStringLiteral("_normal_graph_draw");
    const QString outputDirPath = sourceDir.filePath(outputStem);
    if (!QDir().mkpath(outputDirPath)) {
        emit operationFailed(tr("Cannot create the %1 output directory at %2.")
                                 .arg(method, QDir::toNativeSeparators(outputDirPath)));
        return;
    }

    const QString scriptPath = QDir(rootPath).filePath("src/algorithm/main/test_normal_graph_draw.py");
    QStringList arguments;
    arguments << scriptPath
              << QStringLiteral("--benchmark") << filePath
              << QStringLiteral("--output-dir") << outputDirPath;
    if (!options.generateVisualizations) {
        arguments << QStringLiteral("--skip-figures");
    }
    if (!options.generateLatex) arguments << QStringLiteral("--skip-latex");
    if (!options.generateStageSnapshots) {
        arguments << QStringLiteral("--skip-stage-snapshots");
    }

    emit operationStarted(method, tr("Routing %1 on the four-phase template").arg(sourceInfo.fileName()));
    process.setArguments(arguments);
    QCoreApplication::processEvents();

    QString combinedOutput;
    auto drainOutput = [&]() {
        const QString stdOut = QString::fromLocal8Bit(process.readAllStandardOutput());
        const QString stdErr = QString::fromLocal8Bit(process.readAllStandardError());
        if (!stdOut.isEmpty()) {
            combinedOutput += stdOut;
        }
        if (!stdErr.isEmpty()) {
            combinedOutput += stdErr;
        }
        if (combinedOutput.size() > 20000) {
            combinedOutput = combinedOutput.right(12000);
        }
        QCoreApplication::processEvents();
    };

    process.start();
    if (!process.waitForStarted(5000)) {
        emit operationFailed(tr("Cannot start the %1 Python backend with %2.")
                                 .arg(method, QDir::toNativeSeparators(process.program())));
        return;
    }

    while (process.state() != QProcess::NotRunning) {
        process.waitForReadyRead(250);
        drainOutput();
    }
    drainOutput();

    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        const QString detail = processTail(combinedOutput);
        emit operationFailed(tr("%1 failed with exit code %2.%3%4")
                                 .arg(method)
                                 .arg(process.exitCode())
                                 .arg(detail.isEmpty() ? QString() : QStringLiteral("\n"))
                                 .arg(detail));
        return;
    }

    // An illegal route still exits normally. Its summary deliberately has no
    // IFCN, while a previous successful run may have left one in this folder.
    const QDir outputDir(outputDirPath);
    QFile summary(outputDir.filePath(outputStem + QStringLiteral("_summary.json")));
    if (!summary.open(QIODevice::ReadOnly)) {
        emit operationFailed(tr("%1 did not produce a readable summary in %2.").arg(method, outputDirPath));
        return;
    }
    const auto result = QJsonDocument::fromJson(summary.readAll()).object();
    const QString ifcnPath = result.value("ifcn").toString();
    const bool usable = result.value("layout_legal").toBool() && result.value("input_sync_ok").toBool()
        && !result.value("max_compaction").toBool();
    if (!usable || !QFileInfo(ifcnPath).isFile()) {
        emit operationFailed(tr("%1 found no legal layout. Check routing and clock conflicts in %2.")
                             .arg(method, summary.fileName()));
        return;
    }
    if (!mainWindow->mapIfcnFile(ifcnPath, false)) {
        emit operationFailed(tr("%1 cell mapping failed for %2.").arg(method, ifcnPath));
        return;
    }
    emit operationFinished(tr("%1 layout loaded from %2")
                           .arg(method, QDir::toNativeSeparators(ifcnPath)));
}

void VerilogHandler::runHeuristicLayoutForFile(const QString &filePath, const LayoutOptions &options)
{
    HeuristicLayoutRequest request;
    request.filePath = filePath;
    request.file = filePath.toStdString();
    request.width = options.width;
    request.height = options.height;
    if (options.generations <= 0 || options.population < 2) {
        emit operationFailed(tr("Check the generation count and population size."));
        return;
    }
    request.automaticGrid = options.automaticGrid;
    request.limits.generations = options.generations;
    request.limits.population = options.population;
    request.limits.budgetSeconds = options.gridBudgetSeconds;
    request.limits.firstFeasible = options.firstFeasible;
    const auto scheme = FixedClock::scheme(options.clockScheme);
    if (!scheme) {
        emit operationFailed(tr("Unsupported clock scheme %1").arg(options.clockScheme));
        return;
    }
    request.scheme = *scheme;
    request.clockSchemeStr = FixedClock::name(*scheme);

    heuristicLayoutRunning = true;
    emit operationStarted(tr("Heuristic placement and routing"),
                          tr("Preparing heuristic layout for %1")
                              .arg(QDir::toNativeSeparators(filePath)));
    QCoreApplication::processEvents();

    auto requestPtr = std::make_shared<HeuristicLayoutRequest>(std::move(request));
    QPointer<VerilogHandler> self(this);
    auto postProgress = [self](const QString &detail, int value, int maximum) {
        if (self.isNull()) {
            return;
        }
        QMetaObject::invokeMethod(self, [self, detail, value, maximum]() {
            if (!self.isNull()) {
                emit self->operationProgress(detail, value, maximum);
            }
        }, Qt::QueuedConnection);
    };

    QThread *thread = QThread::create([self, requestPtr, postProgress]() {
        auto result = std::make_shared<HeuristicLayoutResult>();
        try {
            *result = runHeuristicLayoutSearch(*requestPtr, postProgress);
        } catch (const std::exception &ex) {
            result->error = QString::fromLocal8Bit(ex.what());
        } catch (...) {
            result->error = QObject::tr("Heuristic P&R failed with an unknown error.");
        }

        if (self.isNull()) {
            return;
        }

        QMetaObject::invokeMethod(self, [self, requestPtr, result]() {
            if (self.isNull()) {
                return;
            }

            self->heuristicLayoutRunning = false;
            if (!result->success) {
                const QString message = result->error.isEmpty()
                    ? QObject::tr("Heuristic P&R failed.")
                    : result->error;
                self->mainWindow->customStatusBar->addMessage(message);
                emit self->operationFailed(message);
                return;
            }

            self->mainWindow->printToStatusBar(result->statusMessage);

            emit self->operationProgress(QObject::tr("Saving heuristic .ifcn layout"), 6, 7);
            QCoreApplication::processEvents();

            const QString layoutTag = QStringLiteral("_heuristic_pr_layout_") + requestPtr->clockSchemeStr;
            const QString ifcnPath = self->saveGateLevelIfcn(requestPtr->filePath,
                                                             result->parse,
                                                             result->nodePositions,
                                                             result->routes,
                                                             result->posPhase,
                                                             4,
                                                             result->gateNum,
                                                             result->inputNum,
                                                             result->outputNum,
                                                             result->wireNum,
                                                             result->usedBounds.width,
                                                             result->usedBounds.height,
                                                             result->elapsedSeconds,
                                                             QStringLiteral("heuristic P&R algorithm"),
                                                             requestPtr->clockSchemeStr,
                                                             layoutTag,
                                                             layoutTag + QStringLiteral(".ifcn"),
                                                             result->gridMetadata,
                                                             result->patternOffset);
            if (ifcnPath.isEmpty()) {
                const QString message = QObject::tr("Heuristic P&R generated a layout, but failed to save .ifcn.");
                emit self->operationFailed(message);
                return;
            }
            self->saveGraphRenderLatex(requestPtr->filePath,
                                       result->parse,
                                       result->nodePositions,
                                       result->routes,
                                       result->posPhase,
                                       4,
                                       result->usedBounds.width,
                                       result->usedBounds.height,
                                       layoutTag,
                                       layoutTag + QStringLiteral(".tex"));

            emit self->operationProgress(QObject::tr("Loading heuristic .ifcn into UI"), 7, 7);
            QCoreApplication::processEvents();

            if (!self->mainWindow->mapIfcnFile(ifcnPath, false)) {
                emit self->operationFailed(QObject::tr("Heuristic P&R produced an .ifcn file, but cell-level mapping failed: %1")
                                               .arg(QDir::toNativeSeparators(ifcnPath)));
                return;
            }
            emit self->operationFinished(QObject::tr("Heuristic P&R layout loaded: %1")
                                             .arg(QDir::toNativeSeparators(ifcnPath)));
        }, Qt::QueuedConnection);
    });

    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();

}

// Offscreen automation uses the same search implementation without a dialog.
void VerilogHandler::runGraphRenderForFile(const QString &filePath)
{
    LayoutOptions settings;
    if (qEnvironmentVariableIsSet("IFCN_IRREGULAR_BATCH")) {
        if (qEnvironmentVariable("IFCN_IRREGULAR_STRATEGY") == QStringLiteral("multi_agent"))
            settings.method = LayoutMethod::MultiAgent;
        const int phases = qEnvironmentVariableIntValue("IFCN_IRREGULAR_PHASES");
        if (phases >= 2) settings.phaseCount = phases;
        const int attempts = qEnvironmentVariableIntValue("IFCN_IRREGULAR_ATTEMPTS");
        if (attempts > 0) settings.maxAttempts = attempts;
        bool budgetOk = false;
        const double seconds = qEnvironmentVariable("IFCN_IRREGULAR_SECONDS").toDouble(&budgetOk);
        if (budgetOk) settings.timeBudgetSeconds = seconds;
    }
    runLayout(filePath, settings);
}

namespace {
// Draw only newly improved, validated candidates. Bound memory independently
// of circuit size and pass the image by value instead of sharing search state.
QImage candidatePreview(const fcngraph::GraphDrawCandidate &candidate)
{
    const auto &bounds = candidate.bounds;
    if (bounds.width <= 0 || bounds.height <= 0) return {};
    const QSize size = QSize(bounds.width, bounds.height).scaled(1024, 1024, Qt::KeepAspectRatio);
    QImage image(size, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.scale(double(size.width()) / bounds.width, double(size.height()) / bounds.height);
    painter.translate(0.5 - bounds.minX, 0.5 - bounds.minY);
    const QColor phases[] = {QColor("#eff8f0"), QColor("#e0f3fa"),
                             QColor("#fff6db"), QColor("#f6e6f9")};
    for (const auto &cell : candidate.gridCells) {
        const int phase = cell.second.getPhase();
        if (phase > 0 && phase <= 4)
            painter.fillRect(QRectF(cell.first.first - 0.5, cell.first.second - 0.5, 1, 1),
                             phases[phase - 1]);
    }
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor("#506882"), 0.072, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    for (const auto &wire : candidate.routes) {
        QPolygonF path;
        for (const auto &point : wire.second) path << QPointF(point.first, point.second);
        painter.drawPolyline(path);
    }
    painter.setPen(QPen(QColor("#164776"), 0.045));
    painter.setBrush(QColor("#65b7ee"));
    for (const auto &node : candidate.nodePositions)
        painter.drawEllipse(QPointF(node.second.first, node.second.second), 0.2, 0.2);
    painter.end();
    return image;
}

// The worker owns all search state. Only plain progress values cross the
// thread boundary. A closed editor cancels its search before destruction.
class GraphSearchJob final : public QThread
{
    Q_OBJECT
public:
    GraphSearchJob(const QString &path, LayoutOptions options, QObject *parent)
        : QThread(parent), file(path.toStdString()), settings(std::move(options)) {}
    ~GraphSearchJob() override
    {
        requestInterruption();
        wait();
    }

    fcngraph::IrregularLayoutResult result;

signals:
    void progress(const QString &message, int completed, int total);
    void preview(const QImage &image, const QString &caption);

private:
    const std::string file;
    const LayoutOptions settings;

    void run() override
    {
        const bool multiAgent = settings.method == LayoutMethod::MultiAgent;
        fcngraph::IrregularLayoutOptions options;
        options.phaseCount = settings.phaseCount;
        options.maxAttempts = settings.maxAttempts;
        options.timeBudgetSeconds = settings.timeBudgetSeconds;
        options.cancelled = [this] { return isInterruptionRequested(); };
        std::optional<std::tuple<int, std::size_t, int>> bestScore;
        QString evaluation = tr("Evaluating placements");
        const auto report = [&](const fcngraph::GraphDrawSearchProgress &event) {
            if (event.improved && event.best) {
                const auto &candidate = *event.best;
                const auto &box = candidate.bounds;
                const auto score = std::make_tuple(box.area, candidate.physicalCellCount, candidate.routeLength);
                if (!bestScore || score < *bestScore) {
                    bestScore = score;
                    evaluation = tr("Evaluating placements · Best %1 × %2").arg(box.width).arg(box.height);
                    emit preview(candidatePreview(candidate), tr("Best candidate · %1 × %2 · %3 cells")
                                 .arg(box.width).arg(box.height).arg(candidate.physicalCellCount));
                }
            }
            if (multiAgent) {
                emit progress(QString::fromStdString(event.message), event.attempt, event.attemptLimit);
            } else if (event.refining) {
                emit progress(tr("Compacting routed layouts"), 0, 0);
            } else if (event.attemptLimit > 0) {
                emit progress(evaluation, event.attempt, event.attemptLimit);
            }
        };
        try {
            if (multiAgent) result = fcngraph::searchMultiAgentLayout(file, options, report);
            else result = fcngraph::searchIrregularLayout(file, options, report);
        } catch (const std::exception &error) {
            result.error = error.what();
        }
    }
};
} // namespace

void VerilogHandler::runGraphRender(const QString &filePath, const LayoutOptions &settings)
{
    auto *job = new GraphSearchJob(filePath, settings, this);
    graphSearch = job;
    connect(job, &GraphSearchJob::preview, mainWindow->view, &QCADView::setSearchPreview, Qt::QueuedConnection);
    connect(job, &GraphSearchJob::progress, this, &VerilogHandler::operationProgress, Qt::QueuedConnection);
    connect(job, &QThread::finished, this, [this, job, filePath, settings] {
        graphSearch = nullptr;
        mainWindow->view->setSearchPreview({}, {});
        auto result = std::move(job->result);
        job->deleteLater();
        finishGraphRender(filePath, settings, result);
    }, Qt::QueuedConnection);
    emit operationStarted(settings.method == LayoutMethod::MultiAgent ? tr("Multi-Agent P&R")
                                                                     : tr("Random Clocking"),
                          tr("Preparing initial layouts"));
    job->start();
}

void VerilogHandler::finishGraphRender(const QString &filePath, const LayoutOptions &settings,
                                       const fcngraph::IrregularLayoutResult &searchResult)
{
    const bool multiAgent = settings.method == LayoutMethod::MultiAgent;
    try {
        const QString storedAlgorithm = multiAgent ? tr("Multi-Agent P&R") : QStringLiteral("Irregular-Clock Graph P&R");
        const QString algorithmName = multiAgent ? storedAlgorithm : LayoutMethods::title(LayoutMethod::Irregular);
        if (!searchResult.success || !searchResult.parse) {
            emit operationFailed(QString::fromStdString(searchResult.error));
            return;
        }
        emit operationProgress(tr("Mapping the selected layout"), 0, 0);
        // Different internal candidates may use different buffering. Export
        // the exact topology owned by the validated winning snapshot.
        auto& parse = *searchResult.parse;
        const auto* bestLayout = &searchResult.layout;
        const int inputNum = static_cast<int>(parse.get_input_num());
        const int outputNum = static_cast<int>(parse.get_output_num());
        const int gateNum = static_cast<int>(bestLayout->nodePositions.size()) - inputNum;
        const int wireNum = static_cast<int>(bestLayout->routes.size());
        const double elapsedSeconds = searchResult.elapsedSeconds;
        const int width = bestLayout->bounds.width;
        const int height = bestLayout->bounds.height;
        QString message = algorithmName + tr(": %1 x %2 = %3 clock tiles; %4 cells; route length %5; %6 s")
            .arg(width).arg(height).arg(bestLayout->bounds.area)
            .arg(static_cast<qulonglong>(searchResult.metrics.physicalCells))
            .arg(bestLayout->routeLength).arg(elapsedSeconds, 0, 'f', 2);
        if (searchResult.budgetExpired)
            message += tr("; time budget reached, retained the best legal layout");

        std::map<unsigned int, position> node_pos;
        for (auto& pair : bestLayout->nodePositions) {
            node_pos[static_cast<unsigned int>(pair.first)] = pair.second;
        }

        std::map<std::pair<unsigned int, unsigned int>, std::vector<position>> routes = bestLayout->routes;
        std::unordered_map<position, GridCell, PositionHash> gridCells = bestLayout->gridCells;

        unsigned int scale = 0;
        if(!node_pos.empty()) {
            position max = node_pos.begin()->second;
            for(auto &v : node_pos) {
                unsigned int y = v.second.second;
                unsigned int ymax = max.second;
                if(y > ymax) {
                    max = v.second;
                }
            }
            scale = max.second + 1;
        } else {
            throw std::runtime_error("No node positions generated");
        }

        std::map<unsigned int, position> node_pos_trans;
        std::map<std::pair<unsigned int, unsigned int>, std::vector<position>> routes_trans;
        std::vector<std::pair<position, position>> pos_trans; // 坐标转换前后对应

        for(auto &v : node_pos) {
            node_pos_trans[v.first] = coordtrans(v.second, scale);
            pos_trans.push_back(std::make_pair(v.second, node_pos_trans[v.first]));
        }

        for(auto &v : routes) {
            std::vector<position> temp = v.second;
            std::vector<position> temp_trans;
            for(auto & route : temp) {
                temp_trans.push_back(coordtrans(route, scale));
                pos_trans.push_back(std::make_pair(route, coordtrans(route, scale)));
            }
            routes_trans[v.first] = temp_trans;
        }

        std::map<position, int> pos_phase;
        for(auto &v : gridCells) {
            if (v.second.getPhase() < 1) {
                continue;
            }
            for(auto &pair : pos_trans) {
                if(v.first == pair.first) {
                    pos_phase[pair.second] = v.second.getPhase()-1;
                    break;
                }
            }
        }

        // Export the selected candidate at the meaningful P&R boundaries.
        // All snapshots use exactly the same winning placement so that
        // differences between figures reflect routing and phase assignment,
        // rather than a different candidate's geometry.
        const QString layoutSuffix = multiAgent ? QStringLiteral("_multi_agent_layout") : QStringLiteral("_graph_pr_layout");
        const QString stageSuffix = multiAgent ? QStringLiteral("_multi_agent_stages") : QStringLiteral("_graph_pr_stages");
        const std::map<std::pair<unsigned int, unsigned int>, std::vector<position>> noRoutes;
        const std::map<position, int> noPhases;
        saveGraphRenderLatex(filePath,
                             parse,
                             node_pos_trans,
                             noRoutes,
                             noPhases,
                             settings.phaseCount,
                             width,
                             height,
                             stageSuffix,
                             QStringLiteral("_01_layered_placement.tex"),
                             false);
        saveGraphRenderLatex(filePath,
                             parse,
                             node_pos_trans,
                             routes_trans,
                             noPhases,
                             settings.phaseCount,
                             width,
                             height,
                             stageSuffix,
                             QStringLiteral("_02_astar_routing.tex"),
                             false);
        saveGraphRenderLatex(filePath,
                             parse,
                             node_pos_trans,
                             routes_trans,
                             pos_phase,
                             settings.phaseCount,
                             width,
                             height,
                             stageSuffix,
                             QStringLiteral("_03_clock_phase_assignment.tex"),
                             false);
        saveGraphRenderLatex(filePath,
                             parse,
                             node_pos_trans,
                             routes_trans,
                             pos_phase,
                             settings.phaseCount,
                             width,
                             height,
                             stageSuffix,
                             QStringLiteral("_05_compact_final.tex"),
                             false);

        const QString ifcnPath = saveGateLevelIfcn(filePath,
                                                   parse,
                                                   node_pos_trans,
                                                   routes_trans,
                                                   pos_phase,
                                                   settings.phaseCount,
                                                   static_cast<int>(gateNum),
                                                   static_cast<int>(inputNum),
                                                   static_cast<int>(outputNum),
                                                   static_cast<int>(wireNum),
                                                   width,
                                                   height,
                                                   elapsedSeconds,
                                                   storedAlgorithm,
                                                   QStringLiteral("irregular"),
                                                   layoutSuffix,
                                                   layoutSuffix + QStringLiteral(".ifcn"));
        saveGraphRenderLatex(filePath,
                             parse,
                             node_pos_trans,
                             routes_trans,
                             pos_phase,
                             settings.phaseCount,
                             width,
                             height,
                             layoutSuffix,
                             layoutSuffix + QStringLiteral(".tex"));
        if (ifcnPath.isEmpty()) {
            throw std::runtime_error("Graph P&R generated a layout, but failed to save .ifcn.");
        }

        if (!mainWindow->mapIfcnFile(ifcnPath, false)) {
            emit operationFailed(tr("Graph P&R generated a layout, but cell mapping failed: %1")
                                     .arg(QDir::toNativeSeparators(ifcnPath)));
            return;
        }
        emit operationFinished(message + tr(" ; loaded .ifcn: %1").arg(QDir::toNativeSeparators(ifcnPath)));
    } catch (const std::exception &ex) {
        mainWindow->endSceneBatchUpdate(false);
        emit operationFailed(tr("Placement and routing failed. %1").arg(ex.what()));
        return;
    }

}

void VerilogHandler::mappingCellItem(std::map<unsigned int, position>& _node_pos,
                                    std::map<std::pair<unsigned int, unsigned int>,
                                    std::vector<position>>& _nodepair_route,
                                    Parse _parse, std::map<position, int>& _pos_phase)
{
    Mapping mapping;

    std::vector<std::vector<position>> circle_line;
    circle_line.clear();
    for(auto &v: _nodepair_route)
    {
        std::vector<position> unitcell;
        for(auto &pos : v.second)
        {
            unitcell.push_back(pos);
        }
        circle_line.push_back(unitcell);
    }


    std::map<std::pair<position, std::string>, std::pair<std::vector<position>, std::vector<position>>> Nodelink;//map<(node,type), (扇入，扇出)>
    Nodelink.clear();


    for(auto &v : _nodepair_route)
    {
        std::vector<position> templine = v.second;
        std::string startnodeName = _parse.getNodeType(v.first.first);
        position startpos = templine.front();
        std::string endnodeName = _parse.getNodeType(v.first.second);
        position endpos = templine.back();
        Nodelink[std::make_pair(startpos, startnodeName)];
        Nodelink[std::make_pair(endpos, endnodeName)];
    }
    for(auto &pair : Nodelink)
    {
        for(auto &line : circle_line)
        {
            if(pair.first.first == line.front())
            {
                std::vector<position> &output = pair.second.second;
                output.push_back(*std::next(line.begin()));
            }
            else if(pair.first.first == line.back())
            {
                std::vector<position> &intput = pair.second.first;
                intput.push_back(*std::prev(std::prev(line.end())));
            }
        }
        //避免重复放置输入输出
        if(pair.second.first.size() > 1)
        {
            std::sort(pair.second.first.begin(), pair.second.first.end());
            auto unique_end = std::unique(pair.second.first.begin(), pair.second.first.end());
            pair.second.first.erase(unique_end, pair.second.first.end());
        }
        if(pair.second.second.size() > 1)
        {
            std::sort(pair.second.second.begin(), pair.second.second.end());
            auto unique_end = std::unique(pair.second.second.begin(), pair.second.second.end());
            pair.second.second.erase(unique_end, pair.second.second.end());
        }
    }

    std::vector<position> notcell = {};
    if (!_parse.hide_not_place_pair.empty())
    {
        for (auto &v: _parse.hide_not_place_pair){
            QString message = QString("node gate insert position: (%1 , %2)")
                            .arg(v.second.first)
                            .arg(v.second.second);
            mainWindow->customStatusBar->addMessage(message);
        }

        mapping.not_check(circle_line);
        auto noputplace1 = mapping.temppos_list_examp;
        auto noputplace2 = mapping.oneroutepos_list_examp;
        std::vector<position> crosspos = {};//将所有线路中格子容量已满的保存
        for (auto &line : noputplace1)
        {
            crosspos.push_back(line.second);
        }
        for (auto &line : noputplace2)
        {
            crosspos.push_back(line.second);
        }

        std::map<std::pair<unsigned int, unsigned int>, std::vector<position>> not_routes;
        for(auto &line : _parse.hide_not_place_pair)
        {
            not_routes[line.second] = _nodepair_route[line.second];
        }

        std::vector<std::vector<position>> not_line;//放置not的线路（结构同circle_line）
        //std::map<position, int> startpos_num;
        std::map<position, std::vector<std::vector<position>>> startpos_line;
        for(auto &v: not_routes)
        {
            std::vector<position> unitcell;
            for(auto &pos : v.second)
            {
                unitcell.push_back(pos);
            }
            not_line.push_back(unitcell);

            if (startpos_line.find(unitcell.front()) == startpos_line.end())
            {
                startpos_line[unitcell.front()] = {};
                startpos_line[unitcell.front()].push_back(unitcell);
            } else
            {
                startpos_line[unitcell.front()].push_back(unitcell);
            }
        }

        //std::vector<std::vector<position>> not_line_used;
        for(auto &line : startpos_line)
        {
            if(line.second.size() == 1)
            {
                //避免非门插入到复用线路上
                std::vector<std::vector<position>> samestartpos_routes = {};
                std::vector<position> reusepos = {};
                for (auto &v : circle_line)
                {
                    if (line.first == v.front())
                    {
                        samestartpos_routes.push_back(v);
                    }
                }
                if (samestartpos_routes.size() == 2)
                {
                    int i = 0;
                    while(samestartpos_routes.front()[i] == samestartpos_routes.back()[i])
                    {
                        reusepos.push_back(samestartpos_routes.front()[i]);
                        i++;
                    }
                }

                auto single_route = line.second.front();
                for (auto it = single_route.begin(); it != single_route.end(); it++)
                {
                    if (*it == single_route.front())
                    {
                        continue;
                    }
                    else if (*it == single_route.back())
                    {
                        QString message = "NOT gate put fail!";
                        mainWindow->customStatusBar->addMessage(message);
                        return;
                    }
                    else
                    {
                        if ((std::find(crosspos.begin(), crosspos.end(), *it) != crosspos.end())
                        ||(std::find(reusepos.begin(), reusepos.end(), *it) != reusepos.end()))
                        {
                            continue;
                        }
                        else
                        {
                            position prevpos = *(std::prev(it));
                            position nextpos = *(std::next(it));
                            Nodelink[std::make_pair(*it, "not")] = {{}, {}};
                            Nodelink[std::make_pair(*it, "not")].first.push_back(prevpos);
                            Nodelink[std::make_pair(*it, "not")].second.push_back(nextpos);
                            notcell.push_back(*it);

                            std::vector<position> front_line;
                            std::vector<position> back_line;
                            front_line.insert(front_line.end(), single_route.begin(), std::next(it));
                            back_line.insert(back_line.end(), it, single_route.end());

                            auto it1 = std::find(circle_line.begin(), circle_line.end(), single_route);
                            circle_line.insert(it1, front_line);
                            auto it2 = std::find(circle_line.begin(), circle_line.end(), single_route);
                            circle_line.insert(it2, back_line);
                            auto delete_line = std::find(circle_line.begin(), circle_line.end(), single_route);
                            circle_line.erase(delete_line);

                            // circle_line.push_back(front_line);
                            // circle_line.push_back(back_line);

                            break;
                        }
                    }
                }

            }
            else//line.second.size() == 2
            {
                auto route1 = line.second.front();
                auto route2 = line.second.back();
                int i = 0;
                while ((i < route1.size()) && (i < route2.size()) && (route1[i] == route2[i]))
                {
                    ++i;
                }
                int fanout = i-1;

                if (fanout == 0)//无复用线路
                {
                    for (auto it = route1.begin(); it != route1.end(); it++)
                    {
                        if (*it == route1.front())
                        {
                            continue;
                        }
                        else if (*it == route1.back())
                        {
                            QString message = "NOT gate put fail!";
                            mainWindow->customStatusBar->addMessage(message);
                            return;
                        }
                        else
                        {
                            if (std::find(crosspos.begin(), crosspos.end(), *it) != crosspos.end())
                            {
                                continue;
                            }
                            else
                            {
                                position prevpos = *(std::prev(it));
                                position nextpos = *(std::next(it));
                                Nodelink[std::make_pair(*it, "not")] = {{}, {}};
                                Nodelink[std::make_pair(*it, "not")].first.push_back(prevpos);
                                Nodelink[std::make_pair(*it, "not")].second.push_back(nextpos);
                                notcell.push_back(*it);

                                std::vector<position> front_line;
                                std::vector<position> back_line;
                                front_line.insert(front_line.end(), route1.begin(), std::next(it));
                                back_line.insert(back_line.end(), it, route1.end());

                                auto it1 = std::find(circle_line.begin(), circle_line.end(), route1);
                                circle_line.insert(it1, front_line);
                                auto it2 = std::find(circle_line.begin(), circle_line.end(), route1);
                                circle_line.insert(it2, back_line);
                                auto delete_line = std::find(circle_line.begin(), circle_line.end(), route1);
                                circle_line.erase(delete_line);

                                break;
                            }
                        }
                    }

                    for (auto it = route2.begin(); it != route2.end(); it++)
                    {
                        if (*it == route2.front())
                        {
                            continue;
                        }
                        else if (*it == route2.back())
                        {
                            QString message = "NOT gate put fail!";
                            mainWindow->customStatusBar->addMessage(message);
                            return;
                        }
                        else
                        {
                            if (std::find(crosspos.begin(), crosspos.end(), *it) != crosspos.end())
                            {
                                continue;
                            }
                            else
                            {
                                position prevpos = *(std::prev(it));
                                position nextpos = *(std::next(it));
                                Nodelink[std::make_pair(*it, "not")] = {{}, {}};
                                Nodelink[std::make_pair(*it, "not")].first.push_back(prevpos);
                                Nodelink[std::make_pair(*it, "not")].second.push_back(nextpos);
                                notcell.push_back(*it);

                                std::vector<position> front_line;
                                std::vector<position> back_line;
                                front_line.insert(front_line.end(), route2.begin(), std::next(it));
                                back_line.insert(back_line.end(), it, route2.end());

                                auto it1 = std::find(circle_line.begin(), circle_line.end(), route2);
                                circle_line.insert(it1, front_line);
                                auto it2 = std::find(circle_line.begin(), circle_line.end(), route2);
                                circle_line.insert(it2, back_line);
                                auto delete_line = std::find(circle_line.begin(), circle_line.end(), route2);
                                circle_line.erase(delete_line);

                                break;
                            }
                        }
                    }
                }
                else//有复用线路，非门优先放置于扇出点
                {
                    auto fanout1 = std::find(route1.begin(), route1.end(), route1[fanout]);
                    auto fanout2 = std::find(route2.begin(), route2.end(), route2[fanout]);
                    position prevpos1 = *(std::prev(fanout1));
                    position prevpos2 = *(std::prev(fanout2));
                    position nextpos1 = *(std::next(fanout1));
                    position nextpos2 = *(std::next(fanout2));
                    if ((prevpos1 == prevpos2)&&(nextpos1 != nextpos2))
                    {
                        if (std::find(crosspos.begin(), crosspos.end(), *fanout1) == crosspos.end())
                        {
                            Nodelink[std::make_pair(*fanout1, "not")] = {{}, {}};
                            Nodelink[std::make_pair(*fanout1, "not")].first.push_back(prevpos1);
                            Nodelink[std::make_pair(*fanout1, "not")].second.push_back(nextpos1);
                            Nodelink[std::make_pair(*fanout1, "not")].second.push_back(nextpos2);
                            notcell.push_back(*fanout1);

                            std::vector<position> reuse_route = {};
                            std::vector<position> route1_back = {};
                            std::vector<position> route2_back = {};

                            reuse_route.insert(reuse_route.end(), route1.begin(), std::next(fanout1));
                            route1_back.insert(route1_back.end(), fanout1, route1.end());
                            route2_back.insert(route2_back.end(), fanout2, route2.end());

                            auto it0 = std::find(circle_line.begin(), circle_line.end(), route1);
                            circle_line.insert(it0, reuse_route);
                            auto it1 = std::find(circle_line.begin(), circle_line.end(), route1);
                            circle_line.insert(it1, route1_back);
                            auto it2 = std::find(circle_line.begin(), circle_line.end(), route2);
                            circle_line.insert(it2, route2_back);
                            auto delete_line1 = std::find(circle_line.begin(), circle_line.end(), route1);
                            circle_line.erase(delete_line1);
                            auto delete_line2 = std::find(circle_line.begin(), circle_line.end(), route2);
                            circle_line.erase(delete_line2);
                        }
                        else//扇出点有交叉线不可插入not
                        {
                            bool reusenot = false;
                            for (int i = 1; i < fanout; i++)
                            {
                                if (std::find(crosspos.begin(), crosspos.end(), route1[i]) != crosspos.end())
                                {
                                    continue;
                                }
                                else
                                {
                                    Nodelink[std::make_pair(route1[i], "not")] = {{}, {}};
                                    Nodelink[std::make_pair(route1[i], "not")].first.push_back(route1[i-1]);
                                    Nodelink[std::make_pair(route1[i], "not")].second.push_back(route1[i+1]);
                                    notcell.push_back(route1[i]);

                                    std::vector<position> reuse_route = {};
                                    std::vector<position> route1_back = {};
                                    std::vector<position> route2_back = {};
                                    auto notpos1 = std::find(route1.begin(), route1.end(), route1[i]);
                                    auto notpos2 = std::find(route2.begin(), route2.end(), route2[i]);
                                    reuse_route.insert(reuse_route.end(), route1.begin(), std::next(notpos1));
                                    route1_back.insert(route1_back.end(), notpos1, route1.end());
                                    route2_back.insert(route2_back.end(), notpos2, route2.end());

                                    auto it0 = std::find(circle_line.begin(), circle_line.end(), route1);
                                    circle_line.insert(it0, reuse_route);
                                    auto it1 = std::find(circle_line.begin(), circle_line.end(), route1);
                                    circle_line.insert(it1, route1_back);
                                    auto it2 = std::find(circle_line.begin(), circle_line.end(), route2);
                                    circle_line.insert(it2, route2_back);
                                    auto delete_line1 = std::find(circle_line.begin(), circle_line.end(), route1);
                                    circle_line.erase(delete_line1);
                                    auto delete_line2 = std::find(circle_line.begin(), circle_line.end(), route2);
                                    circle_line.erase(delete_line2);

                                    reusenot = true;
                                    break;
                                }
                            }
                            if (!reusenot)//复用线路里无法插入not
                            {
                                std::vector<position> route1_back = {};
                                std::vector<position> route2_back = {};
                                route1_back.insert(route1_back.end(), fanout1, route1.end());
                                route2_back.insert(route2_back.end(), fanout2, route2.end());

                                for (auto it = route1_back.begin(); it != route1_back.end(); it++)
                                {
                                    if (*it == route1_back.front())
                                    {
                                        continue;
                                    }
                                    else if (*it == route1_back.back())
                                    {
                                        QString message = "NOT gate put fail!";
                                        mainWindow->customStatusBar->addMessage(message);
                                        return;
                                    }
                                    else
                                    {
                                        if (std::find(crosspos.begin(), crosspos.end(), *it) != crosspos.end())
                                        {
                                            continue;
                                        }
                                        else
                                        {
                                            position prevpos = *(std::prev(it));
                                            position nextpos = *(std::next(it));
                                            Nodelink[std::make_pair(*it, "not")] = {{}, {}};
                                            Nodelink[std::make_pair(*it, "not")].first.push_back(prevpos);
                                            Nodelink[std::make_pair(*it, "not")].second.push_back(nextpos);
                                            notcell.push_back(*it);

                                            std::vector<position> front_line;
                                            std::vector<position> back_line;
                                            auto itpos = std::find(route1.begin(), route1.end(), *it);
                                            front_line.insert(front_line.end(), route1.begin(), std::next(itpos));
                                            back_line.insert(back_line.end(), itpos, route1.end());

                                            auto it1 = std::find(circle_line.begin(), circle_line.end(), route1);
                                            circle_line.insert(it1, front_line);
                                            auto it2 = std::find(circle_line.begin(), circle_line.end(), route1);
                                            circle_line.insert(it2, back_line);
                                            auto delete_line = std::find(circle_line.begin(), circle_line.end(), route1);
                                            circle_line.erase(delete_line);

                                            break;
                                        }
                                    }
                                }

                                for (auto it = route2_back.begin(); it != route2_back.end(); it++)
                                {
                                    if (*it == route2_back.front())
                                    {
                                        continue;
                                    }
                                    else if (*it == route2_back.back())
                                    {
                                        QString message = "NOT gate put fail!";
                                        mainWindow->customStatusBar->addMessage(message);
                                        return;
                                    }
                                    else
                                    {
                                        if (std::find(crosspos.begin(), crosspos.end(), *it) != crosspos.end())
                                        {
                                            continue;
                                        }
                                        else
                                        {
                                            position prevpos = *(std::prev(it));
                                            position nextpos = *(std::next(it));
                                            Nodelink[std::make_pair(*it, "not")] = {{}, {}};
                                            Nodelink[std::make_pair(*it, "not")].first.push_back(prevpos);
                                            Nodelink[std::make_pair(*it, "not")].second.push_back(nextpos);
                                            notcell.push_back(*it);

                                            std::vector<position> front_line;
                                            std::vector<position> back_line;
                                            auto itpos = std::find(route2.begin(), route2.end(), *it);
                                            front_line.insert(front_line.end(), route2.begin(), std::next(itpos));
                                            back_line.insert(back_line.end(), itpos, route2.end());

                                            auto it1 = std::find(circle_line.begin(), circle_line.end(), route2);
                                            circle_line.insert(it1, front_line);
                                            auto it2 = std::find(circle_line.begin(), circle_line.end(), route2);
                                            circle_line.insert(it2, back_line);
                                            auto delete_line = std::find(circle_line.begin(), circle_line.end(), route2);
                                            circle_line.erase(delete_line);

                                            break;
                                        }
                                    }
                                }
                            }
                        }
                    }
                    else
                    {
                        QString message = "Fanout_NOT gate put fail!";
                        mainWindow->customStatusBar->addMessage(message);
                        return;
                    }
                }
            }
        }
    }

    if(Nodelink.empty())
    {
        QString message = "Nodelink empty!";
        mainWindow->customStatusBar->addMessage(message);
        return;
    }

    try {
        mapping.node_mapping(Nodelink);
    } catch (const std::exception &error) {
        mainWindow->customStatusBar->addMessage(
            tr("Cell mapping rejected: %1").arg(QString::fromUtf8(error.what())));
        return;
    }
    auto nodeexample = mapping.nodecell_list;
    if(nodeexample.empty())
    {
        QString message = "nodeexample empty!";
        mainWindow->customStatusBar->addMessage(message);
        return;
    }
    for(auto &cell : nodeexample)
    {
        auto cellpos_list = cell.second;
        if(cell.first == "input")
        {
            for(auto &cellpos : cellpos_list)
            {
                unsigned int x_node = cellpos.first / 5;
                unsigned int y_node = cellpos.second / 5;
                position node_pos = {x_node, y_node};
                QString Iname = "default";
                for (auto &v : _node_pos)
                {
                    if (node_pos == v.second)
                    {
                        std::string index = _parse.getVertexName(v.first);
                        Iname = QString::fromStdString(index);
                        break;
                    }
                }
                putCellItem(cellpos, 0, CellType::InputCell, _pos_phase, Iname);
            }
        }
        else if (cell.first == "output")
        {
            for(auto &cellpos : cellpos_list)
            {
                unsigned int x_node = cellpos.first / 5;
                unsigned int y_node = cellpos.second / 5;
                position node_pos = {x_node, y_node};
                QString Oname = "default";
                for (auto &v : _node_pos)
                {
                    if (node_pos == v.second)
                    {
                        std::string index = _parse.getVertexName(v.first);
                        Oname = QString::fromStdString(index);
                        break;
                    }
                }
                putCellItem(cellpos, 0, CellType::OutputCell, _pos_phase, Oname);

            }
        }
        else if (cell.first == "normal")
        {
            for(auto &cellpos : cellpos_list)
            {
                putCellItem(cellpos, 0, CellType::NormalCell, _pos_phase);

            }
        }
        else if (cell.first == "fix0")
        {
            for(auto &cellpos : cellpos_list)
            {
                putCellItem(cellpos, 0, CellType::FixedCell_0, _pos_phase);

            }
        }
        else if (cell.first == "fix1")
        {
            for(auto &cellpos : cellpos_list)
            {
                putCellItem(cellpos, 0, CellType::FixedCell_1, _pos_phase);

            }
        }
    }

    auto routeexample = mapping.mapping_line(circle_line);
    auto crossexample = mapping.crossline_list;

    std::vector<position> allroutecells;
    for (auto &pair : routeexample)
    {
        for (auto &v : pair.second)
        {
            allroutecells.insert(allroutecells.end(), v.begin(), v.end());
        }
    }

    //Cross线路元胞放置
    std::vector<position> crosscell;
    std::vector<position> verticalcell;
    if(!crossexample.empty())
    {
        for(auto &crossline : crossexample)
        {
            for(auto &cross : crossline.second)
            {
                crosscell.insert(crosscell.end(), cross.begin(), cross.end());
            }
        }
        for(auto &crossline : crossexample)
        {
            for(auto &cross : crossline.second)
            {
                for(auto unit = cross.begin(); unit != cross.end(); unit++)
                {
                    if((unit == cross.begin()) || (std::next(unit) == cross.end()))
                    {
                        int count = 0;
                        position dir1 = {(*unit).first, (*unit).second + 1};
                        position dir2 = {(*unit).first, (*unit).second - 1};
                        position dir3 = {(*unit).first - 1, (*unit).second};
                        position dir4 = {(*unit).first + 1, (*unit).second};
                        if(std::find(crosscell.begin(), crosscell.end(), dir1) != crosscell.end())
                        {
                            ++count;
                        }
                        if(std::find(crosscell.begin(), crosscell.end(), dir2) != crosscell.end())
                        {
                            ++count;
                        }
                        if(std::find(crosscell.begin(), crosscell.end(), dir3) != crosscell.end())
                        {
                            ++count;
                        }
                        if(std::find(crosscell.begin(), crosscell.end(), dir4) != crosscell.end())
                        {
                            ++count;
                        }
                        if (count >= 2)
                        {
                            position cellpos = *unit;
                            putCellItem(cellpos, 2, CellType::CrossoverCell, _pos_phase);

                        }

                        if(count < 2)
                        {
                            //若端点无法直接放置柱点，则跨时钟延伸两个单位元胞
                            if((std::find(crosscell.begin(), crosscell.end(), dir2) != crosscell.end())
                            &&(std::find(allroutecells.begin(), allroutecells.end(), dir3) != allroutecells.end())
                            &&(std::find(allroutecells.begin(), allroutecells.end(), dir4) != allroutecells.end()))
                            {
                                position cellpos1 = *unit;
                                putCellItem(cellpos1, 2, CellType::CrossoverCell, _pos_phase);


                                position cellpos2 = dir1;
                                putCellItem(cellpos2, 2, CellType::CrossoverCell, _pos_phase);


                                position cellpos3 = {dir1.first, dir1.second + 1};
                                putCellItem(cellpos3, 0, CellType::VerticalCell, _pos_phase);
                                putCellItem(cellpos3, 1, CellType::VerticalCell, _pos_phase);
                                putCellItem(cellpos3, 2, CellType::VerticalCell, _pos_phase);
                                verticalcell.push_back(cellpos3);


                                crosscell.push_back(cellpos2);
                                crosscell.push_back(cellpos3);
                            }
                            else if ((std::find(crosscell.begin(), crosscell.end(), dir3) != crosscell.end())
                            &&(std::find(allroutecells.begin(), allroutecells.end(), dir1) != allroutecells.end())
                            &&(std::find(allroutecells.begin(), allroutecells.end(), dir2) != allroutecells.end()))
                            {
                                position cellpos1 = *unit;
                                putCellItem(cellpos1, 2, CellType::CrossoverCell, _pos_phase);


                                position cellpos2 = dir4;
                                putCellItem(cellpos2, 2, CellType::CrossoverCell, _pos_phase);


                                position cellpos3 = {dir4.first + 1, dir4.second};
                                putCellItem(cellpos3, 0, CellType::VerticalCell, _pos_phase);
                                putCellItem(cellpos3, 1, CellType::VerticalCell, _pos_phase);
                                putCellItem(cellpos3, 2, CellType::VerticalCell, _pos_phase);
                                verticalcell.push_back(cellpos3);

                                crosscell.push_back(cellpos2);
                                crosscell.push_back(cellpos3);
                            }
                            else//放置交叉线端点三层柱点
                            {
                                position cellpos = *unit;
                                putCellItem(cellpos, 0, CellType::VerticalCell, _pos_phase);
                                putCellItem(cellpos, 1, CellType::VerticalCell, _pos_phase);
                                putCellItem(cellpos, 2, CellType::VerticalCell, _pos_phase);
                                verticalcell.push_back(cellpos);
                            }
                        }
                    }
                    else
                    {
                        position cellpos = *unit;
                        putCellItem(cellpos, 2, CellType::CrossoverCell, _pos_phase);


                    }
                }
            }

        }
    }
    //Normal线路元胞放置
    if(!routeexample.empty())
    {
        for(auto &line : routeexample)
        {
            for(auto &unit : line.second)
            {
                for(auto &pos : unit)
                {
                    if(std::find(crosscell.begin(), crosscell.end(), pos) == crosscell.end())
                    {
                        putCellItem(pos, 0, CellType::NormalCell, _pos_phase);

                    }
                    else
                    {
                        std::vector<position> unitroute = unit;
                        std::vector<position> tempcross;
                        for(auto &v : unitroute)
                        {
                            if(std::find(crosscell.begin(), crosscell.end(), v) != crosscell.end())
                            {
                                tempcross.push_back(v);
                            }
                        }
                        bool isvertical = false;
                        for (auto &cell : tempcross)
                        {
                            if (std::find(verticalcell.begin(), verticalcell.end(), cell) != verticalcell.end())
                            {
                                isvertical = true;
                                break;
                            }
                        }
                        if (!isvertical)
                        {
                            for(auto &pos : tempcross)
                            {
                                putCellItem(pos, 0, CellType::NormalCell, _pos_phase);
                            }
                        }

                    }

                }
            }
        }
    }

    for (auto &vpos : verticalcell)
    {
        int pl = 0;
        int posx_node = vpos.first / 5;
        int posy_node = vpos.second / 5;
        position pos_node = {posx_node, posy_node};
        std::vector<position> vtemp = {{vpos.first, vpos.second + 1},
                                    {vpos.first, vpos.second - 1},
                                    {vpos.first - 1, vpos.second},
                                    {vpos.first + 1, vpos.second} };
        for (auto &vcell : vtemp)
        {
            if (std::find(crosscell.begin(), crosscell.end(), vcell) != crosscell.end())
            {
                pl++;
            }
        }
        if ((pl >= 2) || (std::find(notcell.begin(), notcell.end(), pos_node) != notcell.end()))
        {
            QString message = "vertical problem position : ( "+ QString::number(posx_node) + " , "+ QString::number(posy_node) + " )";
            mainWindow->customStatusBar->addMessage(message);
        }
    }

    isOptimizeNOTNode = true;
}

position VerilogHandler::coordtrans(const position& pos, unsigned int scale)
{
    (void)scale;
    unsigned int x = pos.first;
    unsigned int y = pos.second;
    return {x, y};
}

QString VerilogHandler::saveGateLevelIfcn(
    const QString &sourceFilePath,
    Parse &parse,
    const std::map<unsigned int, position> &nodePositions,
    const std::map<std::pair<unsigned int, unsigned int>, std::vector<position>> &routes,
    const std::map<position, int> &posPhase,
    int phaseCount,
    int gateNum,
    int inputNum,
    int outputNum,
    int wireNum,
    int width,
    int height,
    double elapsedSeconds,
    const QString &algorithmLabel,
    const QString &clockScheme,
    const QString &outputDirSuffix,
    const QString &outputFileSuffix,
    const QMap<QString, QString> &gridMetadata,
    position patternOffset)
{
    const int blockSize = 4;
    const QFileInfo sourceInfo(sourceFilePath);
    const QString circuitFileName = sourceInfo.fileName().isEmpty()
        ? QString::fromStdString(parse.get_moduleName())
        : sourceInfo.fileName();
    const QString outputStem = layoutOutputStem(sourceInfo, parse);
    const QString suffix = outputFileSuffix.trimmed().isEmpty()
        ? QStringLiteral("_gate_level_pr.ifcn")
        : outputFileSuffix;
    const QString outputDirPath = layoutOutputDirPath(sourceInfo, outputStem, outputDirSuffix);
    if (!QDir().mkpath(outputDirPath)) {
        mainWindow->printToStatusBar("Failed to create layout output directory: " +
                                     QDir::toNativeSeparators(outputDirPath));
        return QString();
    }
    const QString outputPath = QDir(outputDirPath).filePath(outputStem + suffix);
    const QString label = algorithmLabel.trimmed().isEmpty()
        ? QStringLiteral("placement and routing algorithm")
        : algorithmLabel.trimmed();
    const GateLevelIfcnLayout restoredLayout = restoreHiddenNotNodesForIfcn(parse, nodePositions, routes);

    bool hasCoord = false;
    unsigned int originX = 0;
    unsigned int originY = 0;
    unsigned int maxX = 0;
    unsigned int maxY = 0;
    auto includeCoord = [&](const position &pos) {
        if (!hasCoord) {
            originX = maxX = pos.first;
            originY = maxY = pos.second;
            hasCoord = true;
            return;
        }
        originX = std::min(originX, pos.first);
        originY = std::min(originY, pos.second);
        maxX = std::max(maxX, pos.first);
        maxY = std::max(maxY, pos.second);
    };

    for (const auto &entry : posPhase) {
        includeCoord(entry.first);
    }
    for (const auto &entry : restoredLayout.nodePositions) {
        includeCoord(entry.second);
    }
    for (const auto &route : restoredLayout.routes) {
        for (const position &pos : route.second) {
            includeCoord(pos);
        }
    }

    if (!hasCoord) {
        mainWindow->printToStatusBar("No graph layout coordinates to save.");
        return QString();
    }

    const int normalizedWidth = std::max(width, static_cast<int>(maxX - originX + 1));
    const int normalizedHeight = std::max(height, static_cast<int>(maxY - originY + 1));

    auto normalizePos = [&](const position &pos) -> position {
        return {pos.first - originX, pos.second - originY};
    };

    std::map<unsigned int, position> normalizedNodePositions;
    for (const auto &entry : restoredLayout.nodePositions) {
        normalizedNodePositions[entry.first] = normalizePos(entry.second);
    }

    std::map<std::pair<unsigned int, unsigned int>, std::vector<position>> normalizedRoutes;
    for (const auto &route : restoredLayout.routes) {
        auto &path = normalizedRoutes[route.first];
        path.reserve(route.second.size());
        for (const position &pos : route.second) {
            path.push_back(normalizePos(pos));
        }
    }

    QSaveFile file(outputPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        mainWindow->printToStatusBar("Failed to save .ifcn: " + QDir::toNativeSeparators(outputPath));
        return QString();
    }

    QTextStream out(&file);
    out << "#circuit name: " << circuitFileName << "\n\n";
    out << "#designed by " << label << " with encoded "
        << phaseCount << "-phase clock tiles.\n\n";

    out << "#gate level placement and routing infomation\n";
    out << "#algorithm: " << label << "\n";
    out << "#clock scheme: " << clockScheme << "\n";
    const auto fixedScheme = FixedClock::scheme(clockScheme);
    if (fixedScheme)
        out << "#pattern offset: " << patternOffset.first << "," << patternOffset.second << "\n";
    for (auto it = gridMetadata.cbegin(); it != gridMetadata.cend(); ++it)
        out << "#" << it.key() << ": " << it.value() << "\n";
    out << "#gates number: " << gateNum << "\n";
    out << "#input/output: " << inputNum << " / " << outputNum << "\n";
    out << "#primary output nodes: ";
    bool firstPrimaryOutput = true;
    for (const auto nodeIndex : parse.getOutputNodesIndex()) {
        if (normalizedNodePositions.count(nodeIndex) == 0) continue;
        if (!firstPrimaryOutput) out << ",";
        out << nodeIndex;
        firstPrimaryOutput = false;
    }
    out << "\n";
    out << "#edges number: " << wireNum << "\n";
    out << "#total layers: " << static_cast<int>(parse.getlayerNodeDivVec().size()) << "\n";
    out << "#layout area: width: " << normalizedWidth << ", height: " << normalizedHeight
        << ", area: " << normalizedWidth * normalizedHeight << "\n";
    out << "#phase origin: top-left=(" << originX << "," << originY
        << "), saved coordinates are normalized to (0,0)\n";
    out << "#phase count: " << phaseCount << "\n";
    out << "#runtime: " << QString::number(elapsedSeconds, 'f', 3) << "s\n\n";
    if (!parse.hide_not_place_pair.empty()) {
        out << "#hidden NOT restored: " << restoredLayout.restoredHiddenNotNodes
            << ", skipped routes: " << restoredLayout.skippedHiddenNotRoutes << "\n\n";
    }

    out << "#nodes info \n";
    out << "### nodeIndex, nodeName, nodeType, nodePosition ###\n";
    for (const auto &entry : normalizedNodePositions) {
        const unsigned int nodeIndex = entry.first;
        const auto nameIt = restoredLayout.nodeNames.find(nodeIndex);
        const auto typeIt = restoredLayout.nodeTypes.find(nodeIndex);
        const QString nodeName = nameIt != restoredLayout.nodeNames.end()
            ? nameIt->second
            : safeParseNodeName(parse, nodeIndex);
        const QString nodeType = typeIt != restoredLayout.nodeTypes.end()
            ? typeIt->second
            : safeParseNodeType(parse, nodeIndex, QStringLiteral("unknown"));
        out << nodeIndex << ", "
            << nodeName << ", "
            << nodeType << ", "
            << "(" << entry.second.first << "," << entry.second.second << ");\n";
    }
    out << "#nodes info \n\n";

    out << "#paths info\n";
    out << "### {node1, node2} : path ###\n";
    for (const auto &route : normalizedRoutes) {
        out << "(" << route.first.first << "," << route.first.second << "): ";
        for (std::size_t i = 0; i < route.second.size(); ++i) {
            if (i > 0) {
                out << ",";
            }
            out << "(" << route.second[i].first << "," << route.second[i].second << ")";
        }
        out << ";\n";
    }
    out << "#paths info\n";

    out << "#phase map\n";
    try {
        // Heuristic layouts supply every point in the crop. Do not fill
        // holes or overwrite local phase edits with a nominal template.
        std::optional<std::string> periodic;
        if (fixedScheme && posPhase.size() == quint64(normalizedWidth) * normalizedHeight) {
            periodic = fcngraph::phase_codec::encodeFixedClockTemplate(
                posPhase, *fixedScheme, phaseCount, patternOffset, {originX, originY});
        }
        if (periodic) {
            out << QString::fromStdString(*periodic);
        } else {
            out << "#phase codec: phase_count=" << phaseCount
                << ", block_size=" << blockSize
                << ", encoding=packed_hex_2bit_row_major\n";
            out << "### tile(x,y) : packed_hex for a "
                << blockSize << "x" << blockSize << " phase block ###\n";
            std::map<position, int> normalizedPosPhase;
            for (const auto &[pos, phase] : posPhase)
                normalizedPosPhase.emplace(normalizePos(pos), phase);
            const auto encodedTiles = fcngraph::phase_codec::encodePhaseMapToTiles(
                normalizedPosPhase, phaseCount, blockSize, normalizedWidth, normalizedHeight);
            for (const auto &tile : encodedTiles) {
                out << "tile(" << tile.tileX << "," << tile.tileY << "):0x"
                    << QString::fromStdString(tile.hex) << ";\n";
            }
        }
    } catch (const std::exception &ex) {
        mainWindow->printToStatusBar(QString("Failed to encode phase map: %1").arg(ex.what()));
        return QString();
    }
    out << "#phase map\n";
    out.flush();
    if (out.status() != QTextStream::Ok || !file.commit()) {
        mainWindow->printToStatusBar(tr("Failed to write %1").arg(outputPath));
        return {};
    }

    mainWindow->printToStatusBar(label + " .ifcn saved: " + QDir::toNativeSeparators(outputPath));
    return outputPath;
}

void VerilogHandler::saveGraphRenderLatex(
    const QString &sourceFilePath,
    Parse &parse,
    const std::map<unsigned int, position> &nodePositions,
    const std::map<std::pair<unsigned int, unsigned int>, std::vector<position>> &routes,
    const std::map<position, int> &posPhase,
    int phaseCount,
    int width,
    int height,
    const QString &outputDirSuffix,
    const QString &outputFileSuffix,
    bool showNullLabels)
{
    const QFileInfo sourceInfo(sourceFilePath);
    const QString outputStem = layoutOutputStem(sourceInfo, parse);
    const QString outputDirPath = layoutOutputDirPath(sourceInfo,
                                                     outputStem,
                                                     outputDirSuffix);
    if (!QDir().mkpath(outputDirPath)) {
        mainWindow->printToStatusBar("Failed to create layout LaTeX directory: " +
                                     QDir::toNativeSeparators(outputDirPath));
        return;
    }
    const QString fileSuffix = outputFileSuffix.trimmed().isEmpty()
        ? QStringLiteral("_layout.tex")
        : outputFileSuffix;
    const QString outputPath = QDir(outputDirPath).filePath(outputStem + fileSuffix);

    bool hasCoord = false;
    unsigned int originX = 0;
    unsigned int originY = 0;
    unsigned int maxX = 0;
    unsigned int maxY = 0;
    auto includeCoord = [&](const position &pos) {
        if (!hasCoord) {
            originX = maxX = pos.first;
            originY = maxY = pos.second;
            hasCoord = true;
            return;
        }
        originX = std::min(originX, pos.first);
        originY = std::min(originY, pos.second);
        maxX = std::max(maxX, pos.first);
        maxY = std::max(maxY, pos.second);
    };

    for (const auto &entry : nodePositions) {
        includeCoord(entry.second);
    }
    for (const auto &route : routes) {
        for (const position &pos : route.second) {
            includeCoord(pos);
        }
    }
    if (!hasCoord) {
        for (const auto &entry : posPhase) {
            includeCoord(entry.first);
        }
    }

    if (!hasCoord) {
        mainWindow->printToStatusBar("No layout coordinates to save as LaTeX.");
        return;
    }

    Q_UNUSED(width);
    Q_UNUSED(height);
    const int normalizedWidth = static_cast<int>(maxX - originX + 1);
    const int normalizedHeight = static_cast<int>(maxY - originY + 1);
    auto normalizePos = [&](const position &pos) -> position {
        return {pos.first - originX, pos.second - originY};
    };

    std::map<unsigned int, position> normalizedNodePositions;
    for (const auto &entry : nodePositions) {
        normalizedNodePositions[entry.first] = normalizePos(entry.second);
    }

    std::map<std::pair<unsigned int, unsigned int>, std::vector<position>> normalizedRoutes;
    for (const auto &route : routes) {
        auto &path = normalizedRoutes[route.first];
        path.reserve(route.second.size());
        for (const position &pos : route.second) {
            path.push_back(normalizePos(pos));
        }
    }

    std::map<position, int> normalizedPosPhase;
    for (const auto &entry : posPhase) {
        if (entry.first.first < originX || entry.first.first > maxX ||
            entry.first.second < originY || entry.first.second > maxY) {
            continue;
        }
        normalizedPosPhase[normalizePos(entry.first)] = entry.second;
    }

    std::set<position> usedPositions;
    for (const auto &entry : normalizedNodePositions) {
        usedPositions.insert(entry.second);
    }
    for (const auto &route : normalizedRoutes) {
        for (const position &pos : route.second) {
            usedPositions.insert(pos);
        }
    }

    QSaveFile file(outputPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        mainWindow->printToStatusBar("Failed to save layout LaTeX: " + QDir::toNativeSeparators(outputPath));
        return;
    }

    QTextStream out(&file);
    out << "\\documentclass[tikz]{standalone}\n"
        << "\\usetikzlibrary{calc,arrows.meta}\n"
        << "\\newcommand{\\phasecell}[1]{\\vbox to 1cm{\\vfil\\hbox{\\hspace{1pt}\\scriptsize #1}\\vspace{1pt}}}\n"
        << "\\begin{document}\n"
        << "\\begin{tikzpicture}[\n"
        << "scale=0.5,transform shape,\n"
        << "cell/.style={rectangle, minimum size=1cm, inner sep=0pt, text width=1cm, align=left},\n"
        << "c-1/.style={cell, fill=white, text=black},\n"
        << "c0/.style={cell, fill=lightgray!50, text=black},\n"
        << "c1/.style={cell, fill=lightgray, text=black},\n"
        << "c2/.style={cell, fill=gray, text=black},\n"
        << "c3/.style={cell, fill=darkgray!90, text=white},\n"
        << "v/.style={circle, draw, fill=white, line width = 0.8pt, minimum size=0.7cm},\n"
        << "vi/.style={circle, draw, fill=white, line width = 0.8pt, minimum size=0.5cm,text=red},\n"
        << "vo/.style={circle, draw, fill=white, line width = 0.8pt, minimum size=0.5cm,text=blue},\n"
        << "route/.style={->, >={Stealth[]},line width=0.8pt, blue!50}\n"
        << "]\n";

    for (int y = 0; y < normalizedHeight; ++y) {
        for (int x = 0; x < normalizedWidth; ++x) {
            const position pos{static_cast<unsigned int>(x), static_cast<unsigned int>(y)};
            const QString coord = layoutCoordText(pos);
            if (usedPositions.find(pos) == usedPositions.end()) {
                out << "\\node[c-1] at " << coord
                    << (showNullLabels ? "{\\phasecell{null}};\n" : "{};\n");
                continue;
            }

            const auto phaseIt = normalizedPosPhase.find(pos);
            if (phaseIt == normalizedPosPhase.end()) {
                out << "\\node[c-1] at " << coord
                    << (showNullLabels ? "{\\phasecell{null}};\n" : "{};\n");
                continue;
            }
            const int phase = layoutPhaseValue(phaseIt->second, phaseCount);
            out << "\\node[c" << phase << "] at " << coord
                << "{\\phasecell{" << phase << "}};\n";
        }
    }

    for (const auto &entry : normalizedNodePositions) {
        out << "\\node[v] (" << entry.first << ") at "
            << layoutCoordText(entry.second)
            << "{" << entry.first << "};\n";
    }

    for (const auto &route : normalizedRoutes) {
        if (route.second.empty()) {
            continue;
        }
        out << "\\draw[route](" << route.first.first << ")--";
        for (std::size_t i = 1; i + 1 < route.second.size(); ++i) {
            out << layoutCoordText(route.second[i]) << "--";
        }
        out << "(" << route.first.second << ");\n";
    }

    out << "\\end{tikzpicture}\n\\end{document}\n";
    out.flush();
    if (out.status() != QTextStream::Ok || !file.commit()) {
        mainWindow->printToStatusBar(tr("Failed to write %1").arg(outputPath));
        return;
    }

    mainWindow->printToStatusBar("Layout LaTeX saved: " + QDir::toNativeSeparators(outputPath));
}

void VerilogHandler::putCellItem(position _cellpos, int _celllayer, CellType _cellType,  std::map<position, int>& _pos_phase, QString _name)
{
    int x_coord = 0;
    int y_coord = 0;
    if (!sceneCoordinates(_cellpos, x_coord, y_coord)) {
        qWarning() << "[VerilogHandler] Skip mapped cell with invalid scene coordinate:"
                   << _cellpos.first << _cellpos.second;
        return;
    }

    int cell_layer = _celllayer;
    position node_pos = {_cellpos.first / 5, _cellpos.second / 5};
    auto phase_it = _pos_phase.find(node_pos);
    int phase = (phase_it != _pos_phase.end()) ? phase_it->second : -1;

    QCADCellItem *cellItem = new QCADCellItem(x_coord, y_coord, cell_layer, phase, _cellType, _name);
    mainWindow->checkCellInserted(mainWindow->layers, cellItem, cell_layer, x_coord, y_coord);
}

void VerilogHandler::putClock(std::map<position, int>& _pos_phase)
{
    for(auto &v : _pos_phase)
    {
        auto pos = v.first;
        int x = ((pos.first*5) + 2) * 20 + 200;
        int y = ((pos.second*5) + 2) * 20 + 200;
        if((v.second >= 0) && (v.second <= 3))
        {
            QCADClockScheme *item = new QCADClockScheme(v.second);
            item->setPos(x, y);
            item->setZValue(-1);
            mainWindow->scene->addItem(item);
        }
    }
}

void VerilogHandler::generateSVG()
{
    QRectF itemsBoundingRect = mainWindow->scene->exportContentBounds();

    if (!itemsBoundingRect.isValid() || itemsBoundingRect.isEmpty()) {
        QString message = "No cell-level layout to save.";
        mainWindow->printToStatusBar(message);
        return;
    }

    itemsBoundingRect = itemsBoundingRect.normalized();

    const QFileInfo currentFileInfo(mainWindow->currentFilePath());
    const QString circuitName = currentFileInfo.completeBaseName().isEmpty()
        ? QStringLiteral("cell_level_layout")
        : currentFileInfo.completeBaseName();
    const QDir outputDir = currentFileInfo.absoluteDir().exists()
        ? currentFileInfo.absoluteDir()
        : QDir::current();
    QString selectedFilter;
    QString outputPath = QFileDialog::getSaveFileName(mainWindow,
                                                      QObject::tr("Save Cell-Level Layout"),
                                                      outputDir.absoluteFilePath(circuitName + "_cell_level_layout.pdf"),
                                                      QObject::tr("PDF files (*.pdf);;SVG files (*.svg)"),
                                                      &selectedFilter);
    if (outputPath.isEmpty()) {
        return;
    }

    QString suffix = QFileInfo(outputPath).suffix().toLower();
    if (suffix != QStringLiteral("svg") && suffix != QStringLiteral("pdf")) {
        suffix = selectedFilter.contains(QStringLiteral("SVG"), Qt::CaseInsensitive)
            ? QStringLiteral("svg")
            : QStringLiteral("pdf");
        outputPath += QLatin1Char('.') + suffix;
        // The dialog checked only the literal name entered by the user.
        if (!DesignFile::confirmReplacement(mainWindow, outputPath)) return;
    }

    const auto path = QDir::toNativeSeparators(outputPath);
    if (!mainWindow->saveCellLevelLayoutGraphic(outputPath)) {
        mainWindow->printToStatusBar(tr("Failed to write %1").arg(path));
        return;
    }
    const auto message = suffix == QStringLiteral("pdf")
        ? QStringLiteral("Cell-level layout saved as cropped PDF: %1 (%2x%3 pt)")
        : QStringLiteral("Cell-level layout saved as SVG: %1 (%2x%3)");
    mainWindow->printToStatusBar(message.arg(path).arg(int(std::ceil(itemsBoundingRect.width())))
                                                .arg(int(std::ceil(itemsBoundingRect.height()))));
}

#include "VerilogHandler.moc"
