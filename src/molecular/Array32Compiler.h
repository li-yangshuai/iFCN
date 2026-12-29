#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QStringList>
#include <atomic>
#include <functional>

namespace mol::fpga
{
enum class MappingMode { Optimized, LegalSearch, FixedOrder };

struct ArrayCompilation {
    QByteArray bits;             // 304 hex digits in the same order as the FPGA editor
    QStringList inputs, outputs; // physical PI and PO order
    int luts = 0, relays = 0, constants = 0;
    int switches = 0, crossings = 0, simultaneous = 0;
    int vectors = 0;
    bool exhaustive = false;
    MappingMode mode = MappingMode::Optimized;
    bool yosys = false;
};

// Map with the MolFCN library, then independently replay the complete
// physical image against the source expressions at each read cycle.
ArrayCompilation compileArray32(const QByteArray &verilog, const std::atomic_bool *cancel = nullptr,
                                std::function<void(int)> progress = {},
                                MappingMode mode = MappingMode::Optimized, bool yosys = false,
                                bool systemVerilog = false);

// Partition a new circuit, check site assignments and simulate the host
// bindings. A schedule is not a bitstream or a physical timing result.
QJsonObject planArrayPasses(const QByteArray &verilog, int lanes, bool yosys = false,
                            const std::atomic_bool *cancel = nullptr, bool systemVerilog = false);

QJsonObject remapArrayExperiment(const QString &name, const std::atomic_bool *cancel = nullptr);
QJsonObject runArrayExperiment(const QString &name, int batch, const std::atomic_bool *cancel = nullptr);
} // namespace mol::fpga
