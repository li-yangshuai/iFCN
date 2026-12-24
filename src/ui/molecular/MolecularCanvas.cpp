#include "MolecularCanvas.h"
#include "ui/UiScale.h"
#include "ui/view/WheelZoom.h"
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
QColor phaseInk(int phase)
{
    static const QColor phases[]{"#187c76", "#3261b6", "#8958bc", "#c47324"};
    return phases[phase & 3];
}

QColor ink(const mol::Site &s)
{
    if (s.role == Role::Input)
        return QColor("#0677c2");
    if (s.role == Role::Output)
        return QColor("#c74059");
    if (s.role == Role::Constant)
        return QColor("#28374e");
    return phaseInk(s.phase);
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

bool useGatePreview(PreviewMode mode, double scale)
{
    return mode == PreviewMode::Gates || (mode == PreviewMode::Auto && scale >= 4 && scale < 11);
}

void paintGate(QPainter &p, const mol::Tile &tile, const QRectF &area, QFont font)
{
    const double side = area.width();
    if (side < 3) {
        p.fillRect(area, QColor("#567a9c"));
        return;
    }
    const auto mid = area.center();
    p.setPen(QPen(QColor("#90abc2"), qBound(1., side * .034, 5.), Qt::SolidLine, Qt::FlatCap));
    for (auto c : tile.inputs + tile.outputs) {
        const QPointF edge(c == 'W' ? -1 : c == 'E' ? 1 : 0, c == 'N' ? -1 : c == 'S' ? 1 : 0);
        p.drawLine(mid, mid + edge * (side / 2));
        // SIM(7) ports occupy the two central sites of a face, phase 0 in and 3 out.
        const double unit = side / 10;
        QRectF port(0, 0, edge.x() ? unit : 2 * unit, edge.x() ? 2 * unit : unit);
        port.moveCenter(mid + edge * (side / 2 - unit / 2));
        p.fillRect(port, phaseInk(tile.inputs.contains(c) ? 0 : 3));
    }
    // At distant zoom preserve the connections without drawing over the ports.
    if (side < 24)
        return;
    font.setPixelSize(qBound(8, qRound(side / 6), 28));
    font.setBold(true);
    const double available = .8 * side - 5;
    auto text = gateName(tile);
    if (text == "FANOUT" && QFontMetrics(font).horizontalAdvance(text) > available)
        text = QString("FO%1").arg(tile.outputs.size());
    while (font.pixelSize() > 7 && QFontMetrics(font).horizontalAdvance(text) > available)
        font.setPixelSize(font.pixelSize() - 1);
    const QFontMetrics metrics(font);
    const int width = metrics.horizontalAdvance(text);
    if (width > available)
        return;
    QRectF nameBox(0, 0, width + 5, metrics.height() + 1);
    nameBox.moveCenter(mid);
    p.fillRect(nameBox, QColor("#f8fafd"));
    p.setPen(QColor("#24476b"));
    p.setFont(font);
    p.drawText(nameBox, Qt::AlignCenter, text);
}
} // namespace

MolecularCanvas::MolecularCanvas(QWidget *parent) : QWidget(parent)
{
    setObjectName("molecularCanvas");
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(96, 90);
    setAttribute(Qt::WA_OpaquePaintEvent);
    fit();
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

QIcon MolecularCanvas::cellIcon(const QVector<mol::Site> &sites)
{
    QPixmap pix(64, 64);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing);
    const int unit = sites.size() == 1 ? 58 : 30;
    const QPointF start = sites.size() == 1 ? QPointF(3, 3) : QPointF(17, 2);
    for (const auto &site : sites)
        paintSite(p, site, start + QPointF(site.pos) * unit, unit);
    return QIcon(pix);
}

void MolecularCanvas::setDesign(const mol::Design &value)
{
    probeOutput.clear();
    // A freshly placed pin pair now occupies the preview location. Keep it
    // visible without a red collision marker until the mouse moves again.
    hovering = dragging = false;
    design = value;
    // Resolve label positions once per design, outside the pan/zoom paint path.
    labels.clear();
    positions.clear();
    QSet<QString> seen;
    for (int i = 0; i < value.sites.size(); ++i) {
        const auto &site = value.sites.at(i);
        positions.insert({site.pos.x(), site.pos.y()}, i);
    }
    for (const auto &s : value.sites) {
        if ((s.role != Role::Input && s.role != Role::Output) || seen.contains(s.name))
            continue;
        seen.insert(s.name);
        QPoint outward(0, -1);
        for (QPoint d : {QPoint(1, 0), QPoint(-1, 0), QPoint(0, 1), QPoint(0, -1)}) {
            const int index = siteAt(s.pos + d);
            if (index >= 0 && value.sites.at(index).role == Role::Active &&
                value.sites.at(index).phase == (s.role == Role::Input ? 0 : 3)) {
                outward = -d;
                break;
            }
        }
        labels.append(PinLabel{s.pos, outward, s.name, ink(s)});
    }
    if (!value.tiles.isEmpty())
        offset = value.tiles.first().origin;
    else if (value.sites.isEmpty())
        offset = {};
    select(-1);
    // Undoing the first placement or removing the last site must not move
    // the viewport away from the location restored by Redo or Undo.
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
    brush.clear();
    templateWithPins.clear();
    if (!id.isEmpty() && mol::findTile(id))
        templateWithPins = mol::assemble({{{}, id}}).sites;
    dragging = panning = false;
    setCursor(tool.isEmpty() ? Qt::ArrowCursor : Qt::CrossCursor);
    update();
}

void MolecularCanvas::setCellMode(bool enabled)
{
    if (editingCells == enabled)
        return;
    editingCells = enabled;
    setTool({});
    select(-1);
}

void MolecularCanvas::setPreviewMode(PreviewMode mode)
{
    if (previewPreference == mode)
        return;
    previewPreference = mode;
    update();
}

bool MolecularCanvas::tileOverviewVisible() const
{
    // A hand-drawn layout may have no exact decomposition into SIM(7) gates.
    return !design.tiles.isEmpty() && useGatePreview(previewPreference, scale);
}

void MolecularCanvas::setCellTool(const QVector<mol::Site> &sites)
{
    setTool({});
    select(-1);
    brush = sites;
    setCursor(Qt::CrossCursor);
}

int MolecularCanvas::siteAt(QPoint pos) const
{
    return positions.value({pos.x(), pos.y()}, -1);
}

QVector<int> MolecularCanvas::cellGroup(int index) const
{
    if (index < 0 || index >= design.sites.size())
        return {};
    const auto &s = design.sites.at(index);
    if (s.role == Role::Input || s.role == Role::Output) {
        for (auto d : {QPoint(1, 0), QPoint(-1, 0), QPoint(0, 1), QPoint(0, -1)}) {
            const int neighbor = siteAt(s.pos + d);
            if (neighbor >= 0 && design.sites.at(neighbor).role == s.role &&
                design.sites.at(neighbor).name == s.name)
                return {index, neighbor};
        }
    }
    return {index};
}

QVector<mol::Site> MolecularCanvas::cellStamp(int move) const
{
    if (move < 0)
        return brush;
    QVector<mol::Site> stamp;
    for (int index : cellGroup(move)) {
        auto site = design.sites.at(index);
        site.pos -= design.sites.at(move).pos;
        stamp.append(site);
    }
    return stamp;
}

bool MolecularCanvas::canPlaceCells(QPoint at, const QVector<mol::Site> &stamp, int move) const
{
    const auto moved = cellGroup(move);
    for (const auto &s : stamp) {
        const int occupied = siteAt(at + s.pos);
        if (occupied < 0 || moved.contains(occupied))
            continue;
        // A single click can repaint a phase or a constant, but dragging
        // and paired terminal operations must never overwrite another site.
        if (move >= 0 || stamp.size() != 1 || (s.role != Role::Active && s.role != Role::Constant) ||
            s.role != design.sites.at(occupied).role)
            return false;
    }
    return !stamp.isEmpty();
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
    const auto local = (QPointF(pos) - QPointF(width() / 2., height() / 2.)) / scale + center;
    const QPoint site(int(std::floor(local.x())), int(std::floor(local.y())));
    return editingCells ? site : tileForCell(site).topLeft();
}

QRect MolecularCanvas::tileForCell(QPoint site) const
{
    const auto local = site - offset;
    const auto start = QPoint(int(std::floor(local.x() / 10.)), int(std::floor(local.y() / 10.))) * 10;
    return QRect(offset + start, QSize(10, 10));
}

int MolecularCanvas::hit(QPoint pos) const
{
    const auto point = snap(pos);
    if (editingCells)
        return siteAt(point);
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
    const bool overview = tileOverviewVisible();
    if (grid && side >= 7) {
        const auto gridOrigin = at(offset);
        const auto start = gridOrigin - QPointF(std::ceil(gridOrigin.x() / side), std::ceil(gridOrigin.y() / side)) * side;
        if (editingCells && scale >= 7) {
            p.setPen(QColor("#eff2f7"));
            for (double x = start.x(); x < width(); x += scale)
                p.drawLine(qRound(x), 0, qRound(x), height());
            for (double y = start.y(); y < height(); y += scale)
                p.drawLine(0, qRound(y), width(), qRound(y));
        }
        p.setPen(QColor("#e0e6ed"));
        for (double x = start.x(); x < width(); x += side)
            p.drawLine(qRound(x), 0, qRound(x), height());
        for (double y = start.y(); y < height(); y += side)
            p.drawLine(0, qRound(y), width(), qRound(y));
        if (!overview && !editingCells && scale >= 11 && double(width()) * height() / scale / scale < 28000) {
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
    // Keep both the source and the destination visible when editing a cell.
    QRect source, targetTile;
    if (overview && editingCells) {
        if (selection >= 0 && selection < design.sites.size())
            source = tileForCell(design.sites.at(selection).pos);
        if (hovering && (placing() || dragging) && !panning)
            targetTile = tileForCell(snap(pointer));
    }
    for (int i = 0; i < design.tiles.size(); ++i) {
        const auto &place = design.tiles.at(i);
        if (!dirty.intersects(box(place.origin)))
            continue;
        const bool selected = !editingCells && selection == i;
        if (side >= 10)
            outline(place.origin, selected ? QColor("#0c74ce") : QColor("#b2c6d8"), selected);
        if (overview && !source.contains(place.origin) && !targetTile.contains(place.origin)) {
            if (const auto *tile = mol::findTile(place.id))
                paintGate(p, *tile, box(place.origin), original);
        }
    }
    p.setRenderHint(QPainter::Antialiasing, scale >= 11);
    const auto siteOrigins = dirty.adjusted(-scale, -scale, 0, 0);
    for (const auto &s : qAsConst(design.sites)) {
        const auto pos = at(s.pos);
        if (!siteOrigins.contains(pos))
            continue;
        if (overview && s.role == Role::Active && !source.contains(s.pos) && !targetTile.contains(s.pos))
            continue;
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
    auto markCell = [&](QPoint pos, const QColor &color) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(color, 2));
        p.drawRect(QRectF(at(pos), QSizeF(scale, scale)));
    };
    if (editingCells)
        for (int i : cellGroup(selection))
            markCell(design.sites.at(i).pos, QColor("#0c74ce"));
    if (hovering && (placing() || dragging) && !panning) {
        const auto target = snap(pointer);
        if (editingCells) {
            const int move = dragging ? selection : -1;
            const auto stamp = cellStamp(move);
            const bool free = canPlaceCells(target, stamp, move);
            for (const auto &site : stamp) {
                const auto pos = target + site.pos;
                p.setOpacity(.65);
                if (free)
                    paintSite(p, site, at(pos), scale);
                p.setOpacity(1);
                markCell(pos, free ? QColor("#1976d2") : QColor("#bd3541"));
            }
            return;
        }
        const auto *tile = mol::findTile(dragging && selection >= 0 ? design.tiles.at(selection).id : tool);
        if (tile) {
            const int occupied = hit(pointer);
            const bool custom = design.tiles.isEmpty() && !design.sites.isEmpty();
            const auto &sites = custom ? templateWithPins : tile->sites;
            const bool free = custom ? canPlaceCells(target, sites, -1)
                                     : occupied < 0 || (dragging && selection == occupied);
            outline(target, free ? QColor("#1976d2") : QColor("#bd3541"), true);
            p.setOpacity(.62);
            const bool gate = !custom && useGatePreview(previewPreference, scale);
            if (gate)
                paintGate(p, *tile, box(target), original);
            for (const auto &s : sites)
                if (!gate || s.role != Role::Active)
                    paintSite(p, s, at(target + s.pos), scale);
        }
    } else if (design.sites.isEmpty()) {
        p.setFont(original);
        p.setPen(QColor("#50647c"));
        p.drawText(rect().adjusted(12, 0, -12, 0), Qt::AlignCenter | Qt::TextWordWrap,
                   editingCells ? UiScale::bilingual("Choose a cell, then click a grid square.",
                                                     "选择元胞后，单击网格放置。")
                                : tr("Select a SIM(7) cell on the left, then click the grid to place it."));
    }
}

void MolecularCanvas::wheelEvent(QWheelEvent *e)
{
    const auto factor = WheelZoom::factor(*e);
    if (factor == 1.0) {
        e->ignore();
        return;
    }
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    const auto focus = e->position();
#else
    const auto focus = e->posF();
#endif
    changeZoom(factor, focus);
    e->accept();
}
void MolecularCanvas::mousePressEvent(QMouseEvent *e)
{
    pointer = press = e->pos();
    if (e->button() == Qt::MiddleButton ||
        (e->button() == Qt::LeftButton && !placing() && hit(pointer) < 0)) {
        panning = true;
        setCursor(Qt::ClosedHandCursor);
        if (e->button() == Qt::LeftButton)
            select(-1);
    } else if (e->button() == Qt::LeftButton) {
        if (!brush.isEmpty())
            emit cellPlaced(snap(pointer), -1);
        else if (!tool.isEmpty())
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
    const bool wasPreviewing = hovering && (dragging || placing());
    const QPoint previous = pointer;
    hovering = true;
    if (panning) {
        center -= QPointF(e->pos() - pointer) / scale;
        fitted = false;
    } else if ((e->buttons() & Qt::LeftButton) && !placing() && selection >= 0 &&
               (e->pos() - press).manhattanLength() >= QApplication::startDragDistance()) {
        dragging = true;
    }
    pointer = e->pos();
    if (panning) {
        update();
    } else if (dragging || placing()) {
        // Redraw only when the snapped placement changes.
        const auto from = snap(previous), to = snap(pointer);
        if (wasPreviewing && from == to)
            return;
        if (!wasPreviewing && design.sites.isEmpty()) {
            update(); // Hide the empty-canvas hint.
            return;
        }
        const QPointF origin = QPointF(width() / 2., height() / 2.) - center * scale;
        auto previewRect = [&](QPoint tile) {
            if (editingCells) {
                QRect area(tile - QPoint(1, 1), QSize(3, 3));
                if (tileOverviewVisible() && (!wasPreviewing || tileForCell(from) != tileForCell(to)))
                    area |= tileForCell(tile);
                return QRectF(origin + QPointF(area.topLeft()) * scale, QSizeF(area.size()) * scale)
                    .toAlignedRect().adjusted(-3, -3, 3, 3);
            }
            // A template in a custom layout also previews its paired pins.
            const int margin = design.tiles.isEmpty() && !design.sites.isEmpty() ? 1 : 0;
            const qreal side = (10 + 2 * margin) * scale;
            return QRectF(origin + QPointF(tile - QPoint(margin, margin)) * scale, QSizeF(side, side))
                .toAlignedRect().adjusted(-3, -3, 3, 3);
        };
        if (wasPreviewing)
            update(previewRect(from));
        update(previewRect(to));
    }
}
void MolecularCanvas::mouseReleaseEvent(QMouseEvent *e)
{
    if (dragging && selection >= 0 && e->button() == Qt::LeftButton && rect().contains(e->pos())) {
        if (editingCells)
            emit cellPlaced(snap(e->pos()), selection);
        else
            emit placed(design.tiles.at(selection).id, snap(e->pos()), selection);
    }
    panning = dragging = false;
    setCursor(placing() ? Qt::CrossCursor : Qt::ArrowCursor);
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
