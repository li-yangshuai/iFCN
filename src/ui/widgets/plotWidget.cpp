#include "plotWidget.h"
#include "ui/UiScale.h"

#include <QApplication>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QSaveFile>
#include <QScrollBar>
#include <QSvgGenerator>
#include <QToolTip>
#include <algorithm>
#include <cmath>

namespace {
using Kind = WaveformTrace::Kind;

const QColor cursorAColor("#ffe456");
const QColor cursorBColor("#5ce4f7");
const QColor signalColor("#59f576");
const QColor unknownColor("#ff7474");
// The live viewer and its PNG/SVG exports share the same waveform palette.
const QColor canvasColor("#273340");
const QColor namesColor("#303e4e");
const QColor groupColor("#39495c");
const QColor headerColor("#405167");
const QColor selectionColor("#225c94");
const QColor timeGridColor("#536476");
const QColor rowGridColor("#414f60");
const QColor columnEdge("#65768b");
const QColor headingInk("#f2f6fb");
const QColor mutedInk("#cedbea");

bool isLogicSignal(Kind kind) { return kind == Kind::Input || kind == Kind::Output; }
int level(double value) { return value >= 0.5 ? 1 : value <= -0.5 ? 0 : -1; }

QString displayValue(const WaveformTrace &trace, double value, bool logic)
{
    if (logic && isLogicSignal(trace.kind)) {
        const int state = level(value);
        return state < 0 ? QStringLiteral("X") : QString::number(state);
    }
    if (trace.kind == Kind::Clock) return QString::number(value, 'e', 3);
    if (trace.kind == Kind::Voltage && value != 0. && std::abs(value) < 0.0001)
        return QString::number(value, 'e', 3);
    if (std::abs(value) > 9999) return QString::number(value, 'g', 5);
    return QString::number(std::abs(value) < 0.00005 ? 0.0 : value, 'f', 4);
}

int tickInterval(int span, int pixels, int spacing)
{
    const double ideal = double(span) * spacing / qMax(pixels, 1);
    const double unit = std::pow(10.0, std::floor(std::log10(qMax(1.0, ideal))));
    for (double step : {1., 2., 5., 10.})
        if (step * unit >= ideal) return qMax(1, qRound(step * unit));
    return 1;
}
}

PlotWidget::PlotWidget(QWidget *parent) : QAbstractScrollArea(parent)
{
    setObjectName("waveCanvas");
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setMouseTracking(true);
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    setUiScale(UiScale::workspacePercent(window()->size()));
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, [this](int start) {
        if (first == start) return;
        last += start - first;
        first = start;
        refresh();
    });
}

int PlotWidget::px(int value) const { return UiScale::px(value, uiScale); }

void PlotWidget::setUiScale(int percent)
{
    if (uiScale == percent) return;
    uiScale = percent;
    labelFont = UiScale::font(10, percent);
    valueFont = UiScale::codeFont(10, percent);
    // Use the same pixel metrics in the viewport and in PNG/SVG exports.
    labelFont.setPixelSize(qMax(12, px(14)));
    valueFont.setPixelSize(qMax(12, px(13)));
    valueHeight = qMax(px(16), QFontMetrics(valueFont).height());
    ruler = px(50);
    leftInset = px(7);
    rightInset = px(9);
    verticalScrollBar()->setSingleStep(px(40));
    rebuild();
}

void PlotWidget::setData(WaveformData data)
{
    capture = std::move(data);
    current = -1;
    collapsed.fill(false);
    filter.clear();
    drag = Drag::None;
    first = 0;
    last = capture.samples - 1;
    a = last / 3;
    b = last - a;
    marker = false;
    verticalScrollBar()->setValue(0);
    rebuild();
    fit();
}

void PlotWidget::refresh()
{
    viewport()->update();
    emit changed();
}

int PlotWidget::visibleTraceCount() const
{
    return std::count_if(rows.begin(), rows.end(), [](const Row &row) { return row.trace >= 0; });
}

void PlotWidget::rebuild()
{
    rows.clear();
    const QFontMetrics metrics(labelFont);
    const int groupHeight = qMax(px(24), metrics.height() + px(4));
    nameWidth = 0;
    int groups = 0, traces = 0;
    bool selected = false;
    for (Kind kind : {Kind::Input, Kind::Output, Kind::Clock, Kind::Voltage, Kind::Other}) {
        const int header = rows.size();
        for (int i = 0; i < capture.traces.size(); ++i) {
            const auto &signal = capture.traces.at(i);
            if (signal.kind != kind || !signal.visible || !signal.name.contains(filter, Qt::CaseInsensitive)) continue;
            if (rows.size() == header) {
                rows.append({kind, -1, 0, 0, groupHeight});
                ++groups;
            }
            ++rows[header].count;
            if (collapsed[int(kind)]) continue;
            if (nameWidth < px(180))
                nameWidth = qMax(nameWidth, metrics.horizontalAdvance(signal.name));
            rows.append({kind, i, 0, 0, 0});
            selected |= current == i;
            ++traces;
        }
    }
    const int available = viewport()->height() - ruler;
    // Reserve both readouts so toggling B never moves the selected trace.
    const int minHeight = 2 * valueHeight + px(4);
    const int trackHeight = qBound(minHeight, (available - groups * groupHeight) / qMax(1, traces), px(104));
    const int logicHeight = qMin(trackHeight, qMax(px(40), minHeight));
    contentHeight = 0;
    if (!selected) current = -1;
    for (auto &row : rows) {
        row.y = contentHeight;
        if (row.trace >= 0) {
            if (current < 0) current = row.trace;
            row.height = logic && isLogicSignal(row.kind) ? logicHeight : trackHeight;
        }
        contentHeight += row.height;
    }
    verticalScrollBar()->setPageStep(qMax(1, available));
    verticalScrollBar()->setRange(0, qMax(0, contentHeight - available));
    refresh();
}

void PlotWidget::resizeEvent(QResizeEvent *event)
{
    QAbstractScrollArea::resizeEvent(event);
    rebuild();
}

void PlotWidget::scrollContentsBy(int, int) { viewport()->update(); }

void PlotWidget::select(int trace)
{
    if (trace < 0) return;
    current = trace;
    for (const auto &row : rows) {
        if (row.trace != trace) continue;
        const int bottom = row.y + row.height - viewport()->height() + ruler;
        auto *bar = verticalScrollBar();
        bar->setValue(qMin(row.y, qMax(bottom, bar->value())));
        break;
    }
    refresh();
}

void PlotWidget::setFilter(const QString &text)
{
    filter = text.trimmed();
    if (!filter.isEmpty()) collapsed.fill(false);
    verticalScrollBar()->setValue(0);
    rebuild();
}

void PlotWidget::setTraceVisible(int index, bool visible)
{
    if (index < 0 || index >= capture.traces.size()) return;
    auto &trace = capture.traces[index];
    trace.visible = visible;
    if (visible) collapsed[int(trace.kind)] = false;
    rebuild();
}

void PlotWidget::setAllVisible(bool visible)
{
    for (auto &trace : capture.traces) trace.visible = visible;
    collapsed.fill(false);
    rebuild();
}

void PlotWidget::setLogic(bool on)
{
    logic = on;
    rebuild();
}

QString PlotWidget::selectionText() const
{
    if (current < 0)
        return filter.isEmpty() ? tr("No signals selected") : tr("No matching signals");
    const auto &trace = capture.traces[current];
    const QString unit = trace.unitSuffix();
    QString text = tr("%1    Min %2    Max %3").arg(trace.name, displayValue(trace, trace.minimum, logic && capture.molecular) + unit,
                                                            displayValue(trace, trace.maximum, logic && capture.molecular) + unit);
    if (capture.molecular && trace.kind == Kind::Output)
        text += tr("    X means no valid two-lane sample");
    else if (!capture.molecular && logic && isLogicSignal(trace.kind)) text += tr("    X between −0.5 and +0.5");
    return text;
}

void PlotWidget::setRange(int start, int span)
{
    if (capture.samples == 0) return;
    span = qBound(0, span, capture.samples - 1);
    const int target = qBound(0, start, capture.samples - 1 - span);
    auto *bar = horizontalScrollBar();
    bar->setPageStep(span + 1);
    bar->setSingleStep(qMax(1, span / 10));
    bar->setRange(0, capture.samples - 1 - span);
    first = target;
    last = target + span;
    bar->setValue(first);
    refresh();
}

void PlotWidget::fit() { setRange(0, capture.samples - 1); }

void PlotWidget::zoom(double factor, int anchor)
{
    const int span = last - first;
    if (span < 1) return;
    if (anchor < 0) anchor = a >= first && a <= last ? a : first + span / 2;
    const int target = qBound(1, int(qMin(double(capture.samples - 1), std::floor(span * factor))), capture.samples - 1);
    const double ratio = double(anchor - first) / span;
    setRange(anchor - qRound(target * ratio), target);
}

void PlotWidget::pan(int direction)
{
    const int span = last - first;
    setRange(first + direction * qMax(1, span / 4), span);
}

void PlotWidget::reveal(int sample)
{
    if (sample < first || sample > last) setRange(sample - (last - first) / 2, last - first);
    else refresh();
}

void PlotWidget::setCursorA(int sample)
{
    if (!capture.samples) return;
    a = qBound(0, sample, capture.samples - 1);
    reveal(a);
}

void PlotWidget::setCursorB(int sample)
{
    if (!capture.samples) return;
    marker = true;
    b = qBound(0, sample, capture.samples - 1);
    reveal(b);
}

void PlotWidget::setMarker(bool on)
{
    marker = on;
    if (on && (b < first || b > last)) b = last - (last - first) / 3;
    refresh();
}

void PlotWidget::jumpEdge(int direction)
{
    if (current < 0) return;
    const auto &trace = capture.traces.at(current);
    // Navigate to the first stable sample after a transition, skipping the
    // intermediate X region of a slowly changing polarization.
    const double mid = (trace.minimum + trace.maximum) / 2;
    const auto stateAt = [&](int sample) {
        const double value = trace.values[sample];
        return isLogicSignal(trace.kind) ? level(value) : int(value >= mid);
    };
    int previous = -1;
    int target = -1;
    for (int i = 0; i < trace.values.size(); ++i) {
        if (direction < 0 && i >= a) break;
        const int state = stateAt(i);
        if (state < 0) continue;
        if (previous >= 0 && state != previous) {
            if (direction < 0) target = i;
            else if (i > a) { target = i; break; }
        }
        previous = state;
    }
    if (target >= 0) setCursorA(target);
}

int PlotWidget::divider(int width) const
{
    const int fit = qBound(px(196), nameWidth + px(160), px(330));
    const int target = labelWidth ? px(labelWidth) : fit;
    return qMin(target, qMax(px(175), width * 2 / 5));
}

double PlotWidget::xFor(int sample, int width) const
{
    const int origin = divider(width) + leftInset;
    return origin + double(sample - first) * (width - origin - rightInset) / qMax(1, last - first);
}

int PlotWidget::sampleAt(int x) const
{
    const int width = viewport()->width();
    const int origin = divider(width) + leftInset;
    const int pixels = qMax(1, width - origin - rightInset);
    return first + qRound(double(qBound(0, x - origin, pixels)) * (last - first) / pixels);
}

const PlotWidget::Row *PlotWidget::rowAt(int y) const
{
    if (y < ruler) return nullptr;
    const int local = y - ruler + verticalScrollBar()->value();
    for (const auto &row : rows)
        if (local >= row.y && local < row.y + row.height) return &row;
    return nullptr;
}

void PlotWidget::drawTrace(QPainter &p, const WaveformTrace &trace, const QRect &rect) const
{
    const bool digital = logic && isLogicSignal(trace.kind);
    const int span = qMax(1, last - first);
    const auto x = [&](int i) { return rect.left() + double(i - first) * rect.width() / span; };
    const double extent = qMax(1., qMax(std::abs(trace.minimum), std::abs(trace.maximum)));
    const double low = isLogicSignal(trace.kind) ? -extent : trace.minimum;
    const double high = isLogicSignal(trace.kind) ? extent : trace.maximum;
    const auto y = [&](double value) {
        if (low == high) return rect.center().y() + 0.;
        return rect.top() + (high - value) / (high - low) * rect.height();
    };
    p.setRenderHint(QPainter::Antialiasing, !digital);
    const QPen signalPen(signalColor, qMax(1.6, uiScale * 0.018), Qt::SolidLine,
                         Qt::SquareCap, Qt::RoundJoin);
    p.setPen(signalPen);
    if (first == last) {
        p.drawLine(QPointF(rect.left(), y(trace.values[first])), QPointF(rect.right(), y(trace.values[first])));
    } else if (digital) {
        const auto ordinate = [&](int state) {
            return state < 0 ? rect.center().y() : state == 0 ? rect.bottom() : rect.top();
        };
        int start = first;
        int state = level(trace.values[first]);
        for (int i = first + 1; i <= last + 1; ++i) {
            const int next = i > last ? -2 : level(trace.values[i]);
            if (next == state) continue;
            const double end = x(qMin(i, last));
            if (state < 0) {
                p.setPen(QPen(unknownColor, signalPen.widthF()));
            }
            p.drawLine(QPointF(x(start), ordinate(state)), QPointF(end, ordinate(state)));
            p.setPen(signalPen);
            if (i <= last) p.drawLine(QPointF(end, ordinate(state)), QPointF(end, ordinate(next)));
            state = next;
            start = i;
        }
    } else {
        QPolygonF line;
        line.reserve(qMin(span + 1, 4 * rect.width() + 4));
        // Keep each pixel's extrema in time order. Subpixel pulses must still be visible.
        for (int i = first; i <= last;) {
            int end = i, lo = i, hi = i;
            if (span > 2 * rect.width()) {
                const int column = int(x(i));
                while (end < last && int(x(end + 1)) == column) {
                    ++end;
                    if (trace.values[end] < trace.values[lo]) lo = end;
                    if (trace.values[end] > trace.values[hi]) hi = end;
                }
            }
            auto add = [&](int k) { line << QPointF(x(k), y(trace.values[k])); };
            add(i);
            if (lo > hi) std::swap(lo, hi);
            if (lo > i && lo < end) add(lo);
            if (hi > i && hi < end && hi != lo) add(hi);
            if (end > i) add(end);
            i = end + 1;
        }
        p.drawPolyline(line);
    }
    p.setRenderHint(QPainter::Antialiasing, false);
}

void PlotWidget::draw(QPainter &p, QSize size, int scroll, bool exporting) const
{
    const int width = size.width(), height = size.height();
    const int split = divider(width);
    const int valueWidth = QFontMetrics(valueFont).horizontalAdvance("-0.000e-00") + px(30);
    const int valueX = qMax(px(65), split - valueWidth);
    const int origin = split + leftInset, pixels = width - origin - rightInset;
    p.fillRect(QRect(QPoint(), size), canvasColor);
    if (capture.samples == 0) {
        p.setFont(labelFont);
        p.setPen(Qt::white);
        p.drawText(QRect(px(28), 0, width-px(56), height), Qt::AlignCenter | Qt::TextWordWrap,
                   tr("Could not open the waveform.\n%1").arg(toolTip()));
        return;
    }
    if (pixels <= 0) return;
    p.fillRect(0, 0, split, height, namesColor);
    p.fillRect(0, 0, width, ruler, headerColor);

    QFont heading = labelFont;
    heading.setWeight(QFont::DemiBold);
    const auto text = [&](QRect rect, const QColor &ink, const QString &value, int alignment = Qt::AlignLeft) {
        p.setPen(ink);
        p.drawText(rect, alignment | Qt::AlignVCenter, value);
    };

    // Keep both cursor lines clear of tick labels, including when zoomed in.
    const auto cursorX = [&](int sample) {
        return sample < first || sample > last ? -1 : qRound(xFor(sample, width));
    };
    const int ax = cursorX(a), bx = marker ? cursorX(b) : -1;
    const int span = last - first;
    const int step = tickInterval(span, pixels, qMax(px(72), QFontMetrics(valueFont).horizontalAdvance(QString::number(last)) + px(14)));
    int previousRight = split + 1;
    p.setFont(valueFont);
    const int tickHeight = qMax(valueHeight, px(17));
    const auto indexTitle = capture.molecular ? tr("Step (0-based)") : tr("Sample index");
    const int titleWidth = p.fontMetrics().horizontalAdvance(indexTitle);
    if ((ax < 0 || ax > origin + titleWidth + px(12)) && (bx < 0 || bx > origin + titleWidth + px(12)))
        text({origin + px(3), px(2), titleWidth + 1, tickHeight}, mutedInk, indexTitle);
    else if (capture.molecular && pixels > 2*titleWidth + px(90)
             && qMax(ax,bx) < width - titleWidth - px(90))
        text({width - titleWidth - rightInset, px(2), titleWidth + 1, tickHeight}, mutedInk, indexTitle);
    for (qint64 tick = first / step * step; tick <= last; tick += step) {
        const double x = xFor(int(tick), width);
        p.setPen(mutedInk);
        if (step >= 5 && span > 0) {
            for (int i = 1; i < 5; ++i) {
                const int minor = qRound(x + 0.2*i*step*pixels/span);
                if (minor >= origin && minor <= width-rightInset)
                    p.drawLine(minor, ruler-px(4), minor, ruler-1);
            }
        }
        if (tick < first) continue;
        const int tx = qRound(x);
        p.setPen(timeGridColor);
        p.drawLine(tx, ruler, tx, height);
        p.setPen(mutedInk);
        p.drawLine(tx, ruler-px(16), tx, ruler-1);
        const auto number = QString::number(tick);
        const int w = p.fontMetrics().horizontalAdvance(number);
        for (int start : {tx + px(3), tx - w - px(3)}) {
            const int end = start + w;
            if (start <= previousRight + 2 || end >= width) continue;
            if ((ax >= start-1 && ax <= end+1) || (bx >= start-1 && bx <= end+1)) continue;
            text({start, ruler-tickHeight-px(4), w+1, tickHeight}, headingInk, number);
            previousRight = end;
            break;
        }
    }
    p.setPen(columnEdge);
    p.drawLine(0, ruler-1, width-1, ruler-1);

    p.save();
    p.setClipRect(0, ruler, width, height-ruler);
    for (const auto &row : rows) {
        const int top = ruler + row.y - scroll, h = row.height, middle = top + h / 2;
        if (top + h < ruler || top >= height) continue;
        if (row.trace < 0) {
            p.fillRect(0, top, split, h, groupColor);
            p.setPen(rowGridColor);
            p.drawLine(split, top + h - 1, width, top + h - 1);
            p.setBrush(mutedInk);
            p.setPen(Qt::NoPen);
            if (collapsed[int(row.kind)])
                p.drawPolygon(QPolygon({{px(8),middle-px(4)},{px(13),middle},{px(8),middle+px(4)}}));
            else p.drawPolygon(QPolygon({{px(6),middle-px(2)},{px(14),middle-px(2)},{px(10),middle+px(3)}}));
            p.setFont(heading);
            const auto name = tr("%1 (%2)").arg(capture.groupName(row.kind)).arg(row.count);
            text({px(22),top,split-px(26),h}, headingInk,
                 p.fontMetrics().elidedText(name, Qt::ElideRight, split-px(26)));
            continue;
        }

        const auto &trace = capture.traces.at(row.trace);
        const bool selected = current == row.trace && !exporting;
        const QColor ink = selected ? Qt::white : headingInk;
        const int band = marker ? 2 * valueHeight + px(4) : qMax(px(26), valueHeight + px(6));
        // Limit selection to the two table cells. Never tint a trace or its grid.
        if (selected) {
            p.fillRect(0, middle-band/2, split, band, selectionColor);
            p.fillRect(0, middle-band/2, px(3), band, QColor("#76baff"));
        }
        p.setPen(rowGridColor);
        p.drawLine(valueX, top, valueX, top + h - 1);
        p.drawLine(0, top + h - 1, width, top + h - 1);
        p.setPen(row.kind == Kind::Clock ? QColor("#ce9ef5") :
                 row.kind == Kind::Output ? QColor("#8bdfae") : QColor("#82c8ff"));
        if (row.kind == Kind::Clock) {
            p.drawPolyline(QPolygon({{px(20),middle+px(4)}, {px(23),middle+px(4)}, {px(23),middle-px(4)},
                                     {px(29),middle-px(4)}, {px(29),middle+px(4)}, {px(32),middle+px(4)}}));
        } else if (row.kind == Kind::Voltage) {
            p.drawPolyline(QPolygon({{px(20),middle},{px(23),middle-px(4)},{px(29),middle+px(4)},{px(32),middle}}));
        } else {
            const int dir = row.kind == Kind::Output ? -1 : 1;
            p.drawLine(px(20),middle,px(32),middle);
            p.drawPolyline(QPolygon({{px(26),middle-px(4)},{px(26+5*dir),middle},{px(26),middle+px(4)}}));
        }
        p.setFont(labelFont);
        text({px(38), top, valueX-px(42), h}, ink,
             p.fontMetrics().elidedText(trace.name, Qt::ElideMiddle, valueX-px(42)));
        p.setFont(valueFont);
        const auto readout = [&](int sample, int center, const QString &tag, const QColor &color) {
            const auto value = displayValue(trace, trace.values.at(sample), logic);
            const int y = center - valueHeight/2;
            if (marker) text({valueX+px(6), y, px(12), valueHeight}, color, tag);
            const int start = valueX + px(marker ? 18 : 4);
            text({start, y, split-start-px(6), valueHeight}, value == "X" ? unknownColor : ink,
                 value, Qt::AlignRight);
        };
        const int firstY = marker ? middle-valueHeight/2 : middle;
        readout(a, firstY, "A", cursorAColor);
        if (marker) readout(b, firstY+valueHeight, "B", cursorBColor);

        const int pad = qMax(px(7), h/6);
        drawTrace(p, trace, {origin,top+pad,pixels,h-2*pad});
    }
    if (rows.isEmpty()) {
        p.setFont(labelFont);
        text({split, ruler, width-split, height-ruler}, Qt::lightGray, filter.isEmpty()
             ? tr("Choose signals from the Signals menu") : tr("No signals match this filter"),
             Qt::AlignCenter | Qt::TextWordWrap);
    } else {
        p.setPen(rowGridColor);
        p.drawLine(0, ruler+contentHeight-scroll, width, ruler+contentHeight-scroll);
    }
    if (drag == Drag::Range && !exporting && std::abs(mouseX-press.x()) >= 5) {
        const int x = qMin(mouseX, press.x()), w = std::abs(mouseX - press.x());
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(Qt::white, 1, Qt::DashLine));
        p.drawRect(x, ruler+1, w, height-ruler-2);
    }
    p.restore();

    p.setFont(heading);
    text({px(11),0,valueX-px(13),ruler}, headingInk, tr("Name"));
    text({valueX+px(3),0,split-valueX-px(10),ruler}, headingInk,
         marker ? tr("Value (A/B)") : tr("Value"), Qt::AlignRight);
    p.setPen(columnEdge);
    p.drawLine(valueX, 0, valueX, ruler-1);
    p.fillRect(split-1, 0, 2, height, columnEdge);

    // Place labels on the free side of the cursor at the right edge. If
    // both labels overlap, share a single strip while keeping both lines.
    p.setFont(valueFont);
    const auto cursor = [&](int x, const QColor &color, const QString &tag) {
        if (x < 0) return QRect();
        p.setPen(color);
        p.drawLine(x, 0, x, height);
        const int w = p.fontMetrics().horizontalAdvance(tag) + px(6);
        return QRect(qMax(split+2, qMin(x, width-w)), 0, w, tickHeight);
    };
    const auto flag = [&](QRect rect, const QColor &color, const QString &tag) {
        if (rect.isEmpty()) return;
        p.fillRect(rect, color);
        text(rect, Qt::black, tag, Qt::AlignCenter);
    };
    const auto tagA = QString("A %1").arg(a);
    const auto tagB = QString("B %1").arg(b);
    auto boxB = cursor(bx, cursorBColor, tagB);
    auto boxA = cursor(ax, cursorAColor, tagA);
    if (boxA.intersects(boxB)) {
        const int x = qMax(split+2, qMin(qMin(ax, bx), width-boxA.width()-boxB.width()));
        boxA.moveLeft(a <= b ? x : x + boxB.width());
        boxB.moveLeft(a <= b ? x + boxA.width() : x);
    }
    flag(boxB, cursorBColor, tagB);
    flag(boxA, cursorAColor, tagA);
}

void PlotWidget::paintEvent(QPaintEvent *)
{
    QPainter p(viewport());
    draw(p, viewport()->size(), verticalScrollBar()->value(), false);
}

bool PlotWidget::exportTo(const QString &path) const
{
    if (!visibleTraceCount()) return false;
    const QSize size(qMax(800, viewport()->width()), ruler + contentHeight);
    const auto suffix = QFileInfo(path).suffix().toLower();
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly)) return false;
    if (suffix == "svg") {
        QSvgGenerator svg;
        svg.setOutputDevice(&out);
        svg.setSize(size);
        svg.setViewBox(QRect(QPoint(), size));
        QPainter painter(&svg);
        draw(painter, size, 0, true);
        if (!painter.end()) return false;
    } else if (suffix == "png") {
        if (qint64(size.width()) * size.height() > 64000000) return false;
        QImage image(size, QImage::Format_RGB32);
        if (image.isNull()) return false;
        QPainter painter(&image);
        draw(painter, size, 0, true);
        painter.end();
        if (!image.save(&out, "PNG")) return false;
    } else return false;
    return out.commit();
}

void PlotWidget::mousePressEvent(QMouseEvent *event)
{
    if (!capture.samples) return;
    setFocus();
    press = event->pos();
    mouseX = press.x();
    const int width = viewport()->width();
    if (event->button() == Qt::MiddleButton) {
        panStart = first;
        drag = Drag::Pan;
        viewport()->setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (event->button() != Qt::LeftButton) return;
    if (std::abs(mouseX - divider(width)) <= qMax(4, px(4))) {
        drag = Drag::Divider;
        return;
    }
    const Row *row = rowAt(press.y());
    if (row && row->trace < 0 && mouseX < divider(width)) {
        auto &fold = collapsed[int(row->kind)];
        fold = !fold;
        rebuild();
        return;
    }
    if (row && row->trace >= 0) select(row->trace);
    if (mouseX < divider(width)) {
        if (row && row->trace >= 0) drag = Drag::Reorder;
    } else if (event->modifiers().testFlag(Qt::ShiftModifier) ||
               (marker && std::abs(mouseX-xFor(b,width)) < 5 && a != b)) {
        drag = Drag::B;
        setCursorB(sampleAt(mouseX));
    } else if (press.y() < ruler || std::abs(mouseX-xFor(a,width)) < 5) {
        drag = Drag::A;
        setCursorA(sampleAt(mouseX));
    } else drag = Drag::Range;
}

void PlotWidget::mouseMoveEvent(QMouseEvent *event)
{
    const int width = viewport()->width();
    mouseX = qBound(divider(width), event->pos().x(), width);
    switch (drag) {
    case Drag::A: setCursorA(sampleAt(mouseX)); break;
    case Drag::B: setCursorB(sampleAt(mouseX)); break;
    case Drag::Pan:
        setRange(panStart + qRound(double(press.x()-mouseX)*(last-first) /
                                   qMax(1, width-divider(width)-rightInset-leftInset)), last-first);
        break;
    case Drag::Divider: {
        const int position = qBound(px(175), event->pos().x(), qMax(px(175), width*2/5));
        labelWidth = qRound(position * 100.0 / uiScale);
        viewport()->update();
        break;
    }
    case Drag::Range: viewport()->update(); break;
    case Drag::Reorder:
        if ((event->pos()-press).manhattanLength() >= QApplication::startDragDistance())
            viewport()->setCursor(Qt::ClosedHandCursor);
        break;
    case Drag::None:
        if (std::abs(event->x()-divider(width)) <= qMax(4, px(4))) viewport()->setCursor(Qt::SplitHCursor);
        else if (event->x() < divider(width)) viewport()->setCursor(Qt::ArrowCursor);
        else viewport()->setCursor(Qt::CrossCursor);
    }
}

void PlotWidget::mouseReleaseEvent(QMouseEvent *event)
{
    const auto mode = drag;
    drag = Drag::None;
    viewport()->unsetCursor();
    if (mode == Drag::Range) {
        const int start = sampleAt(press.x()), end = sampleAt(event->x());
        if (std::abs(event->x()-press.x()) < 5 || start == end) setCursorA(end);
        else setRange(qMin(start, end), std::abs(start-end));
    } else if (mode == Drag::Reorder && current >= 0) {
        const auto *target = rowAt(event->y());
        if (target && target->trace >= 0 && target->kind == capture.traces[current].kind) {
            capture.traces.move(current, target->trace);
            current = target->trace;
            rebuild();
        }
    }
}

void PlotWidget::wheelEvent(QWheelEvent *event)
{
    const auto steps = event->angleDelta();
    if (steps.isNull()) return QAbstractScrollArea::wheelEvent(event);
    if (event->modifiers().testFlag(Qt::ShiftModifier) || steps.x()) {
        pan((steps.x() ? steps.x() : steps.y()) < 0 ? 1 : -1);
    } else if (event->modifiers().testFlag(Qt::ControlModifier) ||
               (event->pos().x() > divider(viewport()->width()) && !verticalScrollBar()->isVisible())) {
        zoom(steps.y() > 0 ? 0.5 : 2.0, sampleAt(event->pos().x()));
    } else return QAbstractScrollArea::wheelEvent(event);
    event->accept();
}

void PlotWidget::keyPressEvent(QKeyEvent *event)
{
    switch (event->key()) {
    case Qt::Key_Left:
    case Qt::Key_Right: {
        const int dir = event->key() == Qt::Key_Left ? -1 : 1;
        if (event->modifiers() & Qt::ShiftModifier) jumpEdge(dir);
        else if (event->modifiers() & Qt::ControlModifier) pan(dir);
        else setCursorA(a + dir);
        break;
    }
    case Qt::Key_Up:
    case Qt::Key_Down: {
        const int dir = event->key() == Qt::Key_Up ? -1 : 1;
        bool found = false;
        for (int i = dir > 0 ? 0 : rows.size()-1; i >= 0 && i < rows.size(); i += dir) {
            if (rows[i].trace < 0) continue;
            if (found) { select(rows[i].trace); break; }
            found = rows[i].trace == current;
        }
        break;
    }
    case Qt::Key_Home: setCursorA(0); break;
    case Qt::Key_End: setCursorA(capture.samples-1); break;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
    case Qt::Key_Minus:
        if (event->modifiers().testFlag(Qt::ControlModifier)) return QAbstractScrollArea::keyPressEvent(event);
        zoom(event->key() == Qt::Key_Minus ? 2.0 : 0.5);
        break;
    case Qt::Key_Escape: drag = Drag::None; viewport()->unsetCursor(); viewport()->update(); break;
    default: QAbstractScrollArea::keyPressEvent(event);
    }
}

void PlotWidget::contextMenuEvent(QContextMenuEvent *event)
{
    const auto *row = rowAt(event->y());
    if (row && row->trace >= 0) select(row->trace);
    QMenu menu(this);
    if (event->x() >= divider(viewport()->width())) {
        const int position = sampleAt(event->x());
        menu.addAction(tr("Set cursor A here"), this, [this, position] { setCursorA(position); });
        menu.addAction(tr("Set marker B here"), this, [this, position] { setCursorB(position); });
        menu.addSeparator();
    }
    if (current >= 0) {
        menu.addAction(tr("Hide selected signal"), this, [this] { setTraceVisible(current, false); });
        menu.addAction(tr("Show only this signal"), this, [this] {
            for (int i = 0; i < capture.traces.size(); ++i) capture.traces[i].visible = i == current;
            rebuild();
        });
    }
    menu.addAction(tr("Show all signals"), this, [this] { setAllVisible(true); });
    menu.exec(event->globalPos());
}

bool PlotWidget::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::ToolTip) {
        auto *help = static_cast<QHelpEvent *>(event);
        const auto *row = rowAt(help->y());
        if (row && row->trace >= 0) {
            const auto &trace = capture.traces.at(row->trace);
            const int index = help->x() > divider(viewport()->width()) ? sampleAt(help->x()) : a;
            const auto pattern = capture.molecular ? tr("%1  ·  Step %2\n%3") : tr("%1  ·  Sample %2\n%3");
            QToolTip::showText(help->globalPos(), pattern.arg(trace.name).arg(index)
                .arg(trace.measurement(trace.values[index], 10, capture.molecular && logic)), viewport());
        } else QToolTip::hideText();
        return true;
    }
    return QAbstractScrollArea::viewportEvent(event);
}
