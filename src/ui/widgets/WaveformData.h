#pragma once

#include <QString>
#include <QVector>

struct WaveformTrace {
    enum class Kind { Input, Output, Clock, Voltage, Other };
    Kind kind = Kind::Other;
    QString name;
    QVector<double> values;
    bool visible = true;
    double minimum = 0;
    double maximum = 0;

    QString unitSuffix() const;
    QString measurement(double value, int precision, bool decoded) const;
};

struct WaveformData {
    // The simulator writes sample indices without a physical time step.
    int samples = 0;
    QVector<WaveformTrace> traces;
    bool molecular = false;
    int holdStep = 0; // One-based within each DB17 cycle. Zero means unspecified.

    QString groupName(WaveformTrace::Kind kind) const;

    // Replace the current capture only after all traces have been validated.
    bool load(const QString &path, QString *error = nullptr);
};
