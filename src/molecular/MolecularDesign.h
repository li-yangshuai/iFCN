#pragma once

#include <QByteArray>
#include <QMap>
#include <QPoint>
#include <QStringList>
#include <QVector>

namespace mol
{

enum class Role { Active, Input, Output, Constant };

struct Site {
    QPoint pos;
    Role role = Role::Active;
    int phase = 0;
    QString name;
    int angle = 0;
};

struct Tile {
    QString id;              // SIM(7) filename stem
    QString kind;            // AND, OR, MAJ, INV, WIRE, FANOUT
    QString inputs, outputs; // compass letters
    QVector<Site> sites;     // local coordinates, including constants
};

struct Placement {
    QPoint origin; // upper left corner in sites, 10 x 10
    QString id;
};

struct Design {
    QVector<Site> sites;      // absolute coordinates including external pins
    QVector<Placement> tiles; // empty if raw geometry cannot be decomposed
};

struct Check {
    QStringList errors;
    QStringList inputs, outputs;
    QMap<QString, int> latency; // cycles per output, when known
};

const QVector<Tile> &library();
const Tile *findTile(const QString &id);
// Group exact SIM(7) geometry only. Never add, move or delete a user site.
Design fromSites(QVector<Site> sites);
// Driver signs and output directions follow the same convention as the tile library.
QVector<Site> portPair(Role role, QChar side, const QString &name);
Design readQll(const QByteArray &xml); // throws std::runtime_error on malformed input
QByteArray writeQll(const Design &design);
Design assemble(const QVector<Placement> &tiles, const Design &previous = {}); // preserve matching port names
Check check(const Design &design);
// Digital SIM(7) verification. Each returned bit corresponds to an input
// frame. The physical output cycle is that frame plus check().latency.
QMap<QString, QString> evaluate(const Design &design, const QStringList &inputs, const QStringList &words);

} // namespace mol
