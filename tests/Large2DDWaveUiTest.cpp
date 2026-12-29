#include "ui/mainwindow/MainWindow.h"

#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QMenu>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTableWidget>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>

namespace {
void require(bool condition, const char *message)
{
    if (!condition) qFatal("%s", message);
}

QString metric(const QTableWidget *table, const QString &name)
{
    for (int i = 0; i < table->rowCount(); ++i)
        if (table->item(i, 0) && table->item(i, 0)->text() == name && table->item(i, 1))
            return table->item(i, 1)->text();
    qFatal("Missing field: %s", qPrintable(name));
}

QByteArray contents(const QString &path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), qPrintable(path));
    return file.readAll();
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    require(dir.isValid() && argc == 2, "Expected a writable directory and c432.v");
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    qputenv("IFCN_MAX_INTERACTIVE_MAPPING_CELLS", "500000");
    QApplication app(argc, argv);
    app.setApplicationName("iFCN-large-layout-test");
    const auto source = dir.filePath("test c432.v");
    require(QFile::copy(QString::fromLocal8Bit(argv[1]), source), "Cannot copy input");
    MainWindow window;
    window.disableStartupRestore();
    window.show();
    auto *handler = window.layoutHandler();
    QEventLoop loop;
    QString error;
    int finished = 0, stages = 0;
    QObject::connect(handler, &VerilogHandler::operationProgress, &loop, [&] { ++stages; });
    QObject::connect(handler, &VerilogHandler::operationFinished, &loop, [&] {
        ++finished;
        loop.quit();
    });
    QObject::connect(handler, &VerilogHandler::operationFailed, &loop, [&](const QString &message) {
        error = message;
        loop.quit();
    });
    QTimer::singleShot(120000, &loop, [] { qFatal("Timed out waiting for Large"); });
    LayoutOptions options;
    options.method = LayoutMethod::Large2DDWave;
    auto *choices = window.findChild<QWidget *>("waveChoices");
    auto *goal = window.findChild<QComboBox *>("waveGoal");
    auto *device = window.findChild<QComboBox *>("waveDevice");
    auto *apply = window.findChild<QPushButton *>("applyWaveGoal");
    auto *comparison = window.findChild<QLabel *>("waveComparison");
    require(choices && choices->isHidden() && goal && device && apply && comparison, "Premature or missing choices");
    handler->runLayout(source, options);
    require(error.isEmpty(), qPrintable(error));
    require(finished == 0, "The optimizer blocked the UI thread");
    loop.exec();
    require(error.isEmpty(), qPrintable(error));
    require(finished == 1 && stages >= 3, "Missing Large progress or completion");

    const auto base = dir.filePath("test c432_large_2ddwave/test c432_large_2ddwave");
    const auto path = base + "_initial.ifcn";
    const auto fileData = contents(path);
    const auto report = QJsonDocument::fromJson(contents(base + "_initial_summary.json")).object();
    require(report["layout_legal"].toBool() && report["input_sync_ok"].toBool()
            && report["device"] == "cpu" && report["gpu_candidates"] == 0
            && report["objective"] == "initial" && report["checks"].toArray().size() >= 18,
            "Large must validate the final layout");
    require(window.currentFilePath() == path && !window.isGatePreview(), "Missing mapped circuit");
    auto *circuitViews = window.findChild<QTabWidget *>("circuitViews");
    require(circuitViews, "Missing logic and routing views");
    const bool hadLogic = circuitViews->isTabEnabled(0);
    const auto *table = window.layoutInfoTable;
    require(metric(table, "Algorithm") == "2DDWave-LGD Large" && metric(table, "Nodes") == "506"
            && metric(table, "Input sync") == "Aligned"
            && metric(table, "Critical path").toInt() == report["critical_path"].toInt()
            && metric(table, "Cross").toInt() > 0, "Incorrect Layout Info");
    const auto cells = metric(table, "Current cells").toInt();
    require(cells > 0 && window.scene->usesFastCells(), "No cells drawn");

    require(!choices->isHidden() && goal->currentData() == "initial" && !apply->isEnabled()
            && goal->count() == 4 && !QFile::exists(base + "_area.ifcn")
            && !QFile::exists(base + "_cross.ifcn") && !QFile::exists(base + "_balance.ifcn"),
            "The first run should only build the initial layout");
    auto *menu = window.findChild<QMenu *>("waveMenu");
    auto *primary = window.findChild<QToolButton *>("primaryAlgorithmButton");
    auto *devices = window.findChild<QMenu *>("waveDeviceMenu");
    require(menu && primary && primary->menu()->actions().contains(menu->menuAction())
            && menu->actions().first()->isChecked() && devices && menu->actions().contains(devices->menuAction()),
            "No narrow-screen menu");
    require(device->isHidden() && device->currentData() == "auto" && device->count() == 3
            && devices->actions().size() == 3 && devices->actions().first()->isChecked(),
            "The initial CPU preview must leave Auto selected for optimization");
    auto *slack = window.findChild<QSpinBox *>("waveAreaSlack");
    auto *limit = window.findChild<QLabel *>("waveAreaLimit");
    auto *budgets = window.findChild<QMenu *>("waveBudgetMenu");
    require(slack && limit && slack->isHidden() && limit->isHidden() &&
            slack->minimum() == 0 && slack->maximum() == 100 && budgets, "Missing area allowance controls");
    // Balanced must work directly from a preview, without first opening Area first.
    goal->setCurrentIndex(goal->findData("balance"));
    require(!device->isHidden(), "Missing optimization device selector");
    device->setCurrentIndex(device->findData("cpu"));
    require(devices->actions().at(1)->isChecked(), "CPU selection lost in the folded menu");
    require(slack->value() == 0 && !slack->isHidden() && !limit->isHidden()
            && !handler->waveReferenceArea(), "A new design must start at 0% without a stale reference");
    for (const QString mode : {"balance", "area", "cross"}) {
        goal->setCurrentIndex(goal->findData(mode));
        require(apply->isEnabled() && apply->text() == "Optimize", "Missing optimization option");
        require(slack->isHidden() == (mode != "balance") && limit->isHidden() == slack->isHidden(),
                "Only balanced search should show an allowance");
        const auto last = window.currentFilePath();
        const auto previous = finished;
        apply->click();
        require(error.isEmpty() && finished == previous && !choices->isEnabled()
                && window.currentFilePath() == last, "Goal search must leave the canvas intact while running");
        loop.exec();
        require(error.isEmpty(), qPrintable(error));
        const auto stem = base + "_" + mode;
        const auto result = QJsonDocument::fromJson(contents(stem + "_summary.json")).object();
        require(circuitViews->isTabEnabled(0) == hadLogic && circuitViews->isTabEnabled(1),
                "Switch lost schematic");
        require(finished == previous + 1 && window.currentFilePath() == stem + ".ifcn"
                && goal->currentData() == mode && choices->isEnabled() && !apply->isEnabled()
                && result["requested_device"] == "cpu" && result["device"] == "cpu"
                && result["gpu_candidates"] == 0 && comparison->text().contains("CPU")
                && result["objective"] == mode && result["layout_legal"].toBool()
                && result["checks"].toArray().size() >= 18 && contents(path) == fileData
                && comparison->text().contains('%') && comparison->text().contains('\n')
                && comparison->text().contains(QString::number(report["area"].toInt()))
                && comparison->text().contains(QString::number(result["crossings"].toInt())),
                "Invalid optimized layout or comparison");
        if (mode == "area") require(result["area"].toInt() <= report["area"].toInt(), "Area got worse");
        if (mode == "cross") require(result["crossings"].toInt() <= report["crossings"].toInt(), "More crossings");
    }
    const auto area = QJsonDocument::fromJson(contents(base + "_area_summary.json")).object()["area"].toInt();
    const auto locked = QJsonDocument::fromJson(contents(base + "_balance_summary.json")).object();
    const auto original = contents(base + "_balance.ifcn");
    require(locked["reference_area"] == area && locked["area_cap"] == area
            && locked["area_slack_pct"].toInt(-1) == 0 && locked["area"].toInt() <= area,
            "Balanced must default to the Area first footprint");
    goal->setCurrentIndex(goal->findData("balance"));
    require(apply->text() == "Show" && limit->text().contains(QString::number(area)),
            "Cannot reopen locked balance");
    slack->setValue(5);
    require(apply->text() == "Optimize" && limit->text().contains(QString::number(area * 105 / 100)),
            "Changing the cap did not update the action or area limit");
    const auto beforeBudget = finished;
    apply->click();
    require(error.isEmpty() && finished == beforeBudget && !slack->isEnabled(),
            "The budget must stay fixed until the search finishes");
    loop.exec();
    require(error.isEmpty(), qPrintable(error));
    const auto relaxed = QJsonDocument::fromJson(contents(base + "_balance_5_summary.json")).object();
    require(relaxed["area_slack_pct"] == 5 && relaxed["reference_area"] == area
            && relaxed["area_cap"] == area * 105 / 100
            && relaxed["area"].toInt() <= relaxed["area_cap"].toInt()
            && relaxed["crossings"].toInt() <= locked["crossings"].toInt()
            && window.currentFilePath() == base + "_balance_5.ifcn" && slack->value() == 5
            && !apply->isEnabled() && comparison->text().contains("5%")
            && contents(base + "_balance.ifcn") == original && contents(path) == fileData,
            "A different allowance overwrote or reused the wrong result");
    // Keep Auto, CPU and GPU separate even when Auto uses the same physical device.
    const auto relaxedFile = contents(base + "_balance_5.ifcn");
    const bool testCuda = qEnvironmentVariableIntValue("IFCN_TEST_LARGE_GPU") == 1;
    for (const QString backend : {"auto", "gpu"}) {
        if (backend == "gpu" && !testCuda) continue;
        devices->actions().at(device->findData(backend))->trigger();
        require(device->currentData() == backend && apply->isEnabled() && apply->text() == "Optimize"
                && !handler->hasWaveLayout("balance", 5, backend), "Different device shared CPU cache");
        const auto before = finished;
        apply->click();
        require(error.isEmpty() && !device->isEnabled() && finished == before, "Device changed during search");
        loop.exec();
        require(error.isEmpty(), qPrintable(error));
        const auto prefix = base + "_balance_5_" + backend;
        const auto run = QJsonDocument::fromJson(contents(prefix + "_summary.json")).object();
        const int count = run["gpu_candidates"].toInt(-1);
        const auto actual = run["device"].toString();
        require(run["requested_device"] == backend && handler->waveDevice() == backend
                && handler->hasWaveLayout("balance", 5, backend)
                && window.currentFilePath() == prefix + ".ifcn" && !apply->isEnabled()
                && run["reference_area"] == area && handler->waveReferenceArea() == area
                && run["area"].toInt() <= area * 105 / 100
                && contents(base + "_balance_5.ifcn") == relaxedFile, "Device selection changed CPU reference");
        require((actual == "gpu" && count > 0 && comparison->text().contains("GPU")
                    && comparison->text().contains(QString::number(count))) ||
                (backend == "auto" && actual == "cpu" && count == 0 && comparison->text().contains("CPU")
                    && !handler->waveDeviceNote().isEmpty()), "Actual device or candidate count not displayed");
    }
    const int progressBeforeSwitch = stages;
    device->setCurrentIndex(device->findData("cpu"));
    require(apply->isEnabled() && apply->text() == "Show", "Missing CPU cache after switching devices");
    apply->click();
    require(window.currentFilePath() == base + "_balance_5.ifcn" && stages == progressBeforeSwitch,
            "Switching devices reran the solver");
    auto *keepArea = budgets->actions().first();
    require(keepArea->isEnabled() && budgets->menuAction()->isEnabled(), "Cannot change an active budget");
    keepArea->trigger();
    require(keepArea->isChecked() && !keepArea->isEnabled() && slack->value() == 0
            && window.currentFilePath() == base + "_balance.ifcn", "Menu failed to restore locked layout");
    slack->setValue(5);
    require(apply->text() == "Show" && apply->isEnabled(), "Missing cached 5% result");
    apply->click();
    require(window.currentFilePath() == base + "_balance_5.ifcn" && stages == progressBeforeSwitch,
            "Restoring a cached budget reran the solver");
    handler->selectWaveGoal("balance", -1);
    handler->selectWaveGoal("balance", 101);
    handler->selectWaveGoal("area", 5);
    handler->selectWaveGoal("area", 0, "unknown");
    require(choices->isEnabled() && handler->waveAreaSlack() == 5 && error.isEmpty(),
            "Invalid allowance reached the backend");
    for (const QString mode : {"initial", "area", "initial"}) {
        goal->setCurrentIndex(goal->findData(mode));
        require(apply->isEnabled() && apply->text() == "Show", "Expected a saved layout");
        if (mode == "area") menu->actions().at(1)->trigger();
        else apply->click();
        require(error.isEmpty() && stages == progressBeforeSwitch &&
                window.currentFilePath() == base + "_" + mode + ".ifcn", "Saved layout was recomputed");
    }
    require(metric(table, "Current cells").toInt() == cells, "Initial layout was lost");
    // Explicit GPU cannot silently reuse CPU results when CUDA is unavailable.
    const auto cudaVisibility = qgetenv("CUDA_VISIBLE_DEVICES");
    qputenv("CUDA_VISIBLE_DEVICES", "-1");
    devices->actions().at(device->findData("gpu"))->trigger();
    menu->actions().at(1)->trigger();
    if (error.isEmpty()) loop.exec();
    if (cudaVisibility.isNull()) qunsetenv("CUDA_VISIBLE_DEVICES");
    else qputenv("CUDA_VISIBLE_DEVICES", cudaVisibility);
    require(!error.isEmpty() && window.currentFilePath() == path
            && !QFile::exists(base + "_area_gpu.ifcn") && !handler->hasWaveLayout("area", 0, "gpu"),
            "Unavailable GPU silently used the CPU");
    error.clear();
    devices->actions().at(device->findData("cpu"))->trigger();
    const auto backup = source + ".backup";
    require(QFile::rename(source, backup), "Cannot move input");
    menu->actions().at(1)->trigger();
    require(!error.isEmpty() && window.currentFilePath() == path && menu->actions()[0]->isChecked()
            && !menu->actions()[1]->isChecked(), "Changed source reopened stale layout or checked wrong goal");
    require(QFile::rename(backup, source), "Cannot restore input");
    error.clear();
    const auto cached = base + "_area.ifcn";
    require(QFile::remove(cached), "Cannot remove cached area layout");
    menu->actions().at(1)->trigger();
    require(!error.isEmpty() && window.currentFilePath() == path && contents(path) == fileData
            && !menu->actions()[1]->isChecked(), "Missing cache disturbed current design");
    error.clear();
    // Exercise the multi-million-cell display path without allocating such a layout.
    qputenv("IFCN_MAX_INTERACTIVE_MAPPING_CELLS", "1");
    qputenv("IFCN_MAX_INTERACTIVE_LAYOUT_AREA", "1");
    require(window.mapIfcnFile(path, false) && window.isGatePreview(), "Missing gate preview");
    require(choices->isHidden() && !primary->menu()->actions().contains(menu->menuAction()), "A separate file load retained old optimization controls");
    require(!window.exportCellLevelLayout(dir.filePath("empty.svg")), "Exported a preview as QCA cells");
    require(!window.toolBox->isEnabled(), "An overview must not accept cell edits");
    const auto *gates = window.findChild<QToolButton *>("previewGates");
    const auto *automatic = window.findChild<QToolButton *>("previewAuto");
    require(gates && automatic && gates->isChecked() && !automatic->isEnabled(),
            "Cell preview cannot be selected without interactive cells");
    const auto *mapping = window.findChild<GateLevelMapping *>();
    require(mapping && mapping->clockPeriodSize() == 4
            && mapping->coordPhaseMap.size() <= mapping->nodes.size() + mapping->routes.size() * 3,
            "A periodic gate preview must not expand all wire clocks");
    window.refreshLayoutInfoPanel();
    require(metric(table, "Current cells") == "Gate preview"
            && !window.scene->usesFastCells() && !window.scene->itemsBoundingRect().isEmpty(),
            "Empty or mislabeled gate preview");
    window.centerViewOnItems();
    window.view->viewport()->grab();
    qunsetenv("IFCN_MAX_INTERACTIVE_MAPPING_CELLS");
    qunsetenv("IFCN_MAX_INTERACTIVE_LAYOUT_AREA");
    require(window.mapIfcnFile(path, false) && !window.isGatePreview()
            && window.toolBox->isEnabled()
            && automatic->isEnabled() && automatic->isChecked()
            && metric(table, "Current cells").toInt() == cells, "Stale gate preview");

    // A failed rerun must never reopen a stale success report or overwrite its output.
    const int beforeFailure = finished;
    QFile bad(source);
    require(bad.open(QIODevice::WriteOnly | QIODevice::Truncate), "Cannot replace input");
    bad.write("invalid verilog");
    bad.close();
    handler->runLayout(source, options);
    if (error.isEmpty()) loop.exec();
    require(!error.isEmpty() && finished == beforeFailure && contents(path) == fileData
            && metric(table, "Current cells").toInt() == cells, "Failed run replaced the layout");
}
