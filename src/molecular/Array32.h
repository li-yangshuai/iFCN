#pragma once

#include "MolecularDesign.h"
#include <QRect>
#include <functional>

namespace mol::fpga
{
// Coordinates are in 10 x 10 SIM(7) tiles. The fabric is immutable and
// shared across tabs. Only the programmable bits belong to a document.
struct Pad {
    QString name;
    QPoint tile;
    QChar side;
    bool output;
};

struct Block {
    QString kind;
    int bank;
    QRect bounds;
    QString name;
};

struct Program {
    QString name;
    QStringList inputs, outputs;
    QByteArray matched, unmatched; // 304 hex digits, least significant bit at right
};

struct Array32 {
    int width = 0, height = 0, latency = 5288;
    QString sha256, rawSha256;
    QByteArray plane;
    QVector<const Tile *> templates;
    QVector<Block> blocks;
    QVector<Pad> pads;
    QStringList controls; // ASCII order, index = configuration bit
    QVector<Program> programs;
    int tileCount = 0;
    qint64 siteCount = 0;
    const Tile *tile(int x, int y) const;
};

const Array32 &array32();
bool bit(const QByteArray &hex, int index);
void setBit(QByteArray &hex, int index, bool value);
void exportQll(const QString &path, std::function<bool(int, int)> progress = {});
} // namespace mol::fpga
