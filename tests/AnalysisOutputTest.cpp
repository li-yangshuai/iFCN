#include "simulation/SimulationManager.h"
#include "ui/widgets/WaveformData.h"

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>

namespace {
bool checkAnalysis(const QString &input, const QString &base)
{
    SimulationManager manager;
    QEventLoop loop;
    QString waveform;
    EnergyReport energy;
    QObject::connect(&manager, &SimulationManager::operationFailed, &loop, [&](const QString &message) {
        qCritical().noquote() << message;
        loop.exit(1);
    });
    QObject::connect(&manager, &SimulationManager::simulationFinished, &loop, [&](const QString &path) {
        waveform = path;
        EnergySettings settings;
        settings.mode = EnergySettings::Mode::Fast;
        settings.clockPeriodPs = 2;
        settings.cycles = 4;
        manager.runEnergyAnalysisForFile(input, base + ".ifcn", settings);
    });
    QObject::connect(&manager, &SimulationManager::energyAnalysisFinished, &loop, [&](const EnergyReport &report) {
        energy = report;
        loop.quit();
    });
    if (!manager.setSimulationInputFile(input, base)) return false;
    manager.slotBistableSim();
    if (loop.exec() != 0) return false;
    if (waveform != base + ".rst" || energy.waveformFile != base + "_energy.rst"
        || energy.reportFile != base + "_energy.txt"
        || energy.distributionImage != base + "_energy_distribution.png") {
        qCritical() << "Unexpected output paths" << waveform << energy.waveformFile
                    << energy.reportFile << energy.distributionImage;
        return false;
    }

    for (const auto &path : {waveform, energy.waveformFile}) {
        WaveformData data;
        QString error;
        if (!data.load(path, &error) || data.samples <= 0 || data.traces.isEmpty()) {
            qCritical() << "Invalid waveform" << path << error;
            return false;
        }
    }
    QFile report(energy.reportFile);
    if (!report.open(QIODevice::ReadOnly)) return false;
    const auto text = report.readAll();
    return text.contains("available=TRUE") && text.contains("[#ENERGY_ANALYSIS]")
        && text.trimmed().endsWith("[#ENERGY_RUN_OPTIONS]") && !QImage(energy.distributionImage).isNull();
}
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir temp;
    if (!temp.isValid() || app.arguments().size() != 2) return 1;
    const auto input = app.arguments().at(1);
    // Use the reported Windows output hierarchy with a small, fast circuit fixture.
    const auto name = QStringLiteral("1bitAdderAOIG_graph_pr_layout");
    for (const auto &user : {QStringLiteral("designer"), QStringLiteral("测试 用户")}) {
        const auto dir = temp.filePath("Users/" + user + "/AppData/Local/iFCN/runs/TOY/" + name);
        if (!QDir().mkpath(dir)) return 1;
        const auto base = dir + "/" + name;
        const auto snapshot = dir + "/input.qca";
        if (!QFile::copy(input, snapshot)) return 1;
        for (int pass = 0; pass < 2; ++pass) {
            if (!checkAnalysis(snapshot, base)) {
                qCritical() << "Analysis output check failed" << base << "pass" << pass + 1;
                return 1;
            }
            if (pass == 0) {
                // Existing but invalid files must be replaced on the next run.
                for (const auto &path : QDir(dir).entryList({name + "*"}, QDir::Files))
                    if (!QFile::resize(dir + "/" + path, 0)) return 1;
            }
        }
    }
    return 0;
}
