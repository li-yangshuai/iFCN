#pragma once

#include <QMetaType>
#include <QString>
#include <simulation/Model.hpp>

struct EnergySettings {
    enum class Mode { Automatic, Accurate, Balanced, Fast };
    Mode mode = Mode::Automatic;
    double clockPeriodPs = 10.0;
    int cycles = 8;
    double temperatureK = 1.0;
    double relaxationFs = 1.0;
};

struct EnergyRunInfo {
    EnergySettings::Mode mode = EnergySettings::Mode::Accurate;
    std::size_t cellCount = 0;
    std::size_t sampleCount = 0;
    double timeStep = 0.0;
    double duration = 0.0;
    double clockPeriod = 0.0;
    double temperatureK = 1.0;
    double relaxationFs = 1.0;
};

EnergyRunInfo previewEnergyRun(const EnergySettings &settings, std::size_t cellCount);

struct EnergyReport {
    QString sourceFile, waveformFile, reportFile, distributionImage;
    EnergyRunInfo info;
    simon::EnergyAnalysisSummary summary;
};
Q_DECLARE_METATYPE(EnergyReport)
