#pragma once

#include "config.h"
#include <QPoint>
#include <QVector>

namespace qca_tile
{
enum class Kind { Wire, Bend, Fork, Not, And, Or, Maj, Input, Output, Fan3 };

struct Site {
    QPoint offset; // Grid steps relative to the center of the 5 x 5 tile.
    CellType type;
};

// Mirror top to bottom, then rotate clockwise. Exposed signal arms become
// I/O cells only in pin mode. Dedicated Input and Output keep their centers.
QVector<Site> sites(Kind kind, int turns = 0, bool mirror = false, bool pins = false);
} // namespace qca_tile
