#include "QCADView.h"
#include "QCADScene.h"
#include "mapping/GateLevelMapping.h"

#include <QPainter>
#include <QPaintEvent>
#include <QScopedValueRollback>
#include <algorithm>
#include <cmath>

namespace {
using namespace qca_tile;
using Key = QPair<int, int>;
using Cell = QCADScene::FastCellRecord;
constexpr int pitch = CLOCK_SCHEME_SIZE_5;
constexpr int half = pitch / 2;

Key centerFor(const Cell &cell)
{
    const auto center = [](int n) {
        return int(std::floor((n + GRID_SIZE / 2.) / pitch)) * pitch + (pitch - GRID_SIZE) / 2;
    };
    return {center(cell.x), center(cell.y)};
}

// Layer, type and local cell index. Comparing sorted lists detects edits and
// prevents a hidden crossing layer from reappearing in the overview.
int cellCode(const Cell &cell, Key center)
{
    const int x = (cell.x - center.first) / GRID_SIZE + 2;
    const int y = (cell.y - center.second) / GRID_SIZE + 2;
    return (cell.layer * 8 + int(cell.type)) * 25 + y * 5 + x;
}

struct Block {
    QVector<Site> sites;
    QVector<int> footprint;
    int layer = -1;
    int phase = -1;
    bool keepCells = false;
    int pins = 0;
    QString name;
};

QString routeLabel(const Logic &logic)
{
    if (logic.fanIn == 1 && logic.fanOut > 1) return "FANOUT";
    if (logic.fanIn != 1 || logic.fanOut != 1) return {};
    const int mask = logic.inputs | logic.outputs;
    return mask == (West | East) || mask == (North | South) ? "WIRE" : "TURN";
}

void paintBlock(QPainter &p, const QRectF &box, const Logic &logic, int phase, const QString &name)
{
    const qreal side = box.width();
    const QPointF mid = box.center();
    const QColor paper("#f8fafd"), input("#1479b8"), output("#c36617");
    static const QColor phases[] = {QColor("#187c76"), QColor("#3261b6"), QColor("#8958bc"), QColor("#c77227")};
    p.setRenderHint(QPainter::Antialiasing, false);
    p.fillRect(box, Qt::white);
    p.setPen(QPen(QColor("#b2c6d8"), 1));
    p.setBrush(paper);
    p.drawRect(box.adjusted(1.5, 1.5, -1.5, -1.5));
    if (phase >= 0 && phase < 4)
        p.fillRect(QRectF(box.left() + 2, box.top() + 2, side * .15, 2), phases[phase]);
    const qreal mark = qBound(3., side * .052, 5.);
    p.setRenderHint(QPainter::Antialiasing);
    for (const auto dir : {QPoint(-1, 0), QPoint(1, 0), QPoint(0, -1), QPoint(0, 1)}) {
        const int port = qca_tile::side(dir);
        if (!((logic.inputs | logic.outputs | logic.undirected) & port)) continue;
        const QPointF arm(dir), tangent(-dir.y(), dir.x());
        const auto edge = mid + arm * (side / 2);
        p.setPen(QPen(QColor("#90abc2"), qBound(1.3, side * .027, 2.5)));
        p.drawLine(mid, edge);
        if (logic.undirected & port) continue;
        const bool in = logic.inputs & port;
        const auto point = edge - arm * (mark + 1.5);
        const auto forward = arm * (in ? -mark : mark);
        const QPointF triangle[] = {point + forward, point - forward * .75 + tangent * mark,
                                    point - forward * .75 - tangent * mark};
        p.setPen(Qt::NoPen);
        p.setBrush(in ? input : output);
        p.drawPolygon(triangle, 3);
    }
    QFont font = p.font();
    font.setBold(true);
    font.setPixelSize(qBound(8, qRound(side * .158), 15));
    const qreal available = side - 4 * mark - 7;
    const bool terminal = logic.label == "IN" || logic.label == "OUT";
    auto label = logic.label;
    if (label == "FANOUT" && QFontMetricsF(font).horizontalAdvance(label) > available)
        label = QString("FO%1").arg(logic.fanOut);
    while (font.pixelSize() > 7 && QFontMetricsF(font).horizontalAdvance(label) > available)
        font.setPixelSize(font.pixelSize() - 1);
    p.setFont(font);
    const QFontMetricsF mainFont(font);
    QFont sub = font;
    sub.setPixelSize(qBound(9, qRound(side * .137), 12));
    sub.setWeight(QFont::DemiBold);
    const QFontMetricsF subFont(sub);
    QString detail;
    if (side >= 58 && !name.isEmpty())
        detail = subFont.elidedText(name, Qt::ElideRight, available);
    else if (side >= 58 && (logic.fanIn > 1 || logic.fanOut > 1) && label != "CROSS")
        detail = QStringLiteral("%1 → %2").arg(logic.fanIn).arg(logic.fanOut);
    const qreal h = mainFont.height();
    const qreal subHeight = detail.isEmpty() ? 0 : subFont.height();
    const auto w = qMax(mainFont.horizontalAdvance(label), subFont.horizontalAdvance(detail)) + 5;
    QRectF text(0, 0, w, h + subHeight + 2);
    text.moveCenter(mid);
    p.fillRect(text, paper);
    p.setPen(terminal ? (label == "IN" ? input : output) : QColor("#24476b"));
    p.drawText(QRectF(text.x(), text.y() + 1, w, h), Qt::AlignCenter, label);
    if (!detail.isEmpty()) {
        p.setFont(sub);
        p.setPen(name.isEmpty() ? QColor("#456786") : terminal && label == "IN" ? input : output);
        p.drawText(QRectF(text.x(), text.y() + 1 + h, w, subHeight), Qt::AlignCenter, detail);
    }
}
} // namespace

void QCADView::setTileDesignActive(bool active)
{
    if (active == tileDesignActive) return;
    tileDesignActive = active;
    viewport()->update();
}

bool QCADView::tileOverviewVisible() const
{
    const qreal side = pitch * std::abs(transform().m11());
    return tileDesignActive && side >= 42 && side < 110;
}

void QCADView::setTileMapping(const GateLevelMapping &mapping)
{
    mappedTiles.clear();
    auto *canvas = qobject_cast<QCADScene *>(scene());
    if (!canvas || !canvas->usesFastCells()) return;
    // A route can share several tiles with another sink of the same net.
    // Count distinct physical arms. Independent nets in a tile are crossings.
    QHash<Key, int> drivers;
    for (auto route = mapping.routes.cbegin(); route != mapping.routes.cend(); ++route) {
        const auto &path = route.value();
        const int source = route.key().first;
        for (int i = 0; i < path.size(); ++i) {
            // GateLevelMapping leaves two clock zones before the first cell.
            constexpr int origin = 2 * pitch + (pitch - GRID_SIZE) / 2;
            const auto c = path[i] * pitch + QPoint(origin, origin);
            const Key key{c.x(), c.y()};
            auto &logic = mappedTiles[key].logic;
            if (i) logic.inputs |= side(path[i - 1] - path[i]);
            if (i + 1 < path.size()) logic.outputs |= side(path[i + 1] - path[i]);
            if (!i || i == path.size() - 1) {
                const int node = !i ? source : route.key().second;
                logic.label = mapping.nodes.value(node).type.toUpper();
                if (logic.label == "INPUT") logic.label = "IN";
                if (logic.label == "OUTPUT") logic.label = "OUT";
                if (logic.label == "NOT") logic.label = "INV";
            } else if (drivers.value(key, source) != source) {
                logic.label = "CROSS";
            } else {
                drivers.insert(key, source);
            }
        }
    }
    for (const auto &layer : canvas->fastCellsByLayer())
        for (const auto &cell : layer) {
            const auto key = centerFor(cell);
            auto it = mappedTiles.find(key);
            if (it != mappedTiles.end()) it->footprint.append(cellCode(cell, key));
        }
    for (auto &tile : mappedTiles) {
        std::sort(tile.footprint.begin(), tile.footprint.end());
        auto &logic = tile.logic;
        logic.fanIn = qPopulationCount(unsigned(logic.inputs));
        logic.fanOut = qPopulationCount(unsigned(logic.outputs));
        // A logical fork can travel along a common stem before it splits.
        // Draw the split where its distinct physical arms actually start.
        if (logic.label.isEmpty() || logic.label == "WIRE" || logic.label == "FANOUT")
            logic.label = routeLabel(logic);
    }
    viewport()->update();
}

void QCADView::paintWithTiles(QPaintEvent *event, QCADScene *canvas)
{
    // Include the neighboring pins whose text can extend into the dirty area.
    const auto rect = mapToScene(event->rect()).boundingRect().adjusted(-pitch, -pitch, pitch, pitch);
    QHash<Key, Block> visible;
    canvas->visitTileCells(rect, [&](const Cell &cell) {
        const auto center = centerFor(cell);
        auto &block = visible[center];
        if (cell.x % GRID_SIZE || cell.y % GRID_SIZE) block.keepCells = true;
        if (block.sites.isEmpty()) {
            block.layer = cell.layer;
            block.phase = cell.phase;
        }
        if (cell.layer != block.layer) block.layer = -1;
        if (cell.phase != block.phase) block.phase = -1;
        if (cell.type == CellType::InputCell || cell.type == CellType::OutputCell) {
            if (++block.pins == 1) block.name = cell.name;
            else block.name.clear();
        }
        block.sites.append({QPoint(cell.x - center.first, cell.y - center.second) / GRID_SIZE, cell.type});
        if (!mappedTiles.isEmpty()) block.footprint.append(cellCode(cell, center));
    });
    // A selected cell must remain visible and draggable at any scale.
    for (const auto *item : canvas->selectedItems()) {
        const auto center = canvas->clockZoneRectAt(item->scenePos()).center().toPoint();
        auto it = visible.find({center.x(), center.y()});
        if (it != visible.end()) it->keepCells = true;
    }
    QCADScene::TileOverlay overlay;
    overlay.reserve(visible.size());
    for (auto it = visible.begin(); it != visible.end(); ++it) {
        auto &block = it.value();
        const auto center = it.key();
        auto &glyph = overlay[center];
        if (block.keepCells) continue;
        glyph.name = block.name;
        glyph.phase = block.phase;
        auto &logic = glyph.logic;
        const auto decl = canvas->declaredTiles.constFind({block.layer, center.first, center.second});
        const auto mapped = mappedTiles.constFind(center);
        if (decl != canvas->declaredTiles.cend() && matches(*decl, block.sites)) {
            logic = describe(*decl);
        } else if (mapped != mappedTiles.cend()) {
            std::sort(block.footprint.begin(), block.footprint.end());
            if (block.footprint == mapped->footprint) logic = mapped->logic;
        } else if (block.layer >= 0 && block.phase >= 0) {
            logic = recognize(block.sites);
        }
    }
    QScopedValueRollback<const QCADScene::TileOverlay *> scope(canvas->tileOverlay, &overlay);
    QGraphicsView::paintEvent(event);
}

void QCADView::drawTileOverview(QPainter *painter, const QCADScene *canvas, const QRectF &rect) const
{
    painter->save();
    const auto transform = painter->worldTransform();
    painter->resetTransform();
    // Keep the clock pattern visible, with lower contrast on unoccupied tiles.
    const bool fade = canvas->isClockGridVisible();
    const auto first = canvas->clockZoneRectAt(rect.topLeft()).center().toPoint();
    const auto last = canvas->clockZoneRectAt(rect.bottomRight()).center().toPoint();
    for (int x = first.x(); x <= last.x(); x += pitch) {
        for (int y = first.y(); y <= last.y(); y += pitch) {
            const auto it = canvas->tileOverlay->constFind({x, y});
            const auto box = transform.mapRect(QRectF(x - half, y - half, pitch, pitch));
            if (it == canvas->tileOverlay->cend()) {
                if (fade) painter->fillRect(box, QColor(255, 255, 255, 219));
            } else if (!it->logic.label.isEmpty()) {
                paintBlock(*painter, box, it->logic, it->phase, it->name);
            }
        }
    }
    painter->restore();
}

void QCADScene::drawTilePreview(QPainter *painter, const QRectF &zone)
{
    const bool blocked = !tileConflict(zone).isEmpty();
    const QColor color(blocked ? "#cf3030" : "#007acc");
    painter->save();
    painter->setBrush(QColor(color.red(), color.green(), color.blue(), blocked ? 25 : 14));
    QPen outline(color, 2, blocked ? Qt::DashLine : Qt::SolidLine);
    outline.setCosmetic(true);
    painter->setPen(outline);
    painter->drawRect(zone);
    if (!blocked && tileOverlay) {
        const auto box = painter->worldTransform().mapRect(zone);
        painter->resetTransform();
        painter->setOpacity(.76);
        paintBlock(*painter, box, describe(previewTile), phaseAtPosition(zone.center(), currentClockIndex), {});
        painter->setPen(outline);
        painter->setBrush(Qt::NoBrush);
        painter->drawRect(box);
    } else if (!blocked) {
        const auto center = zone.center().toPoint();
        const int phase = phaseAtPosition(center, currentClockIndex);
        const auto lod = QStyleOptionGraphicsItem::levelOfDetailFromTransform(painter->worldTransform());
        painter->setOpacity(0.72);
        painter->setPen(QPen(Qt::black, 1));
        for (const auto &site : placementTile) {
            const auto pos = center + site.offset * GRID_SIZE;
            drawFastCell(painter, {pos.x(), pos.y(), currentLayerIndex, phase, site.type, {}}, lod);
        }
    }
    painter->restore();
}
