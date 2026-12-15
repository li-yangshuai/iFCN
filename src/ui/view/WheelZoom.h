#pragma once

#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace WheelZoom {
inline qreal factor(const QWheelEvent &event)
{
    // A touchpad gesture can report a coarse angle alongside its pixel motion.
    // Keep the gentler response to swipes and preserve fractional wheel steps.
    const auto pixels = event.pixelDelta();
    const auto angle = event.angleDelta();
    const bool smooth = !pixels.isNull() && (event.phase() != Qt::NoScrollPhase || angle.isNull());
    const int delta = smooth ? pixels.y() : angle.y();
    // Limit one event to three wheel notches.
    const auto steps = std::clamp(delta / 120.0, -3.0, 3.0);
    // A wheel notch scales by 1.25 in or 0.8 out, so opposite steps cancel.
    return std::pow(smooth ? 1.08 : 1.25, steps);
}
}
