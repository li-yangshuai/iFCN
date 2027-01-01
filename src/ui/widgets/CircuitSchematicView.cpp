#include "ui/widgets/CircuitSchematicView.h"
#include "ui/items/QCAPalette.h"
#include "ui/view/WheelZoom.h"

#include <QBrush>
#include <QFontMetricsF>
#include <QGraphicsPathItem>
#include <QGraphicsPolygonItem>
#include <QGraphicsScene>
#include <QHash>
#include <QMouseEvent>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QPair>
#include <QPen>
#include <QPdfWriter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSet>
#include <QStyleOptionGraphicsItem>
#include <QSvgGenerator>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {
constexpr int kNodeIndexRole = Qt::UserRole + 210;
constexpr int kEdgeSourceRole = Qt::UserRole + 211;
constexpr int kEdgeSinkRole = Qt::UserRole + 212;
constexpr qreal kNodeWidth = 86.0;
constexpr qreal kNodeHeight = 56.0;
constexpr qreal kXStep = 150.0;
constexpr qreal kYStep = 96.0;
constexpr qreal kClockCellSize = 96.0;
constexpr qreal kPi = 3.14159265358979323846;

enum class PinSide {
    Left = 0,
    Right = 1,
    Top = 2,
    Bottom = 3
};

QString normalizedType(QString type)
{
    type = type.trimmed().toLower();
    if (type == QStringLiteral("majority") || type == QStringLiteral("majoritygate")) {
        return QStringLiteral("maj");
    }
    if (type == QStringLiteral("buf") || type == QStringLiteral("buffer") ||
        type == QStringLiteral("redundancynode")) {
        return QStringLiteral("redundancy");
    }
    return type;
}

QString displayType(const QString &type)
{
    const QString normalized = normalizedType(type);
    if (normalized == QStringLiteral("maj")) {
        return QStringLiteral("MAJ");
    }
    if (normalized == QStringLiteral("input")) {
        return QStringLiteral("IN");
    }
    if (normalized == QStringLiteral("output")) {
        return QStringLiteral("OUT");
    }
    if (normalized == QStringLiteral("fanout")) {
        return QStringLiteral("FAN");
    }
    if (normalized == QStringLiteral("redundancy")) {
        return QStringLiteral("BUF");
    }
    return normalized.toUpper();
}

QColor fillColorForType(const QString &type)
{
    const QString normalized = normalizedType(type);
    if (normalized == QStringLiteral("input")) {
        return QColor(218, 246, 239);
    }
    if (normalized == QStringLiteral("output")) {
        return QColor(255, 239, 199);
    }
    if (normalized == QStringLiteral("not") || normalized == QStringLiteral("nand") ||
        normalized == QStringLiteral("nor") || normalized == QStringLiteral("xnor")) {
        return QColor(255, 226, 232);
    }
    if (normalized == QStringLiteral("maj")) {
        return QColor(233, 226, 255);
    }
    if (normalized == QStringLiteral("fanout")) {
        return QColor(226, 244, 255);
    }
    if (normalized == QStringLiteral("wire") || normalized == QStringLiteral("redundancy")) {
        return QColor(238, 242, 247);
    }
    return QColor(226, 238, 255);
}

QColor strokeColorForType(const QString &type)
{
    const QString normalized = normalizedType(type);
    if (normalized == QStringLiteral("input")) {
        return QColor(25, 134, 108);
    }
    if (normalized == QStringLiteral("output")) {
        return QColor(185, 118, 0);
    }
    if (normalized == QStringLiteral("not") || normalized == QStringLiteral("nand") ||
        normalized == QStringLiteral("nor") || normalized == QStringLiteral("xnor")) {
        return QColor(192, 54, 82);
    }
    if (normalized == QStringLiteral("maj")) {
        return QColor(108, 76, 196);
    }
    if (normalized == QStringLiteral("fanout")) {
        return QColor(46, 112, 162);
    }
    if (normalized == QStringLiteral("wire") || normalized == QStringLiteral("redundancy")) {
        return QColor(91, 104, 124);
    }
    return QColor(50, 96, 160);
}

qreal pinOffset(int order, int count)
{
    if (count <= 1) {
        return 0.0;
    }

    const qreal usableHeight = kNodeHeight - 18.0;
    const qreal step = usableHeight / static_cast<qreal>(count - 1);
    return -usableHeight / 2.0 + qBound(0, order, count - 1) * step;
}

QString pinBucketKey(int nodeIndex, PinSide side, QChar role)
{
    return QStringLiteral("%1:%2:%3")
        .arg(nodeIndex)
        .arg(static_cast<int>(side))
        .arg(role);
}

QPointF schematicPointForGrid(const QPoint &point, bool logicOnly = false)
{
    // A logic level uses two columns, reserving the midpoint for wire bends.
    const qreal stepX = logicOnly ? kXStep / 2 : kXStep;
    const qreal stepY = logicOnly ? kYStep * 2 / 3 : kYStep;
    return QPointF(90.0 + point.x() * stepX, 80.0 + point.y() * stepY);
}

QRectF clockCellRectForGrid(const QPoint &point)
{
    const QPointF center = schematicPointForGrid(point);
    return QRectF(center.x() - kClockCellSize / 2.0,
                  center.y() - kClockCellSize / 2.0,
                  kClockCellSize,
                  kClockCellSize);
}

QColor wireColor(bool logicOnly)
{
    // Keep the same slate hue, with stronger contrast over dark clock zones.
    return logicOnly ? QColor(78, 91, 110) : QColor(31, 44, 63);
}

// Clocks are passive decoration. Keep one item with spatially grouped cells
// instead of inserting a rectangle and a text item per zone into the scene.
class SchematicClockLayer final : public QGraphicsItem
{
public:
    SchematicClockLayer(const QVector<CircuitSchematicView::ClockRecord> &clocks,
                        const QVector<CircuitSchematicView::NodeRecord> &nodes,
                        const QVector<CircuitSchematicView::EdgeRecord> &edges)
    {
        setFlag(ItemUsesExtendedStyleOption);
        setAcceptedMouseButtons(Qt::NoButton);
        setZValue(-20.0);
        constexpr int blockSize = 32;
        QSet<QPair<int, int>> seen;
        seen.reserve(clocks.size());
        const auto append = [&](const QPoint &pos, int phase) {
            const auto key = qMakePair(pos.x(), pos.y());
            if (seen.contains(key)) return;
            seen.insert(key);
            auto &block = blocks[{pos.x() / blockSize, pos.y() / blockSize}];
            block.cells.append({pos, phase});
            block.bounds |= clockCellRectForGrid(pos);
        };
        for (const auto &clock : clocks) append(clock.gridPos, clock.phase);
        for (const auto &node : nodes) append(node.gridPos, -1);
        for (const auto &edge : edges)
            for (const auto &pos : edge.routePath) append(pos, -1);
        for (const auto &block : std::as_const(blocks)) bounds |= block.bounds;
    }

    QRectF boundingRect() const override { return bounds.adjusted(-0.5, -0.5, 0.5, 0.5); }

    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *) override
    {
        const qreal cellPixels = kClockCellSize *
            QStyleOptionGraphicsItem::levelOfDetailFromTransform(painter->worldTransform());
        if (cellPixels < 6.0) return;
        const bool labels = cellPixels >= 36.0;
        const QRectF exposed = option->exposedRect.adjusted(-0.5, -0.5, 0.5, 0.5);
        const QPen outline(QColor(188, 198, 211), 1.0);
        if (labels) {
            auto font = painter->font();
            font.setPointSize(7);
            font.setBold(true);
            painter->setFont(font);
        }
        for (const auto &block : std::as_const(blocks)) {
            if (!exposed.intersects(block.bounds)) continue;
            for (const auto &cell : block.cells) {
                const QRectF rect = clockCellRectForGrid(cell.gridPos);
                if (!exposed.intersects(rect)) continue;
                painter->setPen(outline);
                const auto &fill = qca_palette::zone(cell.phase);
                painter->setBrush(fill);
                painter->drawRect(rect);
                if (labels) {
                    painter->setPen(fill.lightness() < 160 ? QColor(12, 18, 26) : QColor(52, 66, 85));
                    painter->drawText(rect.adjusted(6, 4, 0, 0), Qt::AlignLeft | Qt::AlignTop,
                                      cell.phase >= 0 ? QStringLiteral("P%1").arg(cell.phase)
                                                      : QStringLiteral("P-"));
                }
            }
        }
    }

private:
    struct Block {
        QRectF bounds;
        QVector<CircuitSchematicView::ClockRecord> cells;
    };
    QRectF bounds;
    QHash<QPair<int, int>, Block> blocks;
};

PinSide sideForDelta(const QPoint &delta)
{
    if (qAbs(delta.x()) >= qAbs(delta.y())) {
        return delta.x() < 0 ? PinSide::Left : PinSide::Right;
    }
    return delta.y() < 0 ? PinSide::Top : PinSide::Bottom;
}

bool nearbySchematicNodes(const QPointF &source, const QPointF &sink)
{
    const qreal dx = qAbs(source.x() - sink.x());
    const qreal dy = qAbs(source.y() - sink.y());
    return (dx > 1.0 || dy > 1.0) &&
           dx <= kXStep + 1.0 &&
           dy <= kYStep + 1.0;
}

bool horizontalFirstFromOutput(PinSide side)
{
    return side == PinSide::Left || side == PinSide::Right;
}

bool horizontalFirstIntoInput(PinSide side)
{
    return side == PinSide::Top || side == PinSide::Bottom;
}

void appendLineIfNeeded(QPainterPath &path, const QPointF &target, QPointF &penultimate)
{
    const QPointF current = path.currentPosition();
    if (QLineF(current, target).length() <= 1.0) {
        return;
    }
    // A routed wire lists every clock cell it visits. Collapse straight runs
    // before stroking, hit-testing and looking for crossings, keeping U-turns.
    const QPointF previous = current - penultimate;
    const QPointF next = target - current;
    if (((previous.x() == 0 && next.x() == 0) || (previous.y() == 0 && next.y() == 0)) &&
        QPointF::dotProduct(previous, next) > 0) {
        path.setElementPositionAt(path.elementCount() - 1, target.x(), target.y());
        return;
    }
    penultimate = current;
    path.lineTo(target);
}

void appendOrthogonalPath(QPainterPath &path,
                          const QPointF &target,
                          bool horizontalFirst,
                          QPointF &penultimate)
{
    const QPointF current = path.currentPosition();
    if (QLineF(current, target).length() <= 1.0) {
        return;
    }

    constexpr qreal kAxisTolerance = 0.5;
    if (qAbs(current.x() - target.x()) <= kAxisTolerance ||
        qAbs(current.y() - target.y()) <= kAxisTolerance) {
        appendLineIfNeeded(path, target, penultimate);
        return;
    }

    const QPointF bend = horizontalFirst
        ? QPointF(target.x(), current.y())
        : QPointF(current.x(), target.y());
    appendLineIfNeeded(path, bend, penultimate);
    appendLineIfNeeded(path, target, penultimate);
}


PinSide sourceSideForEdge(const CircuitSchematicView::EdgeRecord &edge,
                          const QHash<int, CircuitSchematicView::NodeRecord> &nodesByIndex)
{
    if (edge.routePath.size() >= 2) {
        return sideForDelta(edge.routePath[1] - edge.routePath[0]);
    }

    const auto source = nodesByIndex.value(edge.source);
    const auto sink = nodesByIndex.value(edge.sink);
    return sideForDelta(sink.gridPos - source.gridPos);
}

PinSide sinkSideForEdge(const CircuitSchematicView::EdgeRecord &edge,
                        const QHash<int, CircuitSchematicView::NodeRecord> &nodesByIndex)
{
    if (edge.routePath.size() >= 2) {
        return sideForDelta(edge.routePath[edge.routePath.size() - 2] -
                            edge.routePath[edge.routePath.size() - 1]);
    }

    const auto source = nodesByIndex.value(edge.source);
    const auto sink = nodesByIndex.value(edge.sink);
    return sideForDelta(source.gridPos - sink.gridPos);
}

QPolygonF arrowHeadForSegment(const QPointF &tail, const QPointF &tip)
{
    QLineF line(tail, tip);
    if (line.length() <= 0.1) {
        return {};
    }

    const qreal angle = std::atan2(line.dy(), line.dx());
    constexpr qreal arrowSize = 10.0;
    const QPointF left = tip - QPointF(std::cos(angle - kPi / 7.0) * arrowSize,
                                       std::sin(angle - kPi / 7.0) * arrowSize);
    const QPointF right = tip - QPointF(std::cos(angle + kPi / 7.0) * arrowSize,
                                        std::sin(angle + kPi / 7.0) * arrowSize);
    QPolygonF polygon;
    polygon << tip << left << right;
    return polygon;
}

struct DrawnEdgeRecord {
    int source = -1;
    int sink = -1;
    QPainterPath path;
};

bool nearPoint(const QPointF &left, const QPointF &right, qreal tolerance = 2.0)
{
    return QLineF(left, right).length() <= tolerance;
}

bool crossingAtPathTerminal(const QPointF &crossing, const QPainterPath &path)
{
    if (path.elementCount() < 1) {
        return false;
    }

    const QPointF start(path.elementAt(0).x, path.elementAt(0).y);
    const QPointF end(path.elementAt(path.elementCount() - 1).x,
                      path.elementAt(path.elementCount() - 1).y);
    return nearPoint(crossing, start, 8.0) || nearPoint(crossing, end, 8.0);
}

// Index wires once, then enumerate only the crossings that can be seen.
// A large layout can have millions of crossings even with just 10k edges.
class SchematicJumpLayer final : public QGraphicsItem
{
    struct Segment {
        QLineF line;
        int edge;
    };
    QVector<DrawnEdgeRecord> edges;
    QVector<Segment> vertical, horizontal;
    QColor ink;
    QRectF bounds;

public:
    SchematicJumpLayer(QVector<DrawnEdgeRecord> drawnEdges, bool logicOnly)
        : edges(std::move(drawnEdges)), ink(wireColor(logicOnly))
    {
        setAcceptedMouseButtons(Qt::NoButton);
        setFlag(ItemUsesExtendedStyleOption);
        setZValue(1.8);
        for (int i = 0; i < edges.size(); ++i) {
            const auto &path = edges[i].path;
            bounds |= path.controlPointRect().adjusted(-9, -9, 9, 9);
            for (int j = 1; j < path.elementCount(); ++j) {
                const QLineF segment(path.elementAt(j - 1), path.elementAt(j));
                if (segment.length() <= 1.0) continue;
                if (qAbs(segment.dx()) <= 0.5) vertical.append({segment, i});
                else if (qAbs(segment.dy()) <= 0.5) horizontal.append({segment, i});
            }
        }
        std::sort(vertical.begin(), vertical.end(), [](const Segment &a, const Segment &b) {
            return a.line.x1() < b.line.x1();
        });
        std::sort(horizontal.begin(), horizontal.end(), [](const Segment &a, const Segment &b) {
            return a.line.y1() < b.line.y1();
        });
    }

    QRectF boundingRect() const override { return bounds; }

    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *) override
    {
        // The 12-unit bridge is subpixel at overview scale.
        if (QStyleOptionGraphicsItem::levelOfDetailFromTransform(painter->worldTransform()) < 0.12)
            return;
        painter->setPen(QPen(ink, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->setBrush(Qt::NoBrush);
        constexpr qreal tolerance = 1.0;
        constexpr qreal radius = 6.0;
        const QRectF view = option->exposedRect.adjusted(-8, -8, 8, 8);
        QPainterPath bridges;
        QSet<int> seen;
        int row = 0;
        auto h = std::lower_bound(horizontal.cbegin(), horizontal.cend(), view.top(),
                                  [](const Segment &s, qreal y) { return s.line.y1() < y; });
        for (; h != horizontal.cend() && h->line.y1() <= view.bottom(); ++h) {
            const qreal xMin = qMax(view.left(), qMin(h->line.x1(), h->line.x2()) - tolerance);
            const qreal xMax = qMin(view.right(), qMax(h->line.x1(), h->line.x2()) + tolerance);
            if (xMin > xMax) continue;
            const qreal y = h->line.y1();
            if (row != qRound(y * 10)) {
                row = qRound(y * 10);
                seen.clear();
            }
            auto it = std::lower_bound(vertical.cbegin(), vertical.cend(), xMin,
                                       [](const Segment &v, qreal x) { return v.line.x1() < x; });
            for (; it != vertical.cend() && it->line.x1() <= xMax; ++it) {
                if (y < qMin(it->line.y1(), it->line.y2()) - tolerance ||
                    y > qMax(it->line.y1(), it->line.y2()) + tolerance) continue;
                const auto &a = edges.at(h->edge);
                const auto &b = edges.at(it->edge);
                if (a.source == b.source || a.sink == b.sink) continue;
                const qreal x = it->line.x1();
                if (crossingAtPathTerminal({x, y}, a.path) || crossingAtPathTerminal({x, y}, b.path))
                    continue;
                const int key = qRound(x * 10);
                if (seen.contains(key)) continue;
                seen.insert(key);
                bridges.moveTo(x - radius, y);
                bridges.cubicTo(x - radius * 0.55, y - radius * 0.95,
                                x + radius * 0.55, y - radius * 0.95,
                                x + radius, y);
                // Export may request the whole scene in one paint call.
                if (bridges.elementCount() >= 4096) {
                    painter->drawPath(bridges);
                    bridges = QPainterPath();
                }
            }
        }
        if (!bridges.isEmpty()) painter->drawPath(bridges);
    }
};
} // namespace

class CircuitSchematicNodeItem : public QGraphicsItem
{
public:
    CircuitSchematicNodeItem(const CircuitSchematicView::NodeRecord &record, bool logic)
        : node(record),
          normalizedNodeType(normalizedType(record.type)),
          logicOnly(logic)
    {
        setFlags(QGraphicsItem::ItemIsSelectable);
        setAcceptHoverEvents(true);
        setData(kNodeIndexRole, node.index);
        const auto info = QStringLiteral("#%1  %2\n%3").arg(node.index).arg(node.name).arg(node.type);
        setToolTip(logicOnly ? info : info + QStringLiteral("  (%1,%2)").arg(node.gridPos.x()).arg(node.gridPos.y()));
    }

    int nodeIndex() const
    {
        return node.index;
    }

    void setNodeLabelVisible(bool visible)
    {
        if (labelVisible == visible) {
            return;
        }
        labelVisible = visible;
        update();
    }

    void markBottomPin() { hasBottomPin = true; }

    QPointF inputAnchor(PinSide side, int order, int count) const
    {
        return anchor(side, order, count);
    }

    QPointF outputAnchor(PinSide side, int order, int count) const
    {
        auto point = anchor(side, order, count);
        // A crossed pair of fan-outs otherwise shares the exact same
        // horizontal wire between the two bends on adjacent levels.
        if (logicOnly) point.ry() -= pinOffset(order, count) * 0.6;
        return point;
    }

    QRectF boundingRect() const override
    {
        return QRectF(-kNodeWidth / 2.0,
                      -kNodeHeight / 2.0,
                      kNodeWidth,
                      kNodeHeight + 24.0);
    }

    QPainterPath shape() const override
    {
        QPainterPath path;
        path.addRoundedRect(QRectF(-kNodeWidth / 2.0,
                                   -kNodeHeight / 2.0,
                                   kNodeWidth,
                                   kNodeHeight).adjusted(-4.0, -4.0, 4.0, 4.0),
                            8.0,
                            8.0);
        return path;
    }

    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget) override
    {
        Q_UNUSED(option);
        Q_UNUSED(widget);

        painter->setRenderHint(QPainter::Antialiasing, true);

        const qreal lod = QStyleOptionGraphicsItem::levelOfDetailFromTransform(painter->worldTransform());
        const QColor stroke = strokeColorForType(normalizedNodeType);
        if (lod * kNodeWidth < 8.0) {
            // At fit scale a gate can be smaller than a pixel. Preserve its
            // type color and selection without rendering unreadable text.
            QPen dot(isSelected() ? QColor(224, 36, 76) : stroke,
                     isSelected() ? 4.0 : qMax<qreal>(1.5, lod * 48.0), Qt::SolidLine, Qt::RoundCap);
            dot.setCosmetic(true);
            painter->setPen(dot);
            painter->drawPoint(QPointF(0, 0));
            return;
        }
        QPen pen(stroke, isSelected() ? 3.2 : 2.0);
        pen.setWidthF(qMax(pen.widthF(), 0.8 / lod));
        pen.setJoinStyle(Qt::RoundJoin);
        pen.setCapStyle(Qt::RoundCap);

        painter->setPen(pen);
        painter->setBrush(fillColorForType(normalizedNodeType));
        drawSymbol(painter);

        if (isSelected()) {
            QPen glow(QColor(224, 36, 76, 150), 4.0);
            glow.setJoinStyle(Qt::RoundJoin);
            painter->setPen(glow);
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(boundingRect().adjusted(-6.0, -6.0, 6.0, 6.0), 10.0, 10.0);
        }

        if (lod >= 0.3) drawText(painter);
    }

private:
    QPointF anchor(PinSide side, int order, int count) const
    {
        const qreal offset = pinOffset(order, count);
        switch (side) {
            case PinSide::Left:
                return pos() + QPointF(-kNodeWidth / 2.0, offset);
            case PinSide::Right:
                return pos() + QPointF(kNodeWidth / 2.0, offset);
            case PinSide::Top:
                return pos() + QPointF(offset, -kNodeHeight / 2.0);
            case PinSide::Bottom:
                return pos() + QPointF(offset, kNodeHeight / 2.0);
        }
        return pos();
    }

    void drawAndGate(QPainter *painter, bool outputBubble)
    {
        QPainterPath path;
        path.moveTo(-34.0, -22.0);
        path.lineTo(-6.0, -22.0);
        path.cubicTo(22.0, -22.0, 36.0, -12.0, 36.0, 0.0);
        path.cubicTo(36.0, 12.0, 22.0, 22.0, -6.0, 22.0);
        path.lineTo(-34.0, 22.0);
        path.closeSubpath();
        painter->drawPath(path);
        if (outputBubble) {
            painter->drawEllipse(QPointF(42.0, 0.0), 5.2, 5.2);
        }
    }

    void drawOrGate(QPainter *painter, bool xorInputCurve, bool outputBubble)
    {
        QPainterPath path;
        path.moveTo(-36.0, -23.0);
        path.cubicTo(-12.0, -19.0, 21.0, -23.0, 38.0, 0.0);
        path.cubicTo(21.0, 23.0, -12.0, 19.0, -36.0, 23.0);
        path.cubicTo(-20.0, 8.0, -20.0, -8.0, -36.0, -23.0);
        path.closeSubpath();
        painter->drawPath(path);

        if (xorInputCurve) {
            QPainterPath xorCurve;
            xorCurve.moveTo(-43.0, -22.0);
            xorCurve.cubicTo(-27.0, -8.0, -27.0, 8.0, -43.0, 22.0);
            painter->drawPath(xorCurve);
        }
        if (outputBubble) {
            painter->drawEllipse(QPointF(44.0, 0.0), 5.2, 5.2);
        }
    }

    void drawNotGate(QPainter *painter)
    {
        QPolygonF triangle;
        triangle << QPointF(-34.0, -24.0) << QPointF(-34.0, 24.0) << QPointF(20.0, 0.0);
        painter->drawPolygon(triangle);
        painter->drawEllipse(QPointF(29.0, 0.0), 6.0, 6.0);
    }

    void drawBufferGate(QPainter *painter)
    {
        QPolygonF triangle;
        triangle << QPointF(-34.0, -24.0) << QPointF(-34.0, 24.0) << QPointF(30.0, 0.0);
        painter->drawPolygon(triangle);
    }

    void drawMajGate(QPainter *painter)
    {
        QPolygonF hex;
        hex << QPointF(-28.0, -24.0)
            << QPointF(22.0, -24.0)
            << QPointF(38.0, 0.0)
            << QPointF(22.0, 24.0)
            << QPointF(-28.0, 24.0)
            << QPointF(-40.0, 0.0);
        painter->drawPolygon(hex);
    }

    void drawFanoutGate(QPainter *painter)
    {
        painter->drawEllipse(QPointF(0.0, 0.0), 25.0, 20.0);
        painter->drawLine(QPointF(-30.0, 0.0), QPointF(-8.0, 0.0));
        painter->drawLine(QPointF(5.0, 0.0), QPointF(34.0, -18.0));
        painter->drawLine(QPointF(5.0, 0.0), QPointF(34.0, 18.0));
    }

    void drawPort(QPainter *painter, bool output)
    {
        QPolygonF port;
        if (output) {
            port << QPointF(-38.0, -22.0)
                 << QPointF(20.0, -22.0)
                 << QPointF(38.0, 0.0)
                 << QPointF(20.0, 22.0)
                 << QPointF(-38.0, 22.0);
        } else {
            port << QPointF(-38.0, 0.0)
                 << QPointF(-20.0, -22.0)
                 << QPointF(38.0, -22.0)
                 << QPointF(38.0, 22.0)
                 << QPointF(-20.0, 22.0);
        }
        painter->drawPolygon(port);
    }

    void drawWireNode(QPainter *painter)
    {
        painter->drawRoundedRect(QRectF(-36.0, -18.0, 72.0, 36.0), 8.0, 8.0);
        painter->drawLine(QPointF(-28.0, 0.0), QPointF(28.0, 0.0));
    }

    void drawSymbol(QPainter *painter)
    {
        if (normalizedNodeType == QStringLiteral("input")) {
            drawPort(painter, false);
        } else if (normalizedNodeType == QStringLiteral("output")) {
            drawPort(painter, true);
        } else if (normalizedNodeType == QStringLiteral("and")) {
            drawAndGate(painter, false);
        } else if (normalizedNodeType == QStringLiteral("nand")) {
            drawAndGate(painter, true);
        } else if (normalizedNodeType == QStringLiteral("or")) {
            drawOrGate(painter, false, false);
        } else if (normalizedNodeType == QStringLiteral("nor")) {
            drawOrGate(painter, false, true);
        } else if (normalizedNodeType == QStringLiteral("xor")) {
            drawOrGate(painter, true, false);
        } else if (normalizedNodeType == QStringLiteral("xnor")) {
            drawOrGate(painter, true, true);
        } else if (normalizedNodeType == QStringLiteral("not")) {
            drawNotGate(painter);
        } else if (normalizedNodeType == QStringLiteral("maj")) {
            drawMajGate(painter);
        } else if (normalizedNodeType == QStringLiteral("fanout")) {
            drawFanoutGate(painter);
        } else if (normalizedNodeType == QStringLiteral("wire")) {
            drawWireNode(painter);
        } else if (normalizedNodeType == QStringLiteral("redundancy")) {
            drawBufferGate(painter);
        } else {
            painter->drawRoundedRect(QRectF(-38.0, -22.0, 76.0, 44.0), 8.0, 8.0);
        }
    }

    QRectF typeLabelRect() const
    {
        if (normalizedNodeType == QStringLiteral("not")) {
            return QRectF(-34.0, -10.0, 54.0, 20.0);
        }
        return QRectF(-31.0, -11.0, 62.0, 18.0);
    }

    void drawText(QPainter *painter)
    {
        painter->setPen(logicOnly ? QColor(25, 32, 44) : QColor(12, 18, 26));

        QFont typeFont = painter->font();
        typeFont.setBold(true);
        typeFont.setPixelSize(logicOnly ? 14 : 11);
        painter->setFont(typeFont);
        painter->drawText(typeLabelRect(),
                          Qt::AlignCenter,
                          displayType(normalizedNodeType));

        if (!labelVisible) return;
        QFont nameFont = painter->font();
        nameFont.setBold(false);
        nameFont.setPixelSize(logicOnly ? 13 : 10);
        painter->setFont(nameFont);
        const QFontMetricsF metrics(nameFont);
        const QString label = logicOnly ? node.name : QStringLiteral("#%1 %2").arg(node.index).arg(node.name);
        if (hasBottomPin) {
            // Only mask the wire directly underneath the text, including on export.
            painter->setBackground(qca_palette::zone(1));
            painter->setBackgroundMode(Qt::OpaqueMode);
        }
        painter->drawText(QRectF(-40.0, 29.0, 80.0, 18.0),
                          Qt::AlignCenter,
                          metrics.elidedText(label, Qt::ElideRight, 78.0));
    }

    CircuitSchematicView::NodeRecord node;
    QString normalizedNodeType;
    bool logicOnly;
    bool labelVisible = true;
    bool hasBottomPin = false;
};

class CircuitSchematicEdgeItem : public QGraphicsPathItem
{
public:
    CircuitSchematicEdgeItem(const QPainterPath &path, int source, int sink, bool logicOnly)
        : QGraphicsPathItem(path), logicOnly(logicOnly)
    {
        setFlag(QGraphicsItem::ItemIsSelectable);
        setAcceptHoverEvents(true);
        setData(kEdgeSourceRole, source);
        setData(kEdgeSinkRole, sink);
        setToolTip(QStringLiteral("%1 -> %2").arg(source).arg(sink));
        setZValue(0.0);
    }

    QPainterPath shape() const override
    {
        QPainterPathStroker stroker;
        stroker.setWidth(12.0);
        stroker.setCapStyle(Qt::RoundCap);
        stroker.setJoinStyle(Qt::RoundJoin);
        return stroker.createStroke(path());
    }

    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget) override
    {
        Q_UNUSED(widget);
        painter->setRenderHint(QPainter::Antialiasing, true);
        QPen linePen(isSelected() ? QColor(224, 36, 76) : wireColor(logicOnly),
                     isSelected() ? 3.4 : 2.0);
        const qreal lod = QStyleOptionGraphicsItem::levelOfDetailFromTransform(painter->worldTransform());
        const qreal minWidth = isSelected() ? 1.8 : 0.7;
        if (linePen.widthF() * lod < minWidth) {
            linePen.setCosmetic(true);
            linePen.setWidthF(minWidth);
        }
        linePen.setCapStyle(Qt::RoundCap);
        linePen.setJoinStyle(Qt::RoundJoin);
        painter->setPen(linePen);
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(path());

        if (option != nullptr && (option->state & QStyle::State_MouseOver)) {
            QPen hoverPen(QColor(224, 36, 76, 90), 7.0);
            hoverPen.setCapStyle(Qt::RoundCap);
            hoverPen.setJoinStyle(Qt::RoundJoin);
            painter->setPen(hoverPen);
            painter->drawPath(path());
        }
    }

private:
    bool logicOnly;
};

CircuitSchematicView::CircuitSchematicView(QWidget *parent)
    : QGraphicsView(parent),
      schematicScene(new QGraphicsScene(this))
{
    setObjectName(QStringLiteral("circuitSchematicView"));
    setScene(schematicScene);
    setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    setDragMode(QGraphicsView::ScrollHandDrag);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setResizeAnchor(QGraphicsView::AnchorViewCenter);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setBackgroundBrush(QColor(250, 252, 255));

    connect(schematicScene, &QGraphicsScene::selectionChanged,
            this, &CircuitSchematicView::handleSelectionChanged);
}

void CircuitSchematicView::setCircuit(const QString &circuitName,
                                      const QVector<NodeRecord> &nodes,
                                      const QVector<EdgeRecord> &edges,
                                      const QVector<ClockRecord> &clockGrid, bool logicOnly)
{
    Q_UNUSED(circuitName);
    clearCircuit();

    if (nodes.isEmpty() && clockGrid.isEmpty()) {
        schematicScene->setSceneRect(QRectF(0.0, 0.0, 240.0, 160.0));
        fitToCircuit();
        return;
    }

    QHash<int, NodeRecord> nodesByIndex;
    QHash<QString, QVector<int>> pinBuckets;
    for (const auto &node : nodes) {
        nodesByIndex.insert(node.index, node);
    }
    for (int edgeIndex = 0; edgeIndex < edges.size(); ++edgeIndex) {
        const auto &edge = edges[edgeIndex];
        if (!nodesByIndex.contains(edge.source) || !nodesByIndex.contains(edge.sink)) {
            continue;
        }
        const PinSide sourceSide = sourceSideForEdge(edge, nodesByIndex);
        const PinSide sinkSide = sinkSideForEdge(edge, nodesByIndex);
        pinBuckets[pinBucketKey(edge.source, sourceSide, QChar('o'))].push_back(edgeIndex);
        pinBuckets[pinBucketKey(edge.sink, sinkSide, QChar('i'))].push_back(edgeIndex);
    }

    if (!logicOnly)
        schematicScene->addItem(new SchematicClockLayer(clockGrid, nodes, edges));

    auto routeSortKey = [&edges, &nodesByIndex, logicOnly](int edgeIndex, bool sourceRole) {
        const auto &edge = edges[edgeIndex];
        if (!logicOnly && edge.routePath.size() >= 2) {
            const QPoint adjacent = sourceRole
                ? edge.routePath[1]
                : edge.routePath[edge.routePath.size() - 2];
            return adjacent.y() * 10000 + adjacent.x();
        }
        const int nodeIndex = sourceRole ? edge.sink : edge.source;
        const auto node = nodesByIndex.value(nodeIndex);
        return node.gridPos.y() * 10000 + node.gridPos.x();
    };
    for (auto it = pinBuckets.begin(); it != pinBuckets.end(); ++it) {
        const bool sourceRole = it.key().endsWith(QStringLiteral(":o"));
        std::sort(it.value().begin(), it.value().end(), [&](int left, int right) {
            return routeSortKey(left, sourceRole) < routeSortKey(right, sourceRole);
        });
    }

    for (const auto &node : nodes) {
        auto *item = new CircuitSchematicNodeItem(node, logicOnly);
        item->setNodeLabelVisible(showNodeLabels);
        item->setPos(schematicPointForGrid(node.gridPos, logicOnly));
        item->setZValue(2.0);
        schematicScene->addItem(item);
        nodeItems.insert(node.index, item);
    }

    QVector<DrawnEdgeRecord> drawnEdges;
    drawnEdges.reserve(edges.size());
    for (int edgeIndex = 0; edgeIndex < edges.size(); ++edgeIndex) {
        const auto &edge = edges[edgeIndex];
        CircuitSchematicNodeItem *sourceItem = nodeItems.value(edge.source, nullptr);
        CircuitSchematicNodeItem *sinkItem = nodeItems.value(edge.sink, nullptr);
        if (sourceItem != nullptr && sinkItem != nullptr) {
            const PinSide sourceSide = sourceSideForEdge(edge, nodesByIndex);
            const PinSide sinkSide = sinkSideForEdge(edge, nodesByIndex);
            const QVector<int> sourceBucket = pinBuckets.value(pinBucketKey(edge.source, sourceSide, QChar('o')));
            const QVector<int> sinkBucket = pinBuckets.value(pinBucketKey(edge.sink, sinkSide, QChar('i')));
            const QPainterPath path = addEdge(sourceItem,
                                              sinkItem,
                                              edge,
                                              sourceBucket.indexOf(edgeIndex),
                                              qMax(1, sourceBucket.size()),
                                              sinkBucket.indexOf(edgeIndex),
                                              qMax(1, sinkBucket.size()),
                                              logicOnly);
            drawnEdges.push_back({edge.source, edge.sink, path});
        }
    }
    // Keep the existing limit on decorations for live Verilog previews.
    if (!drawnEdges.isEmpty() && (!logicOnly || drawnEdges.size() <= 512))
        schematicScene->addItem(new SchematicJumpLayer(std::move(drawnEdges), logicOnly));

    schematicScene->setSceneRect(schematicScene->itemsBoundingRect().adjusted(-28.0, -28.0, 28.0, 28.0));
    emit circuitAvailable(true);
    fitToCircuit();
}

void CircuitSchematicView::clearCircuit()
{
    suppressSelectionSignal = true;
    schematicScene->clear();
    nodeItems.clear();
    suppressSelectionSignal = false;
    emit circuitAvailable(false);
}

void CircuitSchematicView::selectNode(int nodeIndex)
{
    CircuitSchematicNodeItem *item = nodeItems.value(nodeIndex, nullptr);
    if (item == nullptr) {
        return;
    }

    suppressSelectionSignal = true;
    schematicScene->clearSelection();
    item->setSelected(true);
    suppressSelectionSignal = false;
    centerOn(item);
}

void CircuitSchematicView::zoomIn()
{
    zoomBy(1.18);
}

void CircuitSchematicView::zoomOut()
{
    zoomBy(1.0 / 1.18);
}

void CircuitSchematicView::fitToCircuit()
{
    // Scrollbars change the viewport size. Letting them appear during a fit
    // can cause an endless resize / fit cycle at particular aspect ratios.
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    userAdjustedZoom = false;
    fitCircuit();
}

void CircuitSchematicView::setNodeLabelsVisible(bool visible)
{
    if (showNodeLabels == visible) {
        return;
    }

    showNodeLabels = visible;
    for (CircuitSchematicNodeItem *item : nodeItems) {
        if (item != nullptr) {
            item->setNodeLabelVisible(visible);
        }
    }
    schematicScene->setSceneRect(schematicScene->itemsBoundingRect().adjusted(-28.0, -28.0, 28.0, 28.0));
    if (!userAdjustedZoom) {
        fitCircuit();
    }
}

bool CircuitSchematicView::nodeLabelsVisible() const
{
    return showNodeLabels;
}

void CircuitSchematicView::clearSelectionState()
{
    if (schematicScene == nullptr) {
        return;
    }

    suppressSelectionSignal = true;
    schematicScene->clearSelection();
    suppressSelectionSignal = false;
    pressedNodeIndex = -1;
    pressedEdgeSource = -1;
    pressedEdgeSink = -1;
}

void CircuitSchematicView::mousePressEvent(QMouseEvent *event)
{
    pressedNodeIndex = -1;
    pressedEdgeSource = -1;
    pressedEdgeSink = -1;

    if (event != nullptr && event->button() == Qt::LeftButton) {
        const QList<QGraphicsItem*> pressedItems = items(event->pos());
        for (QGraphicsItem *item : pressedItems) {
            if (item == nullptr) {
                continue;
            }

            const QVariant nodeIndex = item->data(kNodeIndexRole);
            if (nodeIndex.isValid()) {
                pressedNodeIndex = nodeIndex.toInt();
                break;
            }

            const QVariant sourceIndex = item->data(kEdgeSourceRole);
            const QVariant sinkIndex = item->data(kEdgeSinkRole);
            if (sourceIndex.isValid() && sinkIndex.isValid()) {
                pressedEdgeSource = sourceIndex.toInt();
                pressedEdgeSink = sinkIndex.toInt();
                break;
            }
        }
    }

    QGraphicsView::mousePressEvent(event);
}

bool CircuitSchematicView::exportToSvg(const QString &filePath) const
{
    if (filePath.trimmed().isEmpty() || schematicScene == nullptr ||
        schematicScene->items().isEmpty()) {
        return false;
    }

    const QRectF contentRect = schematicScene->itemsBoundingRect().adjusted(-28.0, -28.0, 28.0, 28.0);
    if (!contentRect.isValid() || contentRect.isEmpty()) {
        return false;
    }

    const QSize svgSize(qMax(1, static_cast<int>(std::ceil(contentRect.width()))),
                        qMax(1, static_cast<int>(std::ceil(contentRect.height()))));

    QSvgGenerator svgGenerator;
    svgGenerator.setFileName(filePath);
    svgGenerator.setSize(svgSize);
    svgGenerator.setViewBox(QRect(QPoint(0, 0), svgSize));
    svgGenerator.setTitle(QStringLiteral("iFCN circuit structure"));
    svgGenerator.setDescription(QStringLiteral("Circuit structure schematic exported by iFCN."));

    QPainter painter(&svgGenerator);
    if (!painter.isActive()) {
        return false;
    }
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.fillRect(QRectF(QPointF(0.0, 0.0), QSizeF(svgSize)), QColor(250, 252, 255));
    schematicScene->render(&painter,
                           QRectF(QPointF(0.0, 0.0), QSizeF(svgSize)),
                           contentRect);
    painter.end();
    return true;
}

bool CircuitSchematicView::exportToPdf(const QString &filePath) const
{
    if (filePath.trimmed().isEmpty() || schematicScene == nullptr ||
        schematicScene->items().isEmpty()) {
        return false;
    }

    const QRectF contentRect = schematicScene->itemsBoundingRect().adjusted(-28.0, -28.0, 28.0, 28.0);
    if (!contentRect.isValid() || contentRect.isEmpty()) {
        return false;
    }

    const QSizeF pageSize(qMax<qreal>(1.0, std::ceil(contentRect.width())),
                          qMax<qreal>(1.0, std::ceil(contentRect.height())));
    QPdfWriter pdfWriter(filePath);
    pdfWriter.setResolution(72);
    pdfWriter.setTitle(QStringLiteral("iFCN circuit structure"));
    pdfWriter.setCreator(QStringLiteral("iFCN"));
    pdfWriter.setPageSize(QPageSize(pageSize, QPageSize::Point, QStringLiteral("iFCN circuit structure")));
    pdfWriter.setPageMargins(QMarginsF(0.0, 0.0, 0.0, 0.0), QPageLayout::Point);

    QPainter painter(&pdfWriter);
    if (!painter.isActive()) {
        return false;
    }
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::TextAntialiasing);
    painter.fillRect(QRectF(QPointF(0.0, 0.0), pageSize), QColor(250, 252, 255));
    schematicScene->render(&painter,
                           QRectF(QPointF(0.0, 0.0), pageSize),
                           contentRect,
                           Qt::IgnoreAspectRatio);
    painter.end();
    return true;
}

void CircuitSchematicView::resizeEvent(QResizeEvent *event)
{
    QGraphicsView::resizeEvent(event);
    if (!userAdjustedZoom) {
        fitCircuit();
    }
}

void CircuitSchematicView::wheelEvent(QWheelEvent *event)
{
    const auto factor = WheelZoom::factor(*event);
    if (factor == 1.0) {
        QGraphicsView::wheelEvent(event);
        return;
    }

    zoomBy(factor);
    event->accept();
}

void CircuitSchematicView::mouseReleaseEvent(QMouseEvent *event)
{
    QGraphicsView::mouseReleaseEvent(event);

    if (event == nullptr || event->button() != Qt::LeftButton) {
        return;
    }

    if (pressedNodeIndex >= 0) {
        selectNode(pressedNodeIndex);
        emit nodeActivated(pressedNodeIndex);
        pressedNodeIndex = -1;
        pressedEdgeSource = -1;
        pressedEdgeSink = -1;
        return;
    }

    if (pressedEdgeSource >= 0 && pressedEdgeSink >= 0) {
        suppressSelectionSignal = true;
        schematicScene->clearSelection();
        const QList<QGraphicsItem*> clickedItems = items(event->pos());
        for (QGraphicsItem *item : clickedItems) {
            if (item == nullptr) {
                continue;
            }
            const QVariant sourceIndex = item->data(kEdgeSourceRole);
            const QVariant sinkIndex = item->data(kEdgeSinkRole);
            if (sourceIndex.isValid() && sinkIndex.isValid() &&
                sourceIndex.toInt() == pressedEdgeSource &&
                sinkIndex.toInt() == pressedEdgeSink) {
                item->setSelected(true);
                break;
            }
        }
        suppressSelectionSignal = false;
        emit edgeActivated(pressedEdgeSource, pressedEdgeSink);
        pressedNodeIndex = -1;
        pressedEdgeSource = -1;
        pressedEdgeSink = -1;
        return;
    }

    const QList<QGraphicsItem*> clickedItems = items(event->pos());
    for (QGraphicsItem *item : clickedItems) {
        if (item == nullptr) {
            continue;
        }
        const QVariant nodeIndex = item->data(kNodeIndexRole);
        if (nodeIndex.isValid()) {
            suppressSelectionSignal = true;
            schematicScene->clearSelection();
            item->setSelected(true);
            suppressSelectionSignal = false;
            emit nodeActivated(nodeIndex.toInt());
            return;
        }

        const QVariant sourceIndex = item->data(kEdgeSourceRole);
        const QVariant sinkIndex = item->data(kEdgeSinkRole);
        if (sourceIndex.isValid() && sinkIndex.isValid()) {
            suppressSelectionSignal = true;
            schematicScene->clearSelection();
            item->setSelected(true);
            suppressSelectionSignal = false;
            emit edgeActivated(sourceIndex.toInt(), sinkIndex.toInt());
            return;
        }
    }
}

void CircuitSchematicView::handleSelectionChanged()
{
    if (suppressSelectionSignal) {
        return;
    }

    const QList<QGraphicsItem*> selected = schematicScene->selectedItems();
    for (QGraphicsItem *item : selected) {
        const QVariant nodeIndex = item->data(kNodeIndexRole);
        if (nodeIndex.isValid()) {
            emit nodeActivated(nodeIndex.toInt());
            return;
        }

        const QVariant sourceIndex = item->data(kEdgeSourceRole);
        const QVariant sinkIndex = item->data(kEdgeSinkRole);
        if (sourceIndex.isValid() && sinkIndex.isValid()) {
            emit edgeActivated(sourceIndex.toInt(), sinkIndex.toInt());
            return;
        }
    }
}

qreal CircuitSchematicView::fittedScale() const
{
    // Use the padded scene bounds and the space available once the scrollbars
    // disappear. Reserve two pixels per edge for integer scroll positions.
    const QSize available = maximumViewportSize() - QSize(4, 4);
    const QRectF target = schematicScene->sceneRect();
    if (available.isEmpty() || !target.isValid()) return 0.0;
    return qMin(available.width() / target.width(), available.height() / target.height());
}

void CircuitSchematicView::fitCircuit()
{
    const qreal fit = fittedScale();
    if (fit <= 0.0) return;
    setTransform(QTransform::fromScale(fit, fit));
    centerOn(schematicScene->sceneRect().center());
}

void CircuitSchematicView::zoomBy(qreal factor)
{
    const qreal fit = fittedScale();
    if (factor <= 0.0 || fit <= 0.0) return;

    // A wide circuit can fit at well below 0.15. Keep both zoom directions
    // available around the fitted scale, even in a narrow dock.
    const qreal currentZoom = transform().m11();
    const qreal minZoom = std::min({0.15, fit / 2, currentZoom});
    const qreal maxZoom = std::max({5.0, fit * 2, currentZoom});
    const qreal nextZoom = qBound(minZoom, currentZoom * factor, maxZoom);
    if (qFuzzyCompare(nextZoom, currentZoom)) return;

    // Returning to the fitted scale re-enables automatic sizing on splitter moves.
    if (userAdjustedZoom && (qFuzzyCompare(nextZoom, fit) ||
                             (currentZoom > fit && nextZoom < fit) ||
                             (currentZoom < fit && nextZoom > fit))) {
        fitToCircuit();
        return;
    }

    userAdjustedZoom = true;
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    const qreal appliedFactor = nextZoom / currentZoom;
    scale(appliedFactor, appliedFactor);
}

QPainterPath CircuitSchematicView::addEdge(CircuitSchematicNodeItem *sourceItem,
                                           CircuitSchematicNodeItem *sinkItem,
                                           const EdgeRecord &edge,
                                           int sourceOrder,
                                           int sourceCount,
                                           int sinkOrder,
                                           int sinkCount,
                                           bool logicOnly)
{
    const PinSide sourceSide = edge.routePath.size() >= 2
        ? sideForDelta(edge.routePath[1] - edge.routePath[0])
        : (sinkItem->pos().x() >= sourceItem->pos().x() ? PinSide::Right : PinSide::Left);
    const PinSide sinkSide = edge.routePath.size() >= 2
        ? sideForDelta(edge.routePath[edge.routePath.size() - 2] -
                       edge.routePath[edge.routePath.size() - 1])
        : (sourceItem->pos().x() <= sinkItem->pos().x() ? PinSide::Left : PinSide::Right);

    const QPointF start = sourceItem->outputAnchor(sourceSide, qMax(0, sourceOrder), qMax(1, sourceCount));
    const QPointF end = sinkItem->inputAnchor(sinkSide, qMax(0, sinkOrder), qMax(1, sinkCount));

    if (!logicOnly) {
        if (sourceSide == PinSide::Bottom) sourceItem->markBottomPin();
        if (sinkSide == PinSide::Bottom) sinkItem->markBottomPin();
    }

    QPainterPath path(start);
    QPointF penultimate = start;

    const bool followRoutePath = edge.routePath.size() > 2 &&
                                 (logicOnly || !nearbySchematicNodes(sourceItem->pos(), sinkItem->pos()));
    if (logicOnly && edge.routePath.size() == 4) {
        // Adjacent levels share a channel. Split upward and downward bends
        // and use the actual pin heights so fan-in stays visible at the gate.
        const qreal offset = qBound<qreal>(-12, (start.y() - end.y()) / 8, 12);
        const qreal x = (start.x() + end.x()) / 2 + offset;
        appendLineIfNeeded(path, {x, start.y()}, penultimate);
        appendLineIfNeeded(path, {x, end.y()}, penultimate);
        appendLineIfNeeded(path, end, penultimate);
    } else if (logicOnly && edge.routePath.size() == 6) {
        // Approach the selected input pin directly. Visiting the gate's
        // center line first makes a bypass look connected to the next wire.
        const auto out = schematicPointForGrid(edge.routePath.at(2), true);
        const auto in = schematicPointForGrid(edge.routePath.at(3), true);
        appendLineIfNeeded(path, {out.x(), start.y()}, penultimate);
        appendLineIfNeeded(path, out, penultimate);
        appendLineIfNeeded(path, in, penultimate);
        appendLineIfNeeded(path, {in.x(), end.y()}, penultimate);
        appendLineIfNeeded(path, end, penultimate);
    } else if (followRoutePath) {
        for (int index = 1; index < edge.routePath.size() - 1; ++index) {
            const QPointF routePoint = schematicPointForGrid(edge.routePath[index], logicOnly);
            const bool horizontalFirst = index == 1
                ? horizontalFirstFromOutput(sourceSide)
                : qAbs(routePoint.x() - path.currentPosition().x()) >=
                      qAbs(routePoint.y() - path.currentPosition().y());
            appendOrthogonalPath(path, routePoint, horizontalFirst, penultimate);
        }
        appendOrthogonalPath(path, end, horizontalFirstIntoInput(sinkSide), penultimate);
    } else {
        appendOrthogonalPath(path, end, horizontalFirstFromOutput(sourceSide), penultimate);
    }

    auto *wire = new CircuitSchematicEdgeItem(path, edge.source, edge.sink, logicOnly);
    schematicScene->addItem(wire);

    const QPolygonF head = arrowHeadForSegment(penultimate, end);
    if (!head.isEmpty()) {
        auto *arrow = new QGraphicsPolygonItem(head);
        arrow->setFlag(QGraphicsItem::ItemIsSelectable);
        arrow->setData(kEdgeSourceRole, edge.source);
        arrow->setData(kEdgeSinkRole, edge.sink);
        arrow->setPen(Qt::NoPen);
        arrow->setBrush(wireColor(logicOnly));
        arrow->setZValue(1.0);
        schematicScene->addItem(arrow);
    }

    return path;
}
