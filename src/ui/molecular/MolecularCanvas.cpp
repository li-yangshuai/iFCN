#include "MolecularCanvas.h"
#include <QApplication>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QSet>
#include <QHash>
#include <QWheelEvent>
#include <cmath>

namespace
{
using mol::Role;
constexpr double normalZoom = 14.0;
QColor ink(const mol::Site &s)
{
    static const QColor phases[]{"#187c76", "#3261b6", "#8958bc", "#c47324"};
    if (s.role == Role::Input)
        return QColor("#0677c2");
    if (s.role == Role::Output)
        return QColor("#c74059");
    if (s.role == Role::Constant)
        return QColor("#28374e");
    return phases[s.phase & 3];
}

void paintSite(QPainter &p, const mol::Site &s, QPointF at, double unit)
{
    const auto color = ink(s);
    if (unit < 4) {
        p.fillRect(QRectF(at, QSizeF(unit + .08, unit + .08)), color);
        return;
    }
    const QRectF box(at + QPointF(.04, .04) * unit, QSizeF(.92 * unit, .92 * unit));
    p.setPen(Qt::NoPen);
    if (unit < 11 || s.role != Role::Active) {
        p.fillRect(box, color);
        if (unit >= 11 && s.role == Role::Constant) {
            p.setPen(Qt::white);
            auto f = p.font();
            f.setPixelSize(qRound(unit * .68));
            p.setFont(f);
            p.drawText(box, Qt::AlignCenter, s.name.right(1));
        }
        return;
    }
    QColor tint = color;
    tint.setAlpha(35);
    p.setBrush(tint);
    p.drawRoundedRect(box, unit * .1, unit * .1);
    p.setBrush(color);
    for (double x : {.27, .73}) {
        const QPointF c = at + QPointF(x, .5) * unit;
        p.drawEllipse(c, unit * .167, unit * .167);
    }
}

QString gateName(const mol::Tile &t)
{
    if (t.kind != "WIRE")
        return t.kind;
    return t.id.contains("Lwire", Qt::CaseInsensitive) ? "TURN" : "WIRE";
}
} // namespace

MolecularCanvas::MolecularCanvas(QWidget *parent) : QWidget(parent)
{
    setObjectName("molecularCanvas");
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(96, 90);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

QIcon MolecularCanvas::preview(const mol::Tile &tile)
{
    QPixmap pix(100, 100);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    for (const auto &s : tile.sites)
        paintSite(p, s, QPointF(s.pos) * 10, 10);
    return QIcon(pix);
}

void MolecularCanvas::setDesign(const mol::Design &value)
{
    probeOutput.clear();
    design = value;
    // Resolve label positions once per design, outside the pan/zoom paint path.
    labels.clear();
    QHash<QPair<int, int>, int> phases;
    QSet<QString> seen;
    for (const auto &site : value.sites)
        if (site.role == Role::Active)
            phases.insert({site.pos.x(), site.pos.y()}, site.phase);
    for (const auto &s : value.sites) {
        if ((s.role != Role::Input && s.role != Role::Output) || seen.contains(s.name))
            continue;
        seen.insert(s.name);
        QPoint outward(0, -1);
        for (QPoint d : {QPoint(1, 0), QPoint(-1, 0), QPoint(0, 1), QPoint(0, -1)}) {
            auto near = s.pos + d;
            if (phases.value({near.x(), near.y()}, -1) == (s.role == Role::Input ? 0 : 3)) {
                outward = -d;
                break;
            }
        }
        labels.append(PinLabel{s.pos, outward, s.name, ink(s)});
    }
    offset = value.tiles.isEmpty() ? QPoint() : value.tiles.first().origin;
    select(-1);
    if (design.sites.isEmpty())
        fit();
    update();
}

// DB17 reads the last phase-3 site before each horizontal output load.
// Lane 0 is the upper pin, regardless of the order of pins in QLL.
void MolecularCanvas::setProbe(const QString &output, int row)
{
    probeOutput.clear();
    QVector<QPoint> taps;
    for (const auto &s : qAsConst(design.sites))
        if (s.role == Role::Output && s.name == output && (s.angle == 0 || s.angle == 180))
            taps.append(s.pos + QPoint(s.angle == 0 ? -1 : 1, 0));
    if (taps.size() == 2 && taps[0].x() == taps[1].x() && (row == 0 || row == 1)) {
        probeOutput = output;
        probeSite = taps[taps[0].y() < taps[1].y() ? row : 1-row];
    }
    update();
}

void MolecularCanvas::fit()
{
    fitted = true;
    if (design.sites.isEmpty()) {
        center = QPointF(5, 5);
        scale = normalZoom;
    } else {
        QRect bounds;
        for (const auto &s : qAsConst(design.sites))
            bounds |= QRect(s.pos, QSize(1, 1));
        for (const auto &t : qAsConst(design.tiles))
            bounds |= QRect(t.origin, QSize(10, 10));
        center = QRectF(bounds).center();
        scale = qBound(.001, qMin(width() / (bounds.width() + 8.), height() / (bounds.height() + 7.)), 32.);
    }
    emit zoomChanged(qRound(scale * 100 / normalZoom));
    update();
}

void MolecularCanvas::setTool(const QString &id)
{
    tool = id;
    dragging = panning = false;
    setCursor(tool.isEmpty() ? Qt::ArrowCursor : Qt::CrossCursor);
    update();
}

void MolecularCanvas::setGrid(bool visible)
{
    grid = visible;
    update();
}
void MolecularCanvas::select(int index)
{
    selection = index;
    emit selectionChanged(index);
    update();
}

void MolecularCanvas::changeZoom(double factor, QPointF focus)
{
    fitted = false;
    const auto delta = focus - QPointF(width() / 2., height() / 2.);
    const auto next = qBound(.001, scale * factor, 84.);
    if (next == scale)
        return;
    center += delta * (1 / scale - 1 / next);
    scale = next;
    emit zoomChanged(qRound(scale * 100 / normalZoom));
    update();
}

void MolecularCanvas::zoom(double factor)
{
    changeZoom(factor, rect().center());
}

QPoint MolecularCanvas::snap(QPoint pos) const
{
    const auto local = (QPointF(pos) - QPointF(width() / 2., height() / 2.)) / scale + center - QPointF(offset);
    return offset + QPoint(int(std::floor(local.x() / 10)) * 10, int(std::floor(local.y() / 10)) * 10);
}

int MolecularCanvas::hit(QPoint pos) const
{
    const auto point = snap(pos);
    for (int i = 0; i < design.tiles.size(); ++i)
        if (design.tiles[i].origin == point)
            return i;
    return -1;
}

void MolecularCanvas::paintEvent(QPaintEvent *event)
{
    QPainter p(this);
    p.fillRect(event->rect(), Qt::white);
    const QPointF origin = QPointF(width() / 2., height() / 2.) - center * scale;
    auto at = [&](QPoint pt) { return origin + QPointF(pt) * scale; };
    const double side = 10 * scale;
    auto box = [&](QPoint pt) { return QRectF(at(pt), QSizeF(side, side)); };
    const auto original = font();
    if (grid && side >= 7) {
        const auto start = at(snap({0, 0}));
        p.setPen(QColor("#e0e6ed"));
        for (double x = start.x(); x < width(); x += side)
            p.drawLine(qRound(x), 0, qRound(x), height());
        for (double y = start.y(); y < height(); y += side)
            p.drawLine(0, qRound(y), width(), qRound(y));
        if (scale >= 11 && double(width()) * height() / scale / scale < 28000) {
            p.setPen(QColor("#d9e1ec"));
            QVector<QPoint> points;
            const auto dirty = event->rect().adjusted(-1, -1, 1, 1);
            for (double y = start.y(); y < height() && y <= dirty.bottom(); y += scale) {
                if (y < dirty.top())
                    continue;
                for (double x = start.x(); x < width() && x <= dirty.right(); x += scale)
                    if (x >= dirty.left())
                        points.append(QPoint(qRound(x), qRound(y)));
            }
            p.drawPoints(points);
        }
    }
    auto outline = [&](QPoint pt, QColor color, bool active) {
        const auto area = box(pt);
        p.fillRect(area, active ? QColor(32, 117, 209, 23) : QColor(57, 86, 131, 8));
        p.setPen(QPen(color, active ? 2 : 1));
        p.setBrush(Qt::NoBrush);
        p.drawRect(area.adjusted(1, 1, -1, -1));
    };
    const auto dirty = QRectF(event->rect()).adjusted(-3, -3, 3, 3);
    for (int i = 0; i < design.tiles.size(); ++i) {
        const auto &place = design.tiles.at(i);
        if (!dirty.intersects(box(place.origin)))
            continue;
        const bool selected = selection == i;
        if (side >= 10)
            outline(place.origin, selected ? QColor("#0c74ce") : QColor("#b2c6d8"), selected);
        if (scale >= 4 && scale < 11) {
            const auto *t = mol::findTile(place.id);
            if (t) {
                auto f = original;
                f.setPixelSize(qBound(8, qRound(side / 6), 12));
                f.setBold(true);
                p.setFont(f);
                const auto area = box(place.origin);
                const auto mid = area.center();
                p.setPen(QPen(QColor("#90abc2"), qMax(1., scale * .34)));
                for (auto c : t->inputs + t->outputs) {
                    const QPointF edge(c == 'W' ? -1 : c == 'E' ? 1 : 0, c == 'N' ? -1 : c == 'S' ? 1 : 0);
                    p.drawLine(mid, mid + edge * (side / 2));
                }
                const auto text = gateName(*t);
                const int width = p.fontMetrics().horizontalAdvance(text);
                if (width < side - 6) {
                    QRectF nameBox(0, 0, width + 5, p.fontMetrics().height() + 1);
                    nameBox.moveCenter(mid);
                    p.fillRect(nameBox, QColor("#f8fafd"));
                    p.setPen(QColor("#24476b"));
                    p.drawText(nameBox, Qt::AlignCenter, text);
                }
            }
        }
    }
    p.setRenderHint(QPainter::Antialiasing, scale >= 11);
    const auto siteOrigins = dirty.adjusted(-scale, -scale, 0, 0);
    for (const auto &s : qAsConst(design.sites)) {
        const auto pos = at(s.pos);
        if (!siteOrigins.contains(pos))
            continue;
        if (scale >= 4 && scale < 11 && !design.tiles.isEmpty() && s.role == Role::Active) {
            const QPoint d = s.pos - offset;
            auto edge = [](int n) { return n % 10 == 0 || (n + 1) % 10 == 0; };
            if (!edge(d.x()) && !edge(d.y()))
                continue;
        }
        paintSite(p, s, pos, scale);
    }
    if (scale >= 4) {
        const auto viewport = QRectF(rect()).adjusted(-100, -100, 100, 100);
        auto labelFont = original;
        labelFont.setBold(true);
        p.setFont(labelFont);
        for (const auto &s : labels) {
            const auto pos = at(s.position);
            if (!viewport.contains(pos))
                continue;
            const QPointF direction(s.outward);
            const double len = p.fontMetrics().horizontalAdvance(s.name) + 8.;
            QRectF tag(0, 0, len, p.fontMetrics().height() + 4.);
            tag.moveCenter(pos + QPointF(.5, .5) * scale +
                           direction * (scale * .5 + 4 + (direction.x() ? tag.width() : tag.height()) * .5));
            p.fillRect(tag, QColor(255, 255, 255, 225));
            p.setPen(s.color);
            p.drawText(tag, Qt::AlignCenter, s.name);
        }
    }
    if (!probeOutput.isEmpty()) {
        const QPointF target = at(probeSite) + QPointF(scale * .5, scale * .5);
        const double radius = qMax(6., scale * .64);
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::white, 4));
        p.drawEllipse(target, radius, radius);
        const QColor accent("#ba1540");
        p.setPen(QPen(accent, 2));
        p.drawEllipse(target, radius, radius);
        if (scale < 4 && rect().contains(target.toPoint())) {
            p.setFont(original);
            const double w = p.fontMetrics().horizontalAdvance(probeOutput) + 14.;
            const double h = p.fontMetrics().height() + 4.;
            double sign = target.x() > width() * .5 ? 1 : -1;
            if (target.x() + sign * (w + 28) < 0 || target.x() + sign * (w + 28) > width())
                sign = -sign;
            // Move an inward-facing label off the routing when space permits.
            QPointF edge = target + QPointF(sign * 25, target.y() < 38 ? 16 : -16);
            auto tagAt = [&](QPointF tip) {
                return QRectF(tip.x() - (sign < 0 ? w : 0), tip.y() - h * .5, w, h);
            };
            for (double dy : {-16., 16., -44., 44., -72., 72.}) {
                const QPointF tip = target + QPointF(sign * 25, dy);
                const auto area = tagAt(tip).adjusted(-3,-3,3,3);
                if (!QRectF(rect()).contains(area)) continue;
                bool clear = true;
                for (const auto &tile : qAsConst(design.tiles)) {
                    if (area.intersects(box(tile.origin))) { clear = false; break; }
                }
                if (clear) { edge = tip; break; }
            }
            const auto tag = tagAt(edge);
            QLineF leader(target, edge);
            leader.setP1(leader.pointAt(radius / leader.length()));
            p.drawLine(leader);
            p.fillRect(tag, accent);
            p.setPen(Qt::white);
            p.drawText(tag, Qt::AlignCenter, probeOutput);
        }
    }
    if (hovering && (!tool.isEmpty() || dragging) && !panning) {
        const auto target = snap(pointer);
        const auto *tile = mol::findTile(dragging && selection >= 0 ? design.tiles.at(selection).id : tool);
        if (tile) {
            const int occupied = hit(pointer);
            outline(target,
                    occupied < 0 || (dragging && selection == occupied) ? QColor("#1976d2") : QColor("#bd3541"),
                    true);
            p.setOpacity(.62);
            for (const auto &s : tile->sites)
                paintSite(p, s, at(target + s.pos), scale);
        }
    } else if (design.sites.isEmpty()) {
        p.setFont(original);
        p.setPen(QColor("#50647c"));
        p.drawText(rect().adjusted(12, 0, -12, 0), Qt::AlignCenter | Qt::TextWordWrap,
                   tr("Select a SIM(7) cell on the left, then click the grid to place it."));
    }
}

void MolecularCanvas::wheelEvent(QWheelEvent *e)
{
    if (!e->angleDelta().y())
        return;
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    const auto focus = e->position();
#else
    const auto focus = e->posF();
#endif
    changeZoom(std::pow(1.25, e->angleDelta().y() / 120.), focus);
    e->accept();
}
void MolecularCanvas::mousePressEvent(QMouseEvent *e)
{
    pointer = press = e->pos();
    if (e->button() == Qt::MiddleButton ||
        (e->button() == Qt::LeftButton && tool.isEmpty() && hit(pointer) < 0)) {
        panning = true;
        setCursor(Qt::ClosedHandCursor);
        if (e->button() == Qt::LeftButton)
            select(-1);
    } else if (e->button() == Qt::LeftButton) {
        if (!tool.isEmpty())
            emit placed(tool, snap(pointer), -1);
        else
            select(hit(pointer));
    } else if (e->button() == Qt::RightButton) {
        emit selectRequested();
        select(hit(pointer));
    }
}
void MolecularCanvas::mouseMoveEvent(QMouseEvent *e)
{
    const bool wasPreviewing = hovering && (dragging || !tool.isEmpty());
    const QPoint previous = pointer;
    hovering = true;
    if (panning) {
        center -= QPointF(e->pos() - pointer) / scale;
        fitted = false;
    } else if ((e->buttons() & Qt::LeftButton) && tool.isEmpty() && selection >= 0 &&
               (e->pos() - press).manhattanLength() >= QApplication::startDragDistance()) {
        dragging = true;
    }
    pointer = e->pos();
    if (panning) {
        update();
    } else if (dragging || !tool.isEmpty()) {
        // The preview only changes when it crosses a tile boundary.
        const auto from = snap(previous), to = snap(pointer);
        if (wasPreviewing && from == to)
            return;
        if (!wasPreviewing && design.sites.isEmpty()) {
            update(); // Hide the empty-canvas hint.
            return;
        }
        const QPointF origin = QPointF(width() / 2., height() / 2.) - center * scale;
        auto previewRect = [&](QPoint tile) {
            return QRectF(origin + QPointF(tile) * scale, QSizeF(10 * scale, 10 * scale))
                .toAlignedRect().adjusted(-3, -3, 3, 3);
        };
        if (wasPreviewing)
            update(previewRect(from));
        update(previewRect(to));
    }
}
void MolecularCanvas::mouseReleaseEvent(QMouseEvent *e)
{
    if (dragging && selection >= 0 && e->button() == Qt::LeftButton && rect().contains(e->pos()))
        emit placed(design.tiles.at(selection).id, snap(e->pos()), selection);
    panning = dragging = false;
    setCursor(tool.isEmpty() ? Qt::ArrowCursor : Qt::CrossCursor);
    update();
}
void MolecularCanvas::contextMenuEvent(QContextMenuEvent *e)
{
    QMenu menu(this);
    if (selection >= 0)
        menu.addAction(tr("Delete Cell"), this, &MolecularCanvas::deleteRequested);
    menu.addAction(tr("Fit Design"), this, &MolecularCanvas::fit);
    menu.exec(e->globalPos());
}
void MolecularCanvas::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_Escape) {
        emit selectRequested();
        select(-1);
    } else
        QWidget::keyPressEvent(e);
}
void MolecularCanvas::leaveEvent(QEvent *)
{
    hovering = false;
    update();
}
void MolecularCanvas::resizeEvent(QResizeEvent *)
{
    if (fitted)
        fit();
}
