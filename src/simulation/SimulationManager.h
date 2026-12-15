#ifndef SIMULATIONMANAGER_H
#define SIMULATIONMANAGER_H

#include <QObject>
#include <cstddef>
#include <functional>
#include <mutex>
#include <string>
#include <simulation/simon.hpp>
#include "power/EnergyRun.h"
#include "ui/widgets/waveformwindow.h"
// using namespace fcngraph;
using namespace simon;

struct SimulationSettings {
    double temperatureK = 1.0;
    double relaxationFs = 1.0;
    int samples = 12800;
    int maxIterations = 100;
    double tolerance = 0.001;
};

class SimulationManager : public QObject {
    Q_OBJECT
public:
    explicit SimulationManager(QObject *parent = nullptr);

    void disposeWhenIdle();
    void setSimulationSettings(const SimulationSettings &settings);
    SimulationSettings simulationSettings() const;
    void bistableSim(const std::string &fname, Result &result);
    AcceleratedBistableStatistics acceleratedBistableSim(const std::string &fname, Result &result);
    void coherenceSim(const std::string &fname, Result &result);
    AcceleratedCoherenceStatistics acceleratedCoherenceSim(const std::string &fname, Result &result);
    void runSelectiveSimulation(simon::VectorTable vectors, bool coherence);
    EnergyRunInfo energyAnalysis(const std::string &fname, Result &result,
                                 const EnergySettings &settings = {});
    void runEnergyAnalysisForFile(const QString &fileName, const QString &sourceFileName = QString(),
                                  const EnergySettings &settings = {},
                                  const QString &temporaryInputFile = {});
    bool setSimulationInputFile(const QString &inputFile,
                                const QString &resultBasePath,
                                const QString &temporaryInputFile = QString());

signals:
    void simulationFinished(const QString &outputFileName);
    void simulationFailed(const QString &message);
    void energyAnalysisFinished(const EnergyReport &report);
    void energyAnalysisFailed(const QString &message);
    void operationStarted(const QString &title, const QString &detail);
    void operationProgress(const QString &detail, int value, int maximum);
    void operationFinished(const QString &message);
    void operationFailed(const QString &message);

public slots:
    void slotBistableSim();
    void slotAcceleratedBistableSim();
    void slotCoherenceSim();
    void slotAcceleratedCoherenceSim();
    void slotEnergyAnalysis();
    void slotSavedname(QString fileName);
public:
    QString curfileName;
private:
    void startWorkerOperation(const QString &title,
                              const QString &detail,
                              std::function<void()> task);
    QString writeEnergyDistributionImage(const QString &fileName, const Result &result) const;

    mutable std::mutex settingsMutex;
    SimulationSettings settings_;
    QString currentFile;
    QString simulationResultBasePath;
    QString temporarySimulationInputFile;
    Result result;
    bool operationRunning = false;
    bool disposePending = false;
};

#endif // SIMULATIONMANAGER_H
