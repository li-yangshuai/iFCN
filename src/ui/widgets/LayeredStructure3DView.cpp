#include "ui/widgets/LayeredStructure3DView.h"
#include "ui/view/WheelZoom.h"

#include <QBrush>
#include <QFont>
#include <QHash>
#include <QGraphicsPolygonItem>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QPageLayout>
#include <QPageSize>
#include <QPaintEngine>
#include <QPainter>
#include <QPen>
#include <QPdfWriter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QStyleOptionGraphicsItem>
#include <QSvgGenerator>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {
constexpr qreal kXYScale = 0.62;
constexpr qreal kIsoX = 0.86;
constexpr qreal kIsoY = 0.42;
constexpr qreal kClockRegionSize = 100.0;
constexpr qreal kCellSize = 18.0;
constexpr qreal kGeneratorZ = 0.0;
constexpr qreal kPatternZ = 78.0;
constexpr qreal kFirstCellLayerZ = 128.0;
constexpr qreal kCellLayerStepZ = 7.0;
constexpr int kVisibleCellLayers = 3;
constexpr qreal kDetailScale = 0.7;
constexpr qreal kBottomPadding = 100.0;

// The tilted base can be tens of thousands of pixels wide. Clip its faces
// before rasterization, leaving the artificial edges outside the viewport.
class PlateItem final : public QGraphicsPolygonItem
{
public:
    explicit PlateItem(const QPolygonF &poly) : QGraphicsPolygonItem(poly)
    {
        setFlag(ItemUsesExtendedStyleOption);
    }

    void paint(QPainter *p, const QStyleOptionGraphicsItem *option, QWidget *widget) override
    {
        const qreal pad = 2 + 2 / qMax(0.001, p->worldTransform().m11());
        const QRectF clip = option->exposedRect.adjusted(-pad, -pad, pad, pad);
        if (!widget || clip.contains(boundingRect())) {
            QGraphicsPolygonItem::paint(p, option, widget);
            return;
        }
        p->setPen(pen());
        p->setBrush(brush());
        p->drawPolygon(polygon().intersected(QPolygonF(clip)));
    }
};

class StructureLabel final : public QGraphicsSimpleTextItem
{
public:
    using QGraphicsSimpleTextItem::QGraphicsSimpleTextItem;

    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget) override
    {
        // Scene exports have no viewport and always include every label.
        if (widget && painter->worldTransform().m11() < kDetailScale) return;
        QGraphicsSimpleTextItem::paint(painter, option, widget);
    }
};

QColor withAlpha(QColor color, int alpha)
{
    color.setAlpha(alpha);
    return color;
}
} // namespace

LayeredStructure3DView::LayeredStructure3DView(QWidget *parent)
    : QGraphicsView(parent),
      structureScene(new QGraphicsScene(this))
{
    setObjectName(QStringLiteral("layeredStructure3DView"));
    setMinimumSize(0, 55);
    setScene(structureScene);
    setRenderHint(QPainter::Antialiasing, true);
    setRenderHint(QPainter::TextAntialiasing, true);
    setDragMode(QGraphicsView::ScrollHandDrag);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setResizeAnchor(QGraphicsView::AnchorViewCenter);
    setFrameShape(QFrame::NoFrame);
    setBackgroundBrush(QColor(247, 250, 253));
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
}

void LayeredStructure3DView::setStructure(int phaseCount,
                                          const QVector<ClockRegionRecord> &clockRegions,
                                          const QVector<QVector<CellRecord>> &cellsByLayer,
                                          const QVector<EncodedTileRecord> &encodedTiles)
{
    const int count = qBound(2, phaseCount, 8);
    auto layers = cellsByLayer;
    layers.resize(kVisibleCellLayers);
    // Re-showing the dock, resizing or exporting must not discard a user's
    // zoom or recreate the overview when the displayed geometry is unchanged.
    const auto same = [](const auto &a, const auto &b, auto equal) {
        return std::equal(a.cbegin(), a.cend(), b.cbegin(), b.cend(), equal);
    };
    if (activePhaseCount == count && cachedBounds.isValid() &&
        same(clockRegions, clockRegionRecords, [](const auto &a, const auto &b) {
            return a.x == b.x && a.y == b.y && a.phase == b.phase;
        }) &&
        same(encodedTiles, encodedTileRecords, [](const auto &a, const auto &b) {
            return a.startGridX == b.startGridX && a.startGridY == b.startGridY &&
                   a.blockSize == b.blockSize && a.hex == b.hex;
        }) &&
        same(layers, layerCells, [&](const auto &a, const auto &b) {
            return same(a, b, [](const auto &l, const auto &r) {
                return l.x == r.x && l.y == r.y && l.type == r.type && l.phase == r.phase;
            });
        })) return;
    activePhaseCount = count;
    clockRegionRecords = clockRegions;
    encodedTileRecords = encodedTiles;
    layerCells = std::move(layers);

    rebuildScene();
    fitToStructure();
}

QRectF LayeredStructure3DView::sourceBounds() const
{
    QRectF bounds;

    for (const ClockRegionRecord &clock : clockRegionRecords) {
        const QRectF rect(clock.x - kClockRegionSize / 2.0,
                          clock.y - kClockRegionSize / 2.0,
                          kClockRegionSize,
                          kClockRegionSize);
        bounds = bounds.isValid() ? bounds.united(rect) : rect;
    }

    for (const EncodedTileRecord &tile : encodedTileRecords) {
        const QRectF rect = encodedTileRect(tile);
        bounds = bounds.isValid() ? bounds.united(rect) : rect;
    }

    for (const QVector<CellRecord> &cells : layerCells) {
        for (const CellRecord &cell : cells) {
            const QRectF rect(cell.x - kCellSize / 2.0,
                              cell.y - kCellSize / 2.0,
                              kCellSize,
                              kCellSize);
            bounds = bounds.isValid() ? bounds.united(rect) : rect;
        }
    }

    if (!bounds.isValid() || bounds.isEmpty()) {
        bounds = QRectF(0.0, 0.0, 800.0, 520.0);
    }

    return bounds.adjusted(-120.0, -120.0, 120.0, 120.0);
}

QRectF LayeredStructure3DView::encodedTileRect(const EncodedTileRecord &tile) const
{
    const qreal left = 40.0 + tile.startGridX * CLOCK_SCHEME_SIZE_5 - CLOCK_SCHEME_SIZE_5 / 2.0;
    const qreal top = 40.0 + tile.startGridY * CLOCK_SCHEME_SIZE_5 - CLOCK_SCHEME_SIZE_5 / 2.0;
    return QRectF(left,
                  top,
                  tile.blockSize * CLOCK_SCHEME_SIZE_5,
                  tile.blockSize * CLOCK_SCHEME_SIZE_5);
}

bool LayeredStructure3DView::exportToSvg(const QString &fileName)
{
    if (structureScene == nullptr || fileName.trimmed().isEmpty()) {
        return false;
    }

    const QRectF viewBox = structureScene->itemsBoundingRect().adjusted(-36.0, -36.0, 36.0, 36.0);
    if (!viewBox.isValid() || viewBox.isEmpty()) {
        return false;
    }

    QSvgGenerator generator;
    generator.setFileName(fileName);
    generator.setViewBox(viewBox);
    generator.setSize(QSize(qMax(1, static_cast<int>(std::ceil(viewBox.width()))),
                            qMax(1, static_cast<int>(std::ceil(viewBox.height())))));
    generator.setTitle(QStringLiteral("IFCN 3D Structure"));
    generator.setDescription(QStringLiteral("Layered clock-code and cell structure exported from iFCN."));

    QPainter painter(&generator);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    structureScene->render(&painter, viewBox, viewBox, Qt::KeepAspectRatio);
    return painter.end();
}

bool LayeredStructure3DView::exportToPdf(const QString &fileName)
{
    if (structureScene == nullptr || fileName.trimmed().isEmpty()) {
        return false;
    }

    const QRectF sourceRect = structureScene->itemsBoundingRect().adjusted(-36.0, -36.0, 36.0, 36.0);
    if (!sourceRect.isValid() || sourceRect.isEmpty()) {
        return false;
    }

    const QSizeF pageSize(qMax<qreal>(1.0, std::ceil(sourceRect.width())),
                          qMax<qreal>(1.0, std::ceil(sourceRect.height())));
    QPdfWriter writer(fileName);
    writer.setResolution(72);
    writer.setTitle(QStringLiteral("IFCN 3D Structure"));
    writer.setCreator(QStringLiteral("iFCN"));
    writer.setPageSize(QPageSize(pageSize, QPageSize::Point, QStringLiteral("IFCN 3D Structure")));
    writer.setPageMargins(QMarginsF(0.0, 0.0, 0.0, 0.0), QPageLayout::Point);

    QPainter painter(&writer);
    if (!painter.isActive()) {
        return false;
    }
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    structureScene->render(&painter,
                           QRectF(QPointF(0.0, 0.0), pageSize),
                           sourceRect,
                           Qt::IgnoreAspectRatio);
    return painter.end();
}

QPointF LayeredStructure3DView::project(qreal x, qreal y, qreal z) const
{
    const qreal nx = (x - cachedBounds.left()) * kXYScale;
    const qreal ny = (y - cachedBounds.top()) * kXYScale;
    return QPointF((nx - ny) * kIsoX,
                   (nx + ny) * kIsoY - z);
}

QPolygonF LayeredStructure3DView::isoRect(const QRectF &rect, qreal z) const
{
    QPolygonF polygon;
    polygon << project(rect.left(), rect.top(), z)
            << project(rect.right(), rect.top(), z)
            << project(rect.right(), rect.bottom(), z)
            << project(rect.left(), rect.bottom(), z);
    return polygon;
}

void LayeredStructure3DView::addPlate(const QRectF &rect,
                                      qreal z,
                                      qreal thickness,
                                      const QColor &fill,
                                      const QColor &edge,
                                      qreal opacity)
{
    const QPolygonF top = isoRect(rect, z);
    const QPolygonF lower = isoRect(rect, z - thickness);

    QPen edgePen(edge, 1.2);
    edgePen.setJoinStyle(Qt::RoundJoin);

    const auto face = [&](const QPolygonF &polygon, const QPen &pen, const QColor &color) {
        auto *item = new PlateItem(polygon);
        item->setPen(pen);
        item->setBrush(color);
        item->setOpacity(opacity);
        structureScene->addItem(item);
    };
    const QPen sidePen(withAlpha(edge, 130), 0.8);
    face(QPolygonF() << top[1] << top[2] << lower[2] << lower[1], sidePen, withAlpha(fill.darker(118), 170));
    face(QPolygonF() << top[2] << top[3] << lower[3] << lower[2], sidePen, withAlpha(fill.darker(108), 160));
    face(top, edgePen, fill);
}

void LayeredStructure3DView::addLabel(const QString &text,
                                      const QPointF &pos,
                                      const QColor &color,
                                      int pointSize,
                                      bool bold)
{
    auto *label = new StructureLabel(text);
    structureScene->addItem(label);
    QFont font = label->font();
    font.setPointSize(pointSize);
    font.setBold(bold);
    label->setFont(font);
    label->setBrush(color);
    // Scale the label with its anchor. Fixed-size text collides with adjacent
    // layers and encoded tiles when the structure is docked in a small panel.
    label->setToolTip(text);
    label->setPos(pos);
    label->setZValue(10000.0);
}

void LayeredStructure3DView::addLeaderLabel(const QString &text,
                                            const QPointF &anchor,
                                            const QPointF &labelPos,
                                            const QColor &color,
                                            int pointSize,
                                            bool bold)
{
    QPen leaderPen(withAlpha(color, 150), 1.1);
    leaderPen.setCapStyle(Qt::RoundCap);
    auto *leader = structureScene->addLine(QLineF(anchor, labelPos + QPointF(-8.0, 8.0)),
                                           leaderPen);
    leader->setZValue(9998.0);
    addLabel(text, labelPos, color, pointSize, bold);
}

QColor LayeredStructure3DView::phaseColor(int phase) const
{
    static const QVector<QColor> colors = {
        QColor(111, 205, 132),
        QColor(231, 128, 217),
        QColor(77, 190, 208),
        QColor(238, 209, 101),
        QColor(124, 149, 221),
        QColor(238, 143, 92),
        QColor(136, 201, 166),
        QColor(178, 140, 214)
    };
    if (phase >= 0 && phase < colors.size()) {
        return colors[phase];
    }
    return QColor(189, 198, 209);
}

QColor LayeredStructure3DView::clockPhaseColor(int phase) const
{
    static const QVector<QColor> colors = {
        QColor(CLOCK_ZONE_0),
        QColor(CLOCK_ZONE_1),
        QColor(CLOCK_ZONE_2),
        QColor(CLOCK_ZONE_3)
    };
    if (phase >= 0 && phase < colors.size()) {
        return colors[phase];
    }
    return QColor(172, 172, 172);
}

QColor LayeredStructure3DView::cellColor(const CellRecord &cell) const
{
    switch (cell.type) {
        case CellType::InputCell:
            return QColor(35, 126, 196);
        case CellType::OutputCell:
            return QColor(232, 181, 57);
        case CellType::FixedCell_0:
        case CellType::FixedCell_1:
            return QColor(232, 129, 67);
        case CellType::VerticalCell:
            return QColor(124, 98, 197);
        case CellType::CrossoverCell:
            return QColor(220, 90, 104);
        default:
            return phaseColor(cell.phase).lighter(105);
    }
}

QString LayeredStructure3DView::cellTypeLabel(CellType type) const
{
    switch (type) {
        case CellType::InputCell:
            return QStringLiteral("I");
        case CellType::OutputCell:
            return QStringLiteral("O");
        case CellType::FixedCell_0:
            return QStringLiteral("0");
        case CellType::FixedCell_1:
            return QStringLiteral("1");
        case CellType::VerticalCell:
            return QStringLiteral("V");
        case CellType::CrossoverCell:
            return QStringLiteral("X");
        default:
            return QString();
    }
}

void LayeredStructure3DView::addClockGenerator(const QRectF &bounds)
{
    const QRectF plateRect = bounds.adjusted(-50.0, -50.0, 50.0, 70.0);
    addPlate(plateRect,
             kGeneratorZ,
             28.0,
             QColor(226, 234, 244),
             QColor(98, 112, 132),
             1.0);

    const qreal laneHeight = plateRect.height() / qMax(1, activePhaseCount);
    for (int phase = 0; phase < activePhaseCount; ++phase) {
        const QRectF lane(plateRect.left() + 28.0,
                          plateRect.top() + phase * laneHeight + 8.0,
                          plateRect.width() - 56.0,
                          qMax<qreal>(10.0, laneHeight - 16.0));
        addPlate(lane,
                 kGeneratorZ + 2.0,
                 4.0,
                 withAlpha(clockPhaseColor(phase), 230),
                 clockPhaseColor(phase).darker(145),
                 0.88);
        addLabel(QStringLiteral("P%1").arg(phase),
                 project(plateRect.right() + 14.0, lane.center().y(), kGeneratorZ + 8.0),
                 QColor(48, 60, 78),
                 8,
                 true);
    }

    const QPointF frontLabelPos = project(plateRect.left() + 42.0,
                                          plateRect.bottom() + 28.0,
                                          kGeneratorZ + 16.0);
    addLabel(QStringLiteral("Programmable"),
             frontLabelPos,
             QColor(34, 45, 62),
             12,
             true);
    addLabel(QStringLiteral("%1-phase clock generator").arg(activePhaseCount),
             frontLabelPos + QPointF(0.0, 24.0),
             QColor(79, 92, 111),
             10,
             false);
}

void LayeredStructure3DView::addClockPattern(qreal z)
{
    const QRectF plateRect = cachedBounds.adjusted(-22.0, -22.0, 22.0, 22.0);
    addPlate(plateRect,
             z,
             18.0,
             QColor(245, 248, 252),
             QColor(142, 154, 171),
             0.78);
    const QPointF frontLabelPos = project(plateRect.left() + 42.0,
                                          plateRect.bottom() + 22.0,
                                          z + 14.0);
    addLabel(QStringLiteral("Clock-region"),
             frontLabelPos,
             QColor(52, 66, 88),
             12,
             true);
    addLabel(QStringLiteral("pattern"),
             frontLabelPos + QPointF(0.0, 24.0),
             QColor(79, 92, 111),
             10,
             false);
}

void LayeredStructure3DView::addCellLayer(int layerIndex, qreal z)
{
    const QRectF plateRect = cachedBounds.adjusted(-10.0, -10.0, 10.0, 10.0);
    const QPointF anchor = project(plateRect.right(), plateRect.bottom(), z + 8.0);
    addLeaderLabel(QStringLiteral("Cell layer %1").arg(layerIndex + 1),
                   anchor,
                   anchor + QPointF(32.0, -10.0 - layerIndex * 22.0),
                   QColor(58, 70, 90),
                   12,
                   true);
}

// Keep the dense data in a single scene item. Group projected centres into
// blocks so a close-up only visits the records next to the exposed rectangle.
class LayeredStructure3DView::PatternItem final : public QGraphicsItem
{
    struct Mark {
        QPointF center;
        QColor color;
        CellType type = CellType::NormalCell;
    };

    class Plane {
        static constexpr int blockSize = 512;
        QHash<quint64, QVector<Mark>> blocks;
    public:
        void add(const Mark &mark)
        {
            const auto x = quint32(qFloor(mark.center.x() / blockSize));
            const auto y = quint32(qFloor(mark.center.y() / blockSize));
            blocks[(quint64(x) << 32) | y].append(mark);
        }

        template<class Draw>
        void visit(const QRectF &clip, qreal margin, Draw draw) const
        {
            const auto area = clip.adjusted(-margin, -margin, margin, margin);
            const int x0 = qFloor(area.left() / blockSize);
            const int y0 = qFloor(area.top() / blockSize);
            const int x1 = qFloor(area.right() / blockSize);
            const int y1 = qFloor(area.bottom() / blockSize);
            // A sparse floorplan can have many more empty blocks than marks.
            if (qint64(x1 - x0 + 1) * (y1 - y0 + 1) > 2 * blocks.size()) {
                for (const auto &block : blocks)
                    for (const Mark &mark : block)
                        if (area.contains(mark.center)) draw(mark);
                return;
            }
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    const auto it = blocks.constFind((quint64(quint32(x)) << 32) | quint32(y));
                    if (it == blocks.cend()) continue;
                    for (const Mark &mark : it.value()) {
                        if (area.contains(mark.center)) draw(mark);
                    }
                }
            }
        }
    };

    const LayeredStructure3DView &view;
    const QRectF bounds;
    Plane clocks;
    Plane cells[kVisibleCellLayers];
    QVector<QImage> overviews;

public:
    explicit PatternItem(const LayeredStructure3DView &v)
        : view(v), bounds(v.isoRect(v.cachedBounds, kPatternZ).boundingRect().adjusted(0, -90, 0, 0))
    {
        setFlag(ItemUsesExtendedStyleOption);
        setAcceptedMouseButtons(Qt::NoButton);
        setZValue(kPatternZ);
        for (const auto &clock : v.clockRegionRecords) {
            if (clock.phase < 0) continue;
            clocks.add({v.project(clock.x, clock.y, kPatternZ + 4), v.clockPhaseColor(clock.phase)});
        }
        for (int i = 0; i < kVisibleCellLayers; ++i) {
            const qreal z = kFirstCellLayerZ + i * kCellLayerStepZ + 8;
            for (const auto &cell : v.layerCells[i]) {
                cells[i].add({v.project(cell.x, cell.y, z), v.cellColor(cell), cell.type});
            }
        }
    }

    QRectF boundingRect() const override { return bounds; }

    void paint(QPainter *p, const QStyleOptionGraphicsItem *option, QWidget *) override
    {
        const auto engine = p->paintEngine()->type();
        const bool exporting = engine == QPaintEngine::SVG || engine == QPaintEngine::Pdf;
        const qreal scale = QStyleOptionGraphicsItem::levelOfDetailFromTransform(p->deviceTransform());
        const qreal extent = qMax(bounds.width(), bounds.height());
        // Bound the raster cache independently of circuit size and display DPI.
        // It belongs to this snapshot only. PDF/SVG always draw the full geometry.
        const qreal cacheScale = qMin(0.16, 2560.0 / extent);
        if (!exporting && extent > 2500 && scale < qMin(0.16, 1.6 * cacheScale)) {
            if (overviews.isEmpty()) {
                QImage overview(qCeil(bounds.width() * cacheScale), qCeil(bounds.height() * cacheScale),
                                QImage::Format_ARGB32_Premultiplied);
                overview.fill(Qt::transparent);
                QPainter raster(&overview);
                raster.scale(overview.width() / bounds.width(), overview.height() / bounds.height());
                raster.translate(-bounds.topLeft());
                drawPattern(raster, bounds, cacheScale);
                raster.end();
                overviews.append(overview);
            }
            // Prefilter dense clock patterns instead of subsampling single
            // pixels from the full overview as the user scrolls out.
            int level = 0;
            while (overviews[level].width() > 2 * bounds.width() * scale &&
                   qMin(overviews[level].width(), overviews[level].height()) > 64) {
                if (level + 1 == overviews.size()) {
                    const QImage &last = overviews.last();
                    overviews.append(last.scaled(last.size() / 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
                }
                ++level;
            }
            p->setRenderHint(QPainter::SmoothPixmapTransform);
            p->drawImage(bounds, overviews[level]);
            return;
        }

        drawPattern(*p, exporting ? bounds : option->exposedRect.intersected(bounds),
                    exporting ? 1.0 : scale);
    }

private:
    static void diamond(QPainter &p, QPointF center, qreal side)
    {
        const QPointF dx(side * kXYScale * kIsoX, 0);
        const QPointF dy(0, side * kXYScale * kIsoY);
        const QPointF corners[] = {center - dy, center + dx, center + dy, center - dx};
        p.drawConvexPolygon(corners, 4);
    }

    static void drawCell(QPainter &p, const Mark &cell, bool detailed)
    {
        auto shell = [&](QPointF center) {
            if (!detailed) {
                p.setPen(Qt::NoPen);
                p.setBrush(cell.color);
                diamond(p, center, kCellSize);
                return;
            }
            p.setPen(QPen(cell.color, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            diamond(p, center, kCellSize);
            const QPointF dx(kCellSize * kXYScale * kIsoX, 0);
            const QPointF dy(0, kCellSize * kXYScale * kIsoY);
            if (cell.type != CellType::CrossoverCell && cell.type != CellType::VerticalCell) {
                p.drawLine(center - dx, center + dx);
                p.drawLine(center - dy, center + dy);
            }
            p.setPen(QPen(cell.color, 0.8));
            p.setBrush(QColor(255, 255, 255, 235));
            center.ry() -= 0.1;
            for (auto offset : {dx, -dx, dy, -dy}) p.drawEllipse(center + offset / 2, 1.7, 1.7);
        };
        shell(cell.center);
        if (cell.type == CellType::CrossoverCell) {
            shell(cell.center + QPointF(12 * kXYScale * kIsoX, -0.2));
        } else if (detailed && cell.type == CellType::VerticalCell) {
            p.setPen(QPen(cell.color, 1.8, Qt::SolidLine, Qt::RoundCap));
            const QPointF step(0, kCellLayerStepZ * 0.16);
            p.drawLine(cell.center - step, cell.center + step);
        }
    }

    void drawPattern(QPainter &p, const QRectF &clip, qreal scale) const
    {
        if (clip.isEmpty()) return;
        const bool detailed = scale >= 0.4;
        p.setRenderHint(QPainter::Antialiasing, scale >= 0.16);
        constexpr qreal tileZ = kPatternZ + 22;
        const QColor blue(0, 103, 192);
        struct Tile { QRectF rect; QString hex; };
        QVector<Tile> tiles;
        for (const auto &record : view.encodedTileRecords) {
            const auto rect = view.encodedTileRect(record).adjusted(5, 5, -5, -5);
            const auto top = view.isoRect(rect, tileZ);
            if (!clip.intersects(top.boundingRect().adjusted(-2, -16, 2, 24))) continue;
            tiles.append({rect, record.hex});
            if (!detailed) continue;
            p.setPen(QPen(withAlpha(blue, 112), 0.8));
            const QPointF down(0, 8);
            for (int i : {1, 2}) {
                const QPointF side[] = {top[i], top[i+1], top[i+1] + down, top[i] + down};
                p.setBrush(withAlpha(QColor(218, 237, 255).darker(i == 1 ? 118 : 108), 142));
                p.drawConvexPolygon(side, 4);
            }
            p.setBrush(QColor(218, 237, 255, 71));
            p.setPen(QPen(withAlpha(blue, 219), 1.2));
            p.drawPolygon(top);
        }
        clocks.visit(clip, 55, [&](const Mark &clock) {
            p.setPen(detailed ? QPen(clock.color.darker(160), 0.9) : QPen(Qt::NoPen));
            p.setBrush(withAlpha(clock.color, scale < 0.16 ? 105 : 210));
            diamond(p, clock.center, kClockRegionSize);
        });
        p.setBrush(Qt::NoBrush);
        const QPen outline(blue, 2.2, Qt::SolidLine, Qt::SquareCap, Qt::RoundJoin);
        const QPen grid(withAlpha(blue, 115), 0.85, Qt::DashLine);
        for (const auto &tile : std::as_const(tiles)) {
            const auto &r = tile.rect;
            p.setPen(outline);
            p.drawPolygon(view.isoRect(r, tileZ + 4));
            if (!detailed) continue;
            p.setPen(grid);
            for (int d = CLOCK_SCHEME_SIZE_5; d < r.width(); d += CLOCK_SCHEME_SIZE_5) {
                const auto x = r.left() + d, y = r.top() + d;
                p.drawLine(view.project(x, r.top(), tileZ + 5), view.project(x, r.bottom(), tileZ + 5));
                p.drawLine(view.project(r.left(), y, tileZ + 5), view.project(r.right(), y, tileZ + 5));
            }
        }
        // Cache one antialiased glyph per cell style at this scale, not one
        // image per cell. The painter still emits vector paths when exporting.
        QHash<quint64, QImage> glyphs;
        const bool stamp = p.paintEngine()->type() == QPaintEngine::Raster && scale >= 0.16 && scale <= 6.0;
        if (stamp) p.setRenderHint(QPainter::SmoothPixmapTransform);
        for (const Plane &layer : cells) {
            layer.visit(clip, 18, [&](const Mark &cell) {
                if (scale < 0.16) {
                    // Keep subpixel routes legible against the clock grid.
                    p.setPen(Qt::NoPen);
                    p.setBrush(cell.color.darker(112));
                    diamond(p, cell.center, kCellSize * 1.25);
                    return;
                }
                if (!stamp) return drawCell(p, cell, detailed);
                const auto key = (quint64(cell.color.rgba()) << 32) | quint32(cell.type);
                auto &glyph = glyphs[key];
                if (glyph.isNull()) {
                    const qreal oversample = scale * 2;
                    glyph = QImage(qCeil(36 * oversample), qCeil(14 * oversample),
                                   QImage::Format_ARGB32_Premultiplied);
                    glyph.fill(Qt::transparent);
                    QPainter pen(&glyph);
                    pen.setRenderHint(QPainter::Antialiasing);
                    pen.scale(glyph.width() / 36., glyph.height() / 14.);
                    drawCell(pen, {{18, 7}, cell.color, cell.type}, detailed);
                }
                p.drawImage(QRectF(cell.center - QPointF(18, 7), QSizeF(36, 14)), glyph);
            });
        }

        if (scale < kDetailScale) return;
        QFont font = p.font();
        font.setPointSize(12);
        font.setBold(true);
        p.setFont(font);
        p.setPen(QColor(0, 63, 120));
        const QPointF baseline(0, p.fontMetrics().ascent());
        for (const auto &tile : std::as_const(tiles)) {
            const QPointF pos = view.project(tile.rect.left() + 14, tile.rect.top() + 14, tileZ + 13);
            p.drawText(pos + baseline, QStringLiteral("0x%1").arg(tile.hex));
        }
    }
};

void LayeredStructure3DView::rebuildScene()
{
    structureScene->clear();
    cachedBounds = sourceBounds();

    addClockGenerator(cachedBounds);
    addClockPattern(kPatternZ);
    structureScene->addItem(new PatternItem(*this));
    for (int layer = 0; layer < kVisibleCellLayers; ++layer) {
        addCellLayer(layer, kFirstCellLayerZ + layer * kCellLayerStepZ);
    }

    const QRectF itemsRect = structureScene->itemsBoundingRect().adjusted(-80.0, -80.0, 100.0, kBottomPadding);
    structureScene->setSceneRect(itemsRect);
}

qreal LayeredStructure3DView::fittedScale() const
{
    const QSize available = maximumViewportSize() - QSize(4, 4);
    const QRectF target = structureScene->sceneRect();
    if (available.isEmpty() || !target.isValid()) return 0.0;
    return qMin(available.width() / target.width(), available.height() / target.height());
}

void LayeredStructure3DView::fitToStructure()
{
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    userAdjustedZoom = false;
    const qreal fit = fittedScale();
    if (fit <= 0.0) return;
    setTransform(QTransform::fromScale(fit, fit));
    centerOn(structureScene->sceneRect().center());
}

void LayeredStructure3DView::zoomBy(qreal factor)
{
    const qreal fit = fittedScale();
    if (factor <= 0.0 || fit <= 0.0) return;

    const qreal currentZoom = transform().m11();
    const qreal minZoom = std::min({0.15, fit / 2, currentZoom});
    const qreal maxZoom = std::max({5.0, fit * 2, currentZoom});
    const qreal nextZoom = qBound(minZoom, currentZoom * factor, maxZoom);
    if (qFuzzyCompare(nextZoom, currentZoom)) return;

    if (userAdjustedZoom && (qFuzzyCompare(nextZoom, fit) ||
                             (currentZoom > fit && nextZoom < fit) ||
                             (currentZoom < fit && nextZoom > fit))) {
        fitToStructure();
        return;
    }

    userAdjustedZoom = true;
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    const qreal applied = nextZoom / currentZoom;
    scale(applied, applied);
}

void LayeredStructure3DView::zoomIn()
{
    zoomBy(1.18);
}

void LayeredStructure3DView::zoomOut()
{
    zoomBy(1.0 / 1.18);
}

void LayeredStructure3DView::drawForeground(QPainter *painter, const QRectF &rect)
{
    QGraphicsView::drawForeground(painter, rect);
    if (transform().m11() >= kDetailScale) return;

    // Show one readable caption below the plate when there is room for it.
    const auto bounds = painter->worldTransform().mapRect(structureScene->sceneRect());
    QString key = tr("%1-phase clock · %2 cell layers").arg(activePhaseCount).arg(kVisibleCellLayers);
    if (encodedTileRecords.size() == 1) key += QStringLiteral(" · 0x") + encodedTileRecords.first().hex;
    const QFontMetrics metrics(font());
    const qreal y = bounds.bottom() - kBottomPadding * transform().m11() + 2;
    const QRectF caption(bounds.left(), y, bounds.width(), metrics.height());
    if (caption.width() < metrics.horizontalAdvance(key) || !QRectF(viewport()->rect()).contains(caption)) return;
    painter->save();
    painter->resetTransform();
    painter->setFont(font());
    painter->setPen(QColor(52, 66, 88));
    painter->drawText(caption, Qt::AlignCenter, key);
    painter->restore();
}

void LayeredStructure3DView::resizeEvent(QResizeEvent *event)
{
    QGraphicsView::resizeEvent(event);
    if (!userAdjustedZoom) {
        fitToStructure();
    }
}

void LayeredStructure3DView::wheelEvent(QWheelEvent *event)
{
    const auto factor = WheelZoom::factor(*event);
    if (factor == 1.0) {
        QGraphicsView::wheelEvent(event);
        return;
    }

    zoomBy(factor);
    event->accept();
}
