#include "QCADView.h"
#include "QCADScene.h"
#include "mapping/GateLevelMapping.h"
#include "ui/widgets/PreviewSelector.h"

#include <QPainter>
#include <QPaintEvent>
#include <QScopedValueRollback>
#include <QVarLengthArray>
#include <algorithm>
#include <cmath>

namespace {
using namespace qca_tile;
using Key = QPair<int, int>;
using Cell = QCADScene::FastCellRecord;
constexpr int pitch = CLOCK_SCHEME_SIZE_5;
constexpr int half = pitch / 2;
constexpr qreal labelThreshold = 42;
constexpr qreal laneOffset = .12;
constexpr int typesPerLayer = 8;
constexpr int sitesPerTile = 25;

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
    return (cell.layer * typesPerLayer + int(cell.type)) * sitesPerTile + y * 5 + x;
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

// The mapper may put two routes in one clock zone without either passing
// over the other. A vertical stack is one wire changing layers.
void resolveTracks(Logic &logic, const QVector<int> &footprint)
{
    quint32 main = 0, bridge = 0;
    for (int code : footprint) {
        const quint32 site = 1u << (code % sitesPerTile);
        const int layer = code / sitesPerTile / typesPerLayer;
        const auto type = CellType(code / sitesPerTile % typesPerLayer);
        if (type == CellType::CrossoverCell) bridge |= site;
        else if (layer == 0 && type != CellType::VerticalCell) main |= site;
        logic.trackSites |= site;
    }
    if (main & bridge) {
        logic.label = "CROSS";
        logic.trackSites = 0;
    }
}

// Draw the projected cell runs, leaving room at the edges for the same
// direction markers as ordinary gates. Do not join both runs at the center.
QPainterPath trackPath(const Logic &logic, const QRectF &box)
{
    const qreal step = box.width() * laneOffset;
    const auto occupied = [&](QPoint p) { return logic.trackSites & (1u << (5 * p.y() + p.x())); };
    // Center the two physical lanes on their shared edge. A single
    // port uses the site nearest the middle of its edge.
    struct Lead { QPoint site, dir, lane; };
    QVarLengthArray<Lead, 4> leads;
    QPointF center(2, 2);
    for (const auto dir : {QPoint(-1, 0), QPoint(1, 0), QPoint(0, -1), QPoint(0, 1)}) {
        const int port = side(dir);
        if (!((logic.inputs | logic.outputs) & port)) continue;
        const QPoint tangent(-dir.y(), dir.x());
        const QPoint boundary = QPoint(2, 2) + dir * 2;
        int low = 3, high = -3, nearest = 3;
        for (int offset = -2; offset <= 2; ++offset) {
            if (!occupied(boundary + tangent * offset)) continue;
            low = qMin(low, offset);
            high = qMax(high, offset);
            if (std::abs(offset) < std::abs(nearest)) nearest = offset;
        }
        if (low > high) continue;
        if ((logic.parallel & port) && low != high) {
            const auto middle = boundary + QPointF(tangent) * ((low + high) / 2.);
            if (dir.x()) center.setY(middle.y());
            else center.setX(middle.x());
            leads.append({boundary + tangent * low, dir, -tangent});
            leads.append({boundary + tangent * high, dir, tangent});
        } else {
            leads.append({boundary + tangent * nearest, dir, {}});
        }
    }
    const auto point = [&](QPoint p) { return box.center() + (QPointF(p) - center) * step; };
    QPainterPath path;
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 5; ++x) {
            const QPoint cell(x, y);
            if (!occupied(cell)) continue;
            for (auto delta : {QPoint(1, 0), QPoint(0, 1)}) {
                const auto next = cell + delta;
                if (next.x() < 5 && next.y() < 5 && occupied(next)) {
                    path.moveTo(point(cell));
                    path.lineTo(point(next));
                }
            }
        }
    }
    for (const auto &lead : leads) {
        const QPointF dir(lead.dir);
        const auto from = point(lead.site);
        const auto edge = box.center() + dir * (box.width() / 2) + QPointF(lead.lane) * step;
        const auto control = dir * (QPointF::dotProduct(edge - from, dir) / 2);
        path.moveTo(from);
        path.cubicTo(from + control, edge - control, edge);
    }
    return path;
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
    const qreal mark = side < labelThreshold ? side * .08 : qBound(3., side * .052, 7.);
    p.setRenderHint(QPainter::Antialiasing);
    const QPen wire(QColor("#90abc2"), qBound(1.3, side * .027, 2.5), Qt::SolidLine,
                    logic.trackSites ? Qt::RoundCap : Qt::FlatCap);
    if (logic.trackSites) {
        p.setPen(wire);
        p.setBrush(Qt::NoBrush);
        p.drawPath(trackPath(logic, box));
    }
    for (const auto dir : {QPoint(-1, 0), QPoint(1, 0), QPoint(0, -1), QPoint(0, 1)}) {
        const int port = qca_tile::side(dir);
        if (!((logic.inputs | logic.outputs | logic.undirected) & port)) continue;
        const QPointF arm(dir), tangent(-dir.y(), dir.x());
        const auto drawTrack = [&](int lane) {
            const auto start = mid + tangent * (lane * side * laneOffset);
            const auto edge = start + arm * (side / 2);
            if (!logic.trackSites) {
                p.setPen(wire);
                p.drawLine(start, edge);
            }
            if (logic.undirected & port) return;
            const bool in = logic.inputs & port;
            const auto point = edge - arm * (mark + 1.5);
            const auto forward = arm * (in ? -mark : mark);
            const QPointF triangle[] = {point + forward, point - forward * .75 + tangent * mark,
                                        point - forward * .75 - tangent * mark};
            p.setPen(Qt::NoPen);
            p.setBrush(in ? input : output);
            p.drawPolygon(triangle, 3);
        };
        if (logic.parallel & port) {
            drawTrack(-1);
            drawTrack(1);
        } else {
            drawTrack(0);
        }
    }
    // A pinned gate view can be zoomed out past the point where text fits.
    // Preserve the routes, direction markers and phase at those scales.
    if (logic.trackSites || side < labelThreshold) return;
    QFont font = p.font();
    font.setBold(true);
    font.setPixelSize(qBound(8, qRound(side * .158), 24));
    const qreal available = side - 4 * mark - 7;
    const bool terminal = logic.label == "IN" || logic.label == "OUT";
    auto label = logic.label;
    if (label == "FANOUT" && QFontMetricsF(font).horizontalAdvance(label) > available)
        label = QString("FO%1").arg(logic.fanOut);
    while (font.pixelSize() > 7 && QFontMetricsF(font).horizontalAdvance(label) > available)
        font.setPixelSize(font.pixelSize() - 1);
    label = QFontMetricsF(font).elidedText(label, Qt::ElideRight, available);
    p.setFont(font);
    const QFontMetricsF mainFont(font);
    QFont sub = font;
    sub.setPixelSize(qBound(9, qRound(side * .137), 18));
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

void QCADView::setPreviewMode(PreviewMode mode)
{
    if (mode == preview) return;
    preview = mode;
    updateClockHighlight();
    viewport()->update();
}

bool QCADView::tileOverviewVisible() const
{
    const qreal side = pitch * std::abs(transform().m11());
    // At extreme zoom-out the scene renders aggregate density buckets.
    // Do not enumerate individual gates there, even when Gates is pinned.
    if (preview == PreviewMode::Gates) return side >= 12;
    return preview == PreviewMode::Auto && side >= labelThreshold && side < 110;
}

void QCADView::setTileMapping(const GateLevelMapping &mapping)
{
    if (auto *selector = findChild<PreviewSelector *>())
        selector->setGatesOnly(mapping.overviewOnly());
    mappedTiles.clear();
    tileBins.clear();
    auto *canvas = qobject_cast<QCADScene *>(scene());
    if (!canvas || !canvas->usesFastCells()) return;
    // Match the mapper's shared-prefix rule. Two branches of the same net
    // can diverge, cross again and even run alongside each other for a while.
    // Intern each prefix once per source (routes are ordered by source, sink).
    QHash<QPair<int, Key>, int> prefixes;
    int driver = 0;
    for (auto route = mapping.routes.cbegin(); route != mapping.routes.cend(); ++route) {
        const auto &path = route.value();
        const int source = route.key().first;
        if (source != driver) {
            prefixes.clear();
            driver = source;
        }
        int prefix = 0;
        Key previous;
        for (int i = 0; i < path.size(); ++i) {
            // GateLevelMapping leaves two clock zones before the first cell.
            constexpr int origin = 2 * pitch + (pitch - GRID_SIZE) / 2;
            const auto c = path[i] * pitch + QPoint(origin, origin);
            const Key key{c.x(), c.y()};
            auto &logic = mappedTiles[key].logic;
            const int entrance = i ? side(path[i - 1] - path[i]) : 0;
            if (i + 1 < path.size()) logic.outputs |= side(path[i + 1] - path[i]);
            if (!i || i == path.size() - 1) {
                const int node = !i ? source : route.key().second;
                logic.label = mapping.nodes.value(node).type.toUpper();
                if (logic.label == "INPUT") logic.label = "IN";
                if (logic.label == "OUTPUT") logic.label = "OUT";
                if (logic.label == "NOT") logic.label = "INV";
            } else {
                auto &next = prefixes[{prefix, key}];
                if (!next) {
                    next = prefixes.size(); // zero is the root
                    if (logic.inputs && (logic.label.isEmpty() || logic.label == "PAIR")) {
                        logic.label = "PAIR";
                        // One side mask alone would make these look like a
                        // merge followed by a fanout. Mark both ends of the link.
                        if (logic.inputs & entrance) {
                            logic.parallel |= entrance;
                            mappedTiles[previous].logic.parallel |= side(path[i] - path[i - 1]);
                        }
                    }
                }
                prefix = next;
            }
            logic.inputs |= entrance;
            previous = key;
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
        if (logic.label == "PAIR") resolveTracks(logic, tile.footprint);
        logic.fanIn = qPopulationCount(unsigned(logic.inputs));
        logic.fanOut = qPopulationCount(unsigned(logic.outputs));
        // A logical fork can travel along a common stem before it splits.
        // Draw the split where its distinct physical arms actually start.
        if (logic.label.isEmpty() || logic.label == "WIRE" || logic.label == "FANOUT")
            logic.label = routeLabel(logic);
    }
    viewport()->update();
}

QCADScene::TileOverlay QCADView::recognizeTiles(const QCADScene *canvas, const QRectF &rect) const
{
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
    return overlay;
}

void QCADView::paintWithTiles(QPaintEvent *event, QCADScene *canvas)
{
    // Include the neighboring pins whose text can extend into the dirty area.
    const auto rect = mapToScene(event->rect()).boundingRect().adjusted(-pitch, -pitch, pitch, pitch);
    QCADScene::TileOverlay overlay;
    if (!canvas->usesFastCells()) {
        // Freehand graphics items may move independently of the model.
        overlay = recognizeTiles(canvas, rect);
    } else {
        // Cache recognition, not pixels. A pan only decodes newly exposed bins
        // and zooming reuses the same gates, including paired route footprints.
        if (cachedScene != canvas || cachedRevision != canvas->fastCellRevision() ||
            !cachedDeclarations.isSharedWith(canvas->declaredTiles)) {
            tileBins.clear();
            cachedScene = canvas;
            cachedRevision = canvas->fastCellRevision();
            cachedDeclarations = canvas->declaredTiles;
        }
        constexpr int span = 8 * pitch;
        const auto bin = [](qreal coordinate) { return int(std::floor((coordinate + GRID_SIZE / 2.) / span)); };
        const auto area = rect.adjusted(-half, -half, half, half);
        const int left = bin(rect.left()), right = bin(rect.right());
        const int top = bin(rect.top()), bottom = bin(rect.bottom());
        // Keep enough bins for a full-screen gate view plus a pan in either
        // axis. A cache smaller than one frame would evict every row in turn.
        const int needed = qMin(2048, (right - left + 2) * (bottom - top + 2));
        if (needed > tileBins.maxCost()) tileBins.setMaxCost(needed);
        for (int x = left; x <= right; ++x) {
            for (int y = top; y <= bottom; ++y) {
                const Key key{x, y};
                auto *tiles = tileBins.object(key);
                if (!tiles) {
                    // visitTileCells expands the two corners to whole tiles.
                    const QRectF region(x * span, y * span, span - pitch, span - pitch);
                    tiles = new QCADScene::TileOverlay(recognizeTiles(canvas, region));
                    tileBins.insert(key, tiles);
                }
                for (auto it = tiles->cbegin(); it != tiles->cend(); ++it)
                    if (area.contains(it.key().first, it.key().second)) overlay.insert(it.key(), it.value());
            }
        }
    }

    // Selection and the single-cell brush reveal physical sites for this paint
    // only. Never modify the cached tiles while editing or hovering.
    const auto reveal = [&](QPoint center) {
        auto it = overlay.find({center.x(), center.y()});
        if (it != overlay.end()) *it = {};
    };
    for (const auto *item : canvas->selectedItems())
        reveal(canvas->clockZoneRectAt(item->scenePos()).center().toPoint());
    if (cellBrush && !clockHighlight.isEmpty()) reveal(clockHighlight.center().toPoint());
    QScopedValueRollback<const QCADScene::TileOverlay *> scope(canvas->tileOverlay, &overlay);
    QGraphicsView::paintEvent(event);
}

void QCADView::drawTileOverview(QPainter *painter, const QCADScene *canvas, const QRectF &rect) const
{
    painter->save();
    const auto transform = painter->worldTransform();
    // Soften the clock backdrop only for mapped circuits. Base this decision on
    // layer visibility, not on how many gates happen to be in the dirty rect.
    if (!mappedTiles.isEmpty() && canvas->usesFastCells() && canvas->isClockGridVisible()) {
        const auto &layers = canvas->fastCellsByLayer();
        for (int layer = 0; layer < layers.size(); ++layer) {
            if (layers[layer].isEmpty() || !canvas->isFastLayerVisible(layer)) continue;
            QPainterPath backdrop;
            backdrop.addRect(rect);
            // Odd-even fill leaves holes for freehand cells and editing targets.
            for (auto it = canvas->tileOverlay->cbegin(); it != canvas->tileOverlay->cend(); ++it) {
                if (!it->logic.label.isEmpty()) continue;
                const QRectF zone(it.key().first - half, it.key().second - half, pitch, pitch);
                if (zone.intersects(rect)) backdrop.addRect(zone.intersected(rect));
            }
            painter->fillPath(backdrop, QColor(255, 255, 255, 215));
            break;
        }
    }
    painter->resetTransform();
    for (auto it = canvas->tileOverlay->cbegin(); it != canvas->tileOverlay->cend(); ++it) {
        if (it->logic.label.isEmpty()) continue;
        const QRectF zone(it.key().first - half, it.key().second - half, pitch, pitch);
        if (zone.intersects(rect))
            paintBlock(*painter, transform.mapRect(zone), it->logic, it->phase, it->name);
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
