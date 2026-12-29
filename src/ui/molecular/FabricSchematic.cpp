#include "FabricSchematic.h"
#include "FabricRouteView.h"
#include <QJsonArray>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace fabric
{
namespace
{
const QColor background("#0b1624");
bool inverted(int truth)
{
    return truth == 1 || truth == 3 || truth == 5 || truth == 7 || truth == 9;
}
bool curved(int truth)
{
    return truth == 1 || truth == 6 || truth == 9 || truth == 11 || truth == 13 || truth == 14;
}
bool unary(int truth)
{
    return truth == 3 || truth == 5 || truth == 10 || truth == 12;
}
bool negatedPin(int truth, int pin)
{
    return pin == 0 ? truth == 4 || truth == 13 : truth == 2 || truth == 11;
}
QString operation(int truth)
{
    static const QStringList names{"0",   "NOR",  "A ∧ ¬B", "¬B",     "¬A ∧ B", "¬A",     "XOR", "NAND",
                                   "AND", "XNOR", "A",      "A ∨ ¬B", "B",      "¬A ∨ B", "OR",  "1"};
    return names.value(truth);
}
} // namespace

Schematic::Schematic(QWidget *parent) : QWidget(parent)
{
    setObjectName("fabricSchematic");
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void Schematic::load(const QJsonObject &view)
{
    nodes.clear();
    wires.clear();
    selected = -1;
    const auto routes = view["routes"].toObject();
    QHash<QString, int> netIds;
    QHash<QString, QString> locations;
    for (auto value : routes["nets"].toArray())
    {
        const QString name = value.toObject()["name"].toString();
        netIds.insert(name, wires.size());
        wires.append(Wire{name, {}, {}});
    }
    for (auto value : routes["placements"].toArray())
    {
        const auto p = value.toObject();
        if (p["kind"].toString() == "logic")
            locations.insert(p["name"].toString(),
                             QString("R%1 / LUT%2").arg(p["bank"].toInt() + 1).arg(p["site"].toInt()));
    }

    // A pass node reserves a horizontal channel through each skipped level.
    QVector<QVector<int>> layers(1);
    QHash<QString, int> driver;
    QVector<int> depth;
    auto add = [&](Kind kind, const QString &label, int level, int net, int truth, QVector<int> sources)
    {
        const int id = nodes.size();
        if (level >= layers.size())
            layers.resize(level + 1);
        layers[level].append(id);
        nodes.append(Node{kind, label, locations.value(label), net, truth, sources, {}, {}, false});
        depth.append(level);
        for (int from : sources)
            nodes[from].sinks.append(id);
        if (kind != Output)
            driver.insert(label, id);
        return id;
    };
    for (auto v : view["inputs"].toArray())
    {
        auto name = v.toString();
        add(Input, name, 0, netIds.value(name, -1), 0, {});
    }
    for (auto v : view["luts"].toArray())
    {
        const auto g = v.toObject();
        const auto name = g["net"].toString();
        const int truth = g["truth"].toInt();
        QVector<int> sources;
        int level = 1;
        const auto args = g["inputs"].toArray();
        for (int i = 0; i < args.size(); ++i)
        {
            if (unary(truth) && i != ((truth == 3 || truth == 12) && args.size() > 1 ? 1 : 0))
                continue;
            const int from = driver.value(args.at(i).toString(), -1);
            if (from < 0)
                continue;
            sources.append(from);
            level = qMax(level, depth[from] + 1);
        }
        add(Gate, name, level, netIds.value(name, -1), truth, sources);
    }
    const auto outputs = view["outputs"].toObject();
    const int last = layers.size();
    for (auto it = outputs.begin(); it != outputs.end(); ++it)
    {
        int from = driver.value(it.value().toString(), -1);
        if (from >= 0)
            add(Output, it.key(), last, nodes[from].net, 0, {from});
    }
    int count = nodes.size();
    for (int source = 0; source < count; ++source)
    {
        auto sinks = nodes[source].sinks;
        nodes[source].sinks.clear();
        std::stable_sort(sinks.begin(), sinks.end(), [&](int a, int b) { return depth[a] < depth[b]; });
        int prev = source;
        for (int sink : sinks)
        {
            while (depth[prev] + 1 < depth[sink])
                prev = add(Pass, QString(), depth[prev] + 1, nodes[source].net, 0, {prev});
            nodes[prev].sinks.append(sink);
            nodes[sink].sources.replace(nodes[sink].sources.indexOf(source), prev);
        }
    }

    // Alternate forward and backward barycentric orderings to reduce crossings.
    QVector<double> rank(nodes.size());
    int rows = 1;
    auto assign = [&](const QVector<int> &layer)
    {
        rows = qMax(rows, layer.size());
        for (int i = 0; i < layer.size(); ++i)
            rank[layer[i]] = (i + .5) / layer.size();
    };
    for (const auto &layer : layers)
        assign(layer);
    for (int sweep = 0; sweep < 6; ++sweep)
    {
        const bool back = sweep % 2 == 0;
        for (int j = 1; j < layers.size(); ++j)
        {
            auto &layer = layers[back ? layers.size() - 1 - j : j];
            for (int id : layer)
            {
                const auto &adjacent = back ? nodes[id].sinks : nodes[id].sources;
                if (adjacent.isEmpty())
                    continue;
                double sum = 0;
                for (int other : adjacent)
                    sum += rank[other];
                rank[id] = sum / adjacent.size();
            }
            std::stable_sort(layer.begin(), layer.end(), [&](int a, int b) { return rank[a] < rank[b]; });
            assign(layer);
        }
    }
    const double h = qMax(350., rows * 106.);
    const double w = qMax(h * 1.68, 150. + last * qMax(205., 132. + rows * 15.));
    bounds = QRectF(0, 0, w, h + 20);
    for (int i = 0; i < layers.size(); ++i)
    {
        for (int id : layers[i])
        {
            auto &node = nodes[id];
            node.pos = {75 + (w - 150) * i / last, h * rank[id]};
            node.swapped = node.sources.size() == 2 && rank[node.sources.first()] > rank[node.sources.last()];
        }
    }
    auto terminal = [&](int id, int sink)
    {
        const auto &dst = nodes[sink];
        const int pin = dst.sources.indexOf(id);
        const double dy = dst.sources.size() == 2 ? ((pin == 1) ^ dst.swapped ? 17. : -17.) : 0.;
        const double dx = dst.kind == Pass ? 0 : dst.kind == Output ? -34 : curved(dst.truth) ? -31 : -46;
        return dst.pos + QPointF(dx, dy);
    };
    // Keep long feed-throughs straight and snap nearby input ports to their pins.
    for (int l = layers.size() - 2; l >= 0; --l)
    {
        const auto &layer = layers[l];
        for (int i = 0; i < layer.size(); ++i)
        {
            const int id = layer[i];
            auto &node = nodes[id];
            if ((node.kind != Input && node.kind != Pass) || node.sinks.size() != 1)
                continue;
            const double target = terminal(id, node.sinks.front()).y();
            const double minY = i ? nodes[layer[i - 1]].pos.y() + 82 : 38;
            const double maxY = i + 1 < layer.size() ? nodes[layer[i + 1]].pos.y() - 82 : h - 38;
            if (target >= minY && target <= maxY && std::abs(target - node.pos.y()) < 60)
                node.pos.setY(target);
        }
    }

    // Use one vertical trunk per driver, with junctions only on real branches.
    for (int l = 0; l + 1 < layers.size(); ++l)
    {
        struct Bus
        {
            int id;
            QVector<QPointF> ends;
            double order;
        };
        QVector<Bus> buses;
        for (int id : layers[l])
        {
            const auto &src = nodes[id];
            if (src.net < 0 || src.sinks.isEmpty())
                continue;
            Bus bus{id, {}, 0};
            for (int sink : src.sinks)
            {
                const auto end = terminal(id, sink);
                bus.ends.append(end);
                bus.order += end.y();
            }
            bus.order /= bus.ends.size();
            bus.order = bus.order < src.pos.y() ? src.pos.y() : 2 * h - src.pos.y();
            buses.append(bus);
        }
        std::stable_sort(buses.begin(), buses.end(),
                         [](const Bus &a, const Bus &b) { return a.order < b.order; });
        for (int i = 0; i < buses.size(); ++i)
        {
            const auto &bus = buses[i];
            const auto &src = nodes[bus.id];
            auto &wire = wires[src.net];
            const double x = src.pos.x() + (w - 150) / last * .5 + (i - (buses.size() - 1) * .5) * 15;
            const double y = src.pos.y();
            double low = y, high = y;
            wire.path.moveTo(src.pos + QPointF(src.kind == Pass ? 0 : 46, 0));
            if (bus.ends.size() == 1 && bus.ends.first().y() == y)
            {
                wire.path.lineTo(bus.ends.first());
                continue;
            }
            wire.path.lineTo(x, y);
            for (auto end : bus.ends)
            {
                low = qMin(low, end.y());
                high = qMax(high, end.y());
                wire.path.moveTo(x, end.y());
                wire.path.lineTo(end);
            }
            wire.path.moveTo(x, low);
            wire.path.lineTo(x, high);
            if (low < y && y < high)
                wire.dots.append(QPointF(x, y));
            for (auto end : bus.ends)
                if ((low < end.y() && end.y() < high) || (end.y() == y && low < high))
                    wire.dots.append(QPointF(x, end.y()));
        }
    }
    fit();
}

QTransform Schematic::transform() const
{
    if (bounds.isEmpty())
        return {};
    const double s = qMin(width() / bounds.width(), height() / bounds.height()) * scale;
    return QTransform(s, 0, 0, s, width() * .5 - center.x() * s, height() * .5 - center.y() * s);
}
void Schematic::fit()
{
    center = bounds.center();
    scale = 1;
    update();
}
void Schematic::select(int net)
{
    selected = net;
    update();
}
void Schematic::zoom(double factor)
{
    zoomAt(factor, QRectF(rect()).center());
}
void Schematic::zoomAt(double factor, QPointF anchor)
{
    auto point = transform().inverted().map(anchor);
    scale = qBound(1., scale * factor, 24.);
    if (scale == 1)
        return fit();
    center += point - transform().inverted().map(anchor);
    update();
}

void Schematic::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), background);
    p.setRenderHint(QPainter::Antialiasing);
    p.setTransform(transform());
    auto drawWire = [&](int id)
    {
        const auto &wire = wires[id];
        const auto color = netColor(id);
        const bool active = id == selected;
        p.setOpacity(1);
        p.setPen(QPen(background, 9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(wire.path);
        p.setOpacity(active || selected < 0 ? 1 : .3);
        p.setPen(QPen(color, active ? 4 : 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(wire.path);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        for (auto dot : wire.dots)
            p.drawEllipse(dot, 5, 5);
        p.setBrush(Qt::NoBrush);
    };
    for (int i = 0; i < wires.size(); ++i)
        if (i != selected)
            drawWire(i);
    if (selected >= 0 && selected < wires.size())
        drawWire(selected);
    p.setOpacity(1);
    for (const auto &n : nodes)
    {
        if (n.kind == Pass)
            continue;
        p.save();
        p.translate(n.pos);
        const bool gate = n.kind == Gate;
        const auto color = netColor(n.net);
        const int code = n.truth;
        const bool active = selected >= 0 && n.net == selected;
        if (selected >= 0 && !active)
            p.setOpacity(.58);
        p.setPen(QPen(color, active ? 4 : 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(active ? color.darker(330) : QColor("#192e45"));
        QPainterPath shape;
        if (!gate)
        {
            shape.moveTo(-46, -22);
            shape.lineTo(27, -22);
            shape.lineTo(46, 0);
            shape.lineTo(27, 22);
            shape.lineTo(-46, 22);
            if (n.kind == Output)
                shape.lineTo(-34, 0);
        }
        else if (unary(code))
        {
            shape.moveTo(-46, -36);
            shape.lineTo(46, 0);
            shape.lineTo(-46, 36);
        }
        else if (curved(code))
        {
            shape.moveTo(-46, -34);
            shape.cubicTo(-5, -34, 25, -32, 46, 0);
            shape.cubicTo(25, 32, -5, 34, -46, 34);
            shape.quadTo(-14, 0, -46, -34);
            if (code == 6 || code == 9)
            {
                QPainterPath arc(QPointF(-56, -34));
                arc.quadTo(-24, 0, -56, 34);
                p.setBrush(Qt::NoBrush);
                p.drawPath(arc);
                p.setBrush(active ? color.darker(330) : QColor("#192e45"));
            }
        }
        else
        {
            shape.moveTo(-46, -34);
            shape.lineTo(12, -34);
            shape.arcTo(-22, -34, 68, 68, 90, -180);
            shape.lineTo(-46, 34);
        }
        shape.closeSubpath();
        p.drawPath(shape);
        if (gate)
        {
            p.setBrush(background);
            if (inverted(code))
                p.drawEllipse(QPointF(52, 0), 6, 6);
            for (int pin = 0; pin < 2; ++pin)
                if (negatedPin(code, pin))
                    p.drawEllipse(QPointF(curved(code) ? -40 : -52, ((pin == 1) ^ n.swapped) ? 17 : -17), 6,
                                  6);
        }
        QFont font = p.font();
        font.setWeight(QFont::DemiBold);
        font.setPixelSize(21);
        while (font.pixelSize() > 11 && QFontMetricsF(font).horizontalAdvance(n.label) > 64)
            font.setPixelSize(font.pixelSize() - 1);
        p.setFont(font);
        p.setPen(QColor("#eff7ff"));
        double dx = !gate ? (n.kind == Output ? 0 : -6) : unary(code) ? -16 : curved(code) ? 3 : -3;
        p.drawText(QRectF(dx - 36, -18, 72, 36), Qt::AlignCenter,
                   QFontMetrics(font).elidedText(n.label, Qt::ElideRight, 68));
        if (gate)
        {
            font.setPixelSize(15);
            font.setWeight(QFont::Medium);
            p.setFont(font);
            p.setPen(QColor("#b1c8df"));
            p.drawText(QRectF(-66, 38, 132, 22), Qt::AlignCenter, n.location);
        }
        p.restore();
    }
}

int Schematic::hit(QPointF pt, QString *tip) const
{
    const auto tr = transform();
    const auto point = tr.inverted().map(pt);
    for (const auto &n : nodes)
    {
        if (n.kind == Pass)
            continue;
        const auto box = n.kind == Gate ? QRectF(-55, -36, 113, 96) : QRectF(-46, -23, 92, 46);
        if (!box.translated(n.pos).contains(point))
            continue;
        if (tip)
        {
            *tip = n.label;
            if (n.kind == Gate)
            {
                QStringList args;
                for (int src : n.sources)
                    if (nodes[src].net >= 0)
                        args.append(wires[nodes[src].net].name);
                *tip += QString("  ·  %1 (%2)  ·  %3").arg(operation(n.truth), args.join(", "), n.location);
            }
            else if (n.kind == Output && n.net >= 0)
                *tip += "  ←  " + wires[n.net].name;
        }
        return n.net;
    }
    QPainterPathStroker stroker;
    stroker.setWidth(qMax(8., 12. / tr.m11()));
    for (int i = wires.size() - 1; i >= 0; --i)
    {
        if (stroker.createStroke(wires[i].path).contains(point))
        {
            if (tip)
                *tip = t("Signal", "信号") + "  " + wires[i].name;
            return i;
        }
    }
    return -1;
}
void Schematic::mousePressEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton)
        return;
    dragging = true;
    press = e->localPos();
    startCenter = center;
}
void Schematic::mouseMoveEvent(QMouseEvent *e)
{
    if (dragging)
    {
        if (scale > 1)
        {
            setCursor(Qt::ClosedHandCursor);
            center = startCenter - (e->localPos() - press) / transform().m11();
            center.setX(qBound(0., center.x(), bounds.width()));
            center.setY(qBound(0., center.y(), bounds.height()));
            update();
        }
        return;
    }
    QString tip;
    int id = hit(e->localPos(), &tip);
    setCursor(id >= 0 ? Qt::PointingHandCursor : scale > 1 ? Qt::OpenHandCursor : Qt::ArrowCursor);
    if (describe)
        describe(tip);
}
void Schematic::mouseReleaseEvent(QMouseEvent *e)
{
    if (!dragging)
        return;
    dragging = false;
    unsetCursor();
    if ((e->localPos() - press).manhattanLength() < 5)
    {
        select(hit(e->localPos()));
        if (picked)
            picked(selected);
    }
}
void Schematic::mouseDoubleClickEvent(QMouseEvent *)
{
    fit();
}
void Schematic::wheelEvent(QWheelEvent *e)
{
    zoomAt(std::pow(1.22, e->angleDelta().y() / 120.), e->position());
    e->accept();
}
void Schematic::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_0 || e->key() == Qt::Key_Home)
        fit();
    else if (e->key() == Qt::Key_Plus || e->key() == Qt::Key_Equal)
        zoom(1.25);
    else if (e->key() == Qt::Key_Minus)
        zoom(.8);
    else
        QWidget::keyPressEvent(e);
}
} // namespace fabric
