#pragma once
#include "MolecularDesign.h"
#include <functional>

namespace mol
{
struct Simulation {
    QString database;          // SCERPA root or DB17 model directory
    QStringList inputs, words; // one binary string per cycle
    QMap<QString, int> latency;
    int load = 4;
    int holdStep = 8; // 1..28
};
struct Trace {
    QVector<double> first, second; // lane half-differential voltage
    QString bits;                  // one per requested vector, 0/1/X
};
struct Result {
    QMap<QString, Trace> outputs;
    int molecules = 0;
    double maxResidual = 0;
};
// Verify the external charge tables using the same checks as the solver.
bool validDb17(const QString &path);
using Progress = std::function<bool(int, int)>; // false cancels
Result simulate(const Design &design, const Simulation &config,
                Progress progress = {}); // throws std::runtime_error on error
} // namespace mol
