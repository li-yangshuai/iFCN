#pragma once

#include "config.h"
#include <QColor>
#include <QIcon>
#include <QPainter>

// Parse each palette once, even when thousands of individual cells repaint.
namespace qca_palette {
inline const QColor &cell(int phase)
{
    static const QColor colors[] = {PARSE_0, PARSE_1, PARSE_2, PARSE_3};
    return colors[phase >= 0 && phase < 4 ? phase : 0];
}

inline const QColor &zone(int phase)
{
    static const QColor zones[] = {CLOCK_ZONE_0, CLOCK_ZONE_1, CLOCK_ZONE_2, CLOCK_ZONE_3};
    static const QColor unknown(241, 244, 248);
    return phase >= 0 && phase < 4 ? zones[phase] : unknown;
}

// Pair the zone background with the corresponding cell colour.
inline QIcon phaseSwatch(int phase)
{
    QPixmap image(40, 40);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor("#697888"), 2));
    painter.setBrush(phase < 0 ? QColor(Qt::white) : zone(phase));
    painter.drawRoundedRect(QRectF(2, 2, 36, 36), 4, 4);
    if (phase < 0) {
        painter.drawLine(4, 4, 36, 36);
    } else {
        painter.setPen(QPen(QColor("#384454"), 2));
        painter.setBrush(cell(phase));
        painter.drawRect(QRectF(11, 11, 18, 18));
    }
    return QIcon(image);
}
} // namespace qca_palette
