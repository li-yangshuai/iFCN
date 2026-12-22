#include "DesignPreview.h"

#include "molecular/MolecularDesign.h"
#include "ui/UiScale.h"

#include <QPainter>
#include <algorithm>

namespace
{
struct Colors {
    QColor background, ink, input, output;
    QColor phase[4];
};

const Colors light{QColor("#f3f6fa"),
                   QColor("#38485c"),
                   QColor("#1177b9"),
                   QColor("#bb4851"),
                   {QColor("#128363"), QColor("#8750b5"), QColor("#247bc1"), QColor("#bd6814")}};
const Colors dark{QColor("#21252b"),
                  QColor("#d5deeb"),
                  QColor("#64c5fc"),
                  QColor("#ff838f"),
                  {QColor("#69d8af"), QColor("#c8a0f2"), QColor("#77b6f7"), QColor("#f1b775")}};

QColor tint(QColor color, int alpha)
{
    color.setAlpha(alpha);
    return color;
}

// External signal leads end outside the active device geometry.
void lead(QPainter &p, QPointF cell, double x, const QColor &color, QChar signal)
{
    const int sign = x < cell.x() ? -1 : 1;
    const QPointF end(x, cell.y());
    p.setPen(QPen(tint(color, 175), 1.35));
    p.drawLine(cell, end);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawEllipse(end, 2.5, 2.5);
    p.setPen(color);
    p.drawText(QRectF(x + sign * 12 - 8, cell.y() - 10, 16, 20), Qt::AlignCenter, QString(signal));
}

void qca(QPainter &p, QSize size, const Colors &colors)
{
    const double pitch = std::min((size.height() - 12.) / 5, (size.width() - 60.) / 11);
    const double reach = std::min(.5 * size.width() - 24, pitch * 7.4);
    lead(p, {-5 * pitch, 0}, -reach, colors.input, 'A');
    lead(p, {5 * pitch, 0}, reach, colors.output, 'Y');
    p.setPen(QPen(tint(colors.ink, 145), 1.3));
    p.drawLine(QPointF(-5 * pitch, 0), QPointF(5 * pitch, 0));
    p.drawLine(QPointF(0, -2 * pitch), QPointF(0, 2 * pitch));

    auto cell = [&](int x, int y, QColor color, bool fixed = false) {
        const QPointF mid(x * pitch, y * pitch);
        const QRectF body(mid - QPointF(.455, .455) * pitch, QSizeF(.91 * pitch, .91 * pitch));
        p.setPen(Qt::NoPen);
        p.setBrush(colors.background);
        p.drawRoundedRect(body, .11 * pitch, .11 * pitch);
        p.setPen(QPen(color, std::clamp(pitch * .061, 1., 1.65)));
        p.setBrush(fixed ? color : tint(color, 40));
        p.drawRoundedRect(body, .11 * pitch, .11 * pitch);
        p.setPen(Qt::NoPen);
        p.setBrush(fixed ? colors.background : color);
        for (double dx : {-.203, .203}) {
            for (double dy : {-.203, .203}) {
                if (fixed && dx != dy)
                    continue;
                const double r = pitch * (fixed ? .139 : .112);
                p.drawEllipse(mid + QPointF(dx, dy) * pitch, r, r);
            }
        }
    };

    // A majority gate with a fixed low driver implements AND.
    for (int x = -4; x <= 4; ++x)
        cell(x, 0, colors.phase[x < -1 ? 3 : x > 1 ? 1 : 0]);
    cell(0, -1, colors.phase[0]);
    cell(0, 1, colors.phase[0]);
    cell(0, -2, colors.ink, true);
    cell(-5, 0, colors.input);
    cell(0, 2, colors.input);
    cell(5, 0, colors.output);
    p.setPen(colors.ink);
    p.drawText(QRectF(.63 * pitch, -2 * pitch - 10, 16, 20), Qt::AlignCenter, "0");
    p.setPen(colors.input);
    p.drawText(QRectF(.63 * pitch, 2 * pitch - 10, 16, 20), Qt::AlignCenter, "B");
}

void molecular(QPainter &p, QSize size, const Colors &colors)
{
    // Both inputs traverse one full-period wire before reaching the AND.
    // Use the same oriented SIM(7) cells and driver positions as the editor.
    static const auto design = mol::assemble({{{-10, 0}, "bus_horizontal_dx"},
                                              {{0, -10}, "0_Lwire_dxdw"},
                                              {{0, 0}, "0_AND_dw"},
                                              {{10, 0}, "bus_horizontal_dx"}});
    const double pitch = std::min((size.height() - 12.) / 16, (size.width() - 60.) / 32);
    const double reach = std::min(.5 * size.width() - 24, pitch * 21.);
    auto center = [pitch](QPoint pos) { return (QPointF(pos) - QPointF(4.5, 1.5)) * pitch; };
    for (const auto &s : design.sites) {
        if (s.role != mol::Role::Input && s.role != mol::Role::Output)
            continue;
        const auto pos = center(s.pos);
        if (s.pos.y() != 4 && s.pos.y() != -6)
            continue;
        const bool input = s.role == mol::Role::Input;
        lead(p, pos + QPointF(0, pitch * .5), input ? -reach : reach, input ? colors.input : colors.output,
             input ? s.name.at(0) : QChar('Y'));
    }
    for (const auto &s : design.sites) {
        const auto pos = center(s.pos);
        const auto color = s.role == mol::Role::Input      ? colors.input
                           : s.role == mol::Role::Output   ? colors.output
                           : s.role == mol::Role::Constant ? colors.ink
                                                           : colors.phase[s.phase];
        p.setPen(Qt::NoPen);
        p.setBrush(s.role == mol::Role::Active ? tint(color, 49) : color);
        const QRectF body(pos - QPointF(.47, .47) * pitch, QSizeF(.94 * pitch, .94 * pitch));
        p.drawRoundedRect(body, .13 * pitch, .13 * pitch);
        p.setBrush(s.role == mol::Role::Active ? color : colors.background);
        const double r = pitch * .183;
        for (double dx : {-.222, .222})
            p.drawEllipse(pos + QPointF(dx * pitch, 0), r, r);
    }
}
} // namespace

DesignPreview::DesignPreview(Kind kind, QWidget *parent) : QWidget(parent), kind(kind)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_OpaquePaintEvent);
}

void DesignPreview::paintEvent(QPaintEvent *)
{
    const auto &colors = UiScale::isDark() ? dark : light;
    QPainter p(this);
    p.fillRect(rect(), colors.background);
    if (height() < 40 || width() < 110)
        return;
    p.translate(.5 * width(), .5 * height());
    p.setRenderHint(QPainter::Antialiasing);
    QFont caption = font();
    caption.setPixelSize(std::clamp(height() / 9, 11, 15));
    caption.setWeight(QFont::DemiBold);
    p.setFont(caption);
    if (kind == Kind::FCN)
        qca(p, size(), colors);
    else
        molecular(p, size(), colors);
}
