#pragma once

#include "config.h"
#include <QPoint>
#include <QVector>
#include <QMap>
#include <tuple>

namespace qca_tile
{
enum class Kind { Wire, Bend, Fork, Not, And, Or, Maj, Input, Output, Fan3 };

// Direction is part of the placed tool. A pinless MAJ and a 1-to-3
// splitter have the same nine physical cells.
struct Declaration {
    Kind kind = Kind::Wire;
    int turns = 0;
    bool mirror = false;
    bool pins = false;

    bool operator==(const Declaration &d) const {
        return std::tie(kind, turns, mirror, pins) == std::tie(d.kind, d.turns, d.mirror, d.pins);
    }
};
using Declarations = QMap<std::tuple<int, int, int>, Declaration>; // layer, center x, center y

struct Site {
    QPoint offset; // Grid steps relative to the center of the 5 x 5 tile.
    CellType type;
};

// Mirror top to bottom, then rotate clockwise. Exposed signal arms become
// I/O cells only in pin mode. Dedicated Input and Output keep their centers.
QVector<Site> sites(Kind kind, int turns = 0, bool mirror = false, bool pins = false);
enum Side { West = 1, East = 2, North = 4, South = 8 };
int side(QPoint direction);

struct Logic {
    QString label;
    int inputs = 0, outputs = 0; // Side masks
    int undirected = 0; // Signals with no provable direction in an old file
    int fanIn = 0, fanOut = 0;
    int parallel = 0; // Sides carrying two separate tracks
    quint32 trackSites = 0; // 5 × 5 projection for shared tiles without a crossing
};
Logic describe(const Declaration &tile);
Logic recognize(const QVector<Site> &geometry);
bool matches(const Declaration &tile, const QVector<Site> &geometry);
} // namespace qca_tile
