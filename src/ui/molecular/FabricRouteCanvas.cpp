#include "FabricRouteView.h"
#include <QJsonArray>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <cmath>

namespace fabric
{
namespace
{
QPainterPath curves(const QJsonArray &lines)
{
    QPainterPath all;
    for (auto line : lines)
    {
        bool first = true;
        for (auto point : line.toArray())
        {
            const auto a = point.toArray();
            const QPointF pt(a.at(0).toDouble(), a.at(1).toDouble());
            if (first)
                all.moveTo(pt);
            else
                all.lineTo(pt);
            first = false;
        }
    }
    return all;
}
QColor alpha(QColor c, int a)
{
    c.setAlpha(a);
    return c;
}
QFont face(int px, bool bold = false)
{
    QFont f;
    f.setPixelSize(px);
    f.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    return f;
}
QString symbol(int code)
{
    static const QStringList names{"0",   "NOR",  "A·!B", "!B",   "!A·B", "!A",   "XOR", "NAND",
                                   "AND", "XNOR", "A",    "A+!B", "B",    "!A+B", "OR",  "1"};
    return names.value(code);
}
} // namespace
QColor netColor(int i)
{
    static const QVector<QColor> palette{"#47d9ff", "#ffbb52", "#c09aff", "#40dfaa", "#ff7994", "#fe9653",
                                         "#619cff", "#ed7fe4", "#c4e464", "#55eee2", "#f6d354", "#7c93ff"};
    if (i < 0)
        return QColor("#889eb7");
    return i < palette.size() ? palette[i] : QColor::fromHsv((i * 137 + 45) % 360, 147, 255);
}
Canvas::Canvas(QWidget *parent) : QWidget(parent)
{
    setObjectName("fabricCanvas");
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}
void Canvas::load(const QJsonObject &view)
{
    probe = {-1, -1};
    auto layout = view["layout"].toObject(), overlay = view["routes"].toObject();
    nets.clear();
    blocks.clear();
    ports.clear();
    cells.clear();
    origins.clear();
    lutBlocks.clear();
    w = layout["width"].toInt();
    h = layout["height"].toInt();
    tiles.fill(-1, w * h);
    owners.fill(-1, w * h);
    trackNets.clear();
    trackNets.resize(w * h);
    for (auto v : layout["origins"].toArray())
        origins.append(v.toInt());
    QHash<QString, int> byName;
    for (auto v : overlay["nets"].toArray())
    {
        const auto n = v.toObject();
        Net net{n["name"].toString(), curves(n["guides"].toArray()), curves(n["paths"].toArray()), {}};
        if (net.guide.isEmpty())
            net.guide = net.detailed;
        byName.insert(net.name, nets.size());
        for (auto pt : n["tiles"].toArray())
        {
            auto a = pt.toArray();
            int k = a.at(0).toInt() + w * a.at(1).toInt();
            if (k >= 0 && k < w * h)
            {
                trackNets[k].append(nets.size());
                net.tiles.append(k);
            }
        }
        nets.append(net);
    }
    for (auto v : overlay["ports"].toArray())
    {
        auto a = v.toObject();
        ports.append({QPointF(a["x"].toDouble(), a["y"].toDouble()), a["name"].toString(),
                      byName.value(a["net"].toString(), -1), a["output"].toBool()});
    }
    for (auto v : layout["templates"].toArray())
    {
        auto a = v.toArray();
        Cell c;
        c.name = a.at(0).toString() + " " + a.at(1).toString() + " → " + a.at(2).toString();
        for (auto item : a.at(3).toArray())
        {
            auto point = item.toArray();
            c.sites.append(
                qMakePair(QPointF((point[0].toInt() + .5) / 10., (point[1].toInt() + .5) / 10.),
                          point[2].isDouble() ? point[2].toInt() : (point[2].toString() == "C1" ? 5 : 4)));
        }
        cells.append(c);
    }
    QHash<QString, QJsonObject> binding;
    for (auto v : overlay["placements"].toArray())
    {
        auto a = v.toObject();
        binding.insert(QString("L%1_%2").arg(a["bank"].toInt()).arg(a["site"].toInt()), a);
        const int id = byName.value(a["name"].toString(), -1);
        if (id < 0)
            continue;
        for (auto pt : a["tiles"].toArray())
        {
            const auto xy = pt.toArray();
            const int k = xy.at(0).toInt() + w * xy.at(1).toInt();
            if (k >= 0 && k < w * h && !trackNets[k].contains(id))
                trackNets[k].append(id);
        }
    }
    QSet<QString> used;
    for (auto v : overlay["switches"].toArray())
    {
        auto a = v.toArray();
        used.insert(QString("S%1_%2_%3").arg(a.at(0).toInt()).arg(a.at(1).toInt()).arg(a.at(2).toInt()));
    }
    for (auto v : layout["blocks"].toArray())
    {
        auto a = v.toArray();
        Block b{QRectF(a.at(2).toInt(), a.at(3).toInt(), a.at(4).toInt(), a.at(5).toInt()),
                a.at(0).toString(), a.at(6).toString()};
        if (b.type == "lut")
        {
            lutBlocks.append(blocks.size());
            const auto p = binding.value(b.label);
            b.active = !p.isEmpty();
            b.net = byName.value(p["name"].toString(), -1);
            b.relay = p["kind"].toString() == "relay";
            b.truth = p["truth"].toInt();
        }
        else
            b.active = used.contains(b.label);
        for (int y = int(b.box.top()); y < b.box.bottom(); ++y)
            for (int x = int(b.box.left()); x < b.box.right(); ++x)
                if (x >= 0 && y >= 0 && x < w && y < h)
                    owners[y * w + x] = blocks.size();
        blocks.append(b);
    }
    atlas = QImage(w, h, QImage::Format_RGB32);
    atlas.fill(QColor("#0b1624"));
    for (auto v : layout["tiles"].toArray())
    {
        const auto a = v.toArray();
        int x = a.at(0).toInt(), y = a.at(1).toInt(), k = y * w + x;
        tiles[k] = a.at(2).toInt();
        const int bi = owners[k];
        const auto type = bi >= 0 ? blocks[bi].type : QString();
        atlas.setPixelColor(x, y,
                            type == "sw"      ? QColor("#253c55")
                            : type == "lut"   ? QColor("#304258")
                            : type == "cross" ? QColor("#1e3045")
                                              : QColor("#203449"));
    }
    selected = -1;
    fit();
}
QRectF Canvas::scene() const
{
    return QRectF(47, 50, qMax(50, width() - 94), qMax(50, height() - 76));
}
QTransform Canvas::transform() const
{
    auto r = scene();
    double sx = r.width() / qMax(1, w) * mag;
    // At overview scale, separate adjacent tracks for readability.
    // Restore square tiles continuously as the user zooms in.
    double blend = qBound(0., (mag - 1.) / 5., 1.);
    double sy = (1 - blend) * r.height() / qMax(1, h) * mag + blend * sx;
    return QTransform(sx, 0, 0, sy, r.center().x() - center.x() * sx, r.center().y() - center.y() * sy);
}
void Canvas::fit()
{
    mag = 1;
    center = {w / 2., h / 2.};
    update();
}
void Canvas::confine()
{
    center.setX(qBound(0., center.x(), double(w)));
    center.setY(qBound(0., center.y(), double(h)));
}
void Canvas::zoom(double factor, QPointF anchor)
{
    if (!w)
        return;
    if (anchor.x() < 0)
        anchor = scene().center();
    auto point = transform().inverted().map(anchor);
    mag = qBound(1., mag * factor, 512.);
    if (mag <= 1.001)
        return fit();
    center += point - transform().inverted().map(anchor);
    confine();
    update();
}
void Canvas::select(int net)
{
    if (selected != net)
        probe = {-1, -1};
    selected = net;
    update();
}
void Canvas::locateProbe(QPoint tile)
{
    if (!QRect(0, 0, w, h).contains(tile))
        return;
    probe = tile;
    center = QPointF(tile) + QPointF(.5, .5);
    mag = qBound(1., 134. * w / scene().width(), 512.);
    update();
}
void Canvas::molecules()
{
    // Center on a populated tile, even when the viewport center is in a routing gap.
    if (!w)
        return;
    double best = 1e30;
    QPointF target = center;
    for (int k = 0; k < tiles.size(); ++k)
    {
        if (tiles[k] < 0 || (selected >= 0 && !trackNets[k].contains(selected)))
            continue;
        const QPointF pt(k % w + .5, k / w + .5);
        const double d = QPointF::dotProduct(pt - center, pt - center) + (trackNets[k].isEmpty() ? 1e12 : 0.);
        if (d < best)
        {
            best = d;
            target = pt;
        }
    }
    center = target;
    mag = qBound(1., 96. * w / scene().width(), 512.);
    update();
}
void Canvas::focus(int id)
{
    if (id < 0 || id >= nets.size())
        return;
    auto box = nets[id].guide.boundingRect();
    center = box.center();
    mag = qBound(1., qMin(w / (box.width() + 36.), h / (box.height() + 20.)) * .94, 12.);
    if (mag <= 1)
        return fit();
    update();
}
void Canvas::focusLut(int id)
{
    if (id < 0 || id >= lutBlocks.size())
        return;
    const auto &b = blocks[lutBlocks[id]];
    center = b.box.center();
    mag = qMax(7., scene().height() * w / (scene().width() * 56.));
    select(b.net);
}
void Canvas::paintDetails(QPainter &p, const QTransform &tr)
{
    const auto clip = tr.inverted().mapRect(QRectF(rect()));
    const int x0 = qMax(0, int(clip.left())), x1 = qMin(w, int(clip.right() + 1));
    const int y0 = qMax(0, int(clip.top())), y1 = qMin(h, int(clip.bottom() + 1));
    const QVector<QColor> phases{"#5bd2ff", "#56e3ae", "#ffbe5d", "#dd93ff", "#7a8ba0", "#ecf4fe"};
    const bool molecules = tr.m11() >= 32;
    p.setRenderHint(QPainter::Antialiasing, molecules);
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
        {
            const int k = y * w + x;
            if (tiles[k] < 0)
                continue;
            auto box = tr.mapRect(QRectF(x, y, 1, 1));
            int signal = trackNets[k].isEmpty() ? -1 : trackNets[k].front();
            if (selected >= 0)
                signal = trackNets[k].contains(selected) ? selected : -1;
            const bool active = routes && signal >= 0;
            const QColor c = active ? netColor(signal) : QColor("#66809b");
            if (active || resources)
                p.fillRect(box.adjusted(.4, .4, -.4, -.4), alpha(c, active ? (molecules ? 60 : 130) : 45));
            if (!active && !resources)
                continue;
            const auto &cell = cells[tiles[k]];
            if (molecules)
            {
                qreal d = tr.m11() * .039;
                p.setFont(face(qBound(9, int(1.2 * d), 17), true));
                for (auto site : cell.sites)
                {
                    auto point = tr.map(QPointF(x, y) + site.first);
                    p.setPen(Qt::NoPen);
                    p.setBrush(phases[site.second]);
                    p.drawEllipse(point, d, d);
                    if (d > 6)
                    {
                        p.setPen(QColor("#0a1829"));
                        p.drawText(QRectF(point.x() - d, point.y() - d, 2 * d, 2 * d), Qt::AlignCenter,
                                   site.second < 4 ? QString::number(site.second)
                                                   : QString("C%1").arg(site.second - 4));
                    }
                }
            }
            else if (tr.m11() > 15 && cell.name.section(' ', 0, 0) != "WIRE")
            {
                p.setFont(face(10, true));
                p.setPen(QColor("#d3e4ff"));
                p.drawText(box, Qt::AlignCenter, cell.name.left(1));
            }
        }
}
void Canvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor("#0b1624"));
    if (!w)
    {
        p.setPen(QColor("#94acc3"));
        p.setFont(face(15));
        p.drawText(rect(), Qt::AlignCenter, t("Preparing fixed fabric…", "正在准备固定阵列…"));
        return;
    }
    auto tr = transform();
    const auto sx = tr.m11(), sy = tr.m22();
    const auto board = tr.mapRect(QRectF(0, 0, w, h));
    const bool detail = paths || sx >= 5, dots = sx >= 32;
    p.setClipRect(rect().adjusted(0, 38, 0, -13));
    if (resources && sx < 5)
        p.drawImage(board, atlas);
    p.setPen(QColor("#22354a"));
    for (int i = 0; i < 16; ++i)
    {
        double y = tr.map(QPointF(0, (i + 1) * 12 + .5)).y();
        p.drawLine(QPointF(board.left(), y), QPointF(board.right(), y));
    }
    for (const auto &b : blocks)
    {
        const auto r = tr.mapRect(b.box);
        if (!r.intersects(rect()))
            continue;
        if (b.type == "lut")
            continue;
        if (b.type == "sw")
        {
            const bool on = b.active && routes;
            if (!resources && !on)
                continue;
            p.fillRect(r, alpha(on ? QColor("#3969a1") : QColor("#233849"), on ? 95 : 36));
            p.setPen(on ? QColor("#5680ab") : QColor("#2d4159"));
            p.setBrush(Qt::NoBrush);
            p.drawRect(r.adjusted(.4, .4, -.4, -.4));
        }
        else if (resources && b.type == "cross" && sx >= 2)
        {
            p.setPen(QColor("#2a4057"));
            p.setBrush(Qt::NoBrush);
            p.drawRect(r);
        }
    }
    if (sx >= 5)
        paintDetails(p, tr);
    if (routes && !dots)
    {
        p.setRenderHint(QPainter::Antialiasing);
        for (int pass = 0; pass < (selected < 0 ? 1 : 2); ++pass)
        {
            for (int i = 0; i < nets.size(); ++i)
            {
                const bool on = i == selected, faded = selected >= 0 && !on;
                if (selected >= 0 && on != (pass == 1))
                    continue;
                const auto &net = nets[i];
                auto line = tr.map(detail ? net.detailed : net.guide);
                double thick = on ? 3.9 : detail ? 1.75 : 2.35;
                if (sx >= 5)
                    thick = qMin(5., sx * .28) + (on ? 1. : 0.);
                if (!faded && sx < 5)
                {
                    p.setPen(QPen(alpha(QColor("#06101d"), 195), thick + 2., Qt::SolidLine, Qt::RoundCap,
                                  Qt::RoundJoin));
                    p.setBrush(Qt::NoBrush);
                    p.drawPath(line);
                }
                p.setPen(QPen(alpha(netColor(i), faded ? 38 : 250), thick, Qt::SolidLine, Qt::RoundCap,
                              Qt::RoundJoin));
                p.setBrush(Qt::NoBrush);
                p.drawPath(line);
            }
        }
    }
    p.setRenderHint(QPainter::Antialiasing);
    for (int id : lutBlocks)
    {
        const auto &b = blocks[id];
        auto r = tr.mapRect(b.box);
        if (!r.intersects(rect()))
            continue;
        bool used = routes && b.active, on = used && selected == b.net;
        if (!resources && !used)
            continue;
        QColor c = used ? netColor(b.net) : QColor("#445b72");
        if (!detail)
        {
            p.setPen(QPen(c, on ? 2.5 : 1.3));
            p.setBrush(used ? c.darker(325) : QColor("#172739"));
            p.drawRoundedRect(r.adjusted(1, 1, -1, -1), 3, 3);
            p.setPen(used ? c.lighter(124) : QColor("#587084"));
            p.setFont(face(qBound(9, int(r.width() * .35), 14), true));
            const QString name = b.net < 0 ? "·" : nets[b.net].name;
            p.drawText(r, Qt::AlignCenter, used ? name.left(5) : "–");
            if (used && r.height() >= 41 && r.width() > 21)
            {
                p.setFont(face(qBound(8, int(r.width() * .27), 11), true));
                p.setPen(c);
                p.drawText(r.translated(0, 15), Qt::AlignCenter, b.relay ? "BUF" : symbol(b.truth));
            }
        }
        else
        {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(c, 1.6));
            p.drawRect(r);
        }
    }
    for (const auto &port : ports)
    {
        auto pt = tr.map(port.pos);
        if (pt.y() < 28 || pt.y() > height() - 7)
            continue;
        QColor c = netColor(port.net);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawEllipse(pt, 3.6, 3.6);
        p.setFont(face(12, true));
        p.setPen(c);
        p.drawText(QRectF(port.output ? pt.x() + 6 : pt.x() - 108, pt.y() - 10, 102, 20),
                   Qt::AlignVCenter | (port.output ? Qt::AlignLeft : Qt::AlignRight), port.name);
    }
    if (probe.x() >= 0 && routes)
    {
        const auto area = tr.mapRect(QRectF(probe.x(), probe.y(), 1, 1));
        const QRectF rect = area.adjusted(-2, -2, 2, 2);
        p.setPen(QPen(QColor("#fff0a9"), 2));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(rect, 3, 3);
        if (dots)
        {
            const auto tag = QString("SCERPA   X%1  Y%2").arg(probe.x()).arg(probe.y());
            p.setFont(face(12, true));
            const auto label =
                QRectF(rect.left(), rect.top() - 24, p.fontMetrics().horizontalAdvance(tag) + 14, 22);
            p.fillRect(label, QColor("#fff0a9"));
            p.setPen(QColor("#111c2c"));
            p.drawText(label, Qt::AlignCenter, tag);
        }
    }
    p.setClipping(false);
    p.fillRect(QRectF(0, 0, width(), 38), QColor("#111f30"));
    p.setFont(face(12, true));
    for (int i = 0; i < origins.size(); ++i)
    {
        auto x = tr.map(QPointF(origins[i], 0)).x(),
             end = tr.map(QPointF(origins.value(i + 1, w - 1), 0)).x();
        if (i > 0 && x > 0 && x < width())
        {
            p.setPen(QColor("#395471"));
            p.drawLine(QPointF(x, 0), QPointF(x, height()));
        }
        if (end < 0 || x > width())
            continue;
        double a = qMax(0., x), b = qMin(double(width()), end);
        if (b - a < 64)
            continue;
        p.setPen(QColor("#bdd1e7"));
        auto text = i + 1 == origins.size() ? t("Output network", "输出网络")
                                            : t("Logic row %1", "逻辑行 %1").arg(i + 1);
        p.drawText(QRectF(a, 1, b - a, 34), Qt::AlignCenter, text);
        p.fillRect(QRectF(a + 3, 35, qMax(1., b - a - 6), 2),
                   QColor(i + 1 == origins.size() ? "#986fe4" : "#347fbc"));
    }
    if (dots)
    {
        p.setBrush(QColor("#0a1628"));
        p.setPen(Qt::NoPen);
        p.drawRect(6, height() - 32, 213, 30);
        const QColor phase[] = {"#5bd2ff", "#56e3ae", "#ffbe5d", "#dd93ff"};
        for (int j = 0; j < 4; ++j)
        {
            p.setPen(phase[j]);
            p.drawText(18 + j * 48, height() - 12, QString("● φ%1").arg(j));
        }
    }
}

int Canvas::hit(QPointF pos) const
{
    if (!w)
        return -1;
    auto tr = transform();
    auto a = tr.inverted().map(pos);
    int x = int(std::floor(a.x())), y = int(std::floor(a.y()));
    if (x < 0 || x >= w || y < 0 || y >= h)
        return -1;
    const int k = y * w + x;
    if (owners[k] >= 0 && blocks[owners[k]].type == "lut" && tr.m11() < 5 && !paths)
        return blocks[owners[k]].net;
    if (tr.m11() >= 5 && !trackNets[k].isEmpty())
        return trackNets[k].contains(selected) ? selected : trackNets[k].first();
    double best = 6;
    int idx = -1;
    for (int i = 0; i < nets.size(); ++i)
    {
        const auto &path = (paths || tr.m11() >= 5) ? nets[i].detailed : nets[i].guide;
        QPointF prev;
        for (int j = 0; j < path.elementCount(); ++j)
        {
            auto el = path.elementAt(j);
            auto current = tr.map(QPointF(el.x, el.y));
            if (!el.isMoveTo())
            {
                auto diff = current - prev;
                auto len = QPointF::dotProduct(diff, diff);
                auto nearest =
                    prev +
                    diff * (len == 0 ? 0 : qBound(0., QPointF::dotProduct(pos - prev, diff) / len, 1.));
                double d = QLineF(pos, nearest).length();
                if (d < best)
                {
                    best = d;
                    idx = i;
                }
            }
            prev = current;
        }
    }
    return idx;
}
void Canvas::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::RightButton)
    {
        fit();
        return;
    }
    dragging = true;
    press = e->localPos();
    oldCenter = center;
    setCursor(Qt::ClosedHandCursor);
}
void Canvas::mouseMoveEvent(QMouseEvent *e)
{
    if (!w)
        return;
    auto tr = transform();
    if (dragging)
    {
        QPointF delta = e->localPos() - press;
        center = oldCenter - QPointF(delta.x() / tr.m11(), delta.y() / tr.m22());
        confine();
        update();
        return;
    }
    auto pt = tr.inverted().map(e->localPos());
    int x = int(std::floor(pt.x())), y = int(std::floor(pt.y()));
    if (x < 0 || x >= w || y < 0 || y >= h)
        return;
    int k = y * w + x;
    QStringList tags;
    tags << QString("X%1  Y%2").arg(x).arg(y);
    if (owners[k] >= 0)
        tags << blocks[owners[k]].label;
    if (tiles[k] >= 0)
    {
        const auto &c = cells[tiles[k]];
        tags << c.name;
        if (tr.m11() >= 32)
        {
            int u = int((pt.x() - x) * 10), v = int((pt.y() - y) * 10);
            tags << QString("QLL (%1, %2)").arg(x * 10 + u).arg(y * 10 + v);
            for (auto site : c.sites)
                if (int(site.first.x() * 10) == u && int(site.first.y() * 10) == v)
                    tags << (site.second < 4 ? QString("φ%1").arg(site.second)
                                             : QString("C%1").arg(site.second - 4));
        }
    }
    for (auto id : trackNets[k])
        tags << nets[id].name;
    if (describe)
        describe(tags.join("   ·   "));
}
void Canvas::mouseReleaseEvent(QMouseEvent *e)
{
    if (!dragging)
        return;
    dragging = false;
    unsetCursor();
    if ((press - e->localPos()).manhattanLength() < 4 && picked)
        picked(hit(e->localPos()));
}
void Canvas::mouseDoubleClickEvent(QMouseEvent *e)
{
    dragging = false;
    unsetCursor();
    if (!w)
        return;
    center = transform().inverted().map(e->localPos());
    mag = qMin(512., qMax(mag * 2., 48. * w / scene().width()));
    confine();
    update();
}
void Canvas::wheelEvent(QWheelEvent *e)
{
    const auto delta = e->angleDelta().y() ? e->angleDelta().y() : e->pixelDelta().y() * 3;
    zoom(std::pow(1.24, delta / 120.), e->position());
    e->accept();
}
void Canvas::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_F || e->key() == Qt::Key_0)
        fit();
    else if (e->key() == Qt::Key_Plus || e->key() == Qt::Key_Equal)
        zoom(1.35);
    else if (e->key() == Qt::Key_Minus)
        zoom(.74);
    else if (e->key() == Qt::Key_Escape && picked)
        picked(-1);
    else
        QWidget::keyPressEvent(e);
}
void Canvas::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    update();
}
} // namespace fabric
