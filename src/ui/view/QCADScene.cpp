#include "QCADScene.h"
#include "ui/items/QCAPalette.h"
#include "ui/UiScale.h"
#include <QByteArray>
#include <QFont>
#include <QFontMetricsF>
#include <QPaintEngine>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSimpleTextItem>
#include <QGraphicsView>
#include <QSignalBlocker>
#include<QStandardItem>
#include <QStyleOptionGraphicsItem>
#include <QtGlobal>
#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include "ui/mainwindow/MainWindow.h"

namespace {
constexpr int kFastRenderTileSize = 800;
constexpr int kCellHalfSize = 9;
constexpr int kClockHalfSize = CLOCK_SCHEME_SIZE_5 / 2;
constexpr qreal kCellLabelOffsetX = 12.0;
constexpr qreal kCellLabelOffsetY = -5.0;
constexpr int kCellLabelPointSize = 7;
constexpr qreal kCellLabelMinLod = 0.45;
constexpr qreal kFastRenderAggregateLod = 0.12;
// Keep real route geometry for small windows and sub-5% overview presets.
constexpr qreal kRouteOverviewLod = 0.5 / CLOCK_SCHEME_SIZE_5;
constexpr qulonglong kDefaultInteractiveFastLayerCellLimit = 20000;
constexpr qulonglong kDefaultFastClockOverlayItemLimit = 12000;
constexpr int kIndexedClockThreshold = 2000;

qulonglong environmentLimit(const char *name, qulonglong defaultValue)
{
    const QByteArray rawValue = qgetenv(name);
    if (rawValue.isEmpty()) {
        return defaultValue;
    }

    bool ok = false;
    const qulonglong value = QString::fromLocal8Bit(rawValue).trimmed().toULongLong(&ok);
    return ok ? value : defaultValue;
}

bool exceedsLimit(int value, qulonglong limit)
{
    return limit > 0 && static_cast<qulonglong>(qMax(0, value)) > limit;
}

QRectF cellRect(const QCADScene::FastCellRecord &cell)
{
    if (cell.details) return cell.details->localBounds.translated(cell.center());
    return QRectF(cell.x - 10.0, cell.y - 10.0, 20, 20);
}

QRectF clockRectForPosition(int x, int y)
{
    return QRectF(x - kClockHalfSize, y - kClockHalfSize, CLOCK_SCHEME_SIZE_5, CLOCK_SCHEME_SIZE_5);
}

int fastTileIndex(qreal coordinate)
{
    return int(std::floor(coordinate / kFastRenderTileSize));
}

QRectF tileRectForIndex(int tileX, int tileY)
{
    return QRectF(tileX * kFastRenderTileSize,
                  tileY * kFastRenderTileSize,
                  kFastRenderTileSize,
                  kFastRenderTileSize);
}

QRectF fastCellLabelRect(qreal x, qreal y, const QString &name)
{
    if (name.isEmpty()) {
        return QRectF();
    }

    QFont font;
    font.setPointSize(kCellLabelPointSize);
    const QFontMetricsF metrics(font);
    const QRectF tightText = metrics.tightBoundingRect(name);
    const qreal leftBearing = qMin<qreal>(0.0, tightText.left());
    const qreal tightWidth = qMax<qreal>(1.0, tightText.width());
    return QRectF(x + kCellLabelOffsetX,
                  y + kCellLabelOffsetY,
                  qMax<qreal>(1.0, leftBearing + tightWidth),
                  metrics.height());
}

QRectF tightSimpleTextSceneRect(const QGraphicsSimpleTextItem *textItem)
{
    if (textItem == nullptr || textItem->text().isEmpty()) {
        return QRectF();
    }

    QRectF localBounds = textItem->boundingRect();
    const QFontMetricsF metrics(textItem->font());
    const qreal textWidth = metrics.horizontalAdvance(textItem->text());
    if (textWidth > 0.0) {
        localBounds.setRight(localBounds.left() + textWidth);
    }
    return textItem->mapRectToScene(localBounds).normalized();
}

void includeRect(QRectF &bounds, const QRectF &rect)
{
    if (!rect.isValid() || rect.isEmpty()) {
        return;
    }
    bounds = bounds.isValid() ? bounds.united(rect) : rect;
}

QColor densityColorForLayer(int layer, int itemCount)
{
    static const QColor layerColors[] = {
        QColor(64, 122, 245),
        QColor(238, 150, 58),
        QColor(122, 92, 214)
    };
    QColor color = layerColors[qBound(0, layer, 2)];
    color.setAlpha(qBound(38, 44 + itemCount / 5, 170));
    return color;
}

quint64 packSceneKey(int x, int y)
{
    const quint32 ux = static_cast<quint32>(x);
    const quint32 uy = static_cast<quint32>(y);
    // Qt 5 folds 64-bit keys into 32 bits with XOR. Mix the axes first
    // so long rows of regularly spaced sites don't hit the same hash chain.
    return (static_cast<quint64>(ux) << 32) | (uy ^ (ux * 0x9e3779b9u));
}
}

void QCADScene::rebuildFastLayerIndex(int layer)
{
    ++cellRevision;
    const auto &cells = fastCellsPerLayer.at(layer);
    auto &tileMap = fastCellTilesPerLayer[layer];
    auto &occupancy = fastCellOccupancyPerLayer[layer];
    tileMap.clear();
    occupancy.clear();

    for (int index = 0; index < cells.size(); ++index) {
        const auto &cell = cells[index];
        const quint64 key = packSceneKey(cell.x, cell.y);
        occupancy.insert(key);
        tileMap[packTileKey(fastTileIndex(cell.x), fastTileIndex(cell.y))].append(index, cell);
    }
}

QCADScene::~QCADScene()
{
    clearFastClockOverlay();
    clearInteractiveFastLayer();
}

void QCADScene::notifyClockRegionsChanged()
{
    emit clockRegionsChanged();
}

void QCADScene::commitEdit()
{
    // In a tabbed workspace, the scene's parent owns the document history.
    if (auto *editor = qobject_cast<MainWindow *>(parent())) {
        editor->setDirty(true);
        editor->pushUndoSnapshot();
    }
}

void QCADScene::setEditMode(EditMode mode)
{
    if (currentMode == mode) {
        return;
    }
    currentMode = mode;
    if (mode != EditMode::Select) clearSelection();
    // Select, Insert and clock editing all use the same editable layer.
    if (shouldUseInteractiveFastLayer() != (interactiveFastLayerIndex >= 0))
        rebuildInteractiveFastLayer();
}

void QCADScene::setItemType(CellType type){
    myCellType = type;
}

void QCADScene::setCurrentClockIndex(int _clockPhase){
    currentClockIndex = _clockPhase < 0 ? -1 : qBound(0, _clockPhase, 3);
}

void QCADScene::setCurrentLayerIndex(int _layer){
    if (currentLayerIndex == _layer) return;
    clearSelection();
    currentLayerIndex = _layer;
    rebuildInteractiveFastLayer();
}

QPointF QCADScene::clockCenterForPosition(const QPointF &pos) const
{
    const int x = static_cast<int>(std::floor((pos.x() + 10.0) / CLOCK_SCHEME_SIZE_5)) * CLOCK_SCHEME_SIZE_5 + 40;
    const int y = static_cast<int>(std::floor((pos.y() + 10.0) / CLOCK_SCHEME_SIZE_5)) * CLOCK_SCHEME_SIZE_5 + 40;
    return QPointF(x, y);
}

QRectF QCADScene::cellZoneRect(int x, int y) const
{
    const auto center = clockCenterForPosition(QPoint(x, y)).toPoint();
    return clockRectForPosition(center.x(), center.y());
}

void QCADScene::indexHiddenClock(const QCADClockScheme *clock)
{
    const int x = qRound(clock->x());
    const int y = qRound(clock->y());
    hiddenClockTiles[packTileKey(fastTileIndex(x), fastTileIndex(y))].append({x, y, clock->phase()});
}

void QCADScene::addItem(QCADClockScheme *clock)
{
    // Some importers add clock items directly, including while zones are hidden.
    if (clock && !clockGridVisible && !clock->data(FastClockRole).toBool()) {
        clock->setVisible(false);
        indexHiddenClock(clock);
    }
    QGraphicsScene::addItem(clock);
}

QCADScene::ClockHit QCADScene::clockSchemeAt(const QPointF &pos, const QList<QGraphicsItem *> *hits) const
{
    // A zone's centre may be in the tile next to the queried point. Exclude
    // pen margins and make each shared edge belong to exactly one zone.
    const auto contains = [&](const QRectF &region) {
        return region.contains(pos) && pos.x() < region.right() && pos.y() < region.bottom();
    };
    const auto lookup = [&](const auto &tiles, auto recordAt) -> ClockHit {
        if (tiles.isEmpty()) return {};
        for (int x = fastTileIndex(pos.x() - kClockHalfSize); x <= fastTileIndex(pos.x() + kClockHalfSize); ++x) {
            for (int y = fastTileIndex(pos.y() - kClockHalfSize); y <= fastTileIndex(pos.y() + kClockHalfSize); ++y) {
                const auto tile = tiles.constFind(packTileKey(x, y));
                if (tile == tiles.constEnd()) continue;
                for (const auto &entry : tile.value()) {
                    const auto clock = recordAt(entry);
                    if (contains(clock.region)) return clock;
                }
            }
        }
        return {};
    };
    auto hit = lookup(fastClockTiles, [this](int index) -> ClockHit {
        const auto &clock = fastClocks.at(index);
        return {nullptr, index, clockRectForPosition(clock.x, clock.y), clock.phase};
    });
    if (hit) {
        hit.item = static_cast<QCADClockScheme *>(fastClockOverlayItems.value(hit.fastIndex));
        return hit;
    }
    // Qt's position query skips hidden items. Index manual zones once when
    // hiding them so a cell placement or move never needs a scene-wide sort.
    if (!clockGridVisible) {
        return lookup(hiddenClockTiles, [](const ClockRegionRecord &clock) -> ClockHit {
            return {nullptr, -1, clockRectForPosition(clock.x, clock.y), clock.phase};
        });
    }
    const auto candidates = hits ? *hits : items(pos, Qt::IntersectsItemBoundingRect);
    for (QGraphicsItem *item : candidates) {
        if (item == nullptr || item->type() != QCADClockScheme::Type || item->data(FastClockRole).toBool()) {
            continue;
        }
        const auto region = clockRectForPosition(qRound(item->x()), qRound(item->y()));
        if (contains(region)) {
            auto *clock = static_cast<QCADClockScheme *>(item);
            return {clock, -1, region, clock->phase()};
        }
    }
    return {};
}

int QCADScene::phaseAtPosition(const QPointF &pos, int fallbackPhase, const QList<QGraphicsItem *> *hits) const
{
    const int phase = clockSchemeAt(pos, hits).phase;
    return phase >= 0 ? phase : normalizedCellPhase(fallbackPhase);
}

QRectF QCADScene::clockZoneRectAt(const QPointF &pos) const
{
    if (const auto clock = clockSchemeAt(pos)) return clock.region;
    const auto center = clockCenterForPosition(pos).toPoint();
    return clockRectForPosition(center.x(), center.y());
}

void QCADScene::insertOrUpdateClockScheme(const QPointF &pos, int phase)
{
    if (!clockGridVisible) return;
    if (const auto clock = clockSchemeAt(pos)) {
        applyClockPhase(clock, phase);
        return;
    }

    const auto center = clockCenterForPosition(pos).toPoint();
    auto *item = new QCADClockScheme(phase);
    item->setPos(center);
    item->setZValue(-1);
    addItem(item);
    const auto region = clockRectForPosition(center.x(), center.y());
    if (phase >= 0) visitZoneCells(region, [phase](QPointF) { return phase; });
    update(region);
    emit clockZoneEdited();
    commitEdit();
    notifyClockRegionsChanged();
}

void QCADScene::applyClockPhase(const ClockHit &clock, int phase)
{
    const int nextPhase = qBound(-1, phase, 3);
    const bool phaseChanged = clock.phase != nextPhase;
    if (phaseChanged) {
        if (clock.fastIndex >= 0) fastClocks[clock.fastIndex].phase = nextPhase;
        if (clock.item) clock.item->setPhase(nextPhase);
        emit clockZoneEdited();
    }

    // A zone without an assigned phase leaves each cell's own phase intact.
    const bool cellsChanged = nextPhase >= 0 &&
        visitZoneCells(clock.region, [nextPhase](QPointF) { return nextPhase; }).changed;
    if (phaseChanged || cellsChanged) commitEdit();
    if (phaseChanged) notifyClockRegionsChanged();
    update(clock.region);
}

void QCADScene::deleteClockScheme(const ClockHit &clock)
{
    if (clock.fastIndex >= 0) {
        fastClocks.remove(clock.fastIndex);
        fastClockTiles.clear();
        fastClockOccupancy.clear();
        for (int i = 0; i < fastClocks.size(); ++i) {
            const auto &record = fastClocks.at(i);
            fastClockOccupancy.insert(packSceneKey(record.x, record.y));
            fastClockTiles[packTileKey(fastTileIndex(record.x), fastTileIndex(record.y))].push_back(i);
        }
        updateFastBounds();
        rebuildFastClockOverlay();
    } else {
        removeItem(clock.item);
        delete clock.item;
    }

    emit clockZoneEdited();
    commitEdit();
    notifyClockRegionsChanged();
    update(clock.region);
}

// Use the same layer traversal for the menu count and the actual edit. An
// empty rectangle addresses the whole layout. No callback means count only.
QCADScene::ZoneEdit QCADScene::visitZoneCells(const QRectF &region,
                                              const std::function<int(QPointF)> &phaseAt, bool apply)
{
    ZoneEdit result;
    const bool all = region.isEmpty();
    const auto visit = [&](QPointF pos, int previous, auto updatePhase) {
        if (!all && !region.contains(pos)) return;
        ++result.cells;
        if (!phaseAt) return;
        const int phase = phaseAt(pos);
        if (phase < 0 || phase == previous) return;
        if (apply) updatePhase(phase);
        ++result.changed;
    };
    for (int layer = 0; layer < fastCellsPerLayer.size(); ++layer) {
        const auto process = [&](int index) {
            const auto &record = fastCellsPerLayer.at(layer).at(index);
            visit(record.center(), record.phase, [&](int phase) {
                if (layer == interactiveFastLayerIndex)
                    setCellPhase(static_cast<QCADCellItem *>(interactiveFastLayerItems.at(index)), phase);
                else
                    updateFastCellPhase(layer, index, phase);
            });
        };
        if (all) {
            for (int i = 0; i < fastCellsPerLayer.at(layer).size(); ++i) process(i);
        } else {
            const auto &tiles = fastCellTilesPerLayer.at(layer);
            for (int x = fastTileIndex(region.left()); x <= fastTileIndex(region.right()); ++x)
                for (int y = fastTileIndex(region.top()); y <= fastTileIndex(region.bottom()); ++y) {
                    const auto tile = tiles.constFind(packTileKey(x, y));
                    if (tile != tiles.cend())
                        for (int index : tile->indices) process(index);
                }
        }
    }
    // Scene queries by rectangle skip hidden layers. The document owns the
    // complete manual cell lists, separate from the mapped cell proxies.
    const auto manual = [&](QGraphicsItem *item) {
        auto *cell = qgraphicsitem_cast<QCADCellItem *>(item);
        if (!cell || cell->data(FastLayerRole).isValid()) return;
        visit(cell->pos(), simon::timezone(*cell), [&](int phase) { setCellPhase(cell, phase); });
    };
    if (const auto *editor = qobject_cast<MainWindow *>(parent())) {
        for (const auto &layer : editor->layers)
            for (auto *item : layer) manual(item);
    } else {
        for (auto *item : items()) manual(item);
    }
    return result;
}

int QCADScene::countClockSchemePhaseChanges(const int phases[4][4])
{
    // Preview the new template without replacing the user's existing zones.
    // Use the same origin and half-open zone edges as placeClockScheme.
    const auto origin = clockCenterForPosition({});
    const auto phaseAt = [this, origin, phases](QPointF pos) {
        const auto offset = clockCenterForPosition(pos) - origin;
        if (offset.x() < 0 || offset.x() >= SCENE_WIDTH ||
            offset.y() < 0 || offset.y() >= SCENE_HEIGHT) return -1;
        const int col = int(offset.x()) / CLOCK_SCHEME_SIZE_5;
        const int row = int(offset.y()) / CLOCK_SCHEME_SIZE_5;
        return phases[row % 4][col % 4];
    };
    return visitZoneCells({}, phaseAt, false).changed;
}

int QCADScene::syncCellPhasesToZones()
{
    const auto result = visitZoneCells({}, [this](QPointF pos) { return clockSchemeAt(pos).phase; });
    if (result.changed) commitEdit();
    return result.changed;
}

bool QCADScene::setCellPhase(QCADCellItem *cellItem, int phase)
{
    if (cellItem == nullptr || cellItem->scene() != this) {
        return false;
    }

    const int boundedPhase = normalizedCellPhase(phase);
    if (simon::timezone(*cellItem) == boundedPhase) {
        return false;
    }

    simon::timezone(*cellItem) = boundedPhase;
    cellItem->update();

    const QVariant fastLayer = cellItem->data(FastLayerRole);
    const QVariant fastIndex = cellItem->data(FastIndexRole);
    if (fastLayer.isValid() && fastIndex.isValid()) {
        updateFastCellPhase(fastLayer.toInt(), fastIndex.toInt(), boundedPhase);
    }
    return true;
}

int QCADScene::normalizedCellPhase(int phase) const
{
    return phase < 0 ? 0 : qBound(0, phase, 3);
}


bool QCADScene::placeClockScheme(const int phases[4][4])
{
    // The initial viewport is centred halfway across the sheet. Cover both
    // sides of that point without moving the view or shifting the phase origin.
    const auto origin = clockCenterForPosition(QPointF()).toPoint();
    constexpr int pitch = CLOCK_SCHEME_SIZE_5;
    QVector<ClockRegionRecord> regions;
    regions.reserve((SCENE_WIDTH / pitch) * (SCENE_HEIGHT / pitch));
    for (int col = 0; col * pitch < SCENE_WIDTH; ++col) {
        for (int row = 0; row * pitch < SCENE_HEIGHT; ++row) {
            regions.append({origin.x() + col * pitch, origin.y() + row * pitch, phases[row % 4][col % 4]});
        }
    }
    const auto existing = clockRegions();
    if (existing.size() == regions.size() &&
        std::equal(existing.cbegin(), existing.cend(), regions.cbegin(), [](const auto &a, const auto &b) {
            return a.x == b.x && a.y == b.y && a.phase == b.phase;
        })) return false;
    restoreClockRegions(regions);
    return true;
}


void QCADScene::clearPhaseRecord(){
    hiddenClockTiles.clear();
    clearFastClockOverlay();
    const bool hadFastClocks = !fastClocks.isEmpty();
    fastClocks.clear();
    fastClockTiles.clear();
    fastClockOccupancy.clear();

    if (hadFastClocks) updateFastBounds();

    bool removedClockItem = hadFastClocks;
    foreach(QGraphicsItem *item, items()){
        if(item->type() == QCADClockScheme::Type){
            removeItem(item);
            delete item;
            removedClockItem = true;
        }
    }
    if (removedClockItem) {
        update();
        notifyClockRegionsChanged();
    }
}

void QCADScene::beginFastRenderBuild(int layerCount)
{
    clearFastRender();
    fastRenderEnabled = true;
    const int count = qMax(0, layerCount);
    fastCellsPerLayer.resize(count);
    fastLayerVisible.fill(true, count);
    fastCellTilesPerLayer.resize(count);
    fastCellOccupancyPerLayer.resize(count);
}

QCADScene::FastCellRecord QCADScene::FastCellRecord::fromItem(
    const QCADCellItem &item, QPointF center, int layer)
{
    const auto site = center.toPoint();
    FastCellRecord record{site.x(), site.y(), layer, simon::timezone(item), item.getCellType(),
                          QString::fromStdString(simon::name(item))};
    const auto offset = center - site;
    if (item.importedCell || offset.x() != 0 || offset.y() != 0) {
        record.details = new CellDetails;
        record.details->offset = offset;
        record.details->localBounds = item.boundingRect();
        record.details->importedCell = item.importedCell;
    }
    return record;
}

QCADCellItem *QCADScene::FastCellRecord::createItem() const
{
    const auto pos = center();
    return new QCADCellItem(pos.x(), pos.y(), layer, phase, type, name,
                            details ? details->importedCell : nullptr);
}

bool QCADScene::addFastCell(int x, int y, int layer, int phase, CellType type, const QString &name)
{
    return addFastCell({x, y, layer, phase, type, name});
}

bool QCADScene::addFastCell(const FastCellRecord &record)
{
    const int x = record.x, y = record.y, layer = record.layer;
    if (!fastRenderEnabled || layer < 0) {
        return false;
    }

    if (layer >= fastCellsPerLayer.size()) {
        fastCellsPerLayer.resize(layer + 1);
        while (fastLayerVisible.size() < layer + 1) {
            fastLayerVisible.push_back(true);
        }
        fastCellTilesPerLayer.resize(layer + 1);
        fastCellOccupancyPerLayer.resize(layer + 1);
    }

    const quint64 cellKey = packSceneKey(x, y);
    if (fastCellOccupancyPerLayer[layer].contains(cellKey)) {
        return false;
    }
    fastCellOccupancyPerLayer[layer].insert(cellKey);

    const int index = fastCellsPerLayer[layer].size();
    fastCellsPerLayer[layer].push_back(record);
    const int tileX = int(std::floor(qreal(x) / kFastRenderTileSize));
    const int tileY = int(std::floor(qreal(y) / kFastRenderTileSize));
    fastCellTilesPerLayer[layer][packTileKey(tileX, tileY)].append(index, record);
    ++cellRevision;

    includeRect(fastBounds, cellRect(record));
    return true;
}

bool QCADScene::insertFastCell(QCADCellItem *cell, int layer)
{
    std::unique_ptr<QCADCellItem> pending(cell);
    if (!cell || layer != currentLayerIndex || !isFastLayerVisible(layer)) return false;
    const auto record = FastCellRecord::fromItem(*cell, {simon::x(*cell), simon::y(*cell)}, layer);
    if (!addFastCell(record)) return false;
    const int x = record.x, y = record.y;
    const auto &name = record.name;

    if (shouldUseInteractiveFastLayer()) {
        if (interactiveFastLayerIndex != layer ||
            interactiveFastLayerItems.size() + 1 != fastCellsPerLayer.at(layer).size()) {
            rebuildInteractiveFastLayer();
        } else {
            appendInteractiveFastCell(pending.release());
            placeCellLabels(cell);
        }
    } else if (interactiveFastLayerIndex == layer) {
        // Crossing the proxy limit switches the entire layer to tiled rendering.
        clearInteractiveFastLayer();
        update();
        return true;
    } else {
        auto dirty = cellRect(record);
        if (!name.isEmpty()) {
            // The fast painter scales text around the left edge of its row.
            QFont labelFont = font();
            labelFont.setPointSize(kCellLabelPointSize);
            const QFontMetricsF metrics(labelFont);
            const auto width = (metrics.horizontalAdvance(name) + 4) * MaxCellLabelScale;
            const auto height = (metrics.height() + 4) * MaxCellLabelScale;
            includeRect(dirty, QRectF(x + kCellLabelOffsetX, y + kCellLabelOffsetY * MaxCellLabelScale,
                                      width, height));
        }
        update(dirty);
    }

    // An edit can replace an entire gate, even when only one site changed.
    update(cellZoneRect(x, y));
    // At overview scale the whole tile changes density, even for editable layers.
    for (auto *view : views()) {
        if (QStyleOptionGraphicsItem::levelOfDetailFromTransform(view->viewportTransform()) < kFastRenderAggregateLod) {
            update(tileRectForIndex(fastTileIndex(x), fastTileIndex(y)));
            break;
        }
    }
    return true;
}

void QCADScene::addFastClock(int x, int y, int phase)
{
    const quint64 key = packSceneKey(x, y);
    if (fastClockOccupancy.contains(key)) {
        return;
    }
    fastClockOccupancy.insert(key);

    ClockRegionRecord record;
    record.x = x;
    record.y = y;
    record.phase = qBound(-1, phase, 3);

    const int index = fastClocks.size();
    fastClocks.push_back(record);
    fastClockTiles[packTileKey(fastTileIndex(x), fastTileIndex(y))].push_back(index);

    fastBounds = fastBounds.isValid() ? fastBounds.united(clockRectForPosition(x, y)) : clockRectForPosition(x, y);
}

qreal QCADScene::cellLabelScale(qreal lod) const
{
    if (exportRenderMode || lod < kCellLabelMinLod)
        return 1.0;

    // Keep names readable at fit-to-window zoom. Limit growth in dense layouts
    // and let the original type size take over as the user zooms in.
    const qreal points = qBound<qreal>(10.0, 10.0 * UiScale::percent() / 100.0, 13.0);
    return qBound<qreal>(1.0, points / (kCellLabelPointSize * lod), MaxCellLabelScale);
}

void QCADScene::placeCellLabels(QCADCellItem *inserted)
{
    // Scan just the affected labels on a single edit. Bulk imports call this
    // once after rebuilding the scene index. Keep user-moved labels in place.
    const auto candidates = inserted
        ? items(inserted->sceneBoundingRect(), Qt::IntersectsItemBoundingRect)
        : items();
    for (auto *item : candidates) {
        auto *cell = qgraphicsitem_cast<QCADCellItem *>(item);
        // On insertion only neighbouring text can overlap the new cell.
        // During a bulk pass each label is handled with its owner, once.
        if (inserted && item != inserted) {
            if (item->type() != QGraphicsSimpleTextItem::Type || item->parentItem() == inserted) continue;
            cell = qgraphicsitem_cast<QCADCellItem *>(item->parentItem());
        }
        auto *label = cell ? cell->nameLabel : nullptr;
        if (!label || label->pos() != QPointF(kCellLabelOffsetX, kCellLabelOffsetY)) continue;
        const auto bounds = label->boundingRect();
        const auto freeAt = [&](QPointF position) {
            const auto rect = cell->mapRectToScene(bounds.translated(position));
            for (auto *other : items(rect, Qt::IntersectsItemBoundingRect)) {
                if (other == label || other == cell) continue;
                if (other->type() == QCADCellItem::Type) {
                    // Removing this obstacle should restore the label's default
                    // position, even after a reload or a full history restore.
                    if (position == label->pos()) other->setData(DisplacedLabelRole, true);
                    return false;
                }
                if (other->type() == QGraphicsSimpleTextItem::Type) return false;
            }
            return true;
        };
        if (freeAt(label->pos())) continue;
        for (const auto &position : {QPointF(-kCellLabelOffsetX - bounds.width(), kCellLabelOffsetY),
                                     QPointF(-bounds.width() / 2, -12 - bounds.height()),
                                     QPointF(-bounds.width() / 2, 12)}) {
            if (freeAt(position)) {
                label->setPos(position);
                break;
            }
        }
    }
}

void QCADScene::finalizeFastRenderBuild()
{
    rebuildFastClockOverlay();
    rebuildInteractiveFastLayer();
    update(fastBounds);
    notifyClockRegionsChanged();
}

void QCADScene::clearFastRender()
{
    ++cellRevision;
    declaredTiles.clear();
    clearFastClockOverlay();
    clearInteractiveFastLayer();
    fastRenderEnabled = false;
    fastBounds = QRectF();
    fastCellsPerLayer.clear();
    fastLayerVisible.clear();
    fastCellTilesPerLayer.clear();
    fastCellOccupancyPerLayer.clear();
    fastClocks.clear();
    fastClockTiles.clear();
    fastClockOccupancy.clear();
    interactiveFastLayerIndex = -1;
    update();
}

bool QCADScene::hasFastRender() const
{
    return fastRenderEnabled && fastBounds.isValid();
}

QRectF QCADScene::fastRenderBounds() const
{
    return fastBounds;
}

QRectF QCADScene::exportContentBounds() const
{
    if (!hasFastRender() && fastClocks.isEmpty()) {
        return itemsBoundingRect();
    }

    QRectF bounds;

    if (clockGridVisible) {
        for (const ClockRegionRecord &clock : fastClocks) {
            includeRect(bounds, clockRectForPosition(clock.x, clock.y));
        }
    }

    for (int layer = 0; layer < fastCellsPerLayer.size(); ++layer) {
        if (!isFastLayerVisible(layer)) {
            continue;
        }
        const bool layerDrawnByInteractiveItems =
            layer == interactiveFastLayerIndex && !interactiveFastLayerItems.isEmpty();
        for (const FastCellRecord &cell : fastCellsPerLayer[layer]) {
            QRectF cellBounds = cellRect(cell);
            if (!layerDrawnByInteractiveItems && !cell.name.isEmpty()) {
                const auto center = cell.center();
                cellBounds = cellBounds.united(fastCellLabelRect(center.x(), center.y(), cell.name));
            }
            includeRect(bounds, cellBounds);
        }
    }

    for (QGraphicsItem *item : interactiveFastLayerItems) {
        if (item == nullptr || !item->isVisible()) {
            continue;
        }
        for (QGraphicsItem *child : item->childItems()) {
            auto *label = qgraphicsitem_cast<QGraphicsSimpleTextItem *>(child);
            // Cell labels hidden at low screen zoom are drawn at export scale.
            // Include their actual positions even before the export paint pass.
            if (label != nullptr) {
                includeRect(bounds, tightSimpleTextSceneRect(label));
            }
        }
    }

    const auto sceneItems = items();
    for (QGraphicsItem *item : sceneItems) {
        if (item == nullptr || !item->isVisible()) {
            continue;
        }
        if (item->data(FastClockRole).toBool() || item->data(FastLayerRole).isValid()) {
            continue;
        }
        includeRect(bounds, item->sceneBoundingRect());
    }

    return bounds.isValid() ? bounds : itemsBoundingRect();
}

const QVector<QVector<QCADScene::FastCellRecord>>& QCADScene::fastCellsByLayer() const
{
    return fastCellsPerLayer;
}

bool QCADScene::isFastCellOccupied(int layer, int x, int y) const
{
    return layer >= 0 && layer < fastCellOccupancyPerLayer.size()
           && fastCellOccupancyPerLayer[layer].contains(packSceneKey(x, y));
}

void QCADScene::selectFastCells(int layer, int firstIndex)
{
    if (layer != interactiveFastLayerIndex || firstIndex < 0 ||
        firstIndex >= interactiveFastLayerItems.size()) return;

    // A large paste should update the editor actions once for the whole group.
    QSignalBlocker blocker(this);
    for (int i = firstIndex; i < interactiveFastLayerItems.size(); ++i)
        interactiveFastLayerItems.at(i)->setSelected(true);
    blocker.unblock();
    emit selectionChanged();
}

void QCADScene::updateFastBounds()
{
    fastBounds = QRectF();
    for (const auto &clock : std::as_const(fastClocks))
        includeRect(fastBounds, clockRectForPosition(clock.x, clock.y));
    for (const auto &layer : std::as_const(fastCellsPerLayer))
        for (const auto &cell : layer)
            includeRect(fastBounds, cellRect(cell));
}

void QCADScene::replaceFastCells(const QVector<QVector<FastCellRecord>> &cellsByLayer)
{
    if (!fastRenderEnabled) {
        return;
    }

    clearInteractiveFastLayer();
    fastCellsPerLayer = cellsByLayer;
    ++cellRevision; // Also invalidate a replacement with no layers.
    while (fastLayerVisible.size() < fastCellsPerLayer.size()) fastLayerVisible.append(true);
    fastLayerVisible.resize(fastCellsPerLayer.size());
    fastCellTilesPerLayer.resize(fastCellsPerLayer.size());
    fastCellOccupancyPerLayer.resize(fastCellsPerLayer.size());
    for (int layer = 0; layer < fastCellsPerLayer.size(); ++layer) {
        for (FastCellRecord &cell : fastCellsPerLayer[layer]) {
            cell.layer = layer;
        }
        rebuildFastLayerIndex(layer);
    }

    updateFastBounds();
    rebuildInteractiveFastLayer();
    update();
}

void QCADScene::replaceFastClockRegions(
    const QVector<ClockRegionRecord> &regions)
{
    clearFastClockOverlay();
    fastClocks.clear();
    fastClockTiles.clear();
    fastClockOccupancy.clear();
    fastClocks.reserve(regions.size());
    for (const ClockRegionRecord &region : regions) {
        addFastClock(region.x, region.y, region.phase);
    }

    updateFastBounds();
    rebuildFastClockOverlay();
    update();
    notifyClockRegionsChanged();
}

void QCADScene::setFastLayerVisible(int layer, bool visible)
{
    if (layer < 0) {
        return;
    }
    while (fastLayerVisible.size() <= layer) {
        fastLayerVisible.push_back(true);
    }
    if (fastLayerVisible[layer] == visible) {
        return;
    }
    fastLayerVisible[layer] = visible;
    ++cellRevision;
    rebuildInteractiveFastLayer();
    update();
}

bool QCADScene::isFastLayerVisible(int layer) const
{
    return layer >= 0 && layer < fastLayerVisible.size() ? fastLayerVisible[layer] : true;
}

void QCADScene::updateFastCellPosition(int layer, int index, int x, int y)
{
    if (layer < 0 || layer >= fastCellsPerLayer.size()) {
        return;
    }
    auto &cells = fastCellsPerLayer[layer];
    if (index < 0 || index >= cells.size()) {
        return;
    }

    const quint64 currentKey = packSceneKey(cells[index].x, cells[index].y);
    const quint64 nextKey = packSceneKey(x, y);
    if (currentKey != nextKey && fastCellOccupancyPerLayer[layer].contains(nextKey)) {
        return;
    }

    cells[index].x = x;
    cells[index].y = y;
    rebuildFastLayerIndex(layer);

    updateFastBounds();
    update();
}

void QCADScene::updateFastCellPhase(int layer, int index, int phase)
{
    if (layer < 0 || layer >= fastCellsPerLayer.size()) {
        return;
    }
    auto &cells = fastCellsPerLayer[layer];
    if (index < 0 || index >= cells.size()) {
        return;
    }

    cells[index].phase = qBound(0, phase, 3);
    ++cellRevision;
    update(cellZoneRect(cells[index].x, cells[index].y));
}

void QCADScene::updateFastCellName(int layer, int index, const QString &name)
{
    if (layer < 0 || layer >= fastCellsPerLayer.size()) {
        return;
    }
    auto &cells = fastCellsPerLayer[layer];
    if (index < 0 || index >= cells.size()) {
        return;
    }
    cells[index].name = name;
    ++cellRevision;
    update(cellZoneRect(cells[index].x, cells[index].y).adjusted(0, 0, 48, 20));
}

bool QCADScene::undoFastInsertion(int layer, const QVector<FastCellRecord> &before)
{
    if (!fastRenderEnabled || layer != currentLayerIndex || layer < 0 ||
        layer >= fastCellsPerLayer.size() || !isFastLayerVisible(layer)) return false;
    const int index = before.size();
    const auto &cells = fastCellsPerLayer.at(layer);
    if (cells.size() != index + 1 || cells.last().type != CellType::NormalCell) return false;
    const auto cell = cells.last();
    const int tx = fastTileIndex(cell.x), ty = fastTileIndex(cell.y);
    auto &tiles = fastCellTilesPerLayer[layer];
    auto tile = tiles.find(packTileKey(tx, ty));
    if (tile == tiles.end() || tile->indices.isEmpty() || tile->indices.last() != index) return false;
    const bool interactive = interactiveFastLayerIndex == layer;
    if (interactive && (interactiveFastLayerItems.size() != index + 1 ||
                        interactiveFastLayerItems.last()->data(DisplacedLabelRole).toBool())) return false;

    // Only the final index disappears. Reuse the saved vector, leaving
    // other cells, selection handles and the clock overlay in place.
    fastCellsPerLayer[layer] = before;
    tile->indices.removeLast();
    tile->points.removeLast();
    if (tile->indices.isEmpty()) tiles.erase(tile);
    ++cellRevision;
    fastCellOccupancyPerLayer[layer].remove(packSceneKey(cell.x, cell.y));
    if (interactive) {
        delete interactiveFastLayerItems.takeLast();
    } else if (shouldUseInteractiveFastLayer()) {
        rebuildInteractiveFastLayer();
        placeCellLabels();
        update(); // Also erase the deleted cell in the former tiled layer.
    }
    const auto rect = cellRect(cell);
    if (rect.left() <= fastBounds.left() || rect.right() >= fastBounds.right() ||
        rect.top() <= fastBounds.top() || rect.bottom() >= fastBounds.bottom()) updateFastBounds();
    update(cellZoneRect(cell.x, cell.y));
    for (auto *view : views()) {
        if (QStyleOptionGraphicsItem::levelOfDetailFromTransform(view->viewportTransform()) < kFastRenderAggregateLod) {
            update(tileRectForIndex(tx, ty));
            break;
        }
    }
    return true;
}

void QCADScene::removeFastCell(int layer, int index)
{
    if (layer < 0 || layer >= fastCellsPerLayer.size()) {
        return;
    }
    auto &cells = fastCellsPerLayer[layer];
    if (index < 0 || index >= cells.size()) {
        return;
    }

    cells.remove(index);
    rebuildFastLayerIndex(layer);

    updateFastBounds();
    rebuildInteractiveFastLayer();
    update();
}

void QCADScene::setHighQualityMode(bool enabled)
{
    if (highQualityMode == enabled) {
        return;
    }
    highQualityMode = enabled;
    update();
}

bool QCADScene::isHighQualityMode() const
{
    return highQualityMode;
}

void QCADScene::setClockGridVisible(bool visible)
{
    if (clockGridVisible == visible) {
        return;
    }

    clockGridVisible = visible;
    hiddenClockTiles.clear();
    const auto allItems = items();
    for (QGraphicsItem *item : allItems) {
        if (item != nullptr && item->type() == QCADClockScheme::Type &&
            !item->data(FastClockRole).toBool()) {
            if (!visible) indexHiddenClock(static_cast<QCADClockScheme *>(item));
            item->setVisible(visible);
        }
    }
    if (visible) {
        rebuildFastClockOverlay();
    } else {
        clearFastClockOverlay();
    }
    update();
}

bool QCADScene::isClockGridVisible() const
{
    return clockGridVisible;
}

void QCADScene::renderForExport(QPainter *painter,
                                const QRectF &target,
                                const QRectF &source,
                                Qt::AspectRatioMode aspectRatioMode)
{
    if (painter == nullptr) {
        return;
    }

    const bool previousExportRenderMode = exportRenderMode;
    const bool previousHighQualityMode = highQualityMode;

    QVector<QPair<QGraphicsItem *, QGraphicsItem::CacheMode>> cachedModes;
    const auto sceneItems = items();
    cachedModes.reserve(sceneItems.size());
    for (QGraphicsItem *item : sceneItems) {
        if (item == nullptr) {
            continue;
        }
        const auto cacheMode = item->cacheMode();
        if (cacheMode != QGraphicsItem::NoCache) {
            cachedModes.push_back(qMakePair(item, cacheMode));
            item->setCacheMode(QGraphicsItem::NoCache);
        }
    }

    exportRenderMode = true;
    highQualityMode = true;
    QGraphicsScene::render(painter, target, source, aspectRatioMode);
    highQualityMode = previousHighQualityMode;
    exportRenderMode = previousExportRenderMode;

    for (const auto &entry : cachedModes) {
        if (entry.first != nullptr) {
            entry.first->setCacheMode(entry.second);
        }
    }

    update();
}

QVector<QCADScene::ClockRegionRecord> QCADScene::clockRegions() const
{
    // Indexed clocks are unique. Preserve QVector sharing between undo
    // snapshots until a clock changes or a custom zone is added.
    QVector<ClockRegionRecord> regions = fastClocks;
    QSet<quint64> seen;

    auto appendRegion = [this, &regions, &seen](int x, int y, int phase) {
        const quint64 key = packSceneKey(x, y);
        if (fastClockOccupancy.contains(key) || seen.contains(key)) {
            return;
        }
        seen.insert(key);
        ClockRegionRecord record;
        record.x = x;
        record.y = y;
        record.phase = phase < 0 ? -1 : qBound(0, phase, 3);
        regions.push_back(record);
    };

    const auto allItems = items();
    for (QGraphicsItem *item : allItems) {
        if (item == nullptr || item->type() != QCADClockScheme::Type ||
            item->data(FastClockRole).toBool()) {
            continue;
        }
        auto *clockItem = static_cast<QCADClockScheme *>(item);
        appendRegion(static_cast<int>(std::round(clockItem->pos().x())),
                     static_cast<int>(std::round(clockItem->pos().y())),
                     clockItem->phase());
    }

    const auto byPosition = [](const ClockRegionRecord &lhs, const ClockRegionRecord &rhs) {
        if (lhs.x != rhs.x) {
            return lhs.x < rhs.x;
        }
        return lhs.y < rhs.y;
    };
    if (!std::is_sorted(regions.cbegin(), regions.cend(), byPosition))
        std::sort(regions.begin(), regions.end(), byPosition);
    return regions;
}

void QCADScene::restoreClockRegions(const QVector<ClockRegionRecord> &regions)
{
    {
        QSignalBlocker blocker(this);
        clearPhaseRecord();
    }
    // Large manual templates use the same spatial index as mapped clocks,
    // independently of the cell storage mode. Paint only the visible zones.
    if (regions.size() >= kIndexedClockThreshold) {
        replaceFastClockRegions(regions);
        return;
    }
    for (const ClockRegionRecord &region : regions) {
        auto *item = new QCADClockScheme(region.phase);
        item->setPos(region.x, region.y);
        item->setZValue(-1);
        item->setVisible(clockGridVisible);
        addItem(item);
    }
    update();
    notifyClockRegionsChanged();
}

void QCADScene::drawBackground(QPainter *painter, const QRectF &rect)
{
    painter->fillRect(rect, QColor("#FFFFFF"));
    if (!fastClocks.isEmpty() && clockGridVisible && fastClockOverlayItems.isEmpty()) {
        painter->save();
        const auto visible = rect.intersected(fastBounds);
        if (!visible.isEmpty()) drawFastClockRecords(painter, visible);
        painter->restore();
    }
}

void QCADScene::drawForeground(QPainter *painter, const QRectF &rect)
{
    if (hasFastRender()) {
        // A thumbnail can expose many screenfuls of empty scene. Bound the
        // spatial-index walk to the design plus a margin for cosmetic pens.
        const auto visible = rect.intersected(fastBounds.adjusted(-kFastRenderTileSize, -kFastRenderTileSize,
                                                                  kFastRenderTileSize, kFastRenderTileSize));
        if (!visible.isEmpty()) drawFastCellRecords(painter, visible);
    }
}

QPointF QCADScene::snapToGrid(const QPointF &position)
{
    // Keep fractional scene coordinates at non-integer zoom. Only an exact
    // midpoint belongs to the site closer to the origin on both axes.
    const auto snap = [](qreal coordinate) {
        const qreal base = std::trunc(coordinate / GRID_SIZE) * GRID_SIZE;
        return std::abs(coordinate - base) <= GRID_SIZE / 2.0
            ? base : base + std::copysign(qreal(GRID_SIZE), coordinate);
    };
    return {snap(position.x()), snap(position.y())};
}

namespace {
bool fixedTileCell(CellType type)
{
    return type == CellType::FixedCell_0 || type == CellType::FixedCell_1;
}
}

// Reserve an entire clock zone, including the empty coupling gaps in a NOT.
// Check one extra row on each side so a wire cannot run into a fixed driver.
QString QCADScene::tileConflict(const QRectF &zone) const
{
    if (currentLayerIndex < 0 || !isFastLayerVisible(currentLayerIndex))
        return tr("Show the active layer before placing a tile.");

    const auto center = zone.center().toPoint();
    const auto check = [&](QPoint pos, CellType type) -> QString {
        if (zone.contains(pos))
            return tr("This tile is occupied on the active layer.");
        const QPoint offset = pos - center;
        if (offset.manhattanLength() != 3 * GRID_SIZE || (offset.x() && offset.y()))
            return {};
        for (const auto &site : placementTile) {
            if ((offset - site.offset * GRID_SIZE).manhattanLength() == GRID_SIZE
                && (fixedTileCell(site.type) || fixedTileCell(type)))
                return tr("A fixed cell would touch a neighboring tile. Rotate the tile or choose another zone.");
        }
        return {};
    };

    const auto nearby = zone.adjusted(-GRID_SIZE, -GRID_SIZE, GRID_SIZE, GRID_SIZE);
    if (usesFastCells()) {
        if (currentLayerIndex >= fastCellsPerLayer.size()) return {};
        const auto &cells = fastCellsPerLayer.at(currentLayerIndex);
        const auto &bins = fastCellTilesPerLayer.at(currentLayerIndex);
        for (int x = fastTileIndex(nearby.left()); x <= fastTileIndex(nearby.right()); ++x) {
            for (int y = fastTileIndex(nearby.top()); y <= fastTileIndex(nearby.bottom()); ++y) {
                const auto bin = bins.constFind(packTileKey(x, y));
                if (bin == bins.cend()) continue;
                for (int index : bin->indices) {
                    const auto &cell = cells.at(index);
                    const auto conflict = check({cell.x, cell.y}, cell.type);
                    if (!conflict.isEmpty()) return conflict;
                }
            }
        }
    } else {
        for (auto *item : items(nearby, Qt::IntersectsItemBoundingRect)) {
            auto *cell = qgraphicsitem_cast<QCADCellItem *>(item);
            if (!cell || cell->zValue() != currentLayerIndex) continue;
            const auto conflict = check(cell->pos().toPoint(), cell->getCellType());
            if (!conflict.isEmpty()) return conflict;
        }
    }
    return {};
}

void QCADScene::placeTileAt(const QPointF &pos)
{
    const QRectF zone = clockZoneRectAt(pos);
    const QString conflict = tileConflict(zone);
    if (!conflict.isEmpty()) {
        emit tileRejected(conflict);
        return;
    }
    emit tileRequested(zone.center().toPoint(), phaseAtPosition(zone.center(), currentClockIndex));
}

bool QCADScene::coveredByTile(const QPointF &position) const
{
    if (!tileOverlay || exportRenderMode) return false;
    const auto center = clockCenterForPosition(position).toPoint();
    const auto i = tileOverlay->constFind({center.x(), center.y()});
    return i != tileOverlay->cend() && !i->logic.label.isEmpty();
}

// Read only the visible buckets, including the interactive layer exactly once.
// Expand the dirty area to whole 5 x 5 tiles for partial viewport repaints.
void QCADScene::visitTileCells(const QRectF &rect, const std::function<void(const FastCellRecord &)> &visit) const
{
    const QPointF half(kClockHalfSize, kClockHalfSize);
    const QRectF area(clockCenterForPosition(rect.topLeft()) - half, clockCenterForPosition(rect.bottomRight()) + half);
    if (!fastRenderEnabled) {
        for (auto *item : items(area, Qt::IntersectsItemBoundingRect)) {
            auto *cell = qgraphicsitem_cast<QCADCellItem *>(item);
            if (!cell || !area.contains(cell->pos())) continue;
            visit({qRound(cell->pos().x()), qRound(cell->pos().y()), int(simon::layer_index(*cell)), int(simon::timezone(*cell)),
                   cell->getCellType(), cell->IOName});
        }
        return;
    }
    for (int layer = 0; layer < fastCellsPerLayer.size(); ++layer) {
        if (!isFastLayerVisible(layer)) continue;
        const auto &bins = fastCellTilesPerLayer.at(layer);
        for (int x = fastTileIndex(area.left()); x <= fastTileIndex(area.right()); ++x)
            for (int y = fastTileIndex(area.top()); y <= fastTileIndex(area.bottom()); ++y) {
                const auto bin = bins.constFind(packTileKey(x, y));
                if (bin == bins.cend()) continue;
                for (int index : bin->indices) {
                    const auto &cell = fastCellsPerLayer.at(layer).at(index);
                    if (area.contains(cell.x, cell.y)) visit(cell);
                }
            }
    }
}

void QCADScene::mousePressEvent(QGraphicsSceneMouseEvent *event){

    if (event->button() == Qt::RightButton) {
        if (showClockPhaseMenu(event->scenePos(), event->screenPos())) {
            event->accept();
            return;
        }
        QGraphicsScene::mousePressEvent(event);
        return;
    }

    if (currentMode == EditMode::ClockScheme) {
        if (event->button() == Qt::LeftButton) {
            insertOrUpdateClockScheme(event->scenePos(), currentClockIndex);
            event->accept();
            return;
        }
    } else if(currentMode == EditMode::Insert && event->button() == Qt::LeftButton){

        if (!placementTile.isEmpty()) {
            placeTileAt(event->scenePos());
            event->accept();
            return;
        }
        const QPointF realPos = snapToGrid(event->scenePos());
        if (currentLayerIndex < 0 || !isFastLayerVisible(currentLayerIndex)
            || isFastCellOccupied(currentLayerIndex, realPos.x(), realPos.y())) {
            event->accept();
            return;
        }
        // Mapped layers already checked their occupancy index. For manual
        // cells one spatial query handles both conflicts and visible zones.
        QList<QGraphicsItem *> hits;
        if (!usesFastCells()) {
            hits = items(realPos, Qt::IntersectsItemBoundingRect);
            for (auto *item : std::as_const(hits)) {
                if (item->type() == QCADCellItem::Type && currentLayerIndex == item->zValue()) {
                    event->accept();
                    return;
                }
            }
        }

        const int phase = phaseAtPosition(realPos, currentClockIndex, usesFastCells() ? nullptr : &hits);
        QCADCellItem * cellItem = new QCADCellItem( realPos.x(), realPos.y(), currentLayerIndex, phase, myCellType);
        cellItem->setPos(simon::x(*cellItem), simon::y(*cellItem));     //在scene层添加

        emit cellItemInserted(cellItem);
        event->accept();
        return;

    } else if (currentMode == EditMode::Select && event->button() == Qt::LeftButton) {
        // Qt handles the drag itself, including an initially unselected cell.
        for (auto *item : items(event->scenePos()))
            if (item->type() == QCADCellItem::Type) item->setFlag(QGraphicsItem::ItemIsMovable);
        for (auto *item : selectedItems())
            if (item->type() == QCADCellItem::Type) item->setFlag(QGraphicsItem::ItemIsMovable);
    }
    QGraphicsScene::mousePressEvent(event);
}

void QCADScene::mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event)
{
    // At low zoom two adjacent sites can fall inside Qt's double-click radius.
    // The usual insertion checks also reject a second press on the same site.
    if (event->button() == Qt::LeftButton && currentMode == EditMode::Insert) {
        mousePressEvent(event);
        return;
    }
    QGraphicsScene::mouseDoubleClickEvent(event);
}

void QCADScene::mouseMoveEvent(QGraphicsSceneMouseEvent *event){

    QGraphicsScene::mouseMoveEvent(event);
}

qca_tile::Declarations QCADScene::matchingTiles(const QList<QGraphicsItem *> &cells,
                                                qca_tile::Declarations candidates) const
{
    if (candidates.isEmpty()) return {};
    QMap<qca_tile::Declarations::key_type, QVector<qca_tile::Site>> shapes;
    for (auto *item : cells) {
        const auto *cell = qgraphicsitem_cast<QCADCellItem *>(item);
        if (!cell) continue;
        // A drag has already moved the graphics items. Use model coordinates.
        const QPointF pos(simon::x(*cell), simon::y(*cell));
        const auto key = tileKey(qRound(cell->zValue()), pos);
        if (!candidates.contains(key)) continue;
        const auto delta = pos - QPointF(std::get<1>(key), std::get<2>(key));
        const QPoint offset = (delta / GRID_SIZE).toPoint();
        if (delta != QPointF(offset * GRID_SIZE)) {
            candidates.remove(key);
            continue;
        }
        shapes[key].append({offset, cell->getCellType()});
    }
    qca_tile::Declarations result;
    for (auto it = shapes.cbegin(); it != shapes.cend(); ++it) {
        const auto tile = candidates.constFind(it.key());
        if (tile != candidates.cend() && qca_tile::matches(*tile, it.value()))
            result.insert(it.key(), *tile);
    }
    return result;
}

void QCADScene::transferTiles(const qca_tile::Declarations &tiles, QPoint offset, int layerShift)
{
    // A free set of destination sites may still share its zone with unrelated cells.
    for (auto it = tiles.cbegin(); it != tiles.cend(); ++it) {
        const auto &[layer, x, y] = it.key();
        const int targetLayer = layer + layerShift;
        const QPoint center = QPoint(x, y) + offset;
        QVector<qca_tile::Site> sites;
        visitTileCells(QRectF(center, QSizeF(1, 1)), [&](const FastCellRecord &cell) {
            if (cell.layer == targetLayer)
                sites.append({(QPoint(cell.x, cell.y) - center) / GRID_SIZE, cell.type});
        });
        if (qca_tile::matches(it.value(), sites))
            declaredTiles.insert({targetLayer, center.x(), center.y()}, it.value());
    }
}

void QCADScene::mouseReleaseEvent(QGraphicsSceneMouseEvent *event)
{
    if (currentMode != EditMode::Select || event->button() != Qt::LeftButton) {
        QGraphicsScene::mouseReleaseEvent(event);
        return;
    }

    // Qt has already moved the graphics items. The model still contains the
    // original coordinates, so a selection click never snaps or rephases a cell.
    struct Move {
        QCADCellItem *cell;
        QPointF origin;
        QPointF target;
    };
    QVector<Move> moves;
    QSet<QGraphicsItem *> dragged;
    for (auto *item : selectedItems()) {
        auto *cell = qgraphicsitem_cast<QCADCellItem *>(item);
        if (!cell) continue;
        const QPointF origin(simon::x(*cell), simon::y(*cell));
        const QPointF delta = item->pos() - origin;
        if (delta.isNull()) continue;
        const QPointF offset = snapToGrid(delta);
        if (offset.isNull()) {
            item->setPos(origin);
            continue;
        }
        moves.append({cell, origin, origin + offset});
        dragged.insert(item);
    }

    // Validate the entire group before changing any records. A destination
    // vacated by another member of this drag is available.
    bool conflict = std::any_of(moves.cbegin(), moves.cend(), [&](const Move &move) {
        for (auto *other : items(move.target)) {
            if (other->type() == QCADCellItem::Type && other->zValue() == move.cell->zValue()
                && !dragged.contains(other)) return true;
        }
        return false;
    });

    qca_tile::Declarations movedTiles;
    QPoint shift;
    if (!conflict && !moves.isEmpty() && !declaredTiles.isEmpty()) {
        shift = (moves.first().target - moves.first().origin).toPoint();
        if (!(shift.x() % CLOCK_SCHEME_SIZE_5) && !(shift.y() % CLOCK_SCHEME_SIZE_5) &&
            std::all_of(moves.cbegin(), moves.cend(), [&](const Move &move) {
                return move.target - move.origin == QPointF(shift);
            }))
            movedTiles = matchingTiles(dragged.values(), declaredTiles);
        // A whole tile reserves its empty sites as well. Ignore other
        // members of this drag, including cells vacating a destination.
        for (auto it = movedTiles.cbegin(); !conflict && it != movedTiles.cend(); ++it) {
            const auto &[layer, x, y] = it.key();
            const auto zone = clockRectForPosition(x + shift.x(), y + shift.y());
            for (auto *other : items(zone, Qt::IntersectsItemBoundingRect)) {
                if (other->type() == QCADCellItem::Type && other->zValue() == layer &&
                    zone.contains(other->pos()) && !dragged.contains(other)) {
                    conflict = true;
                    break;
                }
            }
        }
    }
    bool fastMoved = false;
    for (const Move &move : std::as_const(moves)) {
        auto *cell = move.cell;
        if (conflict) {
            cell->setPos(move.origin);
            continue;
        }
        forgetTileAt(qRound(cell->zValue()), move.origin);
        forgetTileAt(qRound(cell->zValue()), move.target);
        cell->setPos(move.target);
        simon::x(*cell) = move.target.x();
        simon::y(*cell) = move.target.y();
        const QVariant layer = cell->data(FastLayerRole);
        if (layer.isValid()) {
            auto &record = fastCellsPerLayer[layer.toInt()][cell->data(FastIndexRole).toInt()];
            record.x = qRound(move.target.x());
            record.y = qRound(move.target.y());
            fastMoved = true;
        }
        setCellPhase(cell, phaseAtPosition(move.target, simon::timezone(*cell)));
    }
    if (fastMoved) {
        // Only the active layer has editable proxies. Keep them alive through
        // mouse release, and rebuild its index once for the whole drag.
        const int layer = interactiveFastLayerIndex;
        rebuildFastLayerIndex(layer);
        updateFastBounds();
        for (const auto &move : std::as_const(moves)) {
            update(cellZoneRect(qRound(move.origin.x()), qRound(move.origin.y())));
            update(cellZoneRect(qRound(move.target.x()), qRound(move.target.y())));
        }
    }
    if (!conflict) transferTiles(movedTiles, shift);
    QGraphicsScene::mouseReleaseEvent(event);
    if (!moves.isEmpty() && !conflict) commitEdit();
}

quint64 QCADScene::packTileKey(int x, int y)
{
    return packSceneKey(x, y);
}

QColor QCADScene::colorForPhase(int phase) const
{
    return qca_palette::cell(phase);
}

void QCADScene::drawFastClockRecords(QPainter *painter, const QRectF &rect)
{
    const qreal lod = exportRenderMode
        ? qMax<qreal>(1.0, QStyleOptionGraphicsItem::levelOfDetailFromTransform(painter->worldTransform()))
        : QStyleOptionGraphicsItem::levelOfDetailFromTransform(painter->worldTransform());
    if (fastRenderEnabled && lod < kFastRenderAggregateLod) {
        painter->save();
        painter->setPen(Qt::NoPen);
        const int minTileX = static_cast<int>(std::floor(rect.left() / kFastRenderTileSize));
        const int maxTileX = static_cast<int>(std::floor(rect.right() / kFastRenderTileSize));
        const int minTileY = static_cast<int>(std::floor(rect.top() / kFastRenderTileSize));
        const int maxTileY = static_cast<int>(std::floor(rect.bottom() / kFastRenderTileSize));

        for (int tileX = minTileX; tileX <= maxTileX; ++tileX) {
            for (int tileY = minTileY; tileY <= maxTileY; ++tileY) {
                const auto it = fastClockTiles.constFind(packTileKey(tileX, tileY));
                if (it == fastClockTiles.constEnd() || it.value().isEmpty()) {
                    continue;
                }
                QColor color(128, 128, 128);
                color.setAlpha(qBound(18, 24 + it.value().size() / 6, 90));
                painter->setBrush(color);
                painter->drawRect(tileRectForIndex(tileX, tileY).intersected(rect));
            }
        }
        painter->restore();
        return;
    }

    const QPen hdClockPen(QColor(120, 120, 120, highQualityMode ? 96 : 48),
                          highQualityMode ? 0.8 : 0.4);
    painter->setPen(highQualityMode ? hdClockPen : Qt::NoPen);

    // Partial repaints can intersect a zone whose center is in the next tile.
    const int minTileX = fastTileIndex(rect.left() - kClockHalfSize);
    const int maxTileX = fastTileIndex(rect.right() + kClockHalfSize);
    const int minTileY = fastTileIndex(rect.top() - kClockHalfSize);
    const int maxTileY = fastTileIndex(rect.bottom() + kClockHalfSize);

    for (int tileX = minTileX; tileX <= maxTileX; ++tileX) {
        for (int tileY = minTileY; tileY <= maxTileY; ++tileY) {
            const auto it = fastClockTiles.constFind(packTileKey(tileX, tileY));
            if (it == fastClockTiles.constEnd()) {
                continue;
            }
            for (int index : it.value()) {
                const ClockRegionRecord &clock = fastClocks.at(index);
                const QRectF clockRect = clockRectForPosition(clock.x, clock.y);
                if (!rect.intersects(clockRect)) {
                    continue;
                }

                if (clock.phase < 0) {
                    painter->save();
                    painter->setPen(QPen(QColor(80, 80, 80, 150), 1, Qt::DashLine));
                    painter->setBrush(Qt::NoBrush);
                    painter->drawRect(clockRect);
                    painter->drawLine(clockRect.topLeft(), clockRect.bottomRight());
                    painter->restore();
                    continue;
                }
                const QColor &color = qca_palette::zone(clock.phase);
                if (!highQualityMode) {
                    painter->fillRect(clockRect, color);
                } else {
                    painter->setBrush(color);
                    painter->drawRect(clockRect);
                }
            }
        }
    }
}

void QCADScene::drawFastCellRecords(QPainter *painter, const QRectF &rect)
{
    // Most mapped views contain only opaque, recognized gates. In that case
    // the view already has everything it needs and no cell scan is necessary.
    if (!exportRenderMode && tileOverlay &&
        std::all_of(tileOverlay->cbegin(), tileOverlay->cend(),
                    [](const TileGlyph &glyph) { return !glyph.logic.label.isEmpty(); }))
        return;
    const qreal lod = exportRenderMode
        ? qMax<qreal>(1.0, QStyleOptionGraphicsItem::levelOfDetailFromTransform(painter->worldTransform()))
        : QStyleOptionGraphicsItem::levelOfDetailFromTransform(painter->worldTransform());
    // A narrow exposed strip during pan can clip a cell in the adjacent bin.
    const qreal margin = lod < kRouteOverviewLod ? 0 : qMax(GRID_SIZE / 2., .5 / lod);
    const int minTileX = fastTileIndex(rect.left() - margin);
    const int maxTileX = fastTileIndex(rect.right() + margin);
    const int minTileY = fastTileIndex(rect.top() - margin);
    const int maxTileY = fastTileIndex(rect.bottom() + margin);

    if (lod < kFastRenderAggregateLod) {
        painter->save();
        painter->setPen(Qt::NoPen);
        const bool showRoutes = lod >= kRouteOverviewLod;
        if (showRoutes) painter->setRenderHint(QPainter::Antialiasing, false);
        for (int layer = 0; layer < fastCellsPerLayer.size(); ++layer) {
            if (!isFastLayerVisible(layer)) {
                continue;
            }
            if (showRoutes) {
                // At fit-to-window scale, draw occupied sites in batches. A cosmetic
                // pen keeps a wire continuous even when a cell is below one pixel.
                static const QColor colors[] = {QColor("#196481"), QColor("#df8022"), QColor("#7548b7")};
                const int width = GRID_SIZE * lod <= 1.0 ? 0 : GRID_SIZE;
                painter->setPen(QPen(colors[qMin(layer, 2)], width, Qt::SolidLine, Qt::SquareCap));
            }
            const auto &tileMap = fastCellTilesPerLayer.at(layer);
            for (int tileX = minTileX; tileX <= maxTileX; ++tileX) {
                for (int tileY = minTileY; tileY <= maxTileY; ++tileY) {
                    const auto it = tileMap.constFind(packTileKey(tileX, tileY));
                    if (it == tileMap.constEnd()) {
                        continue;
                    }
                    if (showRoutes) {
                        const auto &points = it->points;
                        painter->drawPoints(points.constData(), points.size());
                    } else {
                        painter->setBrush(densityColorForLayer(layer, it->indices.size()));
                        painter->drawRect(tileRectForIndex(tileX, tileY).intersected(rect));
                    }
                }
            }
        }
        painter->restore();
        return;
    }

    QPen pen(Qt::black);
    pen.setWidthF(highQualityMode ? 1.0 : 0.8);
    painter->setPen(pen);

    // Many thousands of identical dots may be visible. Rasterize at most
    // four ordinary glyphs for this paint, at the actual device resolution.
    // Keep labels, special cells, vector exports and precise views on their
    // native path. No cache survives a zoom, a layer edit or a DPI change.
    const QTransform device = painter->deviceTransform();
    const qreal scale = device.m11();
    const bool raster = !exportRenderMode && !highQualityMode
        && device.type() <= QTransform::TxScale && qFuzzyCompare(scale, device.m22())
        && scale > 0 && painter->paintEngine()->type() == QPaintEngine::Raster;
    const bool reuseDots = raster && lod >= 0.65 && scale <= 4;
    QImage dots[4];
    const int radius = reuseDots ? int(std::ceil(scale * GRID_SIZE / 2)) : 0;
    const qreal half = reuseDots ? radius / scale : 0;
    const auto drawDots = [&](const FastCellRecord &cell) {
        QImage &image = dots[cell.phase];
        if (image.isNull()) {
            image = QImage(2 * radius, 2 * radius, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter glyph(&image);
            glyph.setRenderHint(QPainter::Antialiasing);
            glyph.setPen(pen);
            glyph.translate(radius, radius);
            glyph.scale(scale, scale);
            FastCellRecord origin;
            origin.phase = cell.phase;
            drawFastCell(&glyph, origin, lod);
        }
        painter->drawImage(QRectF(cell.x - half, cell.y - half, 2 * half, 2 * half), image);
    };
    // Below dot resolution the ordinary bodies within a layer are disjoint.
    // Limit staging memory even when an overview covers the whole design.
    const bool batch = raster && lod < 0.45;
    QVector<QRectF> bodies[4];
    const auto flush = [&](int phase) {
        auto &group = bodies[phase];
        if (group.isEmpty()) return;
        painter->setBrush(qca_palette::cell(phase));
        painter->drawRects(group.constData(), group.size());
        group.clear();
    };

    for (int layer = 0; layer < fastCellsPerLayer.size(); ++layer) {
        if (!isFastLayerVisible(layer)) {
            continue;
        }
        if (layer == interactiveFastLayerIndex && !interactiveFastLayerItems.isEmpty()) {
            continue;
        }
        const auto &tileMap = fastCellTilesPerLayer.at(layer);
        const auto &cells = fastCellsPerLayer.at(layer);
        for (int tileX = minTileX; tileX <= maxTileX; ++tileX) {
            for (int tileY = minTileY; tileY <= maxTileY; ++tileY) {
                const auto it = tileMap.constFind(packTileKey(tileX, tileY));
                if (it == tileMap.constEnd()) {
                    continue;
                }
                for (int index : it->indices) {
                    const FastCellRecord &cell = cells[index];
                    if (!rect.intersects(cellRect(cell)) ||
                        (tileOverlay && coveredByTile(QPoint(cell.x, cell.y)))) {
                        continue;
                    }
                    if (!cell.details && cell.type == CellType::NormalCell && cell.name.isEmpty()
                        && cell.phase >= 0 && cell.phase < 4) {
                        if (batch) {
                            auto &group = bodies[cell.phase];
                            group.append(QRectF(cell.x - kCellHalfSize, cell.y - kCellHalfSize,
                                                2 * kCellHalfSize, 2 * kCellHalfSize));
                            if (group.size() == 1024) flush(cell.phase);
                            continue;
                        }
                        if (reuseDots) {
                            drawDots(cell);
                            continue;
                        }
                    }
                    drawFastCell(painter, cell, lod);
                }
            }
        }
        if (batch) {
            for (int phase = 0; phase < 4; ++phase) flush(phase);
        }
    }
}

void QCADScene::drawFastCell(QPainter *painter, const FastCellRecord &cell, qreal lod)
{
    const qreal detailLod = highQualityMode ? qMax(lod, 0.75) : lod;
    const auto *model = cell.details ? cell.details->importedCell.get() : nullptr;
    const auto center = cell.center();
    const auto w = model ? model->width : 2 * kCellHalfSize;
    const auto h = model ? model->height : 2 * kCellHalfSize;
    const QRectF body(center.x() - w / 2, center.y() - h / 2, w, h);
    const bool fixed = fixedTileCell(cell.type);
    if (fixed) {
        QCADCellItem::drawFixedCell(painter, body, cell.type, model);
    } else {
        static const QColor input(INPUT_COLOR), output(OUTPUT_COLOR);
        const QColor color = cell.type == CellType::InputCell ? input
                           : cell.type == CellType::OutputCell ? output
                           : colorForPhase(cell.phase);
        painter->setBrush(color);
        painter->drawRect(body);
    }

    if (detailLod < 0.45) {
        return;
    }

    if (cell.type == CellType::VerticalCell) {
        painter->drawEllipse(body);
    } else if (!fixed) {
        static constexpr auto defaults = simon::default_dot_offsets();
        const auto &dots = model ? model->dots : defaults;
        const auto position = [&](const auto &dot) { return center + QPointF(dot.x, dot.y); };
        if (cell.type == CellType::CrossoverCell) {
            painter->drawLine(position(dots[0]), position(dots[2]));
            painter->drawLine(position(dots[1]), position(dots[3]));
        } else if (detailLod >= 0.65) {
            for (const auto &dot : dots)
                painter->drawEllipse(position(dot), dot.diameter / 2, dot.diameter / 2);
        }
    }

    if (!cell.name.isEmpty() && detailLod >= kCellLabelMinLod && !coveredByTile(center)) {
        painter->save();
        QFont font = painter->font();
        font.setPointSize(kCellLabelPointSize);
        painter->setFont(font);
        painter->setPen(QPen(Qt::black));
        const QFontMetricsF metrics(font);
        if (!exportRenderMode) {
            // Fast layers have no text items to test for collisions. Keep each
            // label in its own row and stop before the next occupied grid site.
            qreal scale = qMin(cellLabelScale(lod), GRID_SIZE / metrics.height());
            const qreal width = qMax<qreal>(1.0, metrics.horizontalAdvance(cell.name));
            const auto &occupied = fastCellOccupancyPerLayer[cell.layer];
            for (int dx = GRID_SIZE; dx < kCellLabelOffsetX + width * scale + kCellHalfSize; dx += GRID_SIZE) {
                if (occupied.contains(packSceneKey(cell.x + dx, cell.y))) {
                    scale = qMin(scale, (dx - kCellHalfSize - kCellLabelOffsetX) / width);
                    break;
                }
            }
            const QPointF anchor(center.x() + kCellLabelOffsetX, center.y());
            painter->translate(anchor);
            painter->scale(qMax<qreal>(1, scale), qMax<qreal>(1, scale));
            painter->translate(-anchor);
        }
        const QRectF labelRect(center.x() + kCellLabelOffsetX,
                               center.y() + kCellLabelOffsetY,
                               qMax<qreal>(80.0, metrics.horizontalAdvance(cell.name) + 4.0),
                               metrics.height() + 4.0);
        painter->drawText(labelRect, Qt::AlignLeft | Qt::AlignTop, cell.name);
        painter->restore();
    }
}

bool QCADScene::shouldUseInteractiveFastLayer() const
{
    const bool layerIsAvailable = currentLayerIndex >= 0
        && currentLayerIndex < fastCellsPerLayer.size()
        && isFastLayerVisible(currentLayerIndex);
    if (!fastRenderEnabled || currentMode == EditMode::DragScene || !layerIsAvailable) {
        return false;
    }

    const qulonglong interactiveLimit = environmentLimit(
        "IFCN_FAST_INTERACTIVE_LAYER_CELL_LIMIT",
        kDefaultInteractiveFastLayerCellLimit
    );
    if (exceedsLimit(fastCellsPerLayer[currentLayerIndex].size(), interactiveLimit)) {
        return false;
    }

    return fastRenderEnabled
        && currentMode != EditMode::DragScene
        && layerIsAvailable;
}

void QCADScene::clearFastClockOverlay()
{
    for (QGraphicsItem *item : fastClockOverlayItems) {
        if (item != nullptr) {
            removeItem(item);
            delete item;
        }
    }
    fastClockOverlayItems.clear();
}

void QCADScene::rebuildFastClockOverlay()
{
    clearFastClockOverlay();
    if (!clockGridVisible || !fastRenderEnabled) {
        return;
    }

    const qulonglong overlayLimit = environmentLimit(
        "IFCN_FAST_CLOCK_OVERLAY_ITEM_LIMIT",
        kDefaultFastClockOverlayItemLimit
    );
    if (exceedsLimit(fastClocks.size(), overlayLimit)) {
        update(fastBounds);
        return;
    }

    fastClockOverlayItems.reserve(fastClocks.size());
    for (const auto &clock : std::as_const(fastClocks)) {
        auto *item = new QCADClockScheme(clock.phase);
        item->setPos(clock.x, clock.y);
        item->setZValue(-1);
        item->setVisible(true);
        item->setData(FastClockRole, true);
        item->setData(FastIndexRole, fastClockOverlayItems.size());
        addItem(item);
        fastClockOverlayItems.push_back(item);
    }
}

void QCADScene::clearInteractiveFastLayer()
{
    // Let Qt remove each item during destruction. Its BSP index then purges
    // the item and child labels by identity, even if a label's effect changed
    // the indexed bounds since the last paint.
    qDeleteAll(interactiveFastLayerItems);
    interactiveFastLayerItems.clear();
    interactiveFastLayerIndex = -1;
}

void QCADScene::appendInteractiveFastCell(QCADCellItem *item)
{
    item->setPos(simon::x(*item), simon::y(*item));
    item->setZValue(interactiveFastLayerIndex);
    item->setData(FastLayerRole, interactiveFastLayerIndex);
    item->setData(FastIndexRole, interactiveFastLayerItems.size());
    addItem(item);
    interactiveFastLayerItems.push_back(item);
}

void QCADScene::rebuildInteractiveFastLayer()
{
    clearInteractiveFastLayer();
    if (!shouldUseInteractiveFastLayer()) {
        return;
    }

    interactiveFastLayerIndex = currentLayerIndex;
    const auto &cells = fastCellsPerLayer.at(interactiveFastLayerIndex);
    interactiveFastLayerItems.reserve(cells.size());

    for (const auto &cell : cells)
        appendInteractiveFastCell(cell.createItem());
}
