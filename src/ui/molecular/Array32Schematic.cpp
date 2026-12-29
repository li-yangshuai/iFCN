#include "Array32Schematic.h"
#include "molecular/Array32.h"
#include "molecular/Array32Logic.h"
#include <QApplication>
#include <QContextMenuEvent>
#include <QGraphicsScene>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

using namespace mol::fpga;
namespace ArrayUi
{
QString lutName(int bank, int site)
{
    return QString("L%1_%2").arg(bank).arg(site);
}

QString functionName(int truth)
{
    // Address is 2*B + (B ? A1 : A0).
    static const QStringList names{"0",   "NOR",  "A ∧ ¬B", "¬B",     "¬A ∧ B", "¬A",     "XOR", "NAND",
                                   "AND", "XNOR", "A",      "A ∨ ¬B", "B",      "¬A ∨ B", "OR",  "1"};
    return names.value(truth);
}

int truthTable(const QByteArray &bits, const QString &name)
{
    int value = 0;
    for (int i = 0; i < 4; ++i)
        if (bit(bits, array32().controls.indexOf(name + "_cfg" + QString::number(i))))
            value |= 1 << i;
    return value;
}

QString sourceName(int bank, int source)
{
    if (!bank)
        return "PI" + QString::number(source);
    return source < 8 ? lutName(bank - 1, source) : QString("Z%1_%2").arg(bank).arg(source);
}

QString destinationName(int bank, int destination)
{
    if (bank == 4)
        return "PO" + QString::number(destination);
    const char *pin[] = {".A0", ".A1", ".B", ".P"};
    return lutName(bank, destination / 4) + pin[destination % 4];
}

int blockIndex(const QString &name)
{
    static const auto lookup = [] {
        QHash<QString, int> index;
        const auto &blocks = array32().blocks;
        for (int i = 0; i < blocks.size(); ++i)
            index.insert(blocks[i].name, i);
        return index;
    }();
    return lookup.value(name, -1);
}
} // namespace ArrayUi

using namespace ArrayUi;
namespace
{
constexpr int pitch = 24;
constexpr int extent = 1160;
constexpr int top = 48;
constexpr int nodeWidth = 132;
QRectF body(int bank, int row)
{
    return {184.0 + bank * 220, top + 4.0 * pitch * row - 1, nodeWidth, 74};
}
QPointF sourcePort(int bank, int i)
{
    return !bank ? QPointF(120, top + pitch * i)
                 : QPointF(body(bank - 1, i).right(), body(bank - 1, i).center().y());
}
QPointF sinkPort(int bank, int i)
{
    if (bank == 4)
        return {extent - 120., double(top + pitch * i)};
    const int order[] = {0, 2, 1};
    return body(bank, i / 4).topLeft() + QPointF(0, 13 + 24 * order[i % 4]);
}
void trace(QPainter &p, QPointF a, QPointF b, QColor color, qreal width)
{
    QPainterPath path(a);
    const qreal bend = qMax(24., (b.x() - a.x()) * .58);
    path.cubicTo(a + QPointF(bend, 0), b - QPointF(bend, 0), b);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap));
    p.drawPath(path);
}
const QColor wireColor("#047c82"), active("#1465c0"), ink("#19344c"), muted("#586f83");
} // namespace

Array32Schematic::Array32Schematic(QWidget *parent) : QGraphicsView(parent)
{
    setObjectName("array32Schematic");
    setScene(new QGraphicsScene(this));
    setSceneRect(0, 0, extent, 824);
    setBackgroundBrush(Qt::white);
    setFrameStyle(QFrame::NoFrame);
    setTransformationAnchor(AnchorUnderMouse);
    setResizeAnchor(AnchorViewCenter);
    setDragMode(ScrollHandDrag);
    setMouseTracking(true);
    setMinimumSize(110, 100);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
}

void Array32Schematic::fit()
{
    fitted = true;
    fitInView(sceneRect(), Qt::KeepAspectRatio);
}

void Array32Schematic::zoom(double factor)
{
    const auto current = transform().m11();
    const auto next = qBound(.08, current * factor, 5.);
    fitted = false;
    scale(next / current, next / current);
}

void Array32Schematic::resizeEvent(QResizeEvent *e)
{
    QGraphicsView::resizeEvent(e);
    if (fitted)
        fit();
}

void Array32Schematic::wheelEvent(QWheelEvent *e)
{
    if (e->angleDelta().y())
        zoom(e->angleDelta().y() > 0 ? 1.22 : 1 / 1.22);
    e->accept();
}

void Array32Schematic::setDesign(const QByteArray &bits, quint32 pi, quint32 po, quint32 luts,
                                 const QStringList &in, const QStringList &out)
{
    cancelWire();
    inputs = pi;
    outputs = po;
    levels = luts;
    inputNames = in;
    outputNames = out;
    if (bits != configuration) {
        configuration = bits;
        for (int bank = 0; bank <= 4; ++bank)
            for (int lane = 0; lane < 32; ++lane)
                routes[bank][lane] = array32Source(bits, bank, lane);
        for (int i = 0; i < 32; ++i)
            truth[i] = truthTable(bits, lutName(i / 8, i % 8));
    }
    viewport()->update();
}

void Array32Schematic::setShowAllRoutes(bool enabled)
{
    showAllRoutes = enabled;
    viewport()->update();
}

void Array32Schematic::select(int index, int output)
{
    selected = -1;
    selectedOutput = output;
    if (index >= 0 && array32().blocks.at(index).kind == "lut") {
        const auto &block = array32().blocks.at(index);
        selected = 8 * block.bank + block.name.section('_', 1).toInt();
    }
    viewport()->update();
}

void Array32Schematic::drawBackground(QPainter *p, const QRectF &rect)
{
    p->fillRect(rect, Qt::white);
    if (configuration.isEmpty())
        return;
    p->setRenderHint(QPainter::Antialiasing);
    auto f = font();
    const qreal scale = transform().m11();
    const int smallText = qBound(14, qRound(11 / scale), 18);
    auto label = [&](const QRectF &r, const QString &s, QColor color, int size, bool bold = false,
                     Qt::Alignment align = Qt::AlignCenter) {
        f.setPixelSize(size);
        f.setBold(bold);
        p->setFont(f);
        p->setPen(color);
        p->drawText(r, align, s);
    };
    auto pin = [&](QPointF c, bool focus, bool high = false) {
        p->setPen(QPen(focus ? active : wireColor, 1.8));
        p->setBrush(focus ? active : high ? wireColor : QColor(Qt::white));
        p->drawEllipse(c, 4.5, 4.5);
    };
    label({6, 5, 112, 26}, tr("Inputs"), muted, 16, true);
    label({extent - 118., 5, 112, 26}, tr("Outputs"), muted, 16, true);
    for (int b = 0; b < 4; ++b) {
        const auto x = body(b, 0).x();
        label({x - 8, 5, nodeWidth + 16, 26}, tr("Bank %1").arg(b), ink, 16, true);
    }
    // Every unused selector also has a legal value. Trace backwards from
    // named outputs so these don't look like branches of the mapped design.
    // Keep every socket visible for edits, regardless of the filter.
    const bool filter = !showAllRoutes && !outputNames.isEmpty();
    bool live[32]{}, visible[5][32]{};
    for (int b = 4; b >= 0; --b) {
        for (int d = 0; d < 32; ++d) {
            if (b < 4 && d % 4 == 3)
                continue;
            bool needed = !filter;
            if (b == 4) {
                needed |= d < outputNames.size() || d == selectedOutput;
            } else {
                const int lut = b * 8 + d / 4;
                const int t = truth[lut];
                // B chooses the low or high cofactor. A0 and A1 can be
                // different nets on hand-programmed LUTs.
                const bool depends = d % 4 == 2 ? ((t ^ (t >> 2)) & 3) : ((t ^ (t >> 1)) & (d % 4 ? 4 : 1));
                needed |= live[lut] ? depends : lut == selected;
            }
            visible[b][d] = needed;
            if (needed && b && routes[b][d] < 8)
                live[(b - 1) * 8 + routes[b][d]] = true;
        }
    }

    // Draw one path per distinct driver. White clearance at crossings
    // separates independent nets. A dot marks a true, shared branch only.
    for (int b = 0; b <= 4; ++b) {
        std::array<QVector<QPointF>, 32> loads;
        bool focused[32]{};
        for (int d = 0; d < 32; ++d) {
            if (!visible[b][d])
                continue;
            const int src = routes[b][d];
            const auto end = sinkPort(b, d);
            if (b && src >= 8) {
                const bool one = bit(configuration, array32().controls.indexOf(sourceName(b, src)));
                label({end.x() - 24, end.y() - 10, 16, 20}, one ? "1" : "0", one ? wireColor : muted, 14, true);
                continue;
            }
            loads[src].append(end);
            focused[src] |= (b == 4 ? d == selectedOutput : selected == 8 * b + d / 4) ||
                            (b && selected == 8 * (b - 1) + src);
        }
        int channels = 0;
        int lane[32]{};
        for (int src = 0; src < 32; ++src)
            if (loads[src].size() > 1)
                lane[src] = ++channels;
        for (int layer = 0; layer < 2; ++layer) {
            for (int src = 0; src < 32; ++src) {
                if (loads[src].isEmpty() || focused[src] != bool(layer))
                    continue;
                const auto start = sourcePort(b, src);
                const bool high = b ? ((levels >> (8 * (b - 1) + src)) & 1u) : ((inputs >> src) & 1u);
                const auto color = layer ? active : high ? wireColor : QColor("#7699b5");
                const qreal width = layer ? 2.6 : high ? 2.1 : 1.5;
                if (loads[src].size() == 1) {
                    trace(*p, start, loads[src].first(), Qt::white, width + 4);
                    trace(*p, start, loads[src].first(), color, width);
                    continue;
                }
                const auto &ends = loads[src];
                const qreal x =
                    start.x() + 9 + (ends.first().x() - start.x() - 18) * lane[src] / (channels + 1);
                qreal lo = start.y(), hi = lo;
                QPainterPath path(start);
                path.lineTo(x, start.y());
                for (const auto &end : ends) {
                    lo = qMin(lo, end.y());
                    hi = qMax(hi, end.y());
                    path.moveTo(x, end.y());
                    path.lineTo(end);
                }
                path.moveTo(x, lo);
                path.lineTo(x, hi);
                p->setBrush(Qt::NoBrush);
                p->setPen(QPen(Qt::white, width + 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p->drawPath(path);
                p->setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p->drawPath(path);
                p->setBrush(color);
                if (start.y() > lo && start.y() < hi)
                    p->drawEllipse(QPointF(x, start.y()), 1.9, 1.9);
                for (const auto &end : ends)
                    if (end.y() > lo && end.y() < hi && end.y() != start.y())
                        p->drawEllipse(QPointF(x, end.y()), 1.9, 1.9);
            }
        }
    }
    for (int i = 0; i < 32; ++i) {
        for (bool isOut : {false, true}) {
            const auto point = isOut ? sinkPort(4, i) : sourcePort(0, i);
            const bool on = ((isOut ? outputs : inputs) >> i) & 1u;
            const bool focus = isOut ? selectedOutput == i : wire.bank == 0 && wire.lane == i;
            QRectF box(isOut ? point.x() + 7 : 5, point.y() - 10, 108, 20);
            p->setPen(focus ? QPen(active, 2) : QPen(Qt::NoPen));
            p->setBrush(on ? QColor("#c9f4e7") : QColor("#f0f4f8"));
            p->drawRoundedRect(box, 3, 3);
            auto name = (isOut ? outputNames : inputNames).value(i);
            QString text = (isOut ? "PO" : "PI") + QString::number(i);
            if (!name.isEmpty() && name.compare(text, Qt::CaseInsensitive)) {
                auto textFont = font();
                textFont.setPixelSize(smallText);
                if (QFontMetrics(textFont).horizontalAdvance(text + " " + name) <= 83)
                    text += " " + name;
                else
                    text = QFontMetrics(textFont).elidedText(name, Qt::ElideRight, 83);
            }
            label(box.adjusted(5, 0, -20, 0), text, filter && name.isEmpty() ? muted : ink, smallText, false,
                  Qt::AlignVCenter | Qt::AlignLeft);
            label(box.adjusted(87, 0, 0, 0), on ? "1" : "0", on ? wireColor : muted, 15, true);
            pin(point, focus || (isOut && wire.bank == 4), on);
        }
        const int bank = i / 8, site = i % 8;
        const QRectF box = body(bank, site);
        const bool focus = i == selected;
        p->setPen(QPen(focus ? active : QColor("#9cb2c6"), focus ? 2.5 : 1.25));
        p->setBrush(focus ? QColor("#e1efff") : truth[i] ? QColor("#e7f6f3") : QColor("#f5f8fb"));
        p->drawRoundedRect(box, 6, 6);
        const char *pins[] = {"A0", "A1", "B"};
        for (int k = 0; k < 3; ++k) {
            auto point = sinkPort(bank, 4 * site + k);
            pin(point, wire.bank == bank);
            label({point.x() + 6, point.y() - 11, 26, 22}, pins[k], muted, qMin(16, smallText));
        }
        label(box.adjusted(31, 6, -5, -44), lutName(bank, site), focus ? active : muted, qMax(smallText, 16),
              true);
        label(box.adjusted(31, 31, -5, -9), functionName(truth[i]), ink, 19, true);
        pin(sourcePort(bank + 1, site), wire.bank == bank + 1 && wire.lane == site, (levels >> i) & 1u);
    }
    if (wire.bank >= 0)
        trace(*p, sourcePort(wire.bank, wire.lane), cursor, active, 2.5);
}

Array32Schematic::Pin Array32Schematic::sourceAt(QPointF pos) const
{
    for (int b = 0; b <= 4; ++b)
        for (int i = 0; i < (b ? 8 : 32); ++i)
            if (QLineF(pos, sourcePort(b, i)).length() <= 12)
                return {b, i};
    return {};
}

Array32Schematic::Pin Array32Schematic::destinationAt(QPointF pos) const
{
    for (int i = 0; i < 32; ++i) {
        if (QRectF(sinkPort(4, i) - QPointF(10, 12), QSizeF(130, 24)).contains(pos))
            return {4, i};
        if (i % 4 == 3)
            continue;
        for (int b = 0; b < 4; ++b)
            if (QRectF(sinkPort(b, i) - QPointF(11, 12), QSizeF(45, 24)).contains(pos))
                return {b, i};
    }
    return {};
}

void Array32Schematic::mousePressEvent(QMouseEvent *e)
{
    const QPointF pos = mapToScene(e->pos());
    if (e->button() == Qt::LeftButton) {
        press = e->pos();
        if (wire.bank >= 0) {
            finishWire(pos);
            return;
        }
        wire = sourceAt(pos);
        if (wire.bank >= 0) {
            cursor = pos;
            emit hint(
                tr("Connect %1 to a highlighted input. Esc cancels.").arg(sourceName(wire.bank, wire.lane)));
            viewport()->update();
            return;
        }
        for (int i = 0; i < 32; ++i) {
            if (QRectF(5, top + pitch * i - 11, 108, 22).contains(pos)) {
                emit inputToggled(i);
                return;
            }
            if (body(i / 8, i % 8).contains(pos)) {
                emit blockClicked(blockIndex(lutName(i / 8, i % 8)));
                return;
            }
        }
        const auto dst = destinationAt(pos);
        if (dst.bank == 4) {
            emit outputClicked(dst.lane);
            return;
        }
        if (dst.bank >= 0) {
            emit blockClicked(blockIndex(lutName(dst.bank, dst.lane / 4)));
            return;
        }
    }
    QGraphicsView::mousePressEvent(e);
}

void Array32Schematic::mouseMoveEvent(QMouseEvent *e)
{
    if (wire.bank >= 0) {
        cursor = mapToScene(e->pos());
        viewport()->update();
        return;
    }
    QGraphicsView::mouseMoveEvent(e);
    if (e->buttons() == Qt::NoButton) {
        const auto pos = mapToScene(e->pos());
        const bool source = sourceAt(pos).bank >= 0;
        bool clickable =
            destinationAt(pos).bank >= 0 ||
            (pos.x() >= 5 && pos.x() <= 113 && pos.y() >= top - 11 && pos.y() <= top + 31 * pitch + 11);
        for (int i = 0; i < 32 && !clickable; ++i)
            clickable = body(i / 8, i % 8).contains(pos);
        viewport()->setCursor(source      ? Qt::CrossCursor
                              : clickable ? Qt::PointingHandCursor
                                          : Qt::OpenHandCursor);
    }
}

void Array32Schematic::mouseReleaseEvent(QMouseEvent *e)
{
    if (wire.bank >= 0 && e->button() == Qt::LeftButton) {
        if ((press - e->pos()).manhattanLength() >= QApplication::startDragDistance())
            finishWire(mapToScene(e->pos()));
        return;
    }
    QGraphicsView::mouseReleaseEvent(e);
}

void Array32Schematic::finishWire(QPointF pos)
{
    const auto dst = destinationAt(pos);
    const auto start = wire;
    cancelWire();
    if (dst.bank == start.bank)
        emit connectPins(dst.bank, start.lane, dst.lane);
    else
        emit hint(tr("Connect adjacent banks only. Use a buffer LUT to pass a signal forward."));
}

void Array32Schematic::cancelWire()
{
    if (wire.bank < 0)
        return;
    wire = {};
    emit hint({});
    viewport()->update();
}

void Array32Schematic::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Escape)
        cancelWire();
    else
        QGraphicsView::keyPressEvent(e);
}

void Array32Schematic::contextMenuEvent(QContextMenuEvent *e)
{
    cancelWire();
    const auto pos = mapToScene(e->pos());
    for (int i = 0; i < 32; ++i)
        if (body(i / 8, i % 8).contains(pos)) {
            emit blockMenuRequested(blockIndex(lutName(i / 8, i % 8)), e->globalPos());
            return;
        }
}
