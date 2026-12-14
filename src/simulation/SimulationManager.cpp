#include "SimulationManager.h"
#include "QMessageBox"
#include "QFileDialog"
#include <QApplication>
#include <QDebug>
#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QPointer>
#include <QTemporaryFile>
#include <QSaveFile>
#include <QThread>

#include <algorithm>
#include <cmath>
#include <exception>
#include <filesystem>
#include <initializer_list>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>

namespace {
QString simulationResultBase(const QString &inputFile, const QString &configuredBase)
{
    if (!configuredBase.isEmpty()) {
        return configuredBase;
    }
    const QFileInfo fileInfo(inputFile);
    return fileInfo.absolutePath() + "/" + fileInfo.baseName();
}

void removeTemporarySimulationInput(const QString &fileName)
{
    if (!fileName.isEmpty()) {
        QFile::remove(fileName);
    }
}

class TemporarySimulationInputGuard
{
public:
    explicit TemporarySimulationInputGuard(QString fileName)
        : fileName_(std::move(fileName))
    {}

    ~TemporarySimulationInputGuard()
    {
        removeTemporarySimulationInput(fileName_);
    }

private:
    QString fileName_;
};

std::size_t countDesignCells(const QCADesign &design)
{
    std::size_t count = 0;
    for (const auto &layer : design) {
        count += simon::size(layer);
    }
    return count;
}

void validateEnergySummary(const EnergyAnalysisSummary &summary)
{
    if (!summary.available || summary.cells.empty() || summary.cycles.empty() || summary.cycle_count <= 0)
        throw std::runtime_error("No complete energy cycles. Check the circuit or increase the run length.");

    const auto check = [](std::initializer_list<double> values) {
        for (double value : values)
            if (!std::isfinite(value))
                throw std::runtime_error("The energy model produced a non-finite value. Check the layout and try a smaller time step.");
    };
    check({summary.total_bath_eV, summary.total_clock_eV, summary.total_io_eV,
           summary.total_error_eV, summary.total_bath_clock_eV, summary.average_bath_eV,
           summary.average_clock_eV, summary.average_io_eV, summary.average_error_eV,
           summary.average_bath_clock_eV});
    for (const auto &cycle : summary.cycles)
        check({cycle.bath_eV, cycle.clock_eV, cycle.io_eV, cycle.error_eV, cycle.bath_clock_eV});
    for (const auto &cell : summary.cells)
        check({cell.x, cell.y, cell.bath_eV, cell.clock_eV, cell.io_eV, cell.error_eV, cell.bath_clock_eV});
}

// Simon's filename-based writers report neither open failures nor partial writes.
// Verify the end marker on a fresh file before publishing it over a previous run.
template<typename Writer>
bool writeAnalysisOutput(const QString &path, const QByteArray &endMarker, Writer write,
                       const QByteArray &metadata = {})
{
    QTemporaryFile temporary(path + ".XXXXXX");
    if (!temporary.open()) return false;
    const auto temporaryPath = temporary.fileName();
    temporary.close();
    write(temporaryPath.toStdString());
    QFile check(temporaryPath);
    if (!check.open(QIODevice::ReadOnly) || !check.seek(std::max<qint64>(0, check.size() - 64))
        || !check.readAll().trimmed().endsWith(endMarker)) return false;
    check.close();
    if (!metadata.isEmpty()) {
        if (!check.open(QIODevice::WriteOnly | QIODevice::Append) ||
            check.write(metadata) != metadata.size() || !check.flush()) return false;
        check.close();
    }
    std::error_code error;
    std::filesystem::rename(temporaryPath.toStdString(), path.toStdString(), error);
    return !error;
}

void writeWaveform(const Result &result, const QString &path)
{
    if (!writeAnalysisOutput(path, "[#SIMULATION_OUTPUT]",
            [&](const std::string &file) { result.write_text_file(file); }))
        throw std::runtime_error(QObject::tr("Cannot write %1").arg(path).toStdString());
}

void loadSimulationDesign(const std::string &path, QCADesign &design)
{
    if (!parse_design(path, design))
        throw std::runtime_error("Unable to parse the QCA circuit file.");
    for (const auto &layer : design)
        for (const auto &cell : layer)
            if (simon::function(cell) == FCNCellFunction::OUTPUT) return;
    throw std::runtime_error("Place an output cell before starting a simulation.");
}

// startWorkerOperation connects its idle-state update first. Deliver results on
// the same finished signal, after the worker has released the input snapshot.
// A result handler can then safely start the next operation immediately.
void publishWaveform(SimulationManager *manager, const QString &path, const QString &message)
{
    QObject::connect(QThread::currentThread(), &QThread::finished, manager, [manager, path, message] {
        emit manager->operationFinished(message);
        emit manager->simulationFinished(path);
    });
}

void publishFailure(SimulationManager *manager, const QString &message, bool energy = false)
{
    QObject::connect(QThread::currentThread(), &QThread::finished, manager, [manager, message, energy] {
        emit manager->operationFailed(message);
        if (energy) emit manager->energyAnalysisFailed(message);
        else emit manager->simulationFailed(message);
    });
}

QColor energyHeatColor(double normalized)
{
    // A continuous low-to-high ramp shared by the tile colors and the legend.
    static const QColor ramp[] = {QColor("#d7e9ff"), QColor("#5199de"),
                                  QColor("#675dc6"), QColor("#cc466b"), QColor("#f67c1d")};
    const double position = std::clamp(normalized, 0.0, 1.0) * 4;
    const int index = std::min(3, int(position));
    const double t = position - index;
    const auto &a = ramp[index];
    const auto &b = ramp[index + 1];
    return QColor::fromRgbF(a.redF() * (1 - t) + b.redF() * t,
                            a.greenF() * (1 - t) + b.greenF() * t,
                            a.blueF() * (1 - t) + b.blueF() * t);
}
}

SimulationManager::SimulationManager(QObject *parent) : QObject(parent) {
    qRegisterMetaType<EnergyReport>();
}

void SimulationManager::disposeWhenIdle()
{
    // A worker can still be using this manager when its tab is closed.
    disposePending = true;
    if (!operationRunning) deleteLater();
}

bool SimulationManager::setSimulationInputFile(
        const QString &inputFile,
        const QString &resultBasePath,
        const QString &temporaryInputFile)
{
    if (operationRunning) {
        emit operationProgress(
                tr("Another simulation or energy analysis is already running; current task continues."),
                -1, 0);
        return false;
    }

    curfileName = inputFile;
    simulationResultBasePath = resultBasePath;
    temporarySimulationInputFile = temporaryInputFile;
    return true;
}

void SimulationManager::startWorkerOperation(const QString &title,
                                             const QString &detail,
                                             std::function<void()> task)
{
    if (operationRunning) {
        emit operationProgress(tr("Another simulation or energy analysis is already running; current task continues."), -1, 0);
        return;
    }

    operationRunning = true;
    emit operationStarted(title, detail);

    QThread *thread = QThread::create([task = std::move(task)]() mutable {
        task();
        task = {};
    });

    connect(thread, &QThread::finished, this, [this]() {
        operationRunning = false;
        if (disposePending) deleteLater();
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

void SimulationManager::bistableSim(const std::string &fname, Result &result) {
    QCADesign design;
    VectorTable vector_table;
    // Result result;
    QVector<std::string> inames;
    QVector<std::string> onames;
    loadSimulationDesign(fname, design);
    QCABistableOption option;

    BistableAlgorithm algorithm(option);
    algorithm.run(design, vector_table, result, SimulationMode::Exhaustive, inames.toStdVector(), onames.toStdVector());
}

AcceleratedBistableStatistics SimulationManager::acceleratedBistableSim(
        const std::string &fname, Result &result) {
    QCADesign design;
    VectorTable vector_table;
    QVector<std::string> inames;
    QVector<std::string> onames;
    loadSimulationDesign(fname, design);

    QCABistableOption option;
    AcceleratedBistableAlgorithm algorithm(option);
    algorithm.run(design, vector_table, result, SimulationMode::Exhaustive,
                  inames.toStdVector(), onames.toStdVector());
    return algorithm.statistics();
}

void SimulationManager::bistableSimWithSelective(const std::string &fname, const std::string &vfname, Result &result) {
    
    QCADesign design;
    loadSimulationDesign(fname, design);

    QCABistableOption option;
    VectorTable vector_table;

    if (!parse_vector_table(vfname, vector_table)) {
        throw std::runtime_error("Unable to parse vector table file");
    }

    BistableAlgorithm algo(option);
    algo.run(design, vector_table, result, SimulationMode::Selective);
}

void SimulationManager::coherenceSim(const std::string &fname, Result &result) {
    QCADesign design;
    VectorTable vector_table;
    // Result result;
    QVector<std::string> inames;
    QVector<std::string> onames;
    loadSimulationDesign(fname, design);
    QCACoherenceOption option;

    CoherenceAlgorithm algorithm(option);
    algorithm.run(design, vector_table, result, SimulationMode::Exhaustive, inames.toStdVector(), onames.toStdVector());
}

AcceleratedCoherenceStatistics SimulationManager::acceleratedCoherenceSim(
        const std::string &fname, Result &result) {
    QCADesign design;
    VectorTable vector_table;
    QVector<std::string> inames;
    QVector<std::string> onames;
    loadSimulationDesign(fname, design);

    QCACoherenceOption option;
    AcceleratedCoherenceAlgorithm algorithm(option);
    algorithm.run(design, vector_table, result, SimulationMode::Exhaustive,
                  inames.toStdVector(), onames.toStdVector());
    return algorithm.statistics();
}

void SimulationManager::coherenceSimWithSelective(const std::string &fname, const std::string &vfname, Result &result) {
    QCADesign design;
    loadSimulationDesign(fname, design);

    QCACoherenceOption option;
    VectorTable vector_table;

    if (!parse_vector_table(vfname, vector_table)) {
        throw std::runtime_error("Unable to parse vector table file");
    }

    CoherenceAlgorithm algo(option);
    algo.run(design, vector_table, result, SimulationMode::Selective);
}

EnergyRunInfo SimulationManager::energyAnalysis(const std::string &fname, Result &result,
                                                 const EnergySettings &settings)
{
    QCADesign design;
    if (!parse_design(fname, design))
        throw std::runtime_error("Unable to parse the QCA circuit file.");
    const auto cellCount = countDesignCells(design);
    if (!cellCount) throw std::runtime_error("The circuit contains no QCA cells.");

    const auto info = previewEnergyRun(settings, cellCount);
    EnergyAnalysisOption option;
    option.time_step = info.timeStep;
    option.duration = info.duration;
    option.clock_period = info.clockPeriod;
    option.input_period = info.clockPeriod;
    VectorTable vectorTable;
    COSEnergyAnalysisAlgorithm algo(option);
    algo.run(design, vectorTable, result, SimulationMode::Exhaustive);
    validateEnergySummary(result.energy_analysis);
    return info;
}

void SimulationManager::runEnergyAnalysisForFile(const QString &fileName, const QString &sourceFileName,
                                                 const EnergySettings &settings,
                                                 const QString &temporaryInputFile)
{
    // Capture the lifetime in the task so a busy worker also releases a rejected snapshot.
    const auto snapshot = std::make_shared<TemporarySimulationInputGuard>(temporaryInputFile);
    if (fileName.isEmpty()) {
        emit operationFailed(tr("Energy analysis canceled: no input file."));
        emit energyAnalysisFailed(tr("Energy analysis canceled: no input file."));
        return;
    }

    const QString displayName = sourceFileName.isEmpty() ? fileName : sourceFileName;
    QPointer<SimulationManager> self(this);
    startWorkerOperation(
        tr("Energy analysis"),
        tr("Running %1").arg(QFileInfo(displayName).fileName()),
        [self, fileName, displayName, settings, snapshot]() {
            if (!self) {
                return;
            }

            try {
                emit self->operationProgress(QObject::tr("Solving energy model"), -1, 0);

                Result result;
                EnergyReport report;
                report.sourceFile = displayName;
                report.info = self->energyAnalysis(fileName.toStdString(), result, settings);
                if (!self) return;

                emit self->operationProgress(QObject::tr("Writing energy report"), -1, 0);
                const QFileInfo outputInfo(displayName);
                const QString outputBase = outputInfo.absolutePath() + "/" + outputInfo.completeBaseName();
                report.reportFile = outputBase + "_energy.txt";
                // Use the same run-options section as the command-line energy report.
                const auto options = QStringLiteral(
                    "[ENERGY_RUN_OPTIONS]\ntime_step_s=%1\nduration_s=%2\nclock_period_s=%3\n"
                    "input_period_s=%3\nsimulation_mode=EXHAUSTIVE\n[#ENERGY_RUN_OPTIONS]\n")
                    .arg(report.info.timeStep, 0, 'g', 12).arg(report.info.duration, 0, 'g', 12)
                    .arg(report.info.clockPeriod, 0, 'g', 12).toUtf8();
                if (!writeAnalysisOutput(report.reportFile, "[#ENERGY_ANALYSIS]",
                         [&](const std::string &path) { result.write_energy_analysis_file(path); }, options)) {
                    throw std::runtime_error(QObject::tr("Cannot write %1").arg(report.reportFile).toStdString());
                }
                if (!result.outputs.empty() && result.clocks.size() == 4 && !result.clocks.front().data.empty()) {
                    const QString waveform = outputBase + "_energy.rst";
                    if (writeAnalysisOutput(waveform, "[#SIMULATION_OUTPUT]",
                            [&](const std::string &path) { result.write_text_file(path); }))
                        report.waveformFile = waveform;
                }

                if (!self) return;
                emit self->operationProgress(QObject::tr("Rendering energy distribution"), -1, 0);
                report.distributionImage = self->writeEnergyDistributionImage(
                    outputBase + "_energy_distribution.png", result);
                if (!self) return;
                report.summary = std::move(result.energy_analysis);
                report.message = QObject::tr("%1 · %2 measured cycles · Mean bath energy %3 eV/cycle")
                                     .arg(outputInfo.fileName()).arg(report.summary.cycle_count)
                                     .arg(report.summary.average_bath_eV, 0, 'g', 6);
                QObject::connect(QThread::currentThread(), &QThread::finished, self.data(),
                    [self, report = std::move(report)] {
                        emit self->operationFinished(QObject::tr("Energy analysis completed: %1").arg(report.reportFile));
                        emit self->energyAnalysisFinished(report);
                    });
            } catch (const std::exception &e) {
                if (!self) return;
                const QString message = QObject::tr("Energy analysis failed: %1").arg(e.what());
                publishFailure(self, message, true);
            } catch (...) {
                if (!self) return;
                const QString message = QObject::tr("Energy analysis failed.");
                publishFailure(self, message, true);
            }
        });
}

QString SimulationManager::writeEnergyDistributionImage(const QString &fileName, const Result &result) const
{
    if (!result.energy_analysis.available || result.energy_analysis.cells.empty()) {
        return QString();
    }

    const auto &cells = result.energy_analysis.cells;
    double minX = std::numeric_limits<double>::max();
    double minY = std::numeric_limits<double>::max();
    double maxX = std::numeric_limits<double>::lowest();
    double maxY = std::numeric_limits<double>::lowest();
    double maxEnergy = 0.0;

    for (const auto &cell : cells) {
        minX = std::min(minX, cell.x);
        minY = std::min(minY, cell.y);
        maxX = std::max(maxX, cell.x);
        maxY = std::max(maxY, cell.y);
        maxEnergy = std::max(maxEnergy, std::abs(cell.bath_eV));
    }

    const double spanX = maxX - minX + 40.0;
    const double spanY = maxY - minY + 40.0;
    if (!std::isfinite(spanX) || !std::isfinite(spanY)) return {};
    constexpr int margin = 36;
    constexpr int titleHeight = 84;
    constexpr int legendWidth = 250;
    const double scale = std::min({1440.0 / spanX, 1024.0 / spanY, 6.0});
    const int plotWidth = std::max(580, int(std::ceil(spanX * scale)));
    const int plotHeight = std::max(360, int(std::ceil(spanY * scale)));
    const double cellSize = std::max(1.0, 16.0 * scale);
    QImage image(plotWidth + margin * 2 + legendWidth, plotHeight + titleHeight + margin,
                 QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QColor("#172e4a"));
    QFont font = painter.font();
    font.setPixelSize(32);
    font.setBold(true);
    painter.setFont(font);
    painter.drawText(QPointF(margin, 53), tr("Bath energy per cell  |E_bath|  (eV)"));

    const QRectF plotRect(margin, titleHeight, plotWidth, plotHeight);
    painter.fillRect(plotRect, QColor("#f7f9fc"));
    const double originX = plotRect.center().x() - (maxX - minX) * scale / 2;
    const double originY = plotRect.center().y() - (maxY - minY) * scale / 2;
    for (const auto &cell : cells) {
        const double normalized = maxEnergy > 0 ? std::sqrt(std::abs(cell.bath_eV) / maxEnergy) : 0;
        const double layerOffset = cell.layer_index * std::min(3.0, cellSize * 0.16);
        const double x = originX + (cell.x - minX) * scale + layerOffset;
        const double y = originY + (cell.y - minY) * scale + layerOffset;
        painter.fillRect(QRectF(x - cellSize / 2, y - cellSize / 2, cellSize, cellSize),
                         energyHeatColor(normalized));
    }

    // A square-root stretch reveals low-energy cells. Label the scale using
    // the inverse transform so each tick still reports the actual energy.
    const int legendX = margin + plotWidth + 36;
    const int legendY = titleHeight + 28;
    const int legendHeight = std::min(440, plotHeight - 96);
    for (int y = 0; y < legendHeight; ++y) {
        const double t = 1.0 - double(y) / (legendHeight - 1);
        painter.setPen(energyHeatColor(maxEnergy > 0 ? t : 0));
        painter.drawLine(legendX, legendY + y, legendX + 30, legendY + y);
    }
    painter.setPen(QColor("#314964"));
    font.setPixelSize(25);
    font.setBold(false);
    painter.setFont(font);
    for (int tick = 0; tick <= 4; ++tick) {
        const double t = tick / 4.0;
        const double y = legendY + (1.0 - t) * (legendHeight - 1);
        painter.drawText(QPointF(legendX + 44, y + 8), QString::number(maxEnergy * t * t, 'g', 4));
        if (maxEnergy == 0) break;
    }
    painter.drawText(QPointF(legendX, legendY + legendHeight + 52), tr("Square-root scale"));
    painter.end();

    QSaveFile output(fileName);
    if (!output.open(QIODevice::WriteOnly) || !image.save(&output, "PNG") || !output.commit()) return {};
    return fileName;
}

void SimulationManager::slotSavedname(QString fileName)//for 仿真文件名
{
    this->curfileName = fileName;
    simulationResultBasePath.clear();
    temporarySimulationInputFile.clear();
}

void SimulationManager::slotBistableSim() {

    //QString curFile = QFileDialog::getOpenFileName(nullptr, tr("Open File"), ".", tr("QCA files (*.qca)"));
    QString curFile = curfileName;
    const QString resultBasePath = simulationResultBase(curFile, simulationResultBasePath);
    const QString temporaryInputFile = temporarySimulationInputFile;
    if (curFile.isEmpty()) {
        removeTemporarySimulationInput(temporaryInputFile);
        const QString message = tr("Bistable simulation canceled: no circuit file.");
        emit simulationFailed(message);
        emit operationFailed(message);
        return;
    }

    QPointer<SimulationManager> self(this);
    startWorkerOperation(
        tr("Bistable simulation"),
        tr("Running %1").arg(QFileInfo(curFile).fileName()),
        [self, curFile, resultBasePath, temporaryInputFile]() {
            const TemporarySimulationInputGuard snapshotGuard(temporaryInputFile);
            if (!self) {
                return;
            }

            try {
                emit self->operationProgress(QObject::tr("Solving bistable simulation"), -1, 0);

                Result result;
                self->bistableSim(curFile.toStdString(), result);
                const QString outputFileName = resultBasePath + ".rst";

                emit self->operationProgress(QObject::tr("Writing simulation waveform"), -1, 0);
                writeWaveform(result, outputFileName);

                publishWaveform(self, outputFileName, QObject::tr("Bistable simulation completed: %1").arg(outputFileName));
            } catch (const std::exception &e) {
                const QString message = QObject::tr("Bistable simulation failed: %1").arg(e.what());
                publishFailure(self, message);
            } catch (...) {
                const QString message = QObject::tr("Bistable simulation failed.");
                publishFailure(self, message);
            }
        });
}

void SimulationManager::slotAcceleratedBistableSim() {
    const QString curFile = curfileName;
    const QString resultBasePath = simulationResultBase(curFile, simulationResultBasePath);
    const QString temporaryInputFile = temporarySimulationInputFile;
    if (curFile.isEmpty()) {
        removeTemporarySimulationInput(temporaryInputFile);
        const QString message = tr("Accelerated bistable simulation canceled: no circuit file.");
        emit simulationFailed(message);
        emit operationFailed(message);
        return;
    }

    QPointer<SimulationManager> self(this);
    startWorkerOperation(
        tr("Accelerated bistable simulation"),
        tr("Running %1").arg(QFileInfo(curFile).fileName()),
        [self, curFile, resultBasePath, temporaryInputFile]() {
            const TemporarySimulationInputGuard snapshotGuard(temporaryInputFile);
            if (!self) {
                return;
            }

            try {
                emit self->operationProgress(
                        QObject::tr("Solving accelerated bistable simulation"), -1, 0);

                Result result;
                const AcceleratedBistableStatistics statistics =
                        self->acceleratedBistableSim(curFile.toStdString(), result);
                const QString outputFileName = resultBasePath +
                        "_accelerated_bistable.rst";

                emit self->operationProgress(
                        QObject::tr("Writing accelerated bistable waveform"), -1, 0);
                writeWaveform(result, outputFileName);

                const QString summary = QObject::tr(
                        "Accelerated bistable simulation completed: %1 "
                        "[samples=%2, sweeps=%3, cell updates=%4, converged=%5, "
                        "max-iteration samples=%6, dynamic cells=%7, couplings=%8]")
                        .arg(outputFileName)
                        .arg(static_cast<qulonglong>(statistics.samples))
                        .arg(static_cast<qulonglong>(statistics.sweeps))
                        .arg(static_cast<qulonglong>(statistics.cell_updates))
                        .arg(static_cast<qulonglong>(statistics.converged_samples))
                        .arg(static_cast<qulonglong>(statistics.max_iteration_samples))
                        .arg(static_cast<qulonglong>(statistics.dynamic_cells))
                        .arg(static_cast<qulonglong>(statistics.directed_couplings));
                publishWaveform(self, outputFileName, summary);
            } catch (const std::exception &e) {
                const QString message = QObject::tr(
                        "Accelerated bistable simulation failed: %1").arg(e.what());
                publishFailure(self, message);
            } catch (...) {
                const QString message = QObject::tr(
                        "Accelerated bistable simulation failed.");
                publishFailure(self, message);
            }
        });
}

void SimulationManager::slotSimWithSelective()
{
    Typewindow * typewindow = new Typewindow(nullptr, this->lablename);
    typewindow->setAttribute(Qt::WA_DeleteOnClose);
    typewindow->show();
    connect(typewindow, &Typewindow::sendvtnames, this, &SimulationManager::slotSendvtnames);
}

void SimulationManager::slotSavedinputname(QVector<QString> inputname)
{
    this->lablename = inputname;
}

void SimulationManager::slotSendvtnames(const QString &fileName)
{
    this->vtfilenames = fileName;
}

void SimulationManager::slotBistableSimWithSelective() {
    QString curFile = curfileName;
    const QString resultBasePath = simulationResultBase(curFile, simulationResultBasePath);
    const QString temporaryInputFile = temporarySimulationInputFile;
    if (curFile.isEmpty()) {
        removeTemporarySimulationInput(temporaryInputFile);
        const QString message = tr("Selective bistable simulation canceled: no circuit file.");
        emit simulationFailed(message);
        emit operationFailed(message);
        return;
    }
    QString vframe = vtfilenames;
    if (vframe.isEmpty()) {
        removeTemporarySimulationInput(temporaryInputFile);
        const QString message = tr("Selective bistable simulation canceled: no vector table file.");
        emit simulationFailed(message);
        emit operationFailed(message);
        return;
    }

    QPointer<SimulationManager> self(this);
    startWorkerOperation(
        tr("Selective bistable simulation"),
        tr("Running %1").arg(QFileInfo(curFile).fileName()),
        [self, curFile, vframe, resultBasePath, temporaryInputFile]() {
            const TemporarySimulationInputGuard snapshotGuard(temporaryInputFile);
            if (!self) {
                return;
            }

            try {
                emit self->operationProgress(QObject::tr("Solving selective bistable simulation"), -1, 0);

                Result result;
                self->bistableSimWithSelective(curFile.toStdString(), vframe.toStdString(), result);
                const QString outputFileName = resultBasePath + ".rst";

                emit self->operationProgress(QObject::tr("Writing simulation waveform"), -1, 0);
                writeWaveform(result, outputFileName);

                publishWaveform(self, outputFileName, QObject::tr("Selective bistable simulation completed: %1").arg(outputFileName));
            } catch (const std::exception &e) {
                const QString message = QObject::tr("Selective bistable simulation failed: %1").arg(e.what());
                publishFailure(self, message);
            } catch (...) {
                const QString message = QObject::tr("Selective bistable simulation failed.");
                publishFailure(self, message);
            }
        });
}

void SimulationManager::slotCoherenceSim() {
    QString curFile = curfileName;
    const QString resultBasePath = simulationResultBase(curFile, simulationResultBasePath);
    const QString temporaryInputFile = temporarySimulationInputFile;
    if (curFile.isEmpty()) {
        removeTemporarySimulationInput(temporaryInputFile);
        const QString message = tr("Coherence simulation canceled: no circuit file.");
        emit simulationFailed(message);
        emit operationFailed(message);
        return;
    }

    QPointer<SimulationManager> self(this);
    startWorkerOperation(
        tr("Coherence simulation"),
        tr("Running %1").arg(QFileInfo(curFile).fileName()),
        [self, curFile, resultBasePath, temporaryInputFile]() {
            const TemporarySimulationInputGuard snapshotGuard(temporaryInputFile);
            if (!self) {
                return;
            }

            try {
                emit self->operationProgress(QObject::tr("Solving coherence simulation"), -1, 0);

                Result result;
                self->coherenceSim(curFile.toStdString(), result);
                const QString outputFileName = resultBasePath + ".rst";

                emit self->operationProgress(QObject::tr("Writing simulation waveform"), -1, 0);
                writeWaveform(result, outputFileName);

                publishWaveform(self, outputFileName, QObject::tr("Coherence simulation completed: %1").arg(outputFileName));
            } catch (const std::exception &e) {
                const QString message = QObject::tr("Coherence simulation failed: %1").arg(e.what());
                publishFailure(self, message);
            } catch (...) {
                const QString message = QObject::tr("Coherence simulation failed.");
                publishFailure(self, message);
            }
        });
}

void SimulationManager::slotAcceleratedCoherenceSim() {
    const QString curFile = curfileName;
    const QString resultBasePath = simulationResultBase(curFile, simulationResultBasePath);
    const QString temporaryInputFile = temporarySimulationInputFile;
    if (curFile.isEmpty()) {
        removeTemporarySimulationInput(temporaryInputFile);
        const QString message = tr("Accelerated coherence simulation canceled: no circuit file.");
        emit simulationFailed(message);
        emit operationFailed(message);
        return;
    }

    QPointer<SimulationManager> self(this);
    startWorkerOperation(
        tr("Accelerated coherence simulation"),
        tr("Running %1").arg(QFileInfo(curFile).fileName()),
        [self, curFile, resultBasePath, temporaryInputFile]() {
            const TemporarySimulationInputGuard snapshotGuard(temporaryInputFile);
            if (!self) {
                return;
            }

            try {
                emit self->operationProgress(
                        QObject::tr("Solving accelerated coherence simulation"), -1, 0);

                Result result;
                const AcceleratedCoherenceStatistics statistics =
                        self->acceleratedCoherenceSim(curFile.toStdString(), result);
                const QString outputFileName = resultBasePath +
                        "_accelerated_coherence.rst";

                emit self->operationProgress(
                        QObject::tr("Writing accelerated coherence waveform"), -1, 0);
                writeWaveform(result, outputFileName);

                const QString summary = QObject::tr(
                        "Accelerated coherence simulation completed: %1 "
                        "[samples=%2, cell updates=%3, field accumulations=%4, "
                        "dynamic cells=%5, couplings=%6, clock cache=%7, input cache=%8]")
                        .arg(outputFileName)
                        .arg(static_cast<qulonglong>(statistics.samples))
                        .arg(static_cast<qulonglong>(statistics.cell_updates))
                        .arg(static_cast<qulonglong>(statistics.field_accumulations))
                        .arg(static_cast<qulonglong>(statistics.dynamic_cells))
                        .arg(static_cast<qulonglong>(statistics.directed_couplings))
                        .arg(statistics.clock_cache_used ? QObject::tr("on")
                                                         : QObject::tr("off"))
                        .arg(statistics.input_cache_used ? QObject::tr("on")
                                                         : QObject::tr("off"));
                publishWaveform(self, outputFileName, summary);
            } catch (const std::exception &e) {
                const QString message = QObject::tr(
                        "Accelerated coherence simulation failed: %1").arg(e.what());
                publishFailure(self, message);
            } catch (...) {
                const QString message = QObject::tr(
                        "Accelerated coherence simulation failed.");
                publishFailure(self, message);
            }
        });
}

void SimulationManager::slotCoherenceSimWithSelective() {
    QString curFile = curfileName;
    const QString resultBasePath = simulationResultBase(curFile, simulationResultBasePath);
    const QString temporaryInputFile = temporarySimulationInputFile;
    if (curFile.isEmpty()) {
        removeTemporarySimulationInput(temporaryInputFile);
        const QString message = tr("Selective coherence simulation canceled: no circuit file.");
        emit simulationFailed(message);
        emit operationFailed(message);
        return;
    }
    QString vframe = vtfilenames;
    if (vframe.isEmpty()) {
        removeTemporarySimulationInput(temporaryInputFile);
        const QString message = tr("Selective coherence simulation canceled: no vector table file.");
        emit simulationFailed(message);
        emit operationFailed(message);
        return;
    }

    QPointer<SimulationManager> self(this);
    startWorkerOperation(
        tr("Selective coherence simulation"),
        tr("Running %1").arg(QFileInfo(curFile).fileName()),
        [self, curFile, vframe, resultBasePath, temporaryInputFile]() {
            const TemporarySimulationInputGuard snapshotGuard(temporaryInputFile);
            if (!self) {
                return;
            }

            try {
                emit self->operationProgress(QObject::tr("Solving selective coherence simulation"), -1, 0);

                Result result;
                self->coherenceSimWithSelective(curFile.toStdString(), vframe.toStdString(), result);
                const QString outputFileName = resultBasePath + ".rst";

                emit self->operationProgress(QObject::tr("Writing simulation waveform"), -1, 0);
                writeWaveform(result, outputFileName);

                publishWaveform(self, outputFileName, QObject::tr("Selective coherence simulation completed: %1").arg(outputFileName));
            } catch (const std::exception &e) {
                const QString message = QObject::tr("Selective coherence simulation failed: %1").arg(e.what());
                publishFailure(self, message);
            } catch (...) {
                const QString message = QObject::tr("Selective coherence simulation failed.");
                publishFailure(self, message);
            }
        });
}

void SimulationManager::slotEnergyAnalysis() {
    QString curFile = QFileDialog::getOpenFileName(QApplication::activeWindow(), tr("Open File"), ".", tr("QCA files (*.qca)"));
    if (curFile.isEmpty()) {
        return;
    }
    runEnergyAnalysisForFile(curFile);
}
