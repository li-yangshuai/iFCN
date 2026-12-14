#pragma once

#include <QString>
#include <QVector>

struct WaveformTrace {
    enum class Kind { Input, Output, Clock, Other };
    Kind kind = Kind::Other;
    QString name;
    QVector<double> values;
    bool visible = true;
    double minimum = 0;
    double maximum = 0;
};

struct WaveformData {
    // The simulator writes sample indices without a physical time step.
    int samples = 0;
    QVector<WaveformTrace> traces;

    // Replace the current capture only after all traces have been validated.
    bool load(const QString &path, QString *error = nullptr);
};
