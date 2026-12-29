#pragma once

#include <QByteArray>
#include <QStringList>
#include <QVector>
#include <functional>

namespace mol::fpga
{
// Signal IDs follow declaration order for inputs, then topological order
// for LUTs. The literals 0 and 1 have IDs -1 and -2 respectively.
struct Lut2 {
    int a, b, truth; // output bit = (truth >> (A + 2*B)) & 1
};

struct ArrayNetlist {
    QStringList inputs, outputs;
    QVector<Lut2> gates;
    QVector<int> sinks;
    // Evaluate the original expressions independently of LUT mapping.
    std::function<quint32(quint32)> reference;
};

// Single-module, combinational scalar Verilog. Throws std::runtime_error on error.
ArrayNetlist synthesizeArray32(const QByteArray &verilog);
} // namespace mol::fpga
