#include "power/EnergyRun.h"
#include "ui/UiScale.h"
#include "ui/mainwindow/MainWindow.h"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QTabWidget>
#include <QSpinBox>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QSvgRenderer>
#include <QTimer>
#include <QToolButton>
#include <cassert>
#include <cmath>
#include <stdexcept>

namespace {
constexpr double temperatureK = 2.5;
constexpr double relaxationFs = 1.5;

void checkPreview()
{
    EnergySettings settings;
    const auto small = previewEnergyRun(settings, 8);
    assert(small.mode == EnergySettings::Mode::Accurate);
    assert(small.cellCount == 8 && small.timeStep == 1e-17);
    assert(small.temperatureK == 1 && small.relaxationFs == 1);
    assert(previewEnergyRun(settings, 100).mode == EnergySettings::Mode::Balanced);
    const auto fast = previewEnergyRun(settings, 1000);
    assert(fast.mode == EnergySettings::Mode::Fast && fast.timeStep == 2e-16);

    settings.mode = EnergySettings::Mode::Balanced;
    settings.clockPeriodPs = 5;
    settings.cycles = 4;
    settings.temperatureK = temperatureK;
    settings.relaxationFs = relaxationFs;
    const auto run = previewEnergyRun(settings, 56);
    assert(run.mode == EnergySettings::Mode::Balanced);
    assert(run.temperatureK == temperatureK && run.relaxationFs == relaxationFs);
    assert(std::abs(run.clockPeriod - 5e-12) < 1e-25 && run.timeStep == 1e-16);
    assert(std::abs(run.duration - 2e-11) < 1e-25);
    assert(run.sampleCount >= 200000 && run.sampleCount <= 200001);

    const auto rejected = [settings](double temperature, double relaxation) {
        auto invalid = settings;
        invalid.temperatureK = temperature;
        invalid.relaxationFs = relaxation;
        try {
            previewEnergyRun(invalid, 56);
        } catch (const std::invalid_argument &) {
            return true;
        }
        return false;
    };
    assert(rejected(0, relaxationFs) && rejected(-1, relaxationFs));
    assert(rejected(temperatureK, 0) && rejected(temperatureK, -1));
    // Balanced uses a 0.1 fs step. Equality is also outside the allowed range.
    assert(rejected(temperatureK, 0.05) && rejected(temperatureK, 0.1));
}

QAction *energyAction(MainWindow &window)
{
    for (auto *item : window.menuBar()->actions()) {
        auto *menu = item->menu();
        if (!menu || menu->objectName() != "energyMenu") continue;
        assert(menu->title() == "E&nergy Analysis");
        for (auto *action : menu->actions()) {
            if (action->text().remove('&') == "Start Energy Analysis…") {
                assert(action->shortcut() == QKeySequence("Ctrl+E"));
                return action;
            }
        }
    }
    qFatal("Missing Start Energy Analysis menu action");
}

void configure(QAction *action, bool run)
{
    bool shown = false;
    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        assert(dialog);
        auto *mode = dialog->findChild<QComboBox *>("energyMode");
        auto *period = dialog->findChild<QDoubleSpinBox *>("energyPeriod");
        auto *cycles = dialog->findChild<QSpinBox *>("energyCycles");
        auto *temperature = dialog->findChild<QDoubleSpinBox *>("energyTemperature");
        auto *relaxation = dialog->findChild<QDoubleSpinBox *>("energyRelaxation");
        auto *start = dialog->findChild<QPushButton *>("runEnergy");
        assert(mode && mode->count() == 4 && period && cycles && start);
        assert(mode->currentIndex() == 0 && period->value() == 10 && cycles->value() == 8);
        assert(temperature && temperature->value() == 1 && relaxation && relaxation->value() == 1);
        shown = true;
        mode->setCurrentIndex(2); // Balanced
        period->setValue(5);
        cycles->setValue(4);
        temperature->setValue(temperatureK);
        relaxation->setValue(relaxationFs);
        const auto *step = dialog->findChild<QLabel *>("energyStepPreview");
        const auto *duration = dialog->findChild<QLabel *>("energyWindowPreview");
        const auto *samples = dialog->findChild<QLabel *>("energySamplesPreview");
        assert(step && duration && samples);
        assert(step->text() == dialog->locale().toString(0.1, 'g', 5) + " fs");
        assert(duration->text() == dialog->locale().toString(20.0, 'g', 7) + " ps");
        const auto count = dialog->locale().toULongLong(samples->text());
        assert(count >= 200000 && count <= 200001);
        assert(start->isEnabled());
        if (run) start->click();
        else dialog->reject();
    });
    action->trigger();
    assert(shown);
}

QWidget *waitForResults()
{
    QEventLoop loop;
    QTimer poll;
    QWidget *results = nullptr;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (auto *error = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            qFatal("Energy analysis failed: %s", qPrintable(error->text()));
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (widget->isVisible() && widget->objectName() == "energyResults") {
                results = widget;
                loop.quit();
                return;
            }
        }
    });
    poll.start(20);
    QTimer::singleShot(90000, &loop, &QEventLoop::quit);
    loop.exec();
    assert(results);
    return results;
}

void savePlot(QPushButton *button, const QString &path, bool cancel = false, const QString &suffix = {})
{
    bool opened = false;
    QTimer::singleShot(0, button, [&] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        assert(dialog && dialog->acceptMode() == QFileDialog::AcceptSave);
        if (!suffix.isEmpty())
            assert(QFileInfo(dialog->selectedFiles().value(0)).completeBaseName().endsWith(suffix));
        opened = true;
        if (path.endsWith(".pdf") || path.endsWith(".svg")) {
            const auto matches = dialog->nameFilters().filter("*." + QFileInfo(path).suffix(), Qt::CaseInsensitive);
            assert(!matches.isEmpty());
            dialog->selectNameFilter(matches.first());
        } else {
            assert(dialog->selectedNameFilter().contains("*.png", Qt::CaseInsensitive));
        }
        dialog->setDirectory(QFileInfo(path).absolutePath());
        // Qt may preserve the default basename while its editor has focus.
        dialog->setFocus();
        dialog->selectFile(path);
        if (cancel) dialog->reject();
        else QMetaObject::invokeMethod(dialog, "accept");
    });
    button->click();
    assert(opened);
}

void checkPlotExports(QWidget *results, QTabWidget *tabs, const QTemporaryDir &dir)
{
    auto *save = results->findChild<QPushButton *>("saveEnergyPlot");
    auto *chart = results->findChild<QWidget *>("energyCycleChart");
    auto *table = results->findChild<QTableWidget *>("energyCyclesTable");
    assert(save && save->isVisible() && save->isEnabled() && save->text() == "Save Chart…");
    assert(tabs->currentIndex() == 0 && chart && chart->isVisible() && table);
    auto *bath = chart->findChild<QToolButton *>("energyBathView");
    auto *residual = chart->findChild<QToolButton *>("energyResidualView");
    assert(bath && residual && bath->isChecked() && !residual->isChecked());
    // The third bar should select the third measured cycle in the table.
    chart->repaint();
    const QPointF position(chart->width() * .84, chart->height() * .5);
    QMouseEvent press(QEvent::MouseButtonPress, position, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, position, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(chart, &press);
    QApplication::sendEvent(chart, &release);
    assert(table->currentRow() == 2 && table->currentColumn() == 0);

    const auto output = QDir(dir.filePath("plot exports"));
    assert(QDir().mkpath(output.absolutePath()));
    savePlot(save, output.filePath(QStringLiteral("取消 保存")), true);
    assert(output.entryList(QDir::Files | QDir::Hidden).isEmpty());

    const auto chartPath = output.filePath(QStringLiteral("周期 功耗图"));
    savePlot(save, chartPath, false, "_bath_energy");
    const QImage chartImage(chartPath + ".png");
    assert(!chartImage.isNull() && !chartImage.allGray() && !QFileInfo::exists(chartPath));

    residual->click();
    chart->repaint();
    assert(residual->isChecked() && !bath->isChecked() && table->currentRow() == 2);
    table->setCurrentCell(0, 0);
    QApplication::sendEvent(chart, &press);
    QApplication::sendEvent(chart, &release);
    assert(table->currentRow() == 2);
    const auto residualPath = output.filePath("residual.png");
    savePlot(save, residualPath, false, "_residual");
    const QImage residualImage(residualPath);
    assert(!residualImage.isNull() && !residualImage.allGray() && residualImage != chartImage);

    const auto heatmapPath = dir.filePath("xor2_energy_distribution.png");
    const QImage heatmap(heatmapPath);
    assert(!heatmap.isNull() && QFile::remove(heatmapPath));
    tabs->setCurrentIndex(1);
    QApplication::processEvents();
    assert(save->isEnabled() && save->text() == "Save Heatmap…");
    const auto imagePath = output.filePath(QStringLiteral("功耗 热力图.png"));
    savePlot(save, imagePath);
    // Export the full-resolution image retained for this run, even when
    // the heatmap viewport is small and the published file no longer exists.
    const QImage restored(imagePath);
    assert(restored.convertToFormat(QImage::Format_ARGB32) == heatmap.convertToFormat(QImage::Format_ARGB32));

    for (const QString &view : {QString("heat map"), QString("residual"), QString("bath")}) {
        const bool map = view == "heat map";
        tabs->setCurrentIndex(map ? 1 : 0);
        if (view == "bath") bath->click();
        QApplication::processEvents();
        assert(save->text() == (map ? "Save Heatmap…" : "Save Chart…"));
        QFile pdf(output.filePath(view + ".pdf"));
        savePlot(save, pdf.fileName());
        assert(pdf.open(QIODevice::ReadOnly));
        const auto bytes = pdf.readAll();
        assert(bytes.startsWith("%PDF-") && bytes.trimmed().endsWith("%%EOF"));
        const auto svgPath = output.filePath(view + ".svg");
        savePlot(save, svgPath);
        QSvgRenderer svg(svgPath);
        assert(svg.isValid() && !svg.viewBox().isEmpty());
        if (!map) {
            QFile file(svgPath);
            assert(file.open(QIODevice::ReadOnly));
            const auto xml = file.readAll();
            const bool bars = view == "bath";
            assert(xml.contains("Bath (eV)") == bars && xml.contains("Residual (eV)") != bars);
            assert(xml.contains("#2563eb") == bars && xml.contains("#c05c13") != bars);
            assert(table->currentRow() == 2);
        }
    }
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    assert(dir.isValid());
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    qunsetenv("IFCN_ENERGY_MODE");
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setApplicationName("iFCN-energy-analysis-ui-test");
    checkPreview();

    const auto source = dir.filePath("xor2.ifcn");
    assert(argc == 2 && QFile::copy(QString::fromLocal8Bit(argv[1]), source));
    MainWindow window;
    window.disableStartupRestore();
    window.show();
    assert(window.mapIfcnFile(source, false));
    auto *action = energyAction(window);
    configure(action, false);
    assert(QDir(dir.path()).entryList({"xor2_energy*"}, QDir::Files).isEmpty());
    configure(action, true);

    auto *results = waitForResults();
    results->resize(1200, 680);
    QApplication::processEvents();
    auto *settings = results->findChild<QWidget *>("energyRunSettings");
    assert(settings && settings->isVisible());
    results->resize(650, 520);
    QApplication::processEvents();
    assert(!settings->isVisible());
    assert(window.currentFilePath() == source);
    QFile report(dir.filePath("xor2_energy.txt"));
    auto *status = window.customStatusBar->findChild<QLabel *>("latestStatusMessage");
    assert(status && QDir::fromNativeSeparators(status->toolTip()).contains(report.fileName()));
    assert(report.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto text = report.readAll();
    // Four simulated periods leave three recorded cycles after startup.
    assert(text.contains("available=TRUE") && text.contains("cycle_count=3\n"));
    assert(text.contains("[PER_CYCLE]") && text.contains("[PER_CELL]"));
    QFile waveform(dir.filePath("xor2_energy.rst"));
    assert(waveform.open(QIODevice::ReadOnly) && waveform.readLine().startsWith("[SIMULATION_OUTPUT]"));
    assert(!QImage(dir.filePath("xor2_energy_distribution.png")).isNull());

    const auto *table = results->findChild<QTableWidget *>("energyCyclesTable");
    assert(table && table->rowCount() == 3);
    for (const auto *name : {"openEnergyReport", "openEnergyWaveform"}) {
        auto *button = results->findChild<QPushButton *>(name);
        assert(button && button->isEnabled());
    }
    assert(text.contains("clock_period_s=5e-12") && text.contains("duration_s=2e-11"));
    assert(text.contains("time_step_s=1e-16") && text.contains("input_period_s=5e-12"));
    assert(text.contains("temperature_k=2.5\n") && text.contains("relaxation_s=1.5e-15\n"));
    auto *power = results->findChild<QLabel *>("estimatedBathPower");
    assert(power && power->text().endsWith(" nW"));
    const double value = power->text().section(' ', 0, 0).toDouble();
    double bath = 0;
    for (int row = 0; row < table->rowCount(); ++row)
        bath += table->item(row, 1)->text().toDouble();
    const double expected = bath / table->rowCount() * simon::constants::QCHARGE * 1e9 / 5e-12;
    assert(std::isfinite(value) && std::abs(expected - value) < 1e-5 * std::abs(expected));
    auto *tabs = results->findChild<QTabWidget *>("energyResultTabs");
    assert(tabs && tabs->count() == 2);
    // A high zoom saved on a large monitor must still leave all result
    // actions accessible on a 640 x 480 desktop.
    const int previousZoom = UiScale::percent();
    UiScale::setPercent(150);
    results->resize(612, 424);
    for (int index : {1, 0}) {
        tabs->setCurrentIndex(index);
        QApplication::processEvents();
        assert(results->size() == QSize(612, 424));
        if (index == 0) {
            for (const auto *name : {"energyBathView", "energyResidualView"}) {
                auto *button = results->findChild<QToolButton *>(name);
                assert(button && button->isVisible() && button->visibleRegion().contains(button->rect().center()));
            }
        }
        for (const auto *name : {"saveEnergyPlot", "openEnergyReport", "openEnergyWaveform"}) {
            auto *button = results->findChild<QPushButton *>(name);
            assert(button && button->isEnabled() && button->isVisible());
            assert(button->visibleRegion().contains(button->rect().center()));
        }
    }
    UiScale::setPercent(previousZoom);
    results->resize(650, 520);
    QApplication::processEvents();
    checkPlotExports(results, tabs, dir);
    tabs->setCurrentIndex(1);
    // A later run may already have replaced these same file names.
    report.close();
    waveform.close();
    assert(report.remove() && waveform.remove());
    results->findChild<QPushButton *>("openEnergyWaveform")->click();
    auto *resultWave = results->findChild<WaveformWindow *>();
    assert(resultWave && resultWave->isVisible() && resultWave->traceCount() > 0);
    assert(resultWave->windowFilePath() == waveform.fileName());
    assert(!tabs->isVisible() && !resultWave->isWindow());
    results->findChild<QPushButton *>("openEnergyWaveform")->click();
    assert(!resultWave->isVisible() && tabs->isVisible() && tabs->currentIndex() == 1);
    results->findChild<QPushButton *>("openEnergyReport")->click();
    auto *reportPreview = results->findChild<QPlainTextEdit *>();
    assert(reportPreview && reportPreview->isReadOnly() && reportPreview->toPlainText().contains("[PER_CELL]"));
    QTimer::singleShot(0, [] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        assert(dialog && dialog->findChild<QSpinBox *>("energyCycles")->value() == 4);
        assert(dialog->findChild<QDoubleSpinBox *>("energyPeriod")->value() == 5);
        assert(dialog->findChild<QDoubleSpinBox *>("energyTemperature")->value() == temperatureK);
        assert(dialog->findChild<QDoubleSpinBox *>("energyRelaxation")->value() == relaxationFs);
        dialog->reject();
    });
    results->findChild<QAction *>("rerunAnalysis")->trigger();
    results->close();
}
