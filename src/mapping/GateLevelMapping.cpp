#include "GateLevelMapping.h"
#include <QFile>
#include <QTextStream>
#include <QDebug>
#include <QRegularExpression>
#include <QMessageBox>
#include <QTimer>
#include <QApplication>
#include <QScreen>
#include <QSet>
#include <QShowEvent>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QPainter>
#include <QStyleOptionGraphicsItem>
#include <QWindow>
#include <algorithm>
#include <charconv>
#include <iterator>
#include <unordered_map>
#include <unordered_set>
#include <limits>
#include <exception>
#include <string>
#include "layout/FixedClock.h"
#include <mapping/io/ifcnMappingMetadata.h>
#include "ui/mainwindow/MainWindow.h"

namespace {
// A single scene item keeps Fit, pan, zoom and node highlighting usable
// without allocating a graphics item (or a cell) for every occupied site.
class GatePreview final : public QGraphicsObject
{
    static constexpr int pitch = CLOCK_SCHEME_SIZE_5;
    struct Gate {
        QRectF rect;
        QColor color;
        QString label;
    };
    QVector<QLineF> segments;
    QVector<Gate> gates;
    QRectF bounds;

    static QPointF center(const QPoint &tile)
    {
        const auto origin = GateLevelMapping::clockGridOrigin();
        const qreal offset = (pitch - GRID_SIZE) / 2.0;
        return (QPointF(tile) + QPointF(origin)) * pitch + QPointF(offset, offset);
    }

public:
    GatePreview(const GateLevelMapping &mapping, const std::set<int> &outputs)
    {
        setAcceptedMouseButtons(Qt::NoButton);
        setFlag(ItemUsesExtendedStyleOption);
        setZValue(-1);
        for (const auto &path : mapping.routes) {
            // Preserve every bend, including those of legacy multi-bend files.
            int start = 0;
            for (int i = 1; i < path.size(); ++i) {
                if (i + 1 < path.size() && path[i+1] - path[i] == path[i] - path[i-1]) continue;
                const QLineF line(center(path[start]), center(path[i]));
                segments.append(line);
                bounds |= QRectF(line.p1(), line.p2()).normalized().adjusted(-5, -5, 5, 5);
                start = i;
            }
        }
        for (const auto &node : mapping.nodes) {
            const QPointF p = center(node.pos);
            const bool output = outputs.count(node.index) || node.type == "output";
            const bool input = node.type == "input";
            const QColor color = output ? QColor(196, 65, 92) : input ? QColor(0, 116, 185)
                : node.type == "not" ? QColor(109, 83, 174) : QColor(20, 117, 110);
            const QString label = input ? "IN" : node.type == "output" ? "OUT"
                : node.type == "fanout" ? "FAN" : node.type.toUpper();
            const QRectF rect(p.x() - 43, p.y() - 34, 86, 68);
            gates.append({rect, color, label});
            bounds |= rect;
        }
    }

    QRectF boundingRect() const override { return bounds; }
    void paint(QPainter *p, const QStyleOptionGraphicsItem *opt, QWidget *) override
    {
        const qreal side = pitch * QStyleOptionGraphicsItem::levelOfDetailFromTransform(p->worldTransform());
        p->save();
        p->setRenderHint(QPainter::Antialiasing, side >= 5);
        p->setPen(QPen(QColor(55, 101, 144, side < 2 ? 60 : 190), side < 14 ? 0 : 7));
        p->drawLines(segments);
        p->setPen(Qt::NoPen);
        QFont font = p->font();
        font.setBold(true);
        font.setPixelSize(22);
        p->setFont(font);
        for (const auto &gate : gates) {
            if (!opt->exposedRect.intersects(gate.rect)) continue;
            p->fillRect(gate.rect, gate.color);
            if (side >= 44) {
                p->setPen(Qt::white);
                p->drawText(gate.rect, Qt::AlignCenter, gate.label);
            }
        }
        p->restore();
    }
};

QScreen *screenForWidget(QWidget *widget)
{
    if (widget != nullptr) {
        QWidget *topLevel = widget->window();
        if (topLevel != nullptr && topLevel->windowHandle() != nullptr
            && topLevel->windowHandle()->screen() != nullptr) {
            return topLevel->windowHandle()->screen();
        }
    }
    return QApplication::primaryScreen();
}

bool sceneCoordinates(const position &cellPos, int &xCoord, int &yCoord)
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

qulonglong environmentLimit(const char *name, qulonglong defaultValue)
{
    const QByteArray rawValue = qgetenv(name);
    if (rawValue.isEmpty()) {
        return defaultValue;
    }

    bool ok = false;
    const qulonglong value = QString::fromLatin1(rawValue).trimmed().toULongLong(&ok);
    return ok ? value : defaultValue;
}

qulonglong firstUnsignedNumber(const QString &text)
{
    const QRegularExpression numberPattern(QStringLiteral("(\\d+)"));
    const QRegularExpressionMatch match = numberPattern.match(text);
    if (!match.hasMatch()) {
        return 0;
    }

    bool ok = false;
    const qulonglong value = match.captured(1).toULongLong(&ok);
    return ok ? value : 0;
}

qulonglong lastUnsignedNumber(const QString &text)
{
    const QRegularExpression numberPattern(QStringLiteral("(\\d+)"));
    QRegularExpressionMatchIterator matches = numberPattern.globalMatch(text);
    qulonglong value = 0;
    while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        bool ok = false;
        const qulonglong nextValue = match.captured(1).toULongLong(&ok);
        if (ok) {
            value = nextValue;
        }
    }
    return value;
}

bool exceedsInteractiveLimit(qulonglong value, qulonglong limit)
{
    return limit > 0 && value > limit;
}

QSize phaseLayoutSize(const QString &area)
{
    static const QRegularExpression width(QStringLiteral("width\\s*:\\s*(\\d+)"));
    static const QRegularExpression height(QStringLiteral("height\\s*:\\s*(\\d+)"));
    return {width.match(area).captured(1).toInt(), height.match(area).captured(1).toInt()};
}

class CenteredMessageBox : public QMessageBox
{
public:
    CenteredMessageBox(QWidget *parent,
                       QMessageBox::Icon icon,
                       const QString &title,
                       const QString &text)
        : QMessageBox(icon,
                      title,
                      text,
                      QMessageBox::Ok,
                      parent ? parent->window() : nullptr),
          anchor(parent ? parent->window() : nullptr)
    {
        setWindowModality(anchor ? Qt::WindowModal : Qt::ApplicationModal);
    }

protected:
    void showEvent(QShowEvent *event) override
    {
        QMessageBox::showEvent(event);
        centerOnAnchor();
        QTimer::singleShot(0, this, [this]() { centerOnAnchor(); });
        QTimer::singleShot(50, this, [this]() { centerOnAnchor(); });
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QMessageBox::resizeEvent(event);
        if (isVisible()) {
            centerOnAnchor();
        }
    }

private:
    void centerOnAnchor()
    {
        QWidget *target = anchor;
        if (target == nullptr || !target->isVisible()) {
            target = QApplication::activeWindow();
        }

        QPoint centerPoint;
        QScreen *screen = nullptr;
        if (target != nullptr) {
            centerPoint = target->mapToGlobal(target->rect().center());
            screen = screenForWidget(target);
        } else {
            screen = QApplication::primaryScreen();
            if (screen != nullptr) {
                centerPoint = screen->availableGeometry().center();
            }
        }

        QSize dialogSize = frameGeometry().size();
        if (dialogSize.isEmpty() || dialogSize.width() <= 0 || dialogSize.height() <= 0) {
            dialogSize = sizeHint();
        }
        QPoint topLeft(centerPoint.x() - dialogSize.width() / 2,
                       centerPoint.y() - dialogSize.height() / 2);

        if (screen != nullptr) {
            const QRect available = screen->availableGeometry();
            topLeft.setX(qBound(available.left(),
                                topLeft.x(),
                                available.right() - dialogSize.width() + 1));
            topLeft.setY(qBound(available.top(),
                                topLeft.y(),
                                available.bottom() - dialogSize.height() + 1));
        }

        move(topLeft);
    }

    QWidget *anchor = nullptr;
};

void showCenteredMessageBox(QWidget *parent,
                            QMessageBox::Icon icon,
                            const QString &title,
                            const QString &text)
{
    if (qEnvironmentVariableIntValue("IFCN_NONINTERACTIVE") != 0) {
        qInfo().noquote() << "[GateLevelMapping]" << title << "-" << text;
        return;
    }
    CenteredMessageBox box(parent, icon, title, text);
    box.exec();
}

void resetSceneLayers(MainWindow *mainWindow, const QStringList &layerNames = {
                          QStringLiteral("Main Cell Layer"),
                          QStringLiteral("second layer"),
                          QStringLiteral("third layer")})
{
    if (mainWindow == nullptr || mainWindow->scene == nullptr || mainWindow->layerComboBox == nullptr) {
        return;
    }

    mainWindow->scene->clearSelection();
    mainWindow->scene->clearFastRender();
    mainWindow->scene->clearPhaseRecord();

    for (auto &layer : mainWindow->layers) qDeleteAll(layer);
    mainWindow->layers.clear();
    mainWindow->setInputNames({});

    QSignalBlocker blocker(mainWindow->layerComboBox);
    while (mainWindow->layerComboBox->GetNumRows() > 0) {
        mainWindow->layerComboBox->RemoveItem(mainWindow->layerComboBox->GetNumRows() - 1);
    }

    for (const QString &layerName : layerNames) {
        mainWindow->layerComboBox->AddItem(layerName, true);
        mainWindow->layers.push_back(QVector<QGraphicsItem*>());
    }
    mainWindow->layerComboBox->setCurrentIndex(0);
    mainWindow->scene->setCurrentLayerIndex(0);
}
} // namespace

GateLevelMapping::GateLevelMapping(MainWindow *parent)
    : QObject(parent), mainWindow(parent)
{
    // qDebug() << "[GateLevelMapping] initialized (Qt containers)";
}

void GateLevelMapping::resetForCellLayout(const QStringList &layerNames)
{
    GateLevelMapping empty;
    swapMappingData(empty);
    resetSceneLayers(mainWindow, layerNames);
    mainWindow->view->setTileMapping(*this);
}

void GateLevelMapping::swapMappingData(GateLevelMapping &other)
{
    delete overview.data();
    overview = other.overview;
    other.overview = nullptr;
    // Keep the QObject and its signal connections attached to the editor.
    const auto data = [](GateLevelMapping &m) {
        return std::tie(m.circuitName, m.nodes, m.routes, m.routeIterationDistances,
                        m.mappedRouteCells, m.coordPhaseMap, m.physicalPhaseMap,
                        m.hasPhysicalPhaseMap, m.exactPhysicalPhaseTrace, m.metadata,
                        m.currentMappingFilePath, m.phaseCodecPhaseCount, m.phaseCodecBlockSize,
                        m.phaseCodecDeclared, m.phasePeriod, m.legacyPhasePeriod,
                        m.packedPhasesSeen, m.legacyEncodedPhaseMap,
                        m.mappingMode, m.mappingModeExplicit, m.emittedPhysicalSites,
                        m.primaryOutputs, m.primaryOutputCellNames);
    };
    auto current = data(*this);
    auto next = data(other);
    current.swap(next);
}

bool GateLevelMapping::parseGateLevelMappingFile(const QString &filePath, bool showDialogs)
{
    // An invalid file must leave both the circuit metadata and the editable
    // device intact, even if it fails only during physical mapping.
    GateLevelMapping candidate;
    candidate.mainWindow = mainWindow;
    if (!candidate.loadCandidate(filePath, showDialogs)) return false;
    const bool refit = overviewOnly() || candidate.overviewOnly();
    swapMappingData(candidate);
    mainWindow->view->setTileMapping(*this);
    if (refit) mainWindow->centerViewOnItems();
    mainWindow->updateLayoutInfoFromMapping(*this);
    emit mappingLoaded();
    if (showDialogs) {
        showCenteredMessageBox(mainWindow,
            QMessageBox::Information,
            "Parsing Complete",
            QString("Circuit: %1\nNodes: %2\nRoutes: %3\nPhase entries: %4")
            .arg(circuitName)
            .arg(nodes.size())
            .arg(routes.size())
            .arg(coordPhaseMap.size()));
    }
    return true;
}

QVector<QPoint> GateLevelMapping::previewPath(const QVector<QPoint> &path)
{
    // Keep the true pin neighbours for schematic port ordering. Straight
    // runs are bounded by their endpoints, so this preserves all extrema.
    QVector<QPoint> result;
    for (int i = 0; i < path.size(); ++i) {
        if (i < 2 || i + 2 >= path.size() || path[i] - path[i-1] != path[i+1] - path[i])
            result.append(path[i]);
    }
    return result;
}

bool GateLevelMapping::loadCandidate(const QString &filePath, bool showDialogs)
{
    if (filePath.isEmpty()) {
        qWarning() << "[GateLevelMapping] Empty file path.";
        return false;
    }

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (showDialogs) {
            showCenteredMessageBox(mainWindow,
                                   QMessageBox::Warning,
                                   "File Error",
                                   "Cannot open file:\n" + filePath);
        }
        return false;
    }

    QTextStream in(&file);
    currentMappingFilePath = filePath;

    bool nodeSection = false;
    bool pathSection = false;
    bool phaseSection = false;
    bool physicalPhaseSection = false;
    bool physicalPhaseSectionSeen = false;
    bool physicalPhaseTraceSeen = false;
    bool phaseGranularitySeen = false;
    QString phaseGranularityValue;
    qsizetype physicalPhaseEntryCount = 0;
    bool hasPendingIterationDistance = false;
    unsigned int pendingIterationDistance = 0;
    QMap<QPair<int, int>, bool> routesWithExplicitDistance;
    fcngraph::IfcnMappingModeResolver mappingModeResolver;
    QString parseError;
    const QRegularExpression mappingModePattern(
        QStringLiteral("^#\\s*mapping\\s+mode\\s*:\\s*(.*?)\\s*$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression mappingModeKeyPattern(
        QStringLiteral("^#\\s*mapping\\s+mode\\b.*$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression iterationDistancePattern(
        QStringLiteral("^#\\s*iteration(?:_|\\s+)distance\\s*(?:=|:)\\s*(\\d+)\\s*$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression iterationDistanceKeyPattern(
        QStringLiteral("^#\\s*iteration(?:_|\\s+)distance\\b.*$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression physicalPhaseSectionPattern(
        QStringLiteral("^#\\s*physical\\s+phase\\s+map\\s*$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression physicalPhaseSectionKeyPattern(
        QStringLiteral("^#\\s*physical\\s+phase\\s+map\\b.*$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression physicalPhaseTracePattern(
        QStringLiteral("^#\\s*physical\\s+phase\\s+trace\\s*:\\s*layer_aware_xyz\\s*$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression physicalPhaseTraceKeyPattern(
        QStringLiteral("^#\\s*physical\\s+phase\\s+trace\\b.*$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression phaseGranularityPattern(
        QStringLiteral("^#\\s*phase\\s+granularity\\s*:\\s*(.*?)\\s*$"),
        QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression phaseGranularityKeyPattern(
        QStringLiteral("^#\\s*phase\\s+granularity\\b.*$"),
        QRegularExpression::CaseInsensitiveOption);

    const auto rejectDanglingDistance = [&]() -> bool {
        if (!hasPendingIterationDistance) {
            return false;
        }
        parseError = QStringLiteral(
            "iteration_distance is not followed by a route in the paths section");
        return true;
    };

    while (!in.atEnd()) {
        QString line = in.readLine().trimmed();
        if (line.isEmpty()) continue;
        try {
            if (line.startsWith('#') && primaryOutputs.observeLine(line.toStdString())) {
                if (nodeSection || pathSection || phaseSection || physicalPhaseSection)
                    throw std::runtime_error("IFCN primary output declaration must precede data sections");
                continue;
            }
        } catch (const std::exception &error) {
            parseError = QString::fromStdString(error.what());
            break;
        }

        if (physicalPhaseSectionKeyPattern.match(line).hasMatch()) {
            if (!physicalPhaseSectionPattern.match(line).hasMatch()) {
                parseError = QStringLiteral(
                    "malformed IFCN physical phase map section marker");
                break;
            }
            if (rejectDanglingDistance()) break;
            if (physicalPhaseSection) {
                if (physicalPhaseEntryCount == 0) {
                    parseError = QStringLiteral(
                        "IFCN physical phase map section contains no entries");
                    break;
                }
                physicalPhaseSection = false;
            } else {
                if (nodeSection || pathSection || phaseSection) {
                    parseError = QStringLiteral(
                        "IFCN physical phase map starts before the current section is closed");
                    break;
                }
                if (physicalPhaseSectionSeen) {
                    parseError = QStringLiteral(
                        "duplicate IFCN physical phase map section");
                    break;
                }
                physicalPhaseSectionSeen = true;
                physicalPhaseSection = true;
                hasPhysicalPhaseMap = true;
            }
            continue;
        }

        if (physicalPhaseSection) {
            if (line.startsWith('#')) {
                const QString lowered = line.toLower();
                if (lowered.startsWith(QStringLiteral("#nodes info")) ||
                    lowered.startsWith(QStringLiteral("#paths info")) ||
                    lowered.startsWith(QStringLiteral("#phase map")) ||
                    lowered.startsWith(QStringLiteral("#encoded phase map")) ||
                    lowered.startsWith(QStringLiteral("#phase codec")) ||
                    lowered.startsWith(QStringLiteral("#physical phase trace")) ||
                    lowered.startsWith(QStringLiteral("#phase granularity")) ||
                    lowered.startsWith(QStringLiteral("#mapping mode")) ||
                    lowered.startsWith(QStringLiteral("#iteration_distance")) ||
                    lowered.startsWith(QStringLiteral("#iteration distance"))) {
                    parseError = QStringLiteral(
                        "IFCN physical phase map section is not closed");
                    break;
                }
                continue;
            }
            QString physicalPhaseError;
            if (!parsePhysicalPhaseLine(line, &physicalPhaseError)) {
                parseError = physicalPhaseError;
                break;
            }
            ++physicalPhaseEntryCount;
            continue;
        }

        if (physicalPhaseTraceKeyPattern.match(line).hasMatch()) {
            if (!physicalPhaseTracePattern.match(line).hasMatch()) {
                parseError = QStringLiteral(
                    "malformed or unsupported IFCN physical phase trace declaration");
                break;
            }
            if (physicalPhaseTraceSeen) {
                parseError = QStringLiteral(
                    "duplicate IFCN physical phase trace declaration");
                break;
            }
            physicalPhaseTraceSeen = true;
            exactPhysicalPhaseTrace = true;
            parseMetadataLine(line);
            continue;
        }

        if (phaseGranularityKeyPattern.match(line).hasMatch()) {
            const QRegularExpressionMatch granularityMatch =
                phaseGranularityPattern.match(line);
            if (!granularityMatch.hasMatch() ||
                granularityMatch.captured(1).trimmed().isEmpty()) {
                parseError = QStringLiteral(
                    "malformed IFCN phase granularity declaration");
                break;
            }
            if (phaseGranularitySeen) {
                parseError = QStringLiteral(
                    "duplicate IFCN phase granularity declaration");
                break;
            }
            phaseGranularitySeen = true;
            phaseGranularityValue =
                granularityMatch.captured(1).trimmed().toLower();
            parseMetadataLine(line);
            continue;
        }

        if (line.startsWith("#")) {
            parseMetadataLine(line);
        }

        if (mappingModeKeyPattern.match(line).hasMatch()) {
            const QRegularExpressionMatch mappingModeMatch =
                mappingModePattern.match(line);
            if (!mappingModeMatch.hasMatch()) {
                parseError = QStringLiteral("malformed IFCN mapping mode declaration");
                break;
            }
            try {
                mappingModeResolver.observeModeValue(
                    mappingModeMatch.captured(1).toStdString());
            } catch (const std::exception &error) {
                parseError = QString::fromStdString(error.what());
                break;
            }
            continue;
        }

        if (line.startsWith("#circuit name:")) {
            circuitName = line.section(':', 1).trimmed();
        }
        else if (line.startsWith("#nodes info")) {
            if (rejectDanglingDistance()) break;
            const bool opening = !nodeSection;
            nodeSection = opening;
            pathSection = phaseSection = false;
            continue;
        }
        else if (line.startsWith("#paths info")) {
            if (rejectDanglingDistance()) break;
            const bool opening = !pathSection;
            pathSection = opening;
            nodeSection = phaseSection = false;
            continue;
        }
        else if (line.startsWith("#phase map") || line.startsWith("#encoded phase map")) {
            if (line.startsWith("#encoded phase map")) legacyEncodedPhaseMap = true;
            if (rejectDanglingDistance()) break;
            const bool opening = !phaseSection;
            phaseSection = opening;
            nodeSection = pathSection = false;
            continue;
        }
        else if (line.startsWith("#phase codec")) {
            try {
                parsePhaseCodecLine(line);
            } catch (const std::exception &error) {
                parseError = QString::fromUtf8(error.what());
                break;
            }
            continue;
        }
        else if (iterationDistanceKeyPattern.match(line).hasMatch()) {
            if (!pathSection) {
                parseError = QStringLiteral(
                    "iteration_distance is only valid inside the paths section");
                break;
            }
            const QRegularExpressionMatch iterationMatch =
                iterationDistancePattern.match(line);
            if (!iterationMatch.hasMatch()) {
                parseError = QStringLiteral(
                    "malformed IFCN iteration_distance declaration");
                break;
            }
            if (hasPendingIterationDistance) {
                parseError = QStringLiteral(
                    "duplicate iteration_distance before one route");
                break;
            }
            bool converted = false;
            const qulonglong parsedDistance =
                iterationMatch.captured(1).toULongLong(&converted);
            if (!converted ||
                parsedDistance > std::numeric_limits<unsigned int>::max()) {
                parseError = QStringLiteral("IFCN iteration_distance is out of range");
                break;
            }
            pendingIterationDistance = static_cast<unsigned int>(parsedDistance);
            hasPendingIterationDistance = true;
            continue;
        }
        else if (line.startsWith("#")) {
            continue;
        }

        if (nodeSection && line.contains(',')) {
            parseNodeLine(line);
        } 
        else if (pathSection && line.contains(':')) {
            QPair<int, int> parsedEdge;
            QString routeError;
            if (!parsePathLine(line,
                               pendingIterationDistance,
                               &parsedEdge,
                               &routeError)) {
                parseError = routeError;
                break;
            }
            mappingModeResolver.observeIterationDistance(
                pendingIterationDistance);
            if (hasPendingIterationDistance) {
                routesWithExplicitDistance.insert(parsedEdge, true);
            }
            pendingIterationDistance = 0;
            hasPendingIterationDistance = false;
        }
        else if (phaseSection && (line.contains(':') || phasePeriod)) {
            try {
                parsePhaseLine(line);
            } catch (const std::exception &error) {
                parseError = QString::fromUtf8(error.what());
                break;
            }
        }
    }

    file.close();

    if (parseError.isEmpty() && hasPendingIterationDistance) {
        rejectDanglingDistance();
    }
    if (parseError.isEmpty() && physicalPhaseSection) {
        parseError = QStringLiteral("IFCN physical phase map section is not closed");
    }
    const qulonglong cellCount = firstUnsignedNumber(metadataValue({QStringLiteral("cell count")}));
    const qulonglong layoutArea = lastUnsignedNumber(metadataValue({QStringLiteral("layout area")}));
    const qulonglong cellLimit = environmentLimit("IFCN_MAX_INTERACTIVE_MAPPING_CELLS", 500000);
    const qulonglong areaLimit = environmentLimit("IFCN_MAX_INTERACTIVE_LAYOUT_AREA", 300000);
    const bool skipByCellCount = cellCount > 0 && exceedsInteractiveLimit(cellCount, cellLimit);
    const bool skipByArea = cellCount == 0 && layoutArea > 0 && exceedsInteractiveLimit(layoutArea, areaLimit);
    if (parseError.isEmpty() && (packedPhasesSeen || phaseCodecDeclared || legacyEncodedPhaseMap)) {
        QSet<QPoint> occupied;
        for (const auto &node : nodes) occupied.insert(node.pos);
        // The period defines all phases. A gate preview only draws clock
        // markers at pins and bends. Keep full paths for geometry checks.
        const bool compact = phasePeriod && (skipByCellCount || skipByArea)
            && metadata.value("mapping mode") == "combinational";
        for (const auto &path : std::as_const(routes)) {
            const auto points = compact ? previewPath(path) : path;
            for (const auto &point : points) occupied.insert(point);
        }
        if (phasePeriod) {
            parseError = expandPeriodicPhases(occupied);
        } else {
            for (const auto &point : occupied) {
                if (!coordPhaseMap.contains(point)) {
                    parseError = QStringLiteral("packed phase map is missing occupied tile (%1,%2)")
                        .arg(point.x()).arg(point.y());
                    break;
                }
            }
        }
    }
    if (parseError.isEmpty()) {
        mappingModeResolver.observeFlowValue(
            metadataValue({QStringLiteral("flow")}).toStdString());
        try {
            const fcngraph::IfcnMappingModeResolution resolution =
                mappingModeResolver.resolve();
            mappingMode = resolution.mode;
            mappingModeExplicit = resolution.explicitMode;
            if (resolution.explicitMode &&
                mappingMode == MappingMode::Sequential &&
                routesWithExplicitDistance.size() != routes.size()) {
                parseError = QStringLiteral(
                    "sequential IFCN requires iteration_distance before every route");
            }
            if (parseError.isEmpty() &&
                mappingMode == MappingMode::Sequential) {
                if (resolution.explicitMode && !phaseGranularitySeen) {
                    parseError = QStringLiteral(
                        "canonical sequential IFCN requires '#phase granularity: tile'");
                } else if (phaseGranularitySeen &&
                           phaseGranularityValue != QStringLiteral("tile")) {
                    parseError = QStringLiteral(
                        "sequential IFCN requires tile phase granularity; stale qca_cell phase data is unsupported");
                } else if (hasPhysicalPhaseMap || exactPhysicalPhaseTrace) {
                    parseError = QStringLiteral(
                        "sequential IFCN rejects stale physical phase trace/map; the coarse tile phase map is authoritative");
                } else {
                    for (auto phase = coordPhaseMap.cbegin();
                         phase != coordPhaseMap.cend(); ++phase) {
                        if (phase.value() < 0 || phase.value() > 3) {
                            parseError = QStringLiteral(
                                "sequential IFCN tile phase is out of range at (%1,%2)")
                                             .arg(phase.key().x())
                                             .arg(phase.key().y());
                            break;
                        }
                    }
                }
            } else if (parseError.isEmpty() && exactPhysicalPhaseTrace &&
                       !hasPhysicalPhaseMap) {
                parseError = QStringLiteral(
                    "layer_aware_xyz physical phase trace requires a physical phase map");
            }
        } catch (const std::exception &error) {
            parseError = QString::fromStdString(error.what());
        }
    }
    if (!parseError.isEmpty()) {
        const QString message = QStringLiteral(
            "Invalid .ifcn metadata: %1").arg(parseError);
        qWarning().noquote() << "[GateLevelMapping]" << message;
        mainWindow->printToStatusBar(message);
        if (showDialogs) {
            showCenteredMessageBox(mainWindow,
                                   QMessageBox::Warning,
                                   QStringLiteral("Invalid Mapping"),
                                   message);
        }
        return false;
    }

    metadata.insert(QStringLiteral("mapping mode resolved"),
                    mappingMode == MappingMode::Sequential
                        ? QStringLiteral("sequential")
                        : QStringLiteral("combinational"));
    metadata.insert(QStringLiteral("mapping mode source"),
                    mappingModeExplicit
                        ? QStringLiteral("explicit")
                        : QStringLiteral("legacy/default"));

    const QString routeGeometryError = validateParsedRouteGeometry();
    if (!routeGeometryError.isEmpty()) {
        const QString message = QStringLiteral("Invalid .ifcn route geometry: %1")
                                    .arg(routeGeometryError);
        qWarning().noquote() << "[GateLevelMapping]" << message;
        mainWindow->printToStatusBar(message);
        if (showDialogs) {
            showCenteredMessageBox(mainWindow,
                                   QMessageBox::Warning,
                                   QStringLiteral("Invalid Mapping"),
                                   message);
        }
        return false;
    }

    if (mappingMode == MappingMode::Sequential) {
        QSet<QPoint> occupiedTiles;
        for (auto node = nodes.cbegin(); node != nodes.cend(); ++node) {
            occupiedTiles.insert(node.value().pos);
        }
        for (auto route = routes.cbegin(); route != routes.cend(); ++route) {
            for (const QPoint &tile : route.value()) {
                occupiedTiles.insert(tile);
            }
        }
        for (const QPoint &tile : occupiedTiles) {
            const auto phase = coordPhaseMap.constFind(tile);
            if (phase == coordPhaseMap.cend()) {
                const QString message = QStringLiteral(
                    "Invalid .ifcn metadata: sequential IFCN tile phase map is missing occupied tile (%1,%2)")
                                            .arg(tile.x()).arg(tile.y());
                qWarning().noquote() << "[GateLevelMapping]" << message;
                mainWindow->printToStatusBar(message);
                if (showDialogs) {
                    showCenteredMessageBox(mainWindow,
                                           QMessageBox::Warning,
                                           QStringLiteral("Invalid Mapping"),
                                           message);
                }
                return false;
            }
            if (phase.value() < 0 || phase.value() > 3) {
                const QString message = QStringLiteral(
                    "Invalid .ifcn metadata: sequential IFCN tile phase is out of range at (%1,%2)")
                                            .arg(tile.x()).arg(tile.y());
                qWarning().noquote() << "[GateLevelMapping]" << message;
                mainWindow->printToStatusBar(message);
                if (showDialogs) {
                    showCenteredMessageBox(mainWindow,
                                           QMessageBox::Warning,
                                           QStringLiteral("Invalid Mapping"),
                                           message);
                }
                return false;
            }
        }

        QString tilePhaseDrcError;
        const int limit = metadata.value("max same phase tiles", "4").toInt();
        if (limit < 1 || limit > 4)
            tilePhaseDrcError = tr("Sequential same-phase limit must be between 1 and 4.");
        if (metadata.value("clocking mode") == "use_fixed") {
            const auto offset = QRegularExpression(R"(^\((\d+),\s*(\d+)\)$)")
                                    .match(metadata.value("use pattern offset", "(0,0)"));
            if (!offset.hasMatch() || metadata.value("fixed clock template", "USE") != "USE")
                tilePhaseDrcError = tr("Invalid fixed USE clock metadata.");
            GridChessboard board(CLOCK_SCHEME::USE, {0, 0}, {4, 4});
            board.setPatternOffset(offset.captured(1).toUInt(), offset.captured(2).toUInt());
            for (auto it = coordPhaseMap.begin(); it != coordPhaseMap.end(); ++it) {
                const auto p = it.key();
                const int phase = board.getCoorPos_Phase(p.x(), p.y()) - 1;
                if (phasePeriod || occupiedTiles.contains(p)) {
                    if (it.value() != phase) {
                        tilePhaseDrcError = tr("USE phase mismatch at (%1,%2).").arg(p.x()).arg(p.y());
                        break;
                    }
                } else if (packedPhasesSeen) {
                    // The cyclic solver zero-pads unused entries of each packed block.
                    it.value() = phase;
                }
            }
        }
        for (auto route = routes.cbegin();
             route != routes.cend() && tilePhaseDrcError.isEmpty(); ++route) {
            const QVector<QPoint> &path = route.value();
            if (path.isEmpty()) {
                continue;
            }

            int previousPhase = coordPhaseMap.value(path.front());
            qsizetype samePhaseRun = 1;
            for (qsizetype index = 1; index < path.size(); ++index) {
                const QPoint &previousTile = path[index - 1];
                const QPoint &tile = path[index];
                const int phase = coordPhaseMap.value(tile);
                const int delta = (phase - previousPhase + 4) % 4;
                if (delta != 0 && delta != 1) {
                    tilePhaseDrcError = QStringLiteral(
                        "sequential IFCN tile phase DRC failed on route %1->%2: ordered tiles (%3,%4) phase %5 -> (%6,%7) phase %8 must be hold or +1 (mod 4)")
                        .arg(route.key().first).arg(route.key().second)
                        .arg(previousTile.x()).arg(previousTile.y())
                        .arg(previousPhase)
                        .arg(tile.x()).arg(tile.y()).arg(phase);
                    break;
                }

                if (phase == previousPhase) {
                    ++samePhaseRun;
                    if (samePhaseRun > limit) {
                        tilePhaseDrcError = QStringLiteral(
                            "sequential IFCN tile phase DRC failed on route %1->%2: more than %7 consecutive same-phase tiles ending at ordered tile %3 (%4,%5), phase %6")
                            .arg(route.key().first).arg(route.key().second)
                            .arg(index).arg(tile.x()).arg(tile.y()).arg(phase).arg(limit);
                        break;
                    }
                } else {
                    samePhaseRun = 1;
                }
                previousPhase = phase;
            }
        }
        if (!tilePhaseDrcError.isEmpty()) {
            const QString message = QStringLiteral(
                "Invalid .ifcn metadata: %1").arg(tilePhaseDrcError);
            qWarning().noquote() << "[GateLevelMapping]" << message;
            mainWindow->printToStatusBar(message);
            if (showDialogs) {
                showCenteredMessageBox(mainWindow,
                                       QMessageBox::Warning,
                                       QStringLiteral("Invalid Mapping"),
                                       message);
            }
            return false;
        }
        metadata.insert(QStringLiteral("tile phase drc"), QStringLiteral("passed"));
    }

    if (!phasePeriod) applyClockSchemePhaseTemplate();
    if (skipByCellCount || skipByArea) {
        resetSceneLayers(mainWindow);
        overview = new GatePreview(*this, primaryOutputs.nodes());
        mainWindow->scene->addItem(overview.data());
        const QString reason = skipByCellCount
            ? QStringLiteral("cell count %1 exceeds interactive limit %2").arg(cellCount).arg(cellLimit)
            : QStringLiteral("layout area %1 exceeds interactive limit %2").arg(layoutArea).arg(areaLimit);
        const QString skipMessage = QStringLiteral(
            "Gate-level .ifcn loaded, but cell-level interactive rendering was skipped because %1. "
            "Set IFCN_MAX_INTERACTIVE_MAPPING_CELLS=0 or IFCN_MAX_INTERACTIVE_LAYOUT_AREA=0 to disable this guard."
        ).arg(reason);
        qWarning() << "[GateLevelMapping]" << skipMessage;
        mainWindow->printToStatusBar(skipMessage);
        if (showDialogs) {
            showCenteredMessageBox(mainWindow,
                                   QMessageBox::Information,
                                   QStringLiteral("Large Mapping Loaded"),
                                   skipMessage);
        }
        return true;
    }

    bool batchStarted = false;
    try {
        QVector<QCADScene::FastCellRecord> cells;
        if (!mapCells(cells)) {
            throw std::runtime_error("cell mapping rejected the parsed IFCN geometry");
        }
        mainWindow->beginSceneBatchUpdate();
        batchStarted = true;
        resetSceneLayers(mainWindow);
        mainWindow->scene->beginFastRenderBuild(mainWindow->layers.size());
        for (const auto &cell : cells) {
            mainWindow->scene->addFastCell(cell.x, cell.y, cell.layer, cell.phase, cell.type, cell.name);
        }
        putClock();
        mainWindow->scene->finalizeFastRenderBuild();
        QVector<QString> inputNames;
        for (const auto &layerCells : mainWindow->scene->fastCellsByLayer()) {
            for (const auto &cell : layerCells) {
                if (cell.type == CellType::InputCell && !cell.name.isEmpty()) {
                    inputNames.push_back(cell.name);
                }
            }
        }
        mainWindow->setInputNames(inputNames);
        mainWindow->endSceneBatchUpdate(true);
        batchStarted = false;
        mainWindow->scene->notifyClockRegionsChanged();
    } catch (const std::exception &ex) {
        if (batchStarted) {
            mainWindow->scene->clearFastRender();
            mainWindow->endSceneBatchUpdate(false);
        }
        const QString message = QStringLiteral("Cell-level mapping failed: %1").arg(QString::fromLocal8Bit(ex.what()));
        qWarning() << "[GateLevelMapping]" << message;
        mainWindow->printToStatusBar(message);
        if (showDialogs) {
            showCenteredMessageBox(mainWindow,
                                   QMessageBox::Warning,
                                   QStringLiteral("Mapping Failed"),
                                   message);
        }
        return false;
    } catch (...) {
        if (batchStarted) {
            mainWindow->scene->clearFastRender();
            mainWindow->endSceneBatchUpdate(false);
        }
        const QString message = QStringLiteral("Cell-level mapping failed with an unknown error.");
        qWarning() << "[GateLevelMapping]" << message;
        mainWindow->printToStatusBar(message);
        if (showDialogs) {
            showCenteredMessageBox(mainWindow,
                                   QMessageBox::Warning,
                                   QStringLiteral("Mapping Failed"),
                                   message);
        }
        return false;
    }
    return true;
}

void GateLevelMapping::parseMetadataLine(const QString &line)
{
    if (line.startsWith("###")) {
        return;
    }

    QString body = line;
    while (body.startsWith("#")) {
        body.remove(0, 1);
    }
    body = body.trimmed();
    if (body.isEmpty()) {
        return;
    }

    if (body.startsWith("designed by", Qt::CaseInsensitive)) {
        QString value = body.mid(QStringLiteral("designed by").size()).trimmed();
        if (value.endsWith('.')) {
            value.chop(1);
        }
        metadata.insert(QStringLiteral("designed by"), value);
        return;
    }

    const int colonIndex = body.indexOf(':');
    if (colonIndex <= 0) {
        return;
    }

    const QString key = body.left(colonIndex).trimmed().toLower();
    const QString value = body.mid(colonIndex + 1).trimmed();
    if (!key.isEmpty()) {
        metadata.insert(key, value);
    }
}

QString GateLevelMapping::metadataValue(const QStringList &keys) const
{
    for (const QString &key : keys) {
        const auto it = metadata.constFind(key.toLower());
        if (it != metadata.constEnd() && !it.value().isEmpty()) {
            return it.value();
        }
    }
    return QString();
}

int GateLevelMapping::logicGateCount() const
{
    // The historical "gates number" field includes routing nodes in some writers.
    return std::count_if(nodes.cbegin(), nodes.cend(), [](const NodeInfo &node) {
        const auto &type = node.type;
        return type == "and" || type == "or" || type == "not" || type == "maj" ||
               type == "majority" || type == "majoritygate";
    });
}

QString GateLevelMapping::buildMappingStatusMessage() const
{
    QStringList parts;
    parts << QStringLiteral("Circuit: %1").arg(circuitName);

    QString parsedMappingMode = mappingMode == MappingMode::Sequential
        ? QStringLiteral("sequential") : QStringLiteral("combinational");
    if (!mappingModeExplicit) {
        parsedMappingMode += QStringLiteral(" (legacy)");
    }
    parts << QStringLiteral("Mapping: %1").arg(parsedMappingMode);
    int feedbackRoutes = 0;
    for (auto it = routeIterationDistances.cbegin();
         it != routeIterationDistances.cend(); ++it) {
        if (it.value() > 0) {
            ++feedbackRoutes;
        }
    }
    parts << QStringLiteral("Feedback routes: %1").arg(feedbackRoutes);

    parts << QStringLiteral("Nodes: %1").arg(nodes.size());
    parts << QStringLiteral("Gates: %1").arg(logicGateCount());

    const QString io = metadataValue({QStringLiteral("input/output")});
    if (!io.isEmpty()) {
        parts << QStringLiteral("I/O: %1").arg(io);
    }

    const QString edges = metadataValue({QStringLiteral("edges number")});
    if (!edges.isEmpty()) {
        parts << QStringLiteral("Edges: %1").arg(edges);
    }

    const QString layers = metadataValue({QStringLiteral("total layers")});
    if (!layers.isEmpty()) {
        parts << QStringLiteral("Layers: %1").arg(layers);
    }

    const QString area = metadataValue({QStringLiteral("layout area")});
    if (!area.isEmpty()) {
        parts << QStringLiteral("Area: %1").arg(area);
    }

    const QString cellCount = metadataValue({QStringLiteral("cell count")});
    if (!cellCount.isEmpty()) {
        parts << QStringLiteral("Cell count: %1").arg(cellCount);
    }

    const QString crossCount = metadataValue({QStringLiteral("cross count")});
    if (!crossCount.isEmpty()) {
        parts << QStringLiteral("Cross: %1").arg(crossCount);
    }

    const QString criticalPath = metadataValue({QStringLiteral("critical path")});
    if (!criticalPath.isEmpty()) {
        parts << QStringLiteral("Critical path: %1").arg(criticalPath);
    }

    const QString clocks = metadataValue({QStringLiteral("clocks")});
    if (!clocks.isEmpty()) {
        parts << QStringLiteral("Clocks: %1").arg(clocks);
    }

    const QString phaseCount = metadataValue({QStringLiteral("phase count")});
    if (!phaseCount.isEmpty()) {
        parts << QStringLiteral("Phase count: %1").arg(phaseCount);
    }

    const QString runtime = metadataValue({QStringLiteral("run time"),
                                           QStringLiteral("runtime")});
    if (!runtime.isEmpty()) {
        parts << QStringLiteral("Time: %1").arg(runtime);
    }

    const QString scheme = metadataValue({QStringLiteral("clock scheme")});
    if (!scheme.isEmpty()) {
        parts << QStringLiteral("Scheme: %1").arg(scheme);
    }

    const QString consistency = metadataValue({
        QStringLiteral("random phase scheme consistency"),
        QStringLiteral("2ddwave template consistency")
    });
    const QString conflicts = metadataValue({
        QStringLiteral("random phase scheme conflicts"),
        QStringLiteral("2ddwave template conflicts")
    });
    if (!consistency.isEmpty()) {
        QString clockInfo = QStringLiteral("Clock check: %1").arg(consistency);
        if (!conflicts.isEmpty()) {
            clockInfo += QStringLiteral(" (%1 conflicts)").arg(conflicts);
        }
        parts << clockInfo;
    }

    return parts.join(QStringLiteral(", "));
}

void GateLevelMapping::updateMappingMetrics(qulonglong cellCount, qulonglong crossCount)
{
    metadata.insert(QStringLiteral("cell count"), QString::number(cellCount));
    metadata.insert(QStringLiteral("cross count"), QString::number(crossCount));
}

void GateLevelMapping::parseNodeLine(const QString &line)
{
    // 格式: 0, pi00, Input, (0,0);
    QString clean = line;
    clean.remove(';');
    QStringList parts = clean.split(',', QString::SkipEmptyParts);
    if (parts.size() < 4) return;

    NodeInfo node;
    node.index = parts[0].trimmed().toInt();
    node.name  = parts[1].trimmed();
    node.type  = parts[2].trimmed().toLower();

    static const QRegularExpression posPattern("\\((\\d+),(\\d+)\\)");
    QRegularExpressionMatch match = posPattern.match(line);
    if (match.hasMatch()) {
        node.pos = QPoint(match.captured(1).toInt(), match.captured(2).toInt());
    }

    nodes.insert(node.index, node);
}

bool GateLevelMapping::parsePathLine(const QString &line,
                                     unsigned int iterationDistance,
                                     QPair<int, int> *parsedEdge,
                                     QString *errorMessage)
{
    // 格式: (1,2): (10,10),(11,10),(12,10);
    static const QRegularExpression header("\\((\\d+),(\\d+)\\):");
    QRegularExpressionMatch headMatch = header.match(line);
    if (!headMatch.hasMatch()) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral("malformed route declaration");
        }
        return false;
    }

    int u = headMatch.captured(1).toInt();
    int v = headMatch.captured(2).toInt();
    const QPair<int, int> edge{u, v};
    if (routes.contains(edge)) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral("duplicate IFCN route %1->%2")
                                .arg(u).arg(v);
        }
        return false;
    }

    QVector<QPoint> path;
    // Routes may contain millions of coordinates in total. Parse the
    // unsigned (x,y) pairs without allocating a match and two strings per tile.
    const QByteArray bytes = line.toLatin1();
    const char *cursor = bytes.constData() + headMatch.capturedEnd();
    const char *end = bytes.constData() + bytes.size();
    while (cursor != end) {
        if (*cursor != '(') { ++cursor; continue; }
        int x, y;
        auto a = std::from_chars(cursor + 1, end, x);
        if (a.ec != std::errc{} || a.ptr == end || *a.ptr != ',' || x < 0) {
            if (errorMessage) *errorMessage = QStringLiteral("malformed route x coordinate");
            return false;
        }
        auto b = std::from_chars(a.ptr + 1, end, y);
        if (b.ec != std::errc{} || b.ptr == end || *b.ptr != ')' || y < 0) {
            if (errorMessage) *errorMessage = QStringLiteral("malformed route y coordinate");
            return false;
        }
        path.append(QPoint(x, y));
        cursor = b.ptr + 1;
    }

    routes.insert(edge, path);
    routeIterationDistances.insert(edge, iterationDistance);
    if (parsedEdge != nullptr) {
        *parsedEdge = edge;
    }
    return true;
}


void GateLevelMapping::parsePhaseLine(const QString &line)
{
    if (line.startsWith('#')) return;
    const QRect bounds(QPoint(0, 0), phaseLayoutSize(metadata.value("layout area")));

    // Packed files can place several blocks on one line. Historical encoded
    // files omit the tile prefix and declare "#block size: 3x3" instead.
    if (!line.startsWith('#') && (line.startsWith(QStringLiteral("tile"), Qt::CaseInsensitive)
        || line.contains(QStringLiteral("0x"), Qt::CaseInsensitive))) {
        const QRegularExpression entry(QStringLiteral(
            "(?:(tile)\\s*)?\\(\\s*(\\d+)\\s*,\\s*(\\d+)\\s*\\)\\s*:\\s*(?:0[xX])?([0-9a-fA-F]+)\\s*;"));
        auto entries = entry.globalMatch(line);
        int end = 0;
        bool any = false;
        while (entries.hasNext()) {
            const auto match = entries.next();
            if (!line.mid(end, match.capturedStart() - end).trimmed().isEmpty())
                throw std::runtime_error("malformed packed phase tile");
            end = match.capturedEnd();
            any = true;
            const bool legacy = match.captured(1).isEmpty();
            int count = phaseCodecPhaseCount, size = phaseCodecBlockSize;
            int originX = 0, originY = 0;
            if (legacy) {
                if (!legacyEncodedPhaseMap || phaseCodecDeclared)
                    throw std::runtime_error("packed phase entry requires a tile(x,y) prefix");
                const QString phaseText = metadataValue({QStringLiteral("phase count")});
                if (!phaseText.isEmpty()) count = phaseText.toInt();
                const QString blockText = metadataValue({QStringLiteral("block size")});
                const QRegularExpression blockPattern(QStringLiteral("^(3|4)x\\1$"));
                const auto block = blockPattern.match(blockText);
                if (!blockText.isEmpty() && !block.hasMatch())
                    throw std::runtime_error("invalid legacy phase block size");
                size = block.hasMatch() ? block.captured(1).toInt() : count;
                const QRegularExpression originPattern(QStringLiteral("\\((\\d+)\\s*,\\s*(\\d+)\\)"));
                const auto origin = originPattern.match(metadataValue({QStringLiteral("absolute bbox")}));
                if (origin.hasMatch()) {
                    bool originXOk = false, originYOk = false;
                    originX = origin.captured(1).toInt(&originXOk);
                    originY = origin.captured(2).toInt(&originYOk);
                    if (!originXOk || !originYOk)
                        throw std::runtime_error("legacy phase origin is out of range");
                }
            }
            bool xOk = false, yOk = false;
            const auto tileX = match.captured(2).toULongLong(&xOk);
            const auto tileY = match.captured(3).toULongLong(&yOk);
            if (size != 3 && size != 4) throw std::runtime_error("invalid phase block size");
            const auto maxCoordinate = static_cast<qulonglong>(std::numeric_limits<int>::max());
            if (static_cast<qulonglong>(originX) > maxCoordinate - size + 1
                || static_cast<qulonglong>(originY) > maxCoordinate - size + 1
                || !xOk || !yOk || tileX > (maxCoordinate - originX - size + 1) / size
                || tileY > (maxCoordinate - originY - size + 1) / size)
                throw std::runtime_error("packed phase tile coordinate is out of range");
            if (phasePeriod) {
                if (tileX != 0 || tileY != 0 || !phasePeriod->empty())
                    throw std::runtime_error("periodic phase map requires exactly one tile(0,0)");
                if (match.capturedLength(4) != 2 * size)
                    throw std::runtime_error("periodic phase matrix requires one byte per row");
                *phasePeriod = fcngraph::phase_codec::decodePackedHexToMatrix(
                    match.captured(4).toStdString(), count, size);
                continue;
            }
            const auto matrix = fcngraph::phase_codec::decodePackedHexToMatrix(
                match.captured(4).toStdString(), count, size);
            for (int row = 0; row < size; ++row) {
                for (int column = 0; column < size; ++column) {
                    const QPoint point(static_cast<int>(tileX * size + column + originX),
                                       static_cast<int>(tileY * size + row + originY));
                    if (!legacy && bounds.isValid() && !bounds.contains(point)) continue;
                    if (coordPhaseMap.contains(point))
                        throw std::runtime_error("duplicate or overlapping packed phase tile");
                    coordPhaseMap.insert(point, matrix[row][column]);
                }
            }
        }
        if (!any || !line.mid(end).trimmed().isEmpty())
            throw std::runtime_error("malformed packed phase tile");
        packedPhasesSeen = true;
        return;
    }
    if ((packedPhasesSeen || phaseCodecDeclared || legacyEncodedPhaseMap) && !line.startsWith('#'))
        throw std::runtime_error("mixed or malformed packed phase map entry");

    // 格式: (x,y):phase
    QRegularExpression entry("\\((-?\\d+),(-?\\d+)\\)\\s*:\\s*(-?\\d+)");
    QRegularExpressionMatchIterator it = entry.globalMatch(line);

    while (it.hasNext()) {
        QRegularExpressionMatch m = it.next();
        QPoint pt(m.captured(1).toInt(), m.captured(2).toInt());
        if (pt.x() < 0 || pt.y() < 0) {
            continue;
        }
        coordPhaseMap.insert(pt, m.captured(3).toInt());
    }
}

bool GateLevelMapping::parsePhysicalPhaseLine(const QString &line,
                                              QString *errorMessage)
{
    const QRegularExpression entryPattern(
        QStringLiteral("^\\s*\\((\\d+)\\s*,\\s*(\\d+)\\s*,\\s*(\\d+)\\)"
                       "\\s*:\\s*(\\d+)\\s*;\\s*$"));
    const QRegularExpressionMatch match = entryPattern.match(line);
    if (!match.hasMatch()) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral(
                "malformed IFCN physical phase map entry: %1").arg(line);
        }
        return false;
    }

    bool xOk = false;
    bool yOk = false;
    bool layerOk = false;
    bool phaseOk = false;
    const qulonglong x = match.captured(1).toULongLong(&xOk);
    const qulonglong y = match.captured(2).toULongLong(&yOk);
    const qulonglong layer = match.captured(3).toULongLong(&layerOk);
    const qulonglong phase = match.captured(4).toULongLong(&phaseOk);
    if (!xOk || !yOk ||
        x > std::numeric_limits<unsigned int>::max() ||
        y > std::numeric_limits<unsigned int>::max()) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral(
                "IFCN physical phase map coordinate is out of range");
        }
        return false;
    }
    if (!layerOk || layer > 2) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral(
                "IFCN physical phase map layer is out of range (expected 0..2)");
        }
        return false;
    }
    if (!phaseOk || phase > 3) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral(
                "IFCN physical phase is out of range (expected 0..3)");
        }
        return false;
    }

    const auto key = std::make_tuple(static_cast<unsigned int>(x),
                                     static_cast<unsigned int>(y),
                                     static_cast<int>(layer));
    const auto [entry, inserted] = physicalPhaseMap.emplace(
        key, static_cast<int>(phase));
    if (!inserted && entry->second != static_cast<int>(phase)) {
        if (errorMessage != nullptr) {
            *errorMessage = QStringLiteral(
                "conflicting duplicate IFCN physical phase map entry (%1,%2,%3)")
                                .arg(x).arg(y).arg(layer);
        }
        return false;
    }
    return true;
}

void GateLevelMapping::parsePhaseCodecLine(const QString &line)
{
    if (phaseCodecDeclared || packedPhasesSeen)
        throw std::runtime_error("duplicate or late phase codec declaration");
    const QRegularExpression phaseCountPattern("phase_count\\s*=\\s*(\\d+)");
    const QRegularExpression blockSizePattern("block_size\\s*=\\s*(\\d+)");
    const QRegularExpression encodingPattern("encoding\\s*=\\s*([A-Za-z0-9_]+)");
    const auto phase = phaseCountPattern.match(line);
    const auto block = blockSizePattern.match(line);
    const auto encoding = encodingPattern.match(line);
    if (!phase.hasMatch() || !block.hasMatch() || !encoding.hasMatch())
        throw std::runtime_error("phase codec requires phase_count, block_size and encoding");
    phaseCodecPhaseCount = phase.captured(1).toInt();
    phaseCodecBlockSize = block.captured(1).toInt();
    if ((phaseCodecPhaseCount != 3 && phaseCodecPhaseCount != 4)
        || (phaseCodecBlockSize != 3 && phaseCodecBlockSize != 4))
        throw std::runtime_error("phase codec phase_count and block_size must be 3 or 4");
    if (encoding.captured(1) == QStringLiteral("periodic_hex_2bit_row_major")) {
        if (phaseCodecPhaseCount != phaseCodecBlockSize)
            throw std::runtime_error("periodic phase block_size must equal phase_count");
        if (!coordPhaseMap.isEmpty())
            throw std::runtime_error("mixed periodic and expanded phase map entries");
        phasePeriod.emplace();
    } else if (encoding.captured(1) != QStringLiteral("packed_hex_2bit_row_major")) {
        throw std::runtime_error("unsupported phase codec encoding");
    }
    phaseCodecDeclared = true;
}

QString GateLevelMapping::expandPeriodicPhases(const QSet<QPoint> &occupied)
{
    if (phasePeriod->empty()) return QStringLiteral("periodic phase map is missing tile(0,0)");
    if (metadata.contains("phase count") && metadata.value("phase count").toInt() != phaseCodecPhaseCount)
        return QStringLiteral("periodic phase count conflicts with IFCN phase count");
    metadata.insert("phase count", QString::number(phaseCodecPhaseCount));

    // The writer already applied the crop and pattern offset. The matrix's
    // top-left entry is the phase of file coordinate (0,0), even on small boards.
    const auto phaseAt = [this](QPoint p) {
        return (*phasePeriod)[p.y() % phaseCodecBlockSize][p.x() % phaseCodecBlockSize];
    };
    const QSize size = phaseLayoutSize(metadata.value("layout area"));
    const QRect bounds(QPoint(0, 0), size);
    for (const auto &p : occupied) {
        if (p.x() < 0 || p.y() < 0 || (bounds.isValid() && !bounds.contains(p)))
            return QStringLiteral("occupied tile (%1,%2) outside periodic phase map").arg(p.x()).arg(p.y());
    }
    // Very large and unbounded layouts only need node and route phases.
    const auto limit = environmentLimit("IFCN_MAX_INTERACTIVE_LAYOUT_AREA", 300000);
    if (!bounds.isValid() || exceedsInteractiveLimit(qulonglong(size.width()) * size.height(), limit)) {
        for (const auto &p : occupied) coordPhaseMap.insert(p, phaseAt(p));
    } else {
        for (int y = 0; y < size.height(); ++y)
            for (int x = 0; x < size.width(); ++x)
                coordPhaseMap.insert({x, y}, phaseAt({x, y}));
    }
    return {};
}

void GateLevelMapping::applyClockSchemePhaseTemplate()
{
    // Sequential and irregular layouts have individually solved tile phases.
    if (mappingMode == MappingMode::Sequential) return;
    const auto scheme = FixedClock::scheme(metadata.value("clock scheme"));
    if (!scheme) return;
    const bool packed = packedPhasesSeen || phaseCodecDeclared || legacyEncodedPhaseMap;
    const bool oldTemplate = metadata.contains("fixed clock template original origin");
    // Only older fixed-clock exports with a declared template origin used
    // zero padding inside the bounding box. New packed maps are authoritative.
    if (packed && !oldTemplate) return;
    const int count = metadata.value("phase count").toInt() == 3 ? 3 : 4;
    if (count == 3 && (*scheme != CLOCK_SCHEME::TDD || packed)) return;

    QSet<QPoint> occupied;
    for (const auto &node : nodes) occupied.insert(node.pos);
    for (const auto &path : routes) for (const auto &point : path) occupied.insert(point);
    if (occupied.isEmpty()) return;

    const auto readOffset = [](const QString &value) {
        static const QRegularExpression pair(R"((\d+)\s*,\s*(\d+))");
        const auto m = pair.match(value);
        return QPoint(m.captured(1).toUInt() % 4, m.captured(2).toUInt() % 4);
    };
    const QPoint shift = oldTemplate
        ? readOffset(metadata.value("fixed clock template original origin"))
        : readOffset(metadata.value("phase origin")) + readOffset(metadata.value("pattern offset"));
    GridChessboard board(*scheme, {0,0}, {4,4});
    board.setPatternOffset(shift.x(), shift.y());
    const auto phaseAt = [&](QPoint p) {
        if (count == 3) return (p.x() % 3 + p.y() % 3) % 3;
        return board.getCoorPos_Phase(p.x(), p.y()) - 1;
    };

    QRect bounds;
    const QString area = metadata.value("layout area");
    const auto dimensions = QRegularExpression(R"(width\s*:\s*(\d+)\s*,\s*height\s*:\s*(\d+))").match(area);
    // Older expanded maps keep absolute coordinates. Their width and height
    // describe the box at that origin, not a second box starting at (0, 0).
    const auto absolute = QRegularExpression(R"(\((\d+)\s*,\s*(\d+)\))")
                              .match(metadata.value("absolute bbox"));
    if (dimensions.hasMatch() && !absolute.hasMatch())
        bounds = QRect(0, 0, dimensions.captured(1).toInt(), dimensions.captured(2).toInt());
    for (const auto &point : occupied) {
        if (point.x() < 0 || point.y() < 0) return;
        if (packed && coordPhaseMap.value(point, -1) != phaseAt(point)) return;
        bounds |= QRect(point, QSize(1, 1));
    }
    if (!packed) {
        for (auto it = coordPhaseMap.cbegin(); it != coordPhaseMap.cend(); ++it)
            if (it.key().x() >= 0 && it.key().y() >= 0) bounds |= QRect(it.key(), QSize(1, 1));
    }
    // Respect the same interactive limit used by the renderer before filling gaps.
    const auto limit = environmentLimit("IFCN_MAX_INTERACTIVE_LAYOUT_AREA", 300000);
    if (!bounds.isValid() || exceedsInteractiveLimit(qulonglong(bounds.width()) * bounds.height(), limit)) return;
    for (int row = 0; row < bounds.height(); ++row) {
        for (int column = 0; column < bounds.width(); ++column) {
            const QPoint point = bounds.topLeft() + QPoint(column, row);
            if (!coordPhaseMap.contains(point) || (packed && !occupied.contains(point)))
                coordPhaseMap.insert(point, phaseAt(point));
        }
    }

    // A named scheme can include explicit phase overrides. Only offer a
    // complete period for preview when it reproduces every mapped zone.
    for (auto it = coordPhaseMap.cbegin(); it != coordPhaseMap.cend(); ++it) {
        if (it.key().x() < 0 || it.key().y() < 0 || it.value() != phaseAt(it.key())) return;
    }
    auto &period = legacyPhasePeriod.emplace(count, std::vector<int>(count));
    for (int y = 0; y < count; ++y)
        for (int x = 0; x < count; ++x)
            period[y][x] = phaseAt({x, y});
}

QString GateLevelMapping::validateParsedRouteGeometry() const
{
    QHash<QPoint, int> nodeAtCoordinate;
    QMap<int, QSet<QPoint>> inputPortsBySink;
    QMap<int, QPoint> gateLaunchPorts;
    for (auto nodeIt = nodes.cbegin(); nodeIt != nodes.cend(); ++nodeIt) {
        nodeAtCoordinate.insert(nodeIt.value().pos, nodeIt.key());
    }

    for (auto routeIt = routes.cbegin(); routeIt != routes.cend(); ++routeIt) {
        const QPair<int, int> edge = routeIt.key();
        const QVector<QPoint> &path = routeIt.value();
        if (!nodes.contains(edge.first) || !nodes.contains(edge.second)) {
            return QStringLiteral("route %1->%2 refers to an unknown node")
                .arg(edge.first).arg(edge.second);
        }
        if (path.size() < 2) {
            return QStringLiteral("route %1->%2 has fewer than two coordinates")
                .arg(edge.first).arg(edge.second);
        }
        if (path.front() != nodes.value(edge.first).pos
            || path.back() != nodes.value(edge.second).pos) {
            return QStringLiteral("route %1->%2 endpoints do not match its nodes")
                .arg(edge.first).arg(edge.second);
        }
        const QPoint inputPort = path[path.size() - 2];
        auto &sinkPorts = inputPortsBySink[edge.second];
        if (sinkPorts.contains(inputPort)) {
            return QStringLiteral("multiple fanins share one physical input port at sink node %1")
                .arg(edge.second);
        }
        sinkPorts.insert(inputPort);

        // Reject old layouts before resetSceneLayers() discards the open
        // design. A shared wire prefix is a single physical output port.
        const auto &source = nodes.constFind(edge.first).value();
        if (source.type == "and" || source.type == "or" || source.type == "maj") {
            const auto prior = gateLaunchPorts.constFind(edge.first);
            if (prior != gateLaunchPorts.cend() && prior.value() != path[1]) {
                return tr("Gate %1 (%2) at (%3,%4) uses multiple output ports. "
                          "Run Place & Route again to insert a separate fanout tile.")
                    .arg(source.name, source.type.toUpper()).arg(source.pos.x()).arg(source.pos.y());
            }
            gateLaunchPorts.insert(edge.first, path[1]);
        }

        for (qsizetype index = 1; index < path.size(); ++index) {
            const QPoint delta = path[index] - path[index - 1];
            if (qAbs(delta.x()) + qAbs(delta.y()) != 1) {
                return QStringLiteral(
                           "route %1->%2 contains a non-adjacent step at (%3,%4)->(%5,%6)")
                    .arg(edge.first).arg(edge.second)
                    .arg(path[index - 1].x()).arg(path[index - 1].y())
                    .arg(path[index].x()).arg(path[index].y());
            }
        }

        for (qsizetype index = 1; index + 1 < path.size(); ++index) {
            const auto nodeIt = nodeAtCoordinate.constFind(path[index]);
            if (nodeIt == nodeAtCoordinate.cend()) {
                continue;
            }
            return QStringLiteral("route %1->%2 crosses logic node %3 at (%4,%5)")
                .arg(edge.first).arg(edge.second).arg(nodeIt.value())
                .arg(path[index].x()).arg(path[index].y());
        }
    }
    return {};
}

bool GateLevelMapping::mapCells(QVector<QCADScene::FastCellRecord> &cells)
{
    Mapping mapping;
    emittedPhysicalSites.clear();

    const auto toPosition = [](const QPoint &point) {
        return position{static_cast<unsigned int>(point.x()),
                        static_cast<unsigned int>(point.y())};
    };

    std::map<position, int> positionPhaseMap;
    std::unordered_map<position, QString, MappingPositionHash> nodeNameByPos;
    for (auto it = coordPhaseMap.begin(); it != coordPhaseMap.end(); ++it)
    {
        const QPoint &p = it.key();
        int phase = it.value();

        positionPhaseMap[{static_cast<unsigned int>(p.x()), 
                        static_cast<unsigned int>(p.y())}] = phase;
    }

    std::vector<std::vector<position>> circle_line;
    std::vector<unsigned int> circleIterationDistances;
    circle_line.clear();
    circle_line.reserve(routes.size());
    circleIterationDistances.reserve(routes.size());
    for (auto it = routes.begin(); it != routes.end(); ++it) 
    {
        const QVector<QPoint>& qPoints = it.value();
        std::vector<position> convertedRoute;
        convertedRoute.reserve(qPoints.size());
        if (qPoints.size() < 2) {
            continue;
        }
        for (const QPoint& point : qPoints) {
            if (point.x() < 0 || point.y() < 0) {
                convertedRoute.clear();
                break;
            }
            convertedRoute.emplace_back(static_cast<unsigned int>(point.x()),
                                        static_cast<unsigned int>(point.y()));
        }
        if (convertedRoute.size() < 2) {
            continue;
        }
        circle_line.push_back(std::move(convertedRoute));
        circleIterationDistances.push_back(
            routeIterationDistances.value(it.key(), 0));
    }
    std::map<std::pair<position, std::string>, std::pair<std::vector<position>, std::vector<position>>> Nodelink;//map<(node,type), (扇入，扇出)>
    Nodelink.clear();

    std::unordered_map<int, position> routeEndpointByNode;
    for (auto it = routes.begin(); it != routes.end(); ++it)
    {
        const QPair<int,int>& key = it.key();
        const QVector<QPoint>& path = it.value();
        if (path.isEmpty()) {
            continue;
        }

        if (nodes.contains(key.first)) {
            const position sourceEndpoint = toPosition(path.front());
            const auto inserted = routeEndpointByNode.emplace(key.first, sourceEndpoint);
            if (!inserted.second && inserted.first->second != sourceEndpoint) {
                qWarning() << "[GateLevelMapping] Route source endpoint mismatch for node"
                           << key.first;
            }
        }
        if (nodes.contains(key.second)) {
            const position sinkEndpoint = toPosition(path.back());
            const auto inserted = routeEndpointByNode.emplace(key.second, sinkEndpoint);
            if (!inserted.second && inserted.first->second != sinkEndpoint) {
                qWarning() << "[GateLevelMapping] Route sink endpoint mismatch for node"
                           << key.second;
            }
        }
    }

    for (auto it = nodes.begin(); it != nodes.end(); ++it)
    {
        const auto endpointIt = routeEndpointByNode.find(it.key());
        const position nodepos = (endpointIt != routeEndpointByNode.end())
                                     ? endpointIt->second
                                     : toPosition(it.value().pos);
        std::string type = it.value().type.toStdString();
        Nodelink.try_emplace({nodepos, type}, std::make_pair(std::vector<position>{}, std::vector<position>{}));
        nodeNameByPos[nodepos] = it.value().name;
    }


    for (auto it = routes.begin(); it != routes.end(); ++it)
    {
        const QPair<int,int>& key = it.key();
        const QVector<QPoint>& path = it.value();
        const size_t len = static_cast<size_t>(path.size());
        if (len < 2 || !nodes.contains(key.first) || !nodes.contains(key.second)) {
            continue;
        }

        const NodeInfo& source = nodes[key.first];
        const NodeInfo& sink = nodes[key.second];
        const auto sourceKey = std::make_pair(toPosition(path.front()),
                                              source.type.toStdString());
        const auto sinkKey = std::make_pair(toPosition(path.back()),
                                            sink.type.toStdString());

        nodeNameByPos[sourceKey.first] = source.name;
        nodeNameByPos[sinkKey.first] = sink.name;
        Nodelink[sourceKey].second.push_back(toPosition(path[1]));
        Nodelink[sinkKey].first.push_back(toPosition(path[len - 2]));
    }

    for (auto &entry : Nodelink)
    {
        auto &inputs = entry.second.first;
        std::sort(inputs.begin(), inputs.end());
        inputs.erase(std::unique(inputs.begin(), inputs.end()), inputs.end());

        auto &outputs = entry.second.second;
        std::sort(outputs.begin(), outputs.end());
        outputs.erase(std::unique(outputs.begin(), outputs.end()), outputs.end());
    }


    if(Nodelink.empty())
    {
        QString message = "Nodelink empty!";
        mainWindow->customStatusBar->addMessage(message);
        return false;
    }

    mapping.node_mapping(Nodelink, mappingMode);
    auto routeexample = mapping.mapping_line(
        circle_line, mappingMode, circleIterationDistances);
    std::string crossoverError;
    if (!mapping.validate_crossovers(&crossoverError)) {
        const QString message = QStringLiteral("Cell mapping rejected: invalid crossover: %1")
                                    .arg(QString::fromStdString(crossoverError));
        qWarning().noquote() << message;
        mainWindow->customStatusBar->addMessage(message);
        return false;
    }
    // Validate and materialize the same layer-aware geometry in every mode.
    // Exact source ownership and route continuity must hold before any scene
    // item is created, including for compacted combinational templates.
    const std::set<PhysicalCellSite> validatedPhysicalSites =
        mapping.physicalCellSites(circle_line, mappingMode);
    cells.reserve(static_cast<int>(validatedPhysicalSites.size()));
    primaryOutputCellNames.clear();
    if (primaryOutputs.isExplicit()) {
        std::map<int, fcngraph::IfcnObservationNode> observationNodes;
        std::map<std::pair<int, int>, std::vector<position>> observationRoutes;
        for (auto node = nodes.cbegin(); node != nodes.cend(); ++node)
            observationNodes.emplace(node.key(), fcngraph::IfcnObservationNode{
                node->name.toStdString(), node->type.toStdString(), toPosition(node->pos)});
        for (auto route = routes.cbegin(); route != routes.cend(); ++route) {
            auto &path = observationRoutes[{route.key().first, route.key().second}];
            for (const auto &point : route.value()) path.push_back(toPosition(point));
        }
        primaryOutputCellNames = fcngraph::resolveIfcnPrimaryOutputCells(
            primaryOutputs, observationNodes, observationRoutes, mapping);
        for (const auto &output : primaryOutputCellNames) {
            if (validatedPhysicalSites.count(PhysicalCellSite(output.first, 0)) == 0)
                throw std::runtime_error("mapped primary output observation cell is unavailable: " + output.second);
        }
    }
    const auto &crossexample = mapping.crossline_list;
    const auto &nodeexample = mapping.nodecell_list;
    if(nodeexample.empty())
    {
        QString message = "nodeexample empty!";
        mainWindow->customStatusBar->addMessage(message);
        return false;
    }
    if (mappingMode == MappingMode::Sequential) {
        // Clock phases belong to coarse 5x5 mapping tiles.  Validate complete
        // coverage before emitting any scene item so a missing tile cannot
        // leave a partially rendered, silently phase-0 layout behind.
        for (const PhysicalCellSite &site : validatedPhysicalSites) {
            const position tile{site.xy.first / 5, site.xy.second / 5};
            const auto phase = positionPhaseMap.find(tile);
            if (phase == positionPhaseMap.end()) {
                throw std::runtime_error(
                    "sequential IFCN tile phase map is missing tile (" +
                    std::to_string(tile.first) + "," +
                    std::to_string(tile.second) + ") for mapped cell (" +
                    std::to_string(site.xy.first) + "," +
                    std::to_string(site.xy.second) + "," +
                    std::to_string(site.layer) + ")");
            }
            if (phase->second < 0 || phase->second > 3) {
                throw std::runtime_error(
                    "sequential IFCN tile phase is out of range at (" +
                    std::to_string(tile.first) + "," +
                    std::to_string(tile.second) + ")");
            }
        }
    }
    for(auto &cell : nodeexample)
    {
        const auto &cellpos_list = cell.second;
        if(cell.first == "input")
        {
            for(auto &cellpos : cellpos_list)
            {
                position nodePos{cellpos.first / 5, cellpos.second / 5};
                const auto nameIt = nodeNameByPos.find(nodePos);
                const QString Iname = (nameIt != nodeNameByPos.end()) ? nameIt->second : QStringLiteral("default");
                appendCell(cells, cellpos, 0, CellType::InputCell, positionPhaseMap, Iname);
                
            }
        }
        else if (cell.first == "output")
        {
            for(auto &cellpos : cellpos_list)
            {
                position nodePos{cellpos.first / 5, cellpos.second / 5};
                const auto nameIt = nodeNameByPos.find(nodePos);
                const QString Oname = (nameIt != nodeNameByPos.end()) ? nameIt->second : QStringLiteral("default");
                appendCell(cells, cellpos, 0, CellType::OutputCell, positionPhaseMap, Oname);

            }
        }
        else if (cell.first == "normal")
        {
            for(auto &cellpos : cellpos_list)
            {
                appendCell(cells, cellpos, 0, CellType::NormalCell, positionPhaseMap);
                
            }
        }
        else if (cell.first == "fix0")
        {
            for(auto &cellpos : cellpos_list)
            {
                appendCell(cells, cellpos, 0, CellType::FixedCell_0, positionPhaseMap);

            }
        }
        else if (cell.first == "fix1")
        {
            for(auto &cellpos : cellpos_list)
            {
                appendCell(cells, cellpos, 0, CellType::FixedCell_1, positionPhaseMap);
                
            }
        }
    }

    mappedRouteCells.clear();
    for (auto it = routes.begin(); it != routes.end(); ++it)
    {
        const QVector<QPoint>& path = it.value();
        if (path.size() < 2) {
            continue;
        }

        const auto routeKey = std::make_pair(toPosition(path.front()),
                                             toPosition(path.back()));
        const auto routeIt = routeexample.find(routeKey);
        if (routeIt == routeexample.end()) {
            continue;
        }

        QVector<QPoint> mappedCells;
        std::unordered_set<position, MappingPositionHash> seenMappedCells;
        for (const auto &segment : routeIt->second) {
            for (const auto &cellPos : segment) {
                if (seenMappedCells.insert(cellPos).second) {
                    mappedCells.push_back(QPoint(static_cast<int>(cellPos.first),
                                                 static_cast<int>(cellPos.second)));
                }
            }
        }

        if (!mappedCells.isEmpty()) {
            mappedRouteCells.insert(it.key(), mappedCells);
        }
    }

    std::size_t total_cross = 0;
    for (const auto &entry : crossexample) 
    {
        total_cross += entry.second.size();
    }

    const size_t total_count = validatedPhysicalSites.size();
    updateMappingMetrics(static_cast<qulonglong>(total_count),
                         static_cast<qulonglong>(total_cross));

    // PhysicalCellSite sorts by (xy, layer). Validate and emit each stack
    // together without constructing a separate tree for each coordinate.
    if (total_count <= static_cast<size_t>(std::numeric_limits<int>::max()))
        cells.reserve(static_cast<int>(total_count));
    for (auto first = validatedPhysicalSites.begin(); first != validatedPhysicalSites.end();) {
        auto end = first;
        bool isPillar = false;
        while (end != validatedPhysicalSites.end() && end->xy == first->xy) {
            if (end->layer == 1) isPillar = true;
            ++end;
        }
        if (isPillar && (first->layer != 0 || std::prev(end)->layer != 2)) {
            throw std::runtime_error(
                "invalid mapped vertical stack at (" +
                std::to_string(first->xy.first) + "," +
                std::to_string(first->xy.second) + ")");
        }
        for (; first != end; ++first) {
            const auto &site = *first;
            const auto exactKey = std::make_tuple(
                site.xy.first, site.xy.second, site.layer);
            // Node templates were emitted first so their I/O/fixed function is
            // retained when a route terminates at the same exact site.
            if (emittedPhysicalSites.count(exactKey) != 0) {
                continue;
            }
            const CellType cellType = isPillar
                                          ? CellType::VerticalCell
                                          : (site.layer == 2
                                                 ? CellType::CrossoverCell
                                                 : CellType::NormalCell);
            appendCell(cells, site.xy, site.layer, cellType, positionPhaseMap);
        }
    }

    if (exactPhysicalPhaseTrace) {
        std::set<std::tuple<unsigned int, unsigned int, int>> declaredSites;
        for (const auto &entry : physicalPhaseMap) {
            declaredSites.insert(entry.first);
        }
        if (emittedPhysicalSites != declaredSites) {
            for (const auto &site : emittedPhysicalSites) {
                if (declaredSites.count(site) == 0) {
                    throw std::runtime_error(
                        "layer_aware_xyz physical phase trace is missing emitted site (" +
                        std::to_string(std::get<0>(site)) + "," +
                        std::to_string(std::get<1>(site)) + "," +
                        std::to_string(std::get<2>(site)) + ")");
                }
            }
            for (const auto &site : declaredSites) {
                if (emittedPhysicalSites.count(site) == 0) {
                    throw std::runtime_error(
                        "layer_aware_xyz physical phase trace contains extra site (" +
                        std::to_string(std::get<0>(site)) + "," +
                        std::to_string(std::get<1>(site)) + "," +
                        std::to_string(std::get<2>(site)) + ")");
                }
            }
        }
    }

    QString message = QStringLiteral("Mapped .ifcn: %1 cells, %2 crossings")
                          .arg(static_cast<qulonglong>(total_count))
                          .arg(static_cast<qulonglong>(total_cross));
    mainWindow->printToStatusBar(message);

    return true;
}

void GateLevelMapping::appendCell(QVector<QCADScene::FastCellRecord> &cells,
                                  position _cellpos, int _celllayer, CellType _cellType,
                                  const std::map<position, int> &_pos_phase, QString _name)
{
    int x_coord = 0;
    int y_coord = 0;
    if (!sceneCoordinates(_cellpos, x_coord, y_coord)) {
        throw std::runtime_error("mapped cell is outside the supported scene coordinates");
    }

    int phase = 0;
    if (mappingMode == MappingMode::Sequential) {
        const position tile{_cellpos.first / 5, _cellpos.second / 5};
        const auto phaseIt = _pos_phase.find(tile);
        if (phaseIt == _pos_phase.end()) {
            throw std::runtime_error(
                "sequential IFCN tile phase map is missing tile (" +
                std::to_string(tile.first) + "," +
                std::to_string(tile.second) + ") for mapped cell (" +
                std::to_string(_cellpos.first) + "," +
                std::to_string(_cellpos.second) + "," +
                std::to_string(_celllayer) + ")");
        }
        if (phaseIt->second < 0 || phaseIt->second > 3) {
            throw std::runtime_error(
                "sequential IFCN tile phase is out of range at (" +
                std::to_string(tile.first) + "," +
                std::to_string(tile.second) + ")");
        }
        phase = phaseIt->second;
    } else if (hasPhysicalPhaseMap) {
        const auto phaseIt = physicalPhaseMap.find(
            std::make_tuple(_cellpos.first, _cellpos.second, _celllayer));
        if (phaseIt == physicalPhaseMap.end()) {
            throw std::runtime_error(
                "IFCN physical phase map is missing mapped cell (" +
                std::to_string(_cellpos.first) + "," +
                std::to_string(_cellpos.second) + "," +
                std::to_string(_celllayer) + ")");
        }
        phase = phaseIt->second;
    } else {
        const position cellpos = std::make_pair(_cellpos.first / 5,
                                                _cellpos.second / 5);
        const auto phaseIt = _pos_phase.find(cellpos);
        if (phaseIt != _pos_phase.end()) {
            phase = phaseIt->second;
        } else {
            qWarning() << "[GateLevelMapping] Mapped cell outside phase map; using phase 0:"
                       << _cellpos.first << _cellpos.second;
        }
    }

    if (_celllayer == 0 && primaryOutputs.isExplicit()) {
        const auto output = primaryOutputCellNames.find(_cellpos);
        if (output != primaryOutputCellNames.end()) {
            if (_cellType == CellType::InputCell || _cellType == CellType::FixedCell_0 ||
                _cellType == CellType::FixedCell_1)
                throw std::runtime_error("primary output observation cell is not passive");
            _cellType = CellType::OutputCell;
            _name = QString::fromStdString(output->second);
        } else if (_cellType == CellType::OutputCell) {
            _cellType = CellType::NormalCell;
            _name.clear();
        }
    }

    if (emittedPhysicalSites.emplace(_cellpos.first, _cellpos.second, _celllayer).second)
        cells.push_back({x_coord, y_coord, _celllayer, phase, _cellType, _name});
}

void GateLevelMapping::putClock(){
    const QPoint origin = clockGridOrigin();
    std::map<position, int> positionPhaseMap;
    for (auto it = coordPhaseMap.begin(); it != coordPhaseMap.end(); ++it)
    {
        const QPoint &p = it.key();
        int phase = it.value();

        positionPhaseMap[{static_cast<unsigned int>(p.x()), 
                        static_cast<unsigned int>(p.y())}] = phase;
    }

    for(auto &v : positionPhaseMap)
    {
        auto pos = v.first;
        const int x = (pos.first + origin.x()) * CLOCK_SCHEME_SIZE_5 + 2 * GRID_SIZE;
        const int y = (pos.second + origin.y()) * CLOCK_SCHEME_SIZE_5 + 2 * GRID_SIZE;
        if((v.second >= 0) && (v.second <= 3))
        {
            mainWindow->scene->addFastClock(x, y, v.second);
        }
    }
}
