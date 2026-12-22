#include "ComparisonPlot.h"
#include "ui/UiScale.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <cmath>

namespace
{
QString text(const char *english, const char *chinese)
{
    return UiScale::bilingual(english, chinese);
}

QString label(const QString &id, bool stock)
{
    if (stock && id == "scerpa") return "SCERPA 4";
    if (id == "full") return text("Full FFT", "全场 FFT");
    if (id == "fast") return text("Unguarded", "无预警");
    if (id == "adaptive") return "PULSE";
    if (id == "scerpa") return "SCERPA";
    if (id == "ifcn") return "iFCN DB17";
    return id;
}

const QColor ink("#243446"), axisColor("#8997A2"), grid("#DFE5EB");

QPen tracePen(const QString &id, bool stock)
{
    if (stock && id == "scerpa") return QPen(ComparisonPlot::color(id), 2.1, Qt::SolidLine,
                                             Qt::RoundCap, Qt::RoundJoin);
    QPen pen(ComparisonPlot::color(id), id == "full" ? 2.1 : 1.6);
    pen.setJoinStyle(Qt::RoundJoin);
    if (id == "fast") pen.setDashPattern({4.2, 2.9});
    if (id == "scerpa") pen.setDashPattern({1.3, 1.7});
    if (id == "ifcn") pen.setWidthF(1.0);
    return pen;
}

void marker(QPainter &p, const QString &id, QPointF at)
{
    p.setPen(QPen(ComparisonPlot::color(id), 1.7));
    p.setBrush(Qt::white);
    if (id == "adaptive") {
        p.drawEllipse(at, 3., 3.);
    } else if (id == "ifcn") {
        p.drawLine(at - QPointF(2.6, 2.6), at + QPointF(2.6, 2.6));
        p.drawLine(at - QPointF(2.6, -2.6), at + QPointF(2.6, -2.6));
    } else if (id == "hold") {
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        p.drawPolygon(QPolygonF({at + QPointF(-4, -3), at + QPointF(4, -3), at + QPointF(0, 4)}));
    }
    p.setBrush(Qt::NoBrush);
}

double niceTick(double desired)
{
    const double unit = std::pow(10., std::floor(std::log10(desired)));
    for (double multiple : {1., 2., 2.5, 4., 5., 10.})
        if (multiple * unit >= desired) return multiple * unit;
    return desired;
}
} // namespace

ComparisonPlot::ComparisonPlot(QWidget *parent) : QWidget(parent)
{
    setMinimumSize(300, 196);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

QColor ComparisonPlot::color(const QString &id)
{
    if (id == "full") return QColor("#2259A2");
    if (id == "fast") return QColor("#C44C12");
    if (id == "adaptive") return QColor("#008174");
    if (id == "scerpa") return QColor("#815099");
    if (id == "ifcn") return QColor("#536373");
    return ink;
}

void ComparisonPlot::setData(const QJsonObject &result, int column, const QString &readouts)
{
    traces.clear();
    holds.clear();
    axes.clear();
    steps = result["steps"].toInt();
    reference = -1;
    const bool stock = result["reference"].toString() == "scerpa";
    for (const auto &item : result["methods"].toArray()) {
        const auto method = item.toObject();
        const auto rows = method["probes"].toArray();
        if (rows.size() != steps || steps <= 0) continue;
        Trace trace{method["id"].toString(), {}};
        if (stock && trace.id != "scerpa" && trace.id != "adaptive") continue;
        trace.values.reserve(steps);
        for (const auto &row : rows) {
            const auto value = row.toArray().at(column);
            if (!value.isDouble() || !std::isfinite(value.toDouble())) break;
            trace.values.append(value.toDouble());
        }
        if (trace.values.size() != steps) continue;
        if (trace.id == (stock ? "scerpa" : "full")) reference = traces.size();
        traces.append(trace);
    }
    for (const auto &v : result["holds"].toArray())
        if (v.toInt() >= 1 && v.toInt() <= steps) holds.append(v.toInt());
    // Keep entire clock cycles including the samples on either side of each hold.
    // Some gate runs end exactly at their last hold. Never extend the recording.
    holdBits = readouts;
    firstOutput = 1;
    lastOutput = steps;
    period = result["steps_per_cycle"].toInt();
    const int phase = result["hold_step"].toInt();
    bool regular = !holds.isEmpty() && period > 1 && period <= steps && phase >= 1 &&
                   phase <= period && (holds.first()-1) % period == phase-1;
    for (int i=1; regular && i<holds.size(); ++i)
        regular = holds.at(i) - holds.at(i-1) == period;
    if (regular) {
        const int first = holds.first() - phase + 1;
        const int last = holds.last() + qMin(period - phase, steps - holds.last());
        if (first < last) {
            firstOutput = first;
            lastOutput = last;
        }
    }
    setCursor(traces.isEmpty() ? Qt::ArrowCursor : Qt::CrossCursor);
    selected = qBound(1, selected, qMax(steps, 1));
    update();
}

void ComparisonPlot::setOutputsOnly(bool enabled)
{
    outputsOnly = enabled;
    axes.clear();
    update();
}

void ComparisonPlot::setStep(int oneBased)
{
    selected = qBound(1, oneBased, qMax(steps, 1));
    update();
}

void ComparisonPlot::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        for (const auto &axis : qAsConst(axes)) {
            if (!axis.area.contains(event->localPos())) continue;
            const double t = (event->localPos().x() - axis.area.left()) / axis.area.width();
            const int step = axis.first + qRound((axis.last - axis.first) * t);
            setStep(step);
            if (onStep) onStep(step);
            return;
        }
    }
    QWidget::mousePressEvent(event);
}

void ComparisonPlot::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), Qt::white);
    p.setRenderHint(QPainter::Antialiasing);
    axes.clear();
    if (traces.isEmpty()) {
        p.setPen(axisColor);
        p.drawText(rect(), Qt::AlignCenter, text("No probe data", "暂无探针数据"));
        return;
    }
    const bool valid = outputsOnly && hasOutputWindow();
    const int start = valid ? firstOutput : 1;
    const int end = valid ? lastOutput : steps;
    const int count = end - start + 1;
    const int detailSpan = valid ? 3*period : 168;
    const bool singleZoom = traces.size()==1 && count>detailSpan+1 && steps>300 && height()>=340;
    const bool split = (traces.size() > 1 && reference >= 0) || singleZoom;
    const bool stock = reference >= 0 && traces[reference].id == "scerpa";
    const bool zoom = !stock && steps > 300 && count > 41;
    const int px = qBound(11, qMin(width() / 50, height() / (split ? 26 : 17)), 16);
    auto font = p.font();
    font.setPixelSize(px);
    font.setBold(false);
    p.setFont(font);
    const QFontMetrics fm(font);
    const int line = fm.height() + 3;
    QStringList keys;
    for (const auto &trace : traces) keys << trace.id;
    if (!holds.isEmpty()) keys << "hold";
    int x = 12, y = 4;
    for (const auto &id : keys) {
        const auto name = id == "hold" ? text("Hold", "采样") : label(id, stock);
        const int keyWidth = fm.horizontalAdvance(name) + 32;
        if (x + keyWidth > width() - 6) {
            x = 12;
            y += line;
        }
        const QPointF center(x + 12, y + line * .5);
        if (id != "hold") {
            p.setPen(tracePen(id, stock));
            p.drawLine(center - QPointF(12, 0), center + QPointF(12, 0));
        }
        marker(p, id, center);
        p.setPen(ink);
        p.drawText(QRect(x + 29, y, keyWidth - 26, line), Qt::AlignVCenter | Qt::AlignLeft, name);
        x += keyWidth + qBound(5, width() / 42, 24);
    }

    // Axes store one-based quasi-static steps. Never shift the waveforms to
    // align polarities. Coincident traces are distinguished by sparse glyphs.
    // The difference axis can use scientific notation. Leave room for
    // the sign even on the negative tick of a large microvolt value.
    const int left = line + fm.horizontalAdvance("-2.5e+04") + 13;
    const int right = width() - qMax(22, fm.horizontalAdvance(QString::number(steps)) / 2 + 6);
    const bool bits = valid && traces.size()==1 && !holds.isEmpty() && holds.size()==holdBits.size()
                      && (right-left) / holds.size() >= fm.horizontalAdvance("0") + 7;
    const int bitHeight = bits ? line + 2 : 0;
    const int top = y + 2 * line + 6 + bitHeight;
    const int gap = 2 * line + 9;
    const int bottom = height() - line - 7;
    const int plotHeight = split ? (bottom - top - gap) / 2 : bottom - top;
    if (plotHeight <= 4 || left >= right) return;
    axes.append({QRectF(left, top, right - left, plotHeight), start, end});
    if (split) {
        // At output scale, three periods show the selected hold and its two neighbors.
        const int span = singleZoom ? detailSpan : 40;
        const int first = zoom ? qBound(start, selected - span/2, end - span) : start;
        axes.append({QRectF(left, bottom - plotHeight, right - left, plotHeight),
                     first, zoom ? first + span : end});
    }
    for (int a = 0; a < axes.size(); ++a) {
        const auto &axis = axes[a];
        const QRectF r = axis.area;
        const bool delta = a == 1 && !zoom;
        const auto xAt = [&](int i) {
            return r.left() + r.width() * (i - axis.first) / qMax(1, axis.last - axis.first);
        };
        const auto value = [&](const Trace &trace, int i) {
            const double v = trace.values[i - 1];
            return delta ? 1e6 * (v - traces[reference].values[i - 1]) : v;
        };
        double peak = 0.;
        for (const auto &trace : traces)
            for (int i = axis.first; i <= axis.last; ++i)
                peak = qMax(peak, std::abs(value(trace, i)));
        const double tick = niceTick(qMax(peak, delta ? .01 : .5));
        const auto yAt = [&](double v) { return r.center().y() - r.height() * .46 * v / tick; };

        p.setPen(ink);
        const QString title = delta
            ? (stock ? QStringLiteral("PULSE − SCERPA 4")
                     : text("Difference from full FFT", "相对于全场 FFT 的偏差"))
            : (a == 0 ? text("Probe voltage", "探针电压") : text("Detail", "局部波形"));
        const QString range = text("Step ", "步号 ") + QString::number(axis.first) + "–" + QString::number(axis.last);
        const QString cursor = text("Cursor at step ", "光标步号 ") + QString::number(selected);
        const QRectF heading(r.left(), r.top() - line - 4 - (a==0 ? bitHeight : 0), r.width(), line);
        p.drawText(heading, Qt::AlignLeft | Qt::AlignVCenter, title);
        if (fm.horizontalAdvance(title + range) + 12 < r.width())
            p.drawText(heading, Qt::AlignRight | Qt::AlignVCenter, range);
        if ((!split || a == 1) && 2 * qMax(fm.horizontalAdvance(title), fm.horizontalAdvance(range))
                                   + fm.horizontalAdvance(cursor) + 20 < r.width())
            p.drawText(heading, Qt::AlignCenter, cursor);
        p.save();
        p.translate(line * .5 + 2, r.center().y());
        p.rotate(-90);
        p.drawText(QRectF(-50, -line * .5, 100, line), Qt::AlignCenter, delta ? "ΔP (µV)" : "P (V)");
        p.restore();
        for (int k : {-1, 0, 1}) {
            const double yy = yAt(k * tick);
            p.setPen(QPen(k == 0 ? axisColor : grid, .85));
            p.drawLine(QPointF(r.left(), yy), QPointF(r.right(), yy));
            p.setPen(ink);
            p.drawText(QRectF(line, yy - line * .5, left - line - 6, line), Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(k * tick, 'g', 4));
        }
        const double space = qMax(48., fm.horizontalAdvance(QString::number(axis.last)) * 1.6);

        auto xTick = [&](int i) {
            const auto xx = xAt(i);
            if (i != axis.first && i != axis.last) {
                p.setPen(QPen(grid, .85));
                p.drawLine(QPointF(xx, r.top()), QPointF(xx, r.bottom()));
            }
            p.setPen(ink);
            p.drawText(QRectF(xx - 30, r.bottom() + 3, 60, line), Qt::AlignCenter, QString::number(i));
        };
        const double desired = (axis.last - axis.first) / qMin(9., r.width() / space);
        if (valid) {
            // Anchor ticks to measured holds so the step numbers match the sample table.
            const int stride = desired <= period/2 ? period/2 : period * int(std::ceil(desired/period));
            const int offset = (holds.first() % stride - axis.first % stride + stride) % stride;
            for (int i = axis.first + offset; i <= axis.last; i += stride) xTick(i);
        } else {
            const int stride = qMax(1, qRound(niceTick(desired)));
            xTick(axis.first);
            for (int i = (axis.first / stride + 1) * stride; i < axis.last; i += stride)
                if (xAt(i) - r.left() >= space * .9 && r.right() - xAt(i) >= space * .9) xTick(i);
            xTick(axis.last);
        }
        p.setPen(QPen(axisColor, 1.));
        p.drawRect(r);
        if (zoom && split && a == 0) {
            const auto &detail = axes[1];
            p.fillRect(QRectF(QPointF(xAt(detail.first), r.top()), QPointF(xAt(detail.last), r.bottom())),
                       QColor(47, 99, 163, 23));
        }
        for (int j = 0; j < holds.size(); ++j) {
            const int i = holds.at(j);
            if (i < axis.first || i > axis.last) continue;
            if (a==0 && bits) {
                const auto xx = xAt(i);
                p.setPen(QPen(grid, .8, Qt::DashLine));
                p.drawLine(QPointF(xx, r.top()), QPointF(xx, r.bottom()));
                p.setPen(i == selected ? color("adaptive") : ink);
                p.drawText(QRectF(xx-10, r.top()-bitHeight-3, 20, line), Qt::AlignCenter,
                           QString(holdBits.at(j)));
            }
            marker(p, "hold", QPointF(xAt(i), r.top() - 1));
        }
        const double xx = xAt(selected);
        p.setPen(QPen(ink, 1.15, Qt::DashLine));
        p.drawLine(QPointF(xx, r.top()), QPointF(xx, r.bottom()));
        // Draw the continuous traces first, even when they coincide. Markers
        // identify the two traces that would otherwise be hidden by full FFT.
        for (bool symbols : {true, false}) {
            for (const auto &trace : qAsConst(traces)) {
                // The lower panel in SCERPA comparisons has one signed
                // difference series. Its zero axis is drawn with the grid.
                if (delta && stock && trace.id == "scerpa") continue;
                if (symbols != (trace.id == "adaptive" || trace.id == "ifcn")) continue;
                QPainterPath curve;
                for (int i = axis.first; i <= axis.last; ++i) {
                    const QPointF pt(xAt(i), yAt(value(trace, i)));
                    if (i == axis.first) curve.moveTo(pt);
                    else curve.lineTo(pt);
                }
                p.setPen(tracePen(trace.id, stock));
                p.drawPath(curve);
            }
        }
        for (const auto &trace : qAsConst(traces)) {
            if (trace.id != "adaptive" && trace.id != "ifcn") continue;
            const int skip = qMax(1, int(std::ceil((axis.last - axis.first) * 24. / r.width())));
            const int begin = axis.first + (trace.id == "ifcn" ? skip / 2 : 0);
            if (a==0 && bits) {
                for (int i : qAsConst(holds))
                    marker(p, trace.id, QPointF(xAt(i), yAt(value(trace, i))));
            } else {
                for (int i = begin; i <= axis.last; i += skip)
                    marker(p, trace.id, QPointF(xAt(i), yAt(value(trace, i))));
            }
            if (stock && !delta) {
                for (int i : qAsConst(holds))
                    marker(p, trace.id, QPointF(xAt(i), yAt(value(trace, i))));
            }
            if (trace.id == "adaptive")
                marker(p, trace.id, QPointF(xx, yAt(value(trace, selected))));
        }
    }
}
