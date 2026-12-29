#include "Array32Canvas.h"
#include "molecular/Array32.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace
{
using namespace mol::fpga;
constexpr double maximumScale = 320.;
constexpr double padEditScale = 16.;
const QColor blade("#216ecd");
const QColor phases[] = {QColor("#177c73"), QColor("#2e64bd"), QColor("#9655b7"), QColor("#c96b1a")};
enum Ink { Track, Crossing, Lut, Switch00, Switch01, Switch10, Switch11, Count };
const QColor inks[] = {QColor("#859bae"), QColor("#a5b8c9"), QColor("#7950bc"), QColor("#3876ad"),
                       QColor("#138578"), QColor("#ba661b"), QColor("#c34264")};

QColor translucent(QColor color, int alpha)
{
    color.setAlpha(alpha);
    return color;
}

QPointF edge(QChar side)
{
    if (side == 'N')
        return {0, -.5};
    if (side == 'S')
        return {0, .5};
    if (side == 'W')
        return {-.5, 0};
    return {.5, 0};
}

// One lookup plane and one 1-pixel-per-tile image shared by every document.
// At full fit this avoids walking millions of molecular sites on each frame.
struct Atlas {
    QVector<qint16> owner;
    QImage tracks;
    QHash<QString, int> controls;
    QHash<int, int> pads;
    QVector<QRect> banks;

    Atlas()
    {
        const auto &a = array32();
        owner.fill(-1, a.width * a.height);
        banks.resize(5);
        for (int i = 0; i < a.controls.size(); ++i)
            controls.insert(a.controls[i], i);
        for (int i = 0; i < a.pads.size(); ++i) {
            const auto pos = a.pads[i].tile;
            pads.insert(pos.y() * a.width + pos.x(), i);
        }
        for (int i = 0; i < a.blocks.size(); ++i) {
            const auto &b = a.blocks[i];
            banks[b.bank] |= b.bounds;
            for (int y = b.bounds.top(); y <= b.bounds.bottom(); ++y)
                std::fill_n(owner.begin() + y * a.width + b.bounds.left(), b.bounds.width(), i);
        }
        tracks = QImage(a.width, a.height, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < a.height; ++y) {
            auto *row = reinterpret_cast<QRgb *>(tracks.scanLine(y));
            for (int x = 0; x < a.width; ++x)
                row[x] = a.tile(x, y) ? inks[Track].rgb() : 0;
        }
    }
};

const Atlas &atlas()
{
    static const Atlas image;
    return image;
}

int value(const QByteArray &hex, const QString &name)
{
    const int index = atlas().controls.value(name, -1);
    return index < 0 ? -1 : int(bit(hex, index));
}

int ink(const Block &b, int state)
{
    if (b.kind == "lut")
        return Lut;
    if (b.kind == "sw")
        return Switch00 + state;
    return Crossing;
}

QString stateText(const Block &b, int state)
{
    if (b.kind == "lut")
        return "0x" + QString::number(state, 16).toUpper();
    if (b.kind == "sw")
        return QString::number(state, 2).rightJustified(2, '0');
    return {};
}

QRectF board()
{
    const auto &a = array32();
    return {0., 0., double(a.width), double(a.height)};
}
} // namespace

Array32Canvas::Array32Canvas(QWidget *parent) : QWidget(parent)
{
    setObjectName("array32Canvas");
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMinimumSize(110, 100);
    setConfiguration(QByteArray(304, '0'));
    fit();
}

void Array32Canvas::setConfiguration(const QByteArray &hex)
{
    if (hex == configuration || hex.size() != 304)
        return;
    for (const char c : hex)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return;
    const auto &a = array32();
    configuration = hex;
    states.resize(a.blocks.size());
    if (overview.isNull())
        overview = atlas().tracks.copy();
    QPainter p(&overview);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    for (int i = 0; i < a.blocks.size(); ++i) {
        const auto &b = a.blocks[i];
        int code = 0;
        if (b.kind == "sw") {
            code = 2 * (value(hex, b.name + "_u") > 0) + (value(hex, b.name + "_v") > 0);
        } else if (b.kind == "lut") {
            for (int k = 0; k < 4; ++k)
                if (value(hex, b.name + "_cfg" + QString::number(k)) > 0)
                    code |= 1 << k;
        }
        states[i] = code;
        p.fillRect(b.bounds, inks[ink(b, code)]);
    }
    update();
}

void Array32Canvas::setPortValues(quint32 inputs, quint32 outputs)
{
    if (inputs == inputWord && outputs == outputWord)
        return;
    inputWord = inputs;
    outputWord = outputs;
    update();
}

int Array32Canvas::padValue(const QString &name) const
{
    if (name.startsWith("PI") || name.startsWith("PO")) {
        const auto word = name.startsWith("PI") ? inputWord : outputWord;
        const int lane = name.mid(2).toInt();
        return lane >= 0 && lane < 32 ? int((word >> lane) & 1u) : -1;
    }
    return value(configuration, name);
}

int Array32Canvas::padAt(QPointF point) const
{
    if (!viewport().contains(point))
        return -1;
    const auto pos = toTile(point);
    const auto &a = array32();
    if (pos.x() < 0 || pos.y() < 0 || pos.x() >= a.width || pos.y() >= a.height)
        return -1;
    return atlas().pads.value(int(pos.y()) * a.width + int(pos.x()), -1);
}

QRectF Array32Canvas::viewport() const
{
    // Reserve the map's strip even at full fit. Zooming never moves the
    // center of the viewport or covers a programmable switch with an overlay.
    const int bar = qMax(fontMetrics().height() + 14, qMin(width() / 18, 46));
    return QRectF(rect()).adjusted(0, 0, 0, -bar);
}

QRectF Array32Canvas::minimap() const
{
    const auto area = viewport();
    if (scale < base * 1.2 || area.width() < 330 || area.height() < 160)
        return {};
    const double w = std::clamp(area.width() * .24, 130., 225.);
    const double h = w * board().height() / board().width();
    return {area.right() - w - 10, (height() + area.bottom() - h) / 2., w, h};
}

QPointF Array32Canvas::toTile(QPointF point) const
{
    return center + (point - viewport().center()) / scale;
}

int Array32Canvas::hit(QPointF point) const
{
    if (!viewport().contains(point) || minimap().contains(point))
        return -1;
    const auto pos = toTile(point);
    const auto &a = array32();
    if (pos.x() < 0 || pos.y() < 0 || pos.x() >= a.width || pos.y() >= a.height)
        return -1;
    return atlas().owner[int(pos.y()) * a.width + int(pos.x())];
}

void Array32Canvas::selectBlock(int index)
{
    selected = index >= 0 && index < states.size() ? index : -1;
    update();
}

void Array32Canvas::choose(int index)
{
    if (index == selected)
        return;
    selectBlock(index);
    emit blockSelected(selected);
}

void Array32Canvas::recenter(QPointF point)
{
    center.setX(std::clamp(point.x(), 0., board().width()));
    center.setY(std::clamp(point.y(), 0., board().height()));
    hover = -1;
    update();
}

void Array32Canvas::placeView()
{
    const auto area = viewport();
    auto fitScale = [&](QRectF bounds) {
        return std::min((area.width() - 34) / bounds.width(), (area.height() - 50) / bounds.height());
    };
    base = std::max(.001, fitScale(board()));
    if (!target.isEmpty()) {
        scale = std::clamp(fitScale(target), base, maximumScale);
        recenter(target.center());
    } else {
        scale = std::max(base, scale);
        update();
    }
    emit zoomChanged(qRound(100 * scale / base));
}

void Array32Canvas::fit()
{
    target = board();
    placeView();
}

void Array32Canvas::focusBank(int bank)
{
    if (bank < 0 || bank >= atlas().banks.size())
        return;
    const auto bounds = atlas().banks[bank];
    target = QRectF(bounds.x(), 0, bounds.width(), board().height());
    placeView();
}

void Array32Canvas::focusBlock(int index)
{
    if (index < 0 || index >= states.size())
        return;
    selectBlock(index);
    target = QRectF(array32().blocks[index].bounds).adjusted(-1, -1, 1, 1);
    placeView();
}

void Array32Canvas::zoom(double factor)
{
    zoomAt(factor, viewport().center());
}

void Array32Canvas::zoomAt(double factor, QPointF point)
{
    if (!(factor > 0))
        return;
    const double next = std::clamp(scale * factor, base, maximumScale);
    if (next <= base)
        return fit();
    const auto anchor = toTile(point);
    target = {};
    scale = next;
    recenter(anchor - (point - viewport().center()) / scale);
    emit zoomChanged(qRound(100 * scale / base));
}

void Array32Canvas::resizeEvent(QResizeEvent *)
{
    placeView();
}

// A template stamp contains the actual 10 x 10 SIM(7) site positions.
// At high zoom each active site resolves into the physical molecule pair.
const QImage &Array32Canvas::stamp(const mol::Tile *tile)
{
    auto it = stamps.constFind(tile);
    if (it != stamps.cend())
        return it.value();
    const double unit = pixels / 10.;
    QImage image(pixels, pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    QFont label = font();
    label.setPixelSize(qMax(1, qRound(unit * .74)));
    label.setBold(true);
    p.setFont(label);
    for (const auto &s : tile->sites) {
        const auto point = (QPointF(s.pos) + QPointF(.5, .5)) * unit;
        const auto box = QRectF(point - QPointF(.45, .45) * unit, QSizeF(.9 * unit, .9 * unit));
        p.setPen(Qt::NoPen);
        if (s.role == mol::Role::Constant) {
            p.fillRect(box, QColor("#293f53"));
            if (scale >= 90) {
                p.setPen(Qt::white);
                p.drawText(box, Qt::AlignCenter, s.name.right(1));
            }
            continue;
        }
        const auto color = phases[s.phase];
        p.setBrush(color);
        if (scale < 88) {
            const auto r = std::max(.8, .44 * unit);
            p.drawEllipse(point, r, r);
        } else {
            p.setBrush(translucent(color, 50));
            p.drawRoundedRect(box, .14 * unit, .14 * unit);
            p.setBrush(color);
            for (double dx : {-.22, .22})
                p.drawEllipse(point + QPointF(dx * unit, 0), .173 * unit, .173 * unit);
        }
    }
    p.end();
    return stamps.insert(tile, image).value();
}

void Array32Canvas::paintArray(QPainter &p)
{
    const auto &a = array32();
    const auto &plane = atlas();
    const auto view = viewport();
    const QPointF origin = view.center() - center * scale;
    const QRectF chip(origin, board().size() * scale);
    const QRect visible = QRectF(toTile(view.topLeft()), view.size() / scale)
                              .toAlignedRect()
                              .intersected(QRect(0, 0, a.width, a.height));
    auto box = [&](QRect bounds) {
        return QRectF(origin + QPointF(bounds.topLeft()) * scale, QSizeF(bounds.size()) * scale);
    };
    p.fillRect(chip, Qt::white);
    p.setPen(QColor("#cbd6e0"));
    p.drawRect(chip);
    for (int i = 0; i < plane.banks.size(); ++i) {
        const auto range = box(plane.banks[i]);
        if (range.right() < 0 || range.left() > width())
            continue;
        if (chip.top() > 18 && range.width() > 50) {
            p.setPen(QColor("#455d73"));
            const auto name = i == 4 ? tr("Output") : tr("Bank %1").arg(i);
            p.drawText(QRectF(range.left(), chip.top() - 23, range.width(), 20), Qt::AlignCenter, name);
        }
        if (i && scale < 3) {
            p.setPen(QColor("#c4d3e1"));
            p.drawLine(QPointF(range.left(), chip.top()), QPointF(range.left(), chip.bottom()));
        }
    }
    for (int i = 0; i < a.blocks.size(); ++i) {
        const auto &b = a.blocks[i];
        if (!b.bounds.intersects(visible))
            continue;
        const auto rect = box(b.bounds);
        const auto color = inks[ink(b, states[i])];
        const bool fixed = b.kind == "cross";
        p.fillRect(rect, translucent(color, fixed ? 13 : scale < 2 ? 62 : 21));
        if (scale >= 1.5 || !fixed) {
            p.setPen(translucent(color, fixed ? 72 : 154));
            p.drawRect(rect);
        }
    }

    if (scale < 4.) {
        p.setRenderHint(QPainter::SmoothPixmapTransform, scale < 1.);
        p.drawImage(chip, overview);
    } else {
        const bool detail = scale >= 15.;
        const int size = qMin(530, qRound(scale * devicePixelRatioF()));
        if (size != pixels) {
            pixels = size;
            stamps.clear();
        }
        if (detail) {
            p.setPen(QColor(122, 149, 170, 39));
            for (int x = visible.left(); x <= visible.right(); ++x) {
                const double x0 = origin.x() + x * scale;
                p.drawLine(QPointF(x0, chip.top()), QPointF(x0, chip.bottom()));
            }
            for (int y = visible.top(); y <= visible.bottom(); ++y) {
                const double y0 = origin.y() + y * scale;
                p.drawLine(QPointF(chip.left(), y0), QPointF(chip.right(), y0));
            }
        }
        QVector<QLineF> tracks[Count];
        for (int y = visible.top(); y <= visible.bottom(); ++y) {
            for (int x = visible.left(); x <= visible.right(); ++x) {
                const auto *tile = a.tile(x, y);
                if (!tile)
                    continue;
                const QPointF corner = origin + QPointF(x, y) * scale;
                if (detail) {
                    p.drawImage(QRectF(corner, QSizeF(scale, scale)), stamp(tile));
                } else {
                    const int i = plane.owner[y * a.width + x];
                    auto &lines = tracks[i < 0 ? Track : ink(a.blocks[i], states[i])];
                    const auto mid = corner + QPointF(.5, .5) * scale;
                    for (auto dir : tile->inputs)
                        lines.append({mid, mid + edge(dir) * scale});
                    for (auto dir : tile->outputs)
                        lines.append({mid, mid + edge(dir) * scale});
                }
            }
        }
        p.setRenderHint(QPainter::Antialiasing);
        for (int i = 0; i < Count; ++i) {
            if (tracks[i].isEmpty())
                continue;
            p.setPen(QPen(inks[i], qMax(1.1, scale * .19)));
            p.drawLines(tracks[i]);
        }
    }

    // A one-digit truth table remains legible in the bank view, before the
    // four individual configuration pads can be resolved.
    if (scale >= .8 && scale < 4.) {
        p.save();
        QFont f = font();
        f.setBold(true);
        f.setPixelSize(12);
        p.setFont(f);
        p.setPen(Qt::white);
        for (int i = 0; i < a.blocks.size(); ++i) {
            const auto &b = a.blocks[i];
            if (b.kind != "lut" || !b.bounds.intersects(visible))
                continue;
            const auto mid = box(b.bounds).center();
            const QRectF badge(mid.x() - 8, mid.y() - 8, 16, 16);
            p.fillRect(badge, inks[Lut]);
            p.drawText(badge, Qt::AlignCenter, QString::number(states[i], 16).toUpper());
        }
        p.restore();
    }
    p.setRenderHint(QPainter::Antialiasing);
    for (const auto &pad : a.pads) {
        if (!visible.contains(pad.tile))
            continue;
        const bool input = pad.name.startsWith("PI");
        if (scale < 4 && !input && !pad.output)
            continue;
        const int state = padValue(pad.name);
        const auto mid = origin + (QPointF(pad.tile) + QPointF(.5, .5)) * scale;
        const auto color = pad.output ? QColor("#c04130")
                           : input    ? QColor("#00745d")
                           : state    ? QColor("#4a42af")
                                      : QColor("#33485a");
        const double radius = std::clamp(.38 * scale, 1.5, 13.);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(mid, radius, radius);
        if (scale < padEditScale)
            continue;
        const QString text = QString::number(state);
        QFont f = font();
        f.setPixelSize(qMin(13, qRound(scale * .62)));
        f.setBold(true);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRectF(mid.x() - radius, mid.y() - radius, 2 * radius, 2 * radius), Qt::AlignCenter, text);
        if (scale < 44)
            continue;
        const auto contact = mid + edge(pad.side) * (.9 * scale);
        for (double sign : {-1., 1.}) {
            const auto pt = contact + QPointF(0, sign * .05 * scale);
            const double r = .042 * scale;
            p.fillRect(QRectF(pt.x() - r, pt.y() - r, r * 2, r * 2), color);
        }
        f.setPixelSize(11);
        if (scale >= 60 && QFontMetrics(f).horizontalAdvance(pad.name) < scale - 2) {
            p.setFont(f);
            p.setPen(color);
            p.drawText(QRectF(mid.x() - .5 * scale, mid.y() + radius, scale, 18), Qt::AlignCenter, pad.name);
        }
    }
    p.setFont(font());
    p.setBrush(Qt::NoBrush);
    for (int i : {hover, selected}) {
        if (i < 0 || !a.blocks[i].bounds.intersects(visible))
            continue;
        auto area = box(a.blocks[i].bounds);
        if (area.width() < 7)
            area = area.adjusted(-2, -2, 2, 2);
        const auto outline = i == selected ? blade : QColor("#314e67");
        p.setPen(QPen(Qt::white, 4));
        p.drawRect(area);
        p.setPen(QPen(outline, i == selected ? 2.4 : 1.3));
        p.drawRect(area);
        if (i != selected || area.width() < 88)
            continue;
        const auto &b = a.blocks[i];
        const auto text = (b.name + "  " + stateText(b, states[i])).trimmed();
        const int w = fontMetrics().horizontalAdvance(text) + 14;
        const int h = fontMetrics().height() + 5;
        QRectF tag(area.left() - 1, area.top() - h, w, h);
        if (tag.top() < 0)
            tag.moveTop(area.top() + 1);
        p.fillRect(tag, outline);
        p.setPen(Qt::white);
        p.drawText(tag, Qt::AlignCenter, text);
    }
}

void Array32Canvas::paintLegend(QPainter &p)
{
    const auto bar = QRectF(0, viewport().bottom(), width(), height() - viewport().bottom());
    p.fillRect(bar, QColor("#f8fafc"));
    p.setPen(QColor("#d3dde6"));
    p.drawLine(bar.topLeft(), bar.topRight());
    const int right = minimap().isEmpty() ? width() : int(minimap().left()) - 8;
    const bool narrow = right < fontMetrics().horizontalAdvance("LUT SW 00 SW 01 SW 10 SW 11") + 136;
    int x = 12;
    auto key = [&](QColor color, const QString &label) {
        const int w = fontMetrics().horizontalAdvance(label);
        if (x + w + 16 > right)
            return;
        p.fillRect(QRectF(x, bar.center().y() - 4, 9, 9), color);
        p.setPen(QColor("#354c60"));
        p.drawText(QRectF(x + 14, bar.y(), w + 2, bar.height()), Qt::AlignVCenter, label);
        x += w + (narrow ? 21 : 28);
    };
    if (scale < 15.) {
        key(inks[Lut], "LUT");
        for (int i = 0; i < 4; ++i)
            key(inks[Switch00 + i], (narrow && i ? "" : "SW ") + QString::number(i, 2).rightJustified(2, '0'));
        key(inks[Crossing], tr("Crossing"));
    } else {
        for (int i = 0; i < 4; ++i)
            key(phases[i], QString("φ%1").arg(i));
        key(QColor("#293f53"), tr("Constant"));
    }
    const int index = hover >= 0 ? hover : selected;
    if (index >= 0) {
        const auto &b = array32().blocks[index];
        const auto text = (b.name + "  " + stateText(b, states[index])).trimmed();
        if (x + fontMetrics().horizontalAdvance(text) + 15 < right) {
            p.setPen(blade);
            p.drawText(bar.adjusted(x, 0, right - width() - 12, 0), Qt::AlignRight | Qt::AlignVCenter, text);
        }
    }
}

void Array32Canvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor("#f5f8fb"));
    p.save();
    p.setClipRect(viewport());
    paintArray(p);
    p.restore();
    paintLegend(p);
    const auto map = minimap();
    if (!map.isEmpty()) {
        p.setPen(QColor("#b7c8d8"));
        p.setBrush(QColor(255, 255, 255, 245));
        p.drawRect(map.adjusted(-3, -3, 3, 3));
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(map, overview);
        const double ratio = map.width() / board().width();
        QRectF window(toTile(viewport().topLeft()), viewport().size() / scale);
        window = window.intersected(board());
        const QPointF mid = map.topLeft() + window.center() * ratio;
        QRectF marker({}, (window.size() * ratio).expandedTo(QSizeF(5, 5)));
        marker.moveCenter(mid);
        p.setPen(QPen(blade, 1.5));
        p.setBrush(translucent(blade, 35));
        p.drawRect(marker);
    }
}

QString Array32Canvas::describe(QPointF point) const
{
    if (minimap().contains(point))
        return tr("Click or drag to navigate the array.");
    const auto &a = array32();
    const int i = hit(point);
    const auto pos = toTile(point);
    const QPoint tile(qFloor(pos.x()), qFloor(pos.y()));
    QStringList info;
    if (i >= 0) {
        const auto &b = a.blocks[i];
        info << (b.name + "  " + stateText(b, states[i])).trimmed();
    }
    if (scale >= 4.) {
        if (const auto *t = a.tile(tile.x(), tile.y())) {
            info << QString("%1  (%2, %3)").arg(t->id).arg(tile.x()).arg(tile.y());
            if (scale >= 15.) {
                const auto local = (pos - QPointF(tile)) * 10;
                const QPoint cell(qFloor(local.x()), qFloor(local.y()));
                for (const auto &s : t->sites) {
                    if (s.pos == cell) {
                        info << QString("(%1, %2)  %3")
                                    .arg(cell.x())
                                    .arg(cell.y())
                                    .arg(s.role == mol::Role::Active ? QString("φ%1").arg(s.phase) : s.name);
                        break;
                    }
                }
            }
        } else if (const int padIndex = padAt(point); padIndex >= 0) {
            const auto &pad = a.pads[padIndex];
            info << pad.name + " = " + QString::number(padValue(pad.name));
            info << (pad.output             ? tr("Read-only output.")
                     : scale < padEditScale ? tr("Zoom in to edit this pad.")
                                            : tr("Right-click to toggle this pad."));
        }
    }
    return info.join('\n');
}

bool Array32Canvas::event(QEvent *event)
{
    if (event->type() == QEvent::ToolTip) {
        auto *e = static_cast<QHelpEvent *>(event);
        const auto text = describe(e->pos());
        if (!text.isEmpty())
            QToolTip::showText(e->globalPos(), text, this);
        else
            QToolTip::hideText();
        return true;
    }
    return QWidget::event(event);
}

void Array32Canvas::navigateMap(QPoint point)
{
    const auto map = minimap();
    if (map.isEmpty())
        return;
    target = {};
    auto next = (point - map.topLeft()) * (board().width() / map.width());
    // A single pixel in the overview spans several tiles. At molecule
    // scale, anchor to a nearby occupied tile rather than empty substrate.
    if (scale > 60) {
        const auto requested = next;
        double best = 144;
        const auto tile = requested.toPoint();
        for (int y = tile.y() - 12; y <= tile.y() + 12; ++y) {
            for (int x = tile.x() - 12; x <= tile.x() + 12; ++x) {
                if (!array32().tile(x, y))
                    continue;
                const QPointF mid(x + .5, y + .5);
                const auto d = requested - mid;
                const auto distance = QPointF::dotProduct(d, d);
                if (distance >= best)
                    continue;
                best = distance;
                next = mid;
            }
        }
    }
    recenter(next);
}

void Array32Canvas::mousePressEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton && e->button() != Qt::MiddleButton)
        return;
    if (!viewport().contains(e->pos()) && !minimap().contains(e->pos()))
        return;
    press = e->pos();
    movingMap = minimap().contains(press);
    pressed = true;
    dragging = false;
    dragCenter = center;
    if (movingMap)
        navigateMap(press);
}

void Array32Canvas::mouseMoveEvent(QMouseEvent *e)
{
    if (pressed) {
        if (movingMap)
            return navigateMap(e->pos());
        if (!dragging && (e->pos() - press).manhattanLength() < QApplication::startDragDistance())
            return;
        dragging = true;
        setCursor(Qt::ClosedHandCursor);
        target = {};
        if (scale > base)
            recenter(dragCenter - QPointF(e->pos() - press) / scale);
        return;
    }
    const int i = hit(e->pos());
    if (i != hover) {
        hover = i;
        update();
    }
    const int pad = scale >= padEditScale ? padAt(e->pos()) : -1;
    setCursor(i >= 0 || (pad >= 0 && !array32().pads[pad].output) || minimap().contains(e->pos())
                  ? Qt::PointingHandCursor
                  : Qt::ArrowCursor);
}

void Array32Canvas::mouseReleaseEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton && e->button() != Qt::MiddleButton)
        return;
    const bool click = pressed && !dragging && !movingMap && e->button() == Qt::LeftButton &&
                       (press - e->pos()).manhattanLength() < QApplication::startDragDistance();
    pressed = dragging = movingMap = false;
    unsetCursor();
    if (click) {
        if (scale >= padEditScale && padAt(e->pos()) >= 0)
            return;
        const int index = hit(e->pos());
        if (index < 0)
            return;
        choose(index);
        emit blockClicked(index);
    }
}

void Array32Canvas::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton || minimap().contains(e->pos()))
        return;
    const int index = hit(e->pos());
    if (index >= 0) {
        choose(index);
        focusBlock(index);
    } else
        zoomAt(2., e->pos());
}

void Array32Canvas::contextMenuEvent(QContextMenuEvent *e)
{
    if (e->reason() != QContextMenuEvent::Keyboard && scale >= padEditScale) {
        const int i = padAt(e->pos());
        if (i >= 0) {
            const auto &pad = array32().pads[i];
            if (pad.output)
                return;
            const int current = padValue(pad.name);
            QMenu menu(this);
            menu.setObjectName("array32PadMenu");
            auto *toggle =
                menu.addAction(tr("Toggle %1 (%2 → %3)").arg(pad.name).arg(current).arg(1 - current));
            toggle->setObjectName("toggleArray32Pad");
            if (menu.exec(e->globalPos()) == toggle)
                emit padToggleRequested(pad.name);
            return;
        }
    }
    const int index = e->reason() == QContextMenuEvent::Keyboard ? selected : hit(e->pos());
    if (index < 0)
        return;
    choose(index);
    emit blockMenuRequested(index, e->globalPos());
}

void Array32Canvas::wheelEvent(QWheelEvent *e)
{
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    const auto point = e->position();
#else
    const auto point = e->posF();
#endif
    const auto delta = e->pixelDelta().isNull() ? e->angleDelta().y() : e->pixelDelta().y();
    if (delta)
        zoomAt(std::pow(1.32, delta / 120.), minimap().contains(point) ? viewport().center() : point);
    e->accept();
}

void Array32Canvas::keyPressEvent(QKeyEvent *e)
{
    QPointF step;
    switch (e->key()) {
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        return zoom(1.32);
    case Qt::Key_Minus:
        return zoom(1 / 1.32);
    case Qt::Key_Home:
        return fit();
    case Qt::Key_Escape:
        return fit();
    case Qt::Key_Return:
        return focusBlock(selected);
    case Qt::Key_Left:
        step.setX(-1);
        break;
    case Qt::Key_Right:
        step.setX(1);
        break;
    case Qt::Key_Down:
        step.setY(1);
        break;
    case Qt::Key_Up:
        step.setY(-1);
        break;
    default:
        return QWidget::keyPressEvent(e);
    }
    if (scale > base) {
        target = {};
        recenter(center + step * (65. / scale));
    }
}

void Array32Canvas::leaveEvent(QEvent *)
{
    hover = -1;
    update();
}
