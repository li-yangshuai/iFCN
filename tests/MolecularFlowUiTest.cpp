#include "ui/UiScale.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/molecular/Array32Editor.h"
#include "ui/molecular/MolecularCanvas.h"
#include "ui/molecular/ComparisonJob.h"
#include "ui/molecular/MolecularComparison.h"
#include "ui/molecular/MolecularEditor.h"
#include "ui/view/QCADView.h"
#include "ui/widgets/WaveformData.h"
#include "ui/widgets/waveformwindow.h"
#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLineEdit>
#include <QProgressDialog>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTableView>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QWheelEvent>
#include <QTabBar>
#include <QTabWidget>
#include <QSpinBox>

namespace
{
void check(bool ok, const char *why)
{
    if (!ok)
        qFatal("%s", why);
}

void waitForRun(MolecularEditor *doc, const std::function<void()> &operation, bool expect = true)
{
    QEventLoop loop;
    bool success = false, done = false;
    QObject::connect(doc, &MolecularEditor::calculationFinished, &loop, [&](bool result) {
        done = true;
        success = result;
        loop.quit();
    });
    QTimer::singleShot(85000, &loop, &QEventLoop::quit);
    operation();
    if (!done)
        loop.exec();
    check(done && success == expect, "Unexpected calculation outcome.");
    qApp->processEvents();
}

QStringList db17Files()
{
    const QDir base(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    return QDir(base.filePath("runs/molecular")).entryList({"DB17_*"}, QDir::Files | QDir::Hidden, QDir::Name);
}

void capture(QWidget *widget, const QString &file)
{
    const auto dir = qEnvironmentVariable("IFCN_MOLECULAR_SCREENSHOTS");
    if (!dir.isEmpty())
        widget->grab().save(dir + "/" + file + ".png");
}

void checkFabricExport(TabbedMainWindow &host, const QTemporaryDir &work)
{
    // Exercise the viewer and real save dialog without requiring a separate MolFCN checkout.
    QDir root(work.path());
    check(root.mkpath("fpga_fabric") && root.mkpath("artifacts/circuits/small"), "Missing test workspace.");
    QFile rtl(work.filePath("artifacts/circuits/small/c17.v"));
    check(rtl.open(QIODevice::WriteOnly), "Cannot create fabric test input.");
    rtl.close();
    QFile tool(work.filePath("fpga_fabric/interactive_view.py"));
    check(tool.open(QIODevice::WriteOnly) && tool.write(R"PY(
import json, sys
from pathlib import Path
out = Path(sys.argv[sys.argv.index('--out') + 1])
layout = dict(width=32, height=32, tiles=[[0, 0, 0]], templates=[['WIRE', 'A', 'B', []]])
out.write_text(json.dumps(dict(schema='ifcn-fabric-view/1', name='c17', layout=layout,
                               routes={}, verification=dict(frames=4, wrong_bits=0))))
)PY") > 0, "Cannot create fabric test backend.");
    tool.close();
    auto *doc = host.openMolecularTab();
    auto *action = doc->findChild<QAction *>("fabricRoutes");
    auto *button = doc->findChild<QToolButton *>("fabricRouteButton");
    check(action && action->isEnabled() && button && button->defaultAction() == action,
          "Configured 16-lane routing must remain the primary action.");
    action->trigger();
    auto *dialog = doc->findChild<QDialog *>("fabricRouteDialog");
    check(dialog && dialog->findChild<QComboBox *>("fabricCircuit")->count() == 1,
          "The route menu must show only installed examples.");
    QEventLoop loop;
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (dialog->property("routeStatus") == "ready" || dialog->property("routeStatus") == "error")
            loop.quit();
    });
    poll.start(10);
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    check(dialog->property("routeStatus") == "ready" &&
              !dialog->findChild<QToolButton *>("fabricSimulate")->isEnabled(),
          "A missing SCERPA probe must disable simulation only.");

    auto *png = dialog->findChild<QAction *>("fabricExport_png");
    check(png && png->isEnabled(), "Missing PNG export.");
    for (const QString &name : {QString("sample"), QString("sample.v2")}) {
        QFile target(work.filePath(name + ".png"));
        check(target.open(QIODevice::WriteOnly) && target.write("before") == 6, "Cannot create export fixture.");
        target.close();
        bool confirmed = false;
        QObject guard;
        QTimer::singleShot(0, &guard, [&] {
            auto *save = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            check(save && save->acceptMode() == QFileDialog::AcceptSave, "Missing export file picker.");
            save->setDirectory(work.path());
            save->findChild<QLineEdit *>("fileNameEdit")->setText(name);
            QTimer::singleShot(0, &guard, [&] {
                auto *question = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                check(question && question->text().contains(name + ".png"), "Wrong overwrite target.");
                confirmed = true;
                question->button(QMessageBox::No)->click();
            });
            static_cast<QDialog *>(save)->accept();
            if (save->isVisible())
                save->reject();
        });
        png->trigger();
        check(confirmed && target.open(QIODevice::ReadOnly) && target.readAll() == "before",
              "An omitted PNG suffix bypassed overwrite confirmation.");
    }
    dialog->close();
}

void checkModelPrompt(QDialog *dialog, QPushButton *run, const QTemporaryDir &work)
{
    auto &prefs = UiScale::settings();
    const auto key = QStringLiteral("molecular/scerpa");
    const auto original = prefs.value(key);
    prefs.setValue(key, work.path()); // An existing folder with no DB17 tables.
    const QDir root(qEnvironmentVariable("IFCN_SCERPA_ROOT"));
    auto choose = [&](bool accept) {
        bool opened = false;
        QTimer::singleShot(0, dialog, [&] {
            auto *setup = QApplication::activeModalWidget();
            check(setup && setup->objectName() == "molecularModels", "Run did not prompt for DB17.");
            opened = true;
            auto *path = setup->findChild<QLineEdit *>("scerpaFolder");
            auto *buttons = setup->findChild<QDialogButtonBox *>();
            check(path && buttons, "Missing model setup controls.");
            auto *ok = buttons->button(QDialogButtonBox::Ok);
            check(ok && !ok->isEnabled(), "An arbitrary folder must not pass DB17 validation.");
            path->clear();
            check(!ok->isEnabled(), "An empty DB17 folder must not start a solve.");
            if (!accept) {
                capture(setup, "mol-models");
                buttons->button(QDialogButtonBox::Cancel)->click();
                return;
            }
            path->setText(root.filePath("Database/17.ideal_zwitterionic"));
            check(ok->isEnabled(), "DB17 folder rejected.");
            path->setText(root.filePath("Database"));
            check(ok->isEnabled(), "SCERPA Database folder rejected.");
            ok->click();
        });
        run->click();
        check(opened, "Model setup was skipped.");
    };
    choose(false);
    check(prefs.value(key) == work.path() && dialog->property("jobState") == "idle" && run->isEnabled(),
          "Canceling model setup saved a bad path or started a job.");
    if (!qEnvironmentVariableIsEmpty("IFCN_SCERPA_ROOT") && root.exists("Database/17.ideal_zwitterionic")) {
        // Verify submission without requiring a Python installation or performing a live solve.
        const auto python = qgetenv("IFCN_MOLECULAR_PYTHON");
        const auto results = qgetenv("IFCN_FFT_RESULTS");
        qputenv("IFCN_MOLECULAR_PYTHON", work.filePath("missing-python").toUtf8());
        qputenv("IFCN_FFT_RESULTS", work.path().toUtf8());
        choose(true);
        if (!python.isNull()) qputenv("IFCN_MOLECULAR_PYTHON", python);
        else qunsetenv("IFCN_MOLECULAR_PYTHON");
        if (results.isNull()) qunsetenv("IFCN_FFT_RESULTS");
        else qputenv("IFCN_FFT_RESULTS", results);
        check(QDir(prefs.value(key).toString()) == root, "Database folder was not normalized to the SCERPA root.");
        const auto jobs = QDir(work.filePath("scerpa")).entryList({"and2_*"}, QDir::Dirs);
        check(jobs.size() == 1 && QFileInfo::exists(work.filePath("scerpa/" + jobs.first() + "/layout.qll")),
              "Saving DB17 must submit the selected comparison once without another click.");
        // FailedToStart is asynchronous. Closing a running dialog sends it to the tray.
        QEventLoop wait;
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, &wait, [&] {
            if (dialog->property("jobState") != "running") wait.quit();
        });
        QTimer::singleShot(5000, &wait, &QEventLoop::quit);
        poll.start(10);
        if (dialog->property("jobState") == "running") wait.exec();
        auto *status = dialog->findChild<QLabel *>("comparisonStatus");
        check(dialog->property("jobState") == "failed" && run->isEnabled() && status &&
                  status->text().contains("IFCN_MOLECULAR_PYTHON"),
              "Failed PULSE startup must explain the interpreter override and allow retry.");
    }
    if (original.isValid()) prefs.setValue(key, original);
    else prefs.remove(key);
}

void checkAdaptiveOptions(MolecularEditor *doc, const QTemporaryDir &work)
{
    auto *action = doc->findChild<QAction *>("molecularAdaptiveSimulation");
    check(action && action->isEnabled() && !doc->findChild<QAction *>("molecularFftComparison"),
          "PULSE and SCERPA comparison should share one action.");
    action->trigger();
    qApp->processEvents();
    auto *dialog = doc->findChild<QDialog *>("db17Comparison");
    check(dialog && dialog->isVisible(), "PULSE dialog unavailable.");
    auto *mode = dialog->findChild<QComboBox *>("comparisonMode");
    auto *source = dialog->findChild<QComboBox *>("comparisonCase");
    auto *device = dialog->findChild<QComboBox *>("comparisonDevice");
    auto *cache = dialog->findChild<QCheckBox *>("useSavedFull");
    auto *run = dialog->findChild<QPushButton *>("runComparison");
    check(mode && source && device && cache && run && !dialog->findChild<QCheckBox *>("adaptiveOnly"),
          "Simulation options should use one mode selector.");
    const bool zh = UiScale::language() == "zh_CN";
    const auto runText = zh ? "运行仿真" : "Run simulation";
    check(mode->currentData() == "pulse" && mode->currentText() == (zh ? "仅运行 PULSE" : "PULSE only") &&
              source->currentData() == "current" && !cache->isVisible() && run->text() == runText,
          "PULSE must open on the current design without extra comparisons.");
    check(mode->findData("scerpa") == 1 && mode->findData("internal") >= 0 && mode->findData("runtime") >= 0,
          "Comparison and diagnostic modes must remain available.");
#if defined(Q_OS_LINUX) || defined(Q_OS_WIN)
    check(device->isVisible() && device->isEnabled() && device->currentData() == "auto" &&
              device->findData("cpu") >= 0 && device->findData("gpu") >= 0 &&
              device->toolTip().contains("CUDA") && device->toolTip().contains("CPU"),
          "Missing Auto, CPU or GPU selector.");
    device->setCurrentIndex(device->findData("gpu"));
#else
    check(!device->isVisible() && device->count() == 1 && device->currentData() == "cpu",
          "Only CPU is supported on this platform.");
#endif
    const auto selected = device->currentData();
    source->setCurrentIndex(source->findData("adder8"));
    check(source->currentData() == "adder8" && mode->currentData() == "pulse" &&
              !cache->isVisible() && device->currentData() == selected,
          "Selecting a preset discarded the device choice or enabled other solves.");
    mode->setCurrentIndex(mode->findData("internal"));
    const bool cached = !qEnvironmentVariableIsEmpty("IFCN_PULSE_CACHE");
    check(source->currentData() == "adder8" && cache->isVisible() == cached && cache->isChecked() == cached,
          "Only offer saved FFT when a cache has been configured.");
    device->setCurrentIndex(device->findData("cpu"));
    source->setCurrentIndex(source->findData("and2"));
    for (const auto *key : {"pulse", "scerpa", "pulse", "scerpa"}) {
        mode->setCurrentIndex(mode->findData(key));
        check(mode->currentText().contains("PULSE") && dialog->windowTitle().contains("PULSE") &&
                  source->currentData() == "and2" && device->currentData() == "cpu" &&
                  !cache->isVisible() && run->isVisible() && run->text() == runText,
              "Switching modes changed the preset, device or shared run button.");
    }
    auto *rerun = dialog->findChild<QCheckBox *>("rerunScerpa");
#ifdef Q_OS_LINUX
    check(rerun && rerun->isVisible() && !rerun->isChecked(), "Live SCERPA should be opt-in on Linux.");
#else
    check(rerun && !rerun->isVisible() && !rerun->isChecked(), "Live SCERPA requires Linux.");
#endif
    checkModelPrompt(dialog, run, work);
    check(mode->currentData() == "scerpa" && source->currentData() == "and2",
          "Model setup discarded the selected comparison.");
    dialog->close();
    qApp->sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void checkAdaptiveReplay(MolecularEditor *doc, const QTemporaryDir &work)
{
    const auto layout = mol::writeQll(doc->layoutData());
    const auto digest = QCryptographicHash::hash(layout, QCryptographicHash::Sha256).toHex();
    QJsonObject report{{"case", "current"}, {"model", "DB17"}, {"steps_per_cycle", 28}, {"steps", 2},
                       {"layout_xml", QString::fromUtf8(layout)}, {"qll_sha256", QString::fromLatin1(digest)},
                       {"outputs", QJsonArray{"Y"}}, {"words", QJsonArray{"11"}}, {"holds", QJsonArray{2}},
                       {"expected", QJsonArray{"1"}}};
    QJsonObject method{{"id", "adaptive"}, {"device", "gpu"}, {"seconds", 0.25},
                       {"probes", QJsonArray{QJsonArray{0.,0.}, QJsonArray{1.,1.}}}};
    auto replay = [&](const QString &expectedAlgorithm = {}) {
        report["methods"] = QJsonArray{method};
        QFile file(work.filePath("comparison.json"));
        const auto json = QJsonDocument(report).toJson();
        check(file.open(QIODevice::WriteOnly) && file.write(json)==json.size(), "Cannot save test report.");
        file.close();
        showMolecularComparison(doc, file.fileName());
        qApp->processEvents();
        auto *dialog = doc->findChild<QDialog *>("db17Comparison");
        check(dialog && dialog->property("jobState").toString()=="complete", "Cannot replay timing report.");
        auto *times = dialog->findChild<QLabel *>("comparisonStageTimes");
        auto checkSolverName = [dialog] {
            auto *mode = dialog->findChild<QComboBox *>("comparisonMode");
            const auto title = UiScale::language() == "zh_CN" ? "PULSE 与 SCERPA 4 对比" : "PULSE vs. SCERPA 4";
            check(mode && mode->currentData() == "pulse", "Replaying a standalone result changed the mode.");
            check(mode->itemText(mode->findData("scerpa")) == title,
                  "SCERPA comparison must name PULSE in the selected language.");
            auto *metrics = dialog->findChild<QTableWidget *>("comparisonMetrics");
            auto *holds = dialog->findChild<QTableWidget *>("comparisonHolds");
            check(metrics && metrics->item(0, 0) && metrics->item(0, 0)->text() == "PULSE" &&
                      holds && holds->horizontalHeaderItem(3) && holds->horizontalHeaderItem(3)->text() == "PULSE",
                  "Stored adaptive reports must show PULSE in the metrics and hold samples.");
        };
        checkSolverName();
        const bool withModel = method.contains("model_device");
        check(times && times->isVisible()==withModel, "Unexpected timings for legacy report.");
        const auto text = times->text().simplified();
        if (withModel)
            check(text.contains("CPU 0.125 s") && text.contains(method["device"].toString().toUpper()+" 0.25 s"),
                  "Incorrect modeling or solve time.");
        check(expectedAlgorithm.isEmpty() ? !text.contains("CUDA") && !text.contains("FMA")
                                          : text.endsWith(expectedAlgorithm),
              "The displayed GPU algorithm must match the recorded solve.");
        auto *status = dialog->findChild<QLabel *>("comparisonStatus");
        const auto reason = method.value("device_reason").toString();
        check(status && status->isVisible() && status->text().contains(method["device"].toString().toUpper()) &&
                  status->toolTip() == reason && (reason.isEmpty() || status->text().contains("GPU")),
              "The result must show the actual device and explain fallback to CPU.");
        auto *device = dialog->findChild<QComboBox *>("comparisonDevice");
        check(device && device->currentIndex() == 0, "Replaying a result changed the next run's device.");
        auto *valid = dialog->findChild<QPushButton *>("validOutputs");
        if (report["steps"].toInt() == 2) {
            check(!valid || !valid->isVisible() || !valid->isEnabled(),
                  "A two-step report has no output window to crop.");
        } else {
            auto *full = dialog->findChild<QPushButton *>("fullTrace");
            auto *step = dialog->findChild<QSpinBox *>("comparisonStep");
            auto *lane = dialog->findChild<QComboBox *>("comparisonRow");
            check(step && lane, "Missing probe selectors");
            check(full && valid && full->isVisible() && valid->isVisible() &&
                      full->isEnabled() && valid->isEnabled() && !full->isChecked() && valid->isChecked(),
                  "PULSE should open on the valid output cycles.");
            auto checkTraceLabels = [=] {
                const bool zh = UiScale::language() == "zh_CN";
                check(full->text() == (zh ? "完整波形" : "Full Trace") &&
                          valid->text() == (zh ? "有效输出" : "Valid Outputs"),
                      "Waveform controls are in the wrong language.");
            };
            checkTraceLabels();
            step->setValue(1);
            check(full->isChecked() && !valid->isChecked() && step->value() == 1,
                  "Moving into the startup cycles must reveal the full trace.");
            valid->click();
            check(valid->isChecked() && !full->isChecked() && step->value() == 344,
                  "Returning from startup must select the first one-based hold step.");
            step->setValue(375); // Inside a valid cycle, between hold samples.
            lane->setCurrentIndex(1);
            check(lane->currentIndex() == 1 && valid->isChecked() && !full->isChecked() && step->value() == 375,
                  "Changing the probe row discarded the selected output window or cursor.");
            full->click();
            check(full->isChecked() && !valid->isChecked() && step->value() == 375,
                  "Expanding the trace moved an in-range cursor.");
            valid->click();
            check(valid->isChecked() && !full->isChecked() && step->value() == 375,
                  "An in-range cursor must not snap to a hold step.");
            full->click();
            lane->setCurrentIndex(0);
            check(full->isChecked() && !valid->isChecked() && step->value() == 375,
                  "Changing the probe row restored the default window over a manual selection.");
            lane->setCurrentIndex(1);
            const auto selected = device->currentData();
            const auto language = UiScale::language();
            const bool toChinese = language == "en";
            check(file.remove(), "Cannot remove temporary report before language switch");
            dialog->activateWindow();
            qApp->processEvents();
            QTimer::singleShot(0, dialog, [=] {
                auto *prefs = QApplication::activeModalWidget();
                check(prefs && prefs->objectName() == "preferencesDialog", "Missing FFT preferences");
                auto *choice = prefs->findChild<QComboBox *>("interfaceLanguage");
                choice->setCurrentIndex(choice->findData(toChinese ? "zh_CN" : "en"));
                prefs->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            });
            QKeyEvent key(QEvent::KeyPress, Qt::Key_Comma, Qt::ControlModifier);
            QApplication::sendEvent(dialog, &key);
            qApp->processEvents();
            checkSolverName();
            checkTraceLabels();
            check(times->text().contains(toChinese ? "建模" : "Model") && times->text().contains(expectedAlgorithm),
                  "FFT timings not refreshed in place");
            check(full->isChecked() && !valid->isChecked() && step->value() == 375 &&
                  lane->currentIndex() == 1 && selected == device->currentData() &&
                  dialog->property("jobState") == "complete", "Changing language reset the FFT result");
            UiScale::setLanguage(language);
            checkTraceLabels();
            check(times->text().simplified() == text, "Timing labels failed to round-trip");
        }
        dialog->close();
        qApp->sendPostedEvents(nullptr, QEvent::DeferredDelete);
    };
    replay();
    method["model_device"] = "cpu";
    method["model_seconds"] = 0.125;
    replay();
    method["gpu_solver"] = "cuda_fma";
    replay("CUDA + FP64 FMA");
    method["gpu_solver"] = "unknown";
    replay();
    method["gpu_solver"] = "cuda_graph_fma";
    method["device"] = "cpu";
    replay();
    method["device_reason"] = "CUDA driver unavailable";
    replay();
    method.remove("device_reason");

    // Twelve startup cycles followed by three output cycles, sampled at step 8 of each.
    report["steps"] = 420;
    report["latency"] = 12;
    report["hold_step"] = 8;
    report["holds"] = QJsonArray{344, 372, 400};
    report["words"] = QJsonArray{"00", "11", "01"};
    report["expected"] = QJsonArray{"0", "1", "0"};
    QJsonArray probes;
    for (int i = 0; i < 420; ++i) {
        const double voltage = i / 28 == 13 ? 0.45 : -0.45;
        probes.append(QJsonArray{voltage, voltage});
    }
    method["probes"] = probes;
    method["device"] = "gpu";
    replay("CUDA Graph + FP64 FMA");
}

void routeDialog(MolecularEditor *doc, const QTemporaryDir &work, bool run)
{
    auto *action = doc->findChild<QAction *>("molecularPlacement");
    check(action && action->isEnabled(), "Missing molecular placement action.");
    QFile source(work.filePath("source file.v"));
    check(source.open(QIODevice::WriteOnly) &&
              source.write("module wire1(input a, output y); assign y=a; endmodule") > 0,
          "Cannot prepare Verilog source.");
    source.close();
    const auto sv = work.filePath("source file.sv");
    check(source.copy(sv), "Cannot prepare SystemVerilog source.");
    bool inspected = false;
    QTimer::singleShot(30, doc, [&] {
        auto *dlg = qobject_cast<QDialog *>(qApp->activeModalWidget());
        check(dlg && dlg->objectName() == "molecularRouteSetup", "Missing placement dialog.");
        auto *circuit = dlg->findChild<QComboBox *>("routeCircuit");
        auto *path = dlg->findChild<QLineEdit *>("routeSource");
        auto *seconds = dlg->findChild<QSpinBox *>("routeSeconds");
        auto *buttons = dlg->findChild<QDialogButtonBox *>();
        check(circuit && path && seconds && buttons, "Missing placement controls.");
        auto *browse = dlg->findChild<QPushButton *>("routeBrowse");
        auto *start = buttons->button(QDialogButtonBox::Ok);
        auto *cancel = buttons->button(QDialogButtonBox::Cancel);
        check(start && cancel, "Missing placement actions.");
        for (auto *edit : dlg->findChildren<QLineEdit *>())
            check(edit == path || seconds->isAncestorOf(edit), "Unexpected interpreter field.");
        check(circuit->currentIndex() == 0 && browse && browse->isEnabled() &&
                  path->isEnabled() && path->text().isEmpty() &&
                  !start->isEnabled(),
              "Placement must start with an empty Verilog source.");
        path->setText(work.filePath("missing.v"));
        check(!start->isEnabled(), "Accepted missing source.");
        path->setText(source.fileName());
        check(start->isEnabled(), "Rejected existing .v source.");
        path->setText(work.filePath("device 1.molfcn"));
        check(!start->isEnabled(), "Accepted a project as Verilog.");
        path->setText(sv);
        check(start->isEnabled(), "Rejected existing .sv source.");
        path->clear();
        check(!start->isEnabled(), "Clearing the path left placement enabled.");
        circuit->setCurrentIndex(1);
        check(circuit->currentData().toString() == "and3" && !path->isEnabled() &&
                  !browse->isEnabled() && start->isEnabled(),
              "Built-in AND3 must be runnable without a source file.");
        seconds->setValue(4);
        capture(dlg, "mol-route-setup");
        inspected = true;
        (run ? start : cancel)->click();
    });
    action->trigger();
    check(inspected, "The placement action did not open its setup dialog.");
}

void click(QWidget *widget, QPoint pos)
{
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent mouse(type, pos, Qt::LeftButton,
                          type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        qApp->sendEvent(widget, &mouse);
    }
}

void trigger(MolecularEditor *doc, QKeySequence key)
{
    for (auto *a : doc->findChildren<QAction *>())
        if (a->shortcuts().contains(key) && a->isEnabled()) {
            a->trigger();
            return;
        }
    qFatal("Missing document shortcut.");
}

void applySettings(QDialog *dialog)
{
    auto *buttons = dialog->findChild<QDialogButtonBox *>();
    for (auto *button : buttons->buttons())
        if (buttons->buttonRole(button) == QDialogButtonBox::ActionRole) {
            button->click();
            return;
        }
    qFatal("No Apply Only action.");
}

void checkCellEditing(const QTemporaryDir &work)
{
    TabbedMainWindow host;
    host.resize(1366, 768);
    host.show();
    auto *doc = host.openMolecularTab();
    auto *canvas = doc->findChild<MolecularCanvas *>();
    auto *tabs = doc->findChild<QTabWidget *>("molecularLibraryTabs");
    auto *tools = doc->findChild<QListWidget *>("molecularCells");
    auto *side = doc->findChild<QComboBox *>("molecularCellSide");
    check(canvas && tabs && tabs->count() == 2 && tools && tools->count() == 8 && side,
          "Missing cell tools or SIM(7) library.");
    auto *cellsPage = tabs->widget(0), *tilesPage = tabs->widget(1);
    auto *modules = tilesPage->findChild<QListWidget *>("molecularLibrary");
    auto *direction = tilesPage->findChild<QComboBox *>("molecularOrientation");
    check(cellsPage->isAncestorOf(tools) && modules && direction &&
              tabs->currentWidget() == tilesPage && !canvas->cellMode(),
          "Cells must be on the left and Tiles on the right, with SIM(7) selected by default.");
    qApp->processEvents();
    const int scale = UiScale::workspacePercent(doc->size());
    const int original = modules->font().pixelSize();
    const int cellSize = tools->font().pixelSize();
    const int canvasSize = canvas->font().pixelSize();
    check(UiScale::libraryFontSize() == 10 && original == UiScale::libraryFont(scale).pixelSize(),
          "Unexpected default MolFCN module font.");
    UiScale::setAppearance(UiScale::theme(), UiScale::percent(), 16);
    qApp->processEvents();
    const int larger = UiScale::libraryFont(scale).pixelSize();
    check(larger > original && modules->font().pixelSize() == larger && direction->font().pixelSize() == larger &&
              direction->view()->font().pixelSize() == larger && tools->font().pixelSize() == cellSize &&
              canvas->font().pixelSize() == canvasSize, "MolFCN font change must affect only the Tiles palette.");
    UiScale::setAppearance(UiScale::theme(), UiScale::percent(), 10);
    tabs->setCurrentWidget(cellsPage);
    qApp->processEvents();
    const int pixels = UiScale::uiFont(UiScale::workspacePercent(doc->size())).pixelSize();
    check(canvas->font().pixelSize() == pixels && tools->font().pixelSize() == qMax(11, pixels - 2) &&
              side->view()->font().pixelSize() == tools->font().pixelSize() &&
              doc->findChild<QLabel *>("molecularStatus")->font().pixelSize() == qMax(12, pixels - 1) &&
              tabs->tabBar()->font().pixelSize() == tools->font().pixelSize(),
          "The sidebar should use the smaller workspace font without shrinking the canvas.");
    auto choose = [&](int row) {
        auto *item = tools->item(row);
        tools->scrollToItem(item);
        click(tools->viewport(), tools->visualItemRect(item).center());
        check(tools->currentRow() == row, "Cell tool selection failed.");
    };
    auto selectMode = [&] {
        QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        qApp->sendEvent(canvas, &esc);
    };
    const auto &d = doc->layoutData();
    const auto start = canvas->rect().center() + QPoint(7, 7);
    auto cancelBrush = [&](QWidget *focus) {
        focus->setFocus();
        qApp->processEvents();
        QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        qApp->sendEvent(focus, &esc);
        click(canvas, start);
        check(d.sites.isEmpty(), "Escape in the sidebar left a placement tool active.");
    };
    choose(1);
    cancelBrush(tools);
    choose(6);
    cancelBrush(side);
    tabs->setCurrentWidget(tilesPage);
    qApp->processEvents();
    cancelBrush(modules);
    tabs->setCurrentWidget(cellsPage);
    qApp->processEvents();
    // An empty design can be panned before placing its first site.
    const auto offset = start + QPoint(84, 0);
    QMouseEvent panPress(QEvent::MouseButtonPress, start, Qt::MiddleButton, Qt::MiddleButton, Qt::NoModifier);
    QMouseEvent panMove(QEvent::MouseMove, offset, Qt::NoButton, Qt::MiddleButton, Qt::NoModifier);
    QMouseEvent panRelease(QEvent::MouseButtonRelease, offset, Qt::MiddleButton, Qt::NoButton, Qt::NoModifier);
    for (auto *event : {&panPress, &panMove, &panRelease})
        qApp->sendEvent(canvas, event);
    choose(0);
    click(canvas, start);
    check(d.tiles.isEmpty() && d.sites.size() == 1 && d.sites.first().role == mol::Role::Active &&
              d.sites.first().phase == 0, "A click must place one active site.");
    const auto pos = d.sites.first().pos;
    trigger(doc, QKeySequence::Undo);
    trigger(doc, QKeySequence::Redo);
    selectMode();
    click(canvas, start);
    check(canvas->selected() == 0 && d.sites.first().pos == pos,
          "Undoing the first site changed the viewport or redid it at another position.");
    choose(2);
    click(canvas, start);
    check(d.sites.size() == 1 && d.sites.first().phase == 2, "Rephasing duplicated a site.");
    selectMode();
    const auto end = start + QPoint(28, 14);
    QMouseEvent press(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent drag(QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    for (auto *event : {&press, &drag, &release})
        qApp->sendEvent(canvas, event);
    check(d.sites.size() == 1 && d.sites.first().pos == pos + QPoint(2, 1), "Drag snapped to tile pitch.");
    click(canvas, end);
    trigger(doc, QKeySequence::Delete);
    check(d.sites.isEmpty(), "Selected site was not deleted.");
    trigger(doc, QKeySequence::Undo);
    check(d.sites.size() == 1 && d.sites.first().phase == 2 && d.sites.first().pos == pos + QPoint(2, 1),
          "Undo lost the position or phase.");
    trigger(doc, QKeySequence::Redo);
    check(d.sites.isEmpty(), "Redo did not delete the site.");
    choose(4);
    doc->placeCell({1, 1});
    choose(5);
    doc->placeCell({1, 1});
    check(d.sites.size() == 1 && d.sites.first().role == mol::Role::Constant &&
              d.sites.first().name == "C1", "Changing C0 to C1 duplicated the driver.");
    selectMode();
    canvas->select(0);
    trigger(doc, QKeySequence::Delete);

    // Build a two-lane wire shorter than a SIM(7) template. Its latency must be explicit.
    for (int phase = 0; phase < 4; ++phase) {
        choose(phase);
        for (int row : {4, 5})
            for (int x : {1, 2})
                doc->placeCell({phase * 2 + x, row});
    }
    choose(6);
    side->setCurrentIndex(side->findData("W"));
    doc->placeCell({1, 3}); // Its second lane would overwrite a wire site.
    check(d.sites.size() == 16 && doc->settings().inputs.isEmpty(), "Partially overlapping pad accepted.");
    doc->placeCell({0, 4});
    choose(7);
    side->setCurrentIndex(side->findData("E"));
    doc->placeCell({9, 4});
    const auto report = mol::check(d);
    check(d.tiles.isEmpty() && d.sites.size() == 20 && report.errors.isEmpty() &&
              report.inputs.size() == 1 && report.outputs.size() == 1 && doc->settings().latency.isEmpty() &&
              doc->settings().words == QStringList({"0", "1"}), "Invalid hand-drawn wire or paired pins.");
    const auto xml = mol::writeQll(d);
    selectMode();
    doc->placeCell({10, 6}, canvas->siteAt({9, 5}));
    check(canvas->siteAt({10, 5}) >= 0 && canvas->siteAt({10, 6}) >= 0 &&
              canvas->siteAt({9, 4}) < 0 && canvas->siteAt({9, 5}) < 0,
          "Moving the second pin did not move its partner.");
    trigger(doc, QKeySequence::Undo);
    canvas->select(canvas->siteAt({9, 5}));
    trigger(doc, QKeySequence::Delete);
    check(d.sites.size() == 18 && mol::check(d).outputs.isEmpty(), "Deleting a pin left a single lane.");
    trigger(doc, QKeySequence::Undo);
    check(mol::writeQll(d) == xml, "Undo did not restore the pin pair.");
    // A missing delay is fixable in the editor, even when DB17 is not configured.
    showMolecularComparison(doc);
    auto *pulse = doc->findChild<QDialog *>("db17Comparison");
    auto *run = pulse ? pulse->findChild<QPushButton *>("runComparison") : nullptr;
    auto *status = pulse ? pulse->findChild<QLabel *>("comparisonStatus") : nullptr;
    check(run && status, "Missing PULSE controls for a hand-drawn wire.");
    run->click();
    check(pulse->property("jobState") == "failed" && status->text().contains("F5") && run->isEnabled(),
          "A missing wire delay must explain how to set it before requesting DB17.");
    pulse->close();
    qApp->sendPostedEvents(nullptr, QEvent::DeferredDelete);
    // An omitted output delay must not close the dialog and discard the other fields.
    auto *setup = doc->findChild<QAction *>("molecularSimulation");
    QTimer::singleShot(0, doc, [] {
        auto *dialog = qobject_cast<QDialog *>(qApp->activeModalWidget());
        check(dialog && dialog->objectName() == "molecularSetup", "Missing raw simulation settings.");
        auto *table = dialog->findChild<QTableWidget *>();
        auto *delay = table ? qobject_cast<QSpinBox *>(table->cellWidget(0, 1)) : nullptr;
        auto *vectors = dialog->findChild<QTableView *>("molecularVectors");
        auto *load = dialog->findChild<QSpinBox *>("molecularLoad");
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        auto *run = buttons->button(QDialogButtonBox::Ok);
        check(delay && vectors && load && run && !run->isEnabled(), "Missing delay must block simulation.");
        load->setValue(23);
        emit vectors->clicked(vectors->model()->index(0, 2));
        applySettings(dialog);
        check(dialog->isVisible(), "Apply Only discarded edits with a missing delay.");
        delay->setValue(0);
        check(run->isEnabled(), "A zero-cycle delay is valid.");
        delay->setValue(-1);
        check(!run->isEnabled(), "Clearing a manual delay must block simulation again.");
        delay->setValue(1);
        applySettings(dialog);
    });
    setup->trigger();
    check(doc->settings().load == 23 && doc->settings().words == QStringList({"1", "1"}) &&
              doc->settings().latency.value(report.outputs.first()) == 1,
          "Completing the missing delay lost the edits to the vectors or output load.");
    trigger(doc, QKeySequence::Undo);
    check(doc->settings().latency.isEmpty() && doc->settings().words == QStringList({"0", "1"}),
          "Undo did not revert the simulation settings as one edit.");
    QTimer::singleShot(0, doc, [&] {
        auto *dialog = qobject_cast<QDialog *>(qApp->activeModalWidget());
        check(dialog && dialog->objectName() == "molecularSetup", "Missing raw simulation settings.");
        auto *table = dialog->findChild<QTableWidget *>();
        auto *delay = table ? qobject_cast<QSpinBox *>(table->cellWidget(0, 1)) : nullptr;
        check(delay && delay->value() < 0, "Missing manual output delay.");
        delay->setValue(1);
        applySettings(dialog);
    });
    setup->trigger();
    const auto file = work.filePath("manual-wire.molfcn");
    check(doc->settings().latency.value(report.outputs.first()) == 1 && doc->saveAs(file) && doc->load(file) &&
              d.tiles.isEmpty() && mol::writeQll(d) == xml &&
              doc->settings().latency.value(report.outputs.first()) == 1,
          "The custom wire changed on save or lost its manual output delay.");
    auto *ports = doc->findChild<QTableWidget *>("molecularPorts");
    check(ports && ports->rowCount() == 2, "Custom wire port table missing.");
    QTimer::singleShot(0, doc, [] {
        auto *dialog = qobject_cast<QInputDialog *>(qApp->activeModalWidget());
        check(dialog, "Missing port rename dialog.");
        dialog->setTextValue("result");
        dialog->accept();
    });
    emit ports->cellDoubleClicked(1, 0);
    check(mol::check(d).outputs == QStringList{"result"} && doc->settings().latency.size() == 1 &&
              doc->settings().latency.value("result") == 1,
          "Renaming a paired output lost its manual delay.");
    trigger(doc, QKeySequence::Undo);
    check(mol::writeQll(d) == xml && doc->settings().latency.value(report.outputs.first()) == 1,
          "Undo did not restore both output lanes and their manual delay.");
    canvas->fit();
    canvas->zoom(1.6);
    qApp->processEvents();
    capture(&host, "mol-custom-wire");
    if (const auto out = qEnvironmentVariable("IFCN_MOLECULAR_SCREENSHOTS"); !out.isEmpty())
        check(doc->saveAs(out + "/manual-wire.molfcn"), "Failed to export the hand-drawn example.");
    if (!qEnvironmentVariableIsEmpty("IFCN_SCERPA_ROOT")) {
        waitForRun(doc, [&] { doc->runSimulation(); });
        WaveformData data;
        check(data.load(doc->lastResult()) && data.molecular && data.samples == 84 && data.traces.size() == 4 &&
                  data.traces[1].values.at(35) == -1 && data.traces[1].values.at(63) == 1,
              "The custom DB17 wire did not transmit both bits.");
        auto *lastWave = doc->findChild<QAction *>("molecularLastWave");
        check(lastWave && lastWave->isEnabled() && doc->sampleSummary().samples == 2,
              "Completed simulation did not publish its waveform.");
        const auto previous = doc->lastResult();
        const auto files = db17Files();
        check(files.contains(QFileInfo(previous).fileName()), "Missing committed DB17 result.");
        for (auto *w : qApp->topLevelWidgets())
            if (qobject_cast<WaveformWindow *>(w))
                w->close();
        // Replacing the document before the worker's queued callback must
        // invalidate both the previous and the in-flight waveform.
        waitForRun(doc, [&] {
            doc->runSimulation();
            check(doc->load(":/molecular/sim7/AND/0_AND_dw.qll"), "Cannot replace the simulated layout.");
        }, false);
        check(doc->lastResult().isEmpty() && !lastWave->isEnabled() && !doc->sampleSummary().samples,
              "A stale DB17 waveform was attached to the next layout.");
        check(db17Files() == files && data.load(previous),
              "Discarding a stale DB17 run leaked a file or damaged the previous result.");
    }

    // Alter an internal site of a tile without changing its neighbors or cloning the template.
    tabs->setCurrentWidget(tilesPage);
    check(doc->load(":/molecular/sim7/AND/0_AND_dw.qll"), "Missing AND fixture.");
    tabs->setCurrentWidget(cellsPage);
    choose(2);
    auto *gateView = doc->findChild<QToolButton *>("previewGates");
    gateView->click();
    canvas->fit();
    const auto gateImage = canvas->grab().toImage();
    QMouseEvent hover(QEvent::MouseMove, canvas->rect().center(), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(canvas, &hover);
    const auto brushImage = canvas->grab().toImage();
    doc->findChild<QToolButton *>("previewCells")->click();
    check(brushImage != gateImage && brushImage == canvas->grab().toImage(),
          "A gate is hiding cells under the active brush.");
    gateView->click();
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(canvas, &leave);
    check(gateImage == canvas->grab().toImage(), "Gate preview did not return after the brush left.");
    doc->findChild<QToolButton *>("previewAuto")->click();
    tabs->setCurrentWidget(tilesPage);
    doc->place("inv_horizontal_dx", {10, 0});
    doc->place("0_T_dxdw", {20, 0});
    const auto before = mol::writeQll(d);
    const auto count = d.sites.size();
    check(d.tiles.size() == 3 && doc->settings().latency.size() == 2, "Bad tile chain.");
    tabs->setCurrentWidget(cellsPage);
    qApp->processEvents();
    choose(2);
    doc->placeCell({3, 3});
    check(d.tiles.isEmpty() && d.sites.size() == count && doc->settings().latency.isEmpty() &&
              mol::writeQll(d) != before, "Modified template retained its automatic timing.");
    const auto changed = mol::writeQll(d);
    tabs->setCurrentWidget(tilesPage);
    doc->place("bus_horizontal_dx", {40, 0});
    check(d.sites.size() > count, "Cannot append a tile to custom geometry.");
    trigger(doc, QKeySequence::Undo);
    check(mol::writeQll(d) == changed, "Tile insertion or undo lost the manual site edit.");
    tabs->setCurrentWidget(cellsPage);
    choose(1);
    doc->placeCell({3, 3});
    check(d.tiles.size() == 3 && mol::writeQll(d) == before && doc->settings().latency.size() == 2,
          "Restoring the original site did not restore template recognition.");
    selectMode();
    canvas->select(canvas->siteAt({3, 3}));
    canvas->fit();
    qApp->processEvents();
    capture(&host, "mol-single-cells");

    // Incomplete user geometry must survive both file formats. Only bare
    // library resources may acquire automatic terminals when opened.
    check(doc->load(":/molecular/sim7/AND/0_AND_dw.qll"), "Missing AND fixture.");
    tabs->setCurrentWidget(cellsPage);
    const auto assembled = d.sites;
    for (const auto &site : assembled) {
        if (site.role != mol::Role::Input && site.role != mol::Role::Output)
            continue;
        const auto index = canvas->siteAt(site.pos);
        if (index >= 0) {
            canvas->select(index);
            trigger(doc, QKeySequence::Delete);
        }
    }
    check(d.tiles.isEmpty() && d.sites.size() == assembled.size() - 6 && doc->settings().words.isEmpty(),
          "Removing all pads should leave only the bare AND geometry.");
    const auto draft = mol::writeQll(d);
    const auto project = work.filePath("unwired.molfcn");
    QFile qll(work.filePath("unwired.qll"));
    check(doc->saveAs(project) && qll.open(QIODevice::WriteOnly) && qll.write(draft) == draft.size(),
          "Cannot save an unwired draft.");
    qll.close();
    for (const auto &path : {project, qll.fileName()}) {
        tabs->setCurrentWidget(tilesPage);
        check(doc->load(path) && tabs->currentWidget() == cellsPage && d.tiles.isEmpty() && mol::writeQll(d) == draft,
              "Reload of a draft regenerated deleted terminals or left the editor in tile mode.");
        const auto cells = canvas->grab().toImage();
        doc->findChild<QToolButton *>("previewGates")->click();
        check(!canvas->tileOverviewVisible() && canvas->grab().toImage() == cells && !doc->isWindowModified(),
              "Gate preview must not hide unclassified cells or change a hand-drawn design.");
        doc->findChild<QToolButton *>("previewAuto")->click();
    }
}

void checkPreview(TabbedMainWindow &host, MolecularEditor *doc, MolecularCanvas *canvas, QTabBar *tabs)
{
    auto *automatic = doc->findChild<QToolButton *>("previewAuto");
    auto *cells = doc->findChild<QToolButton *>("previewCells");
    auto *gates = doc->findChild<QToolButton *>("previewGates");
    auto *menu = doc->findChild<QMenu *>("previewMenu");
    check(menu && automatic && cells && gates && automatic->isChecked() && gates->isVisible(),
          "Missing preview controls.");
    check(menu->actions().contains(cells->defaultAction()) && menu->actions().contains(gates->defaultAction()),
          "The View menu must share the canvas preview actions.");
    const auto layout = mol::writeQll(doc->layoutData());
    const auto selected = canvas->selected();
    const auto wheel = [canvas](int delta) {
        const QPoint p = canvas->rect().center();
        QWheelEvent e(p, canvas->mapToGlobal(p), {}, {0, delta}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(canvas, &e);
        QApplication::processEvents();
        check(e.isAccepted(), "Canvas did not accept the mouse wheel.");
    };
    // A pending resize can refit the design at different interface scales.
    // Start both wheel gestures at the same canvas zoom.
    int fittedPercent = 0;
    const auto connection = QObject::connect(canvas, &MolecularCanvas::zoomChanged,
                                             [&](int percent) { fittedPercent = percent; });
    canvas->fit();
    QObject::disconnect(connection);
    check(fittedPercent > 0, "Missing fitted canvas zoom.");
    canvas->zoom(100.0 / fittedPercent);
    check(!canvas->tileOverviewVisible(), "Expected cells at normal zoom.");
    wheel(-240);
    check(canvas->tileOverviewVisible() && automatic->isChecked(), "Zoom out did not reveal gates.");
    const auto overview = canvas->grab().toImage();
    cells->click();
    check(!canvas->tileOverviewVisible() && canvas->grab().toImage() != overview, "Cannot pin cells.");
    wheel(240);
    wheel(-240);
    check(!canvas->tileOverviewVisible() && cells->isChecked(), "Zoom changed the pinned cell preview.");
    gates->defaultAction()->trigger();
    check(gates->isChecked() && !cells->isChecked() && canvas->tileOverviewVisible(), "Cannot pin gates.");
    wheel(240);
    check(canvas->tileOverviewVisible() && canvas->selected() == selected && !canvas->cellMode() &&
              mol::writeQll(doc->layoutData()) == layout, "Pinned preview affected editing or geometry.");
    capture(&host, "mol-gates");
    tabs->setCurrentIndex(0);
    QApplication::processEvents();
    auto *qca = host.findChild<MainWindow *>();
    check(qca && qca->findChild<QToolButton *>("previewAuto")->isChecked(), "Preview leaked into QCA.");
    qca->findChild<QToolButton *>("previewCells")->click();
    check(qca->view->previewMode() == PreviewMode::Cells && !qca->isWindowModified(), "Cannot pin QCA cells.");
    tabs->setCurrentIndex(1);
    QApplication::processEvents();
    check(gates->isChecked() && canvas->tileOverviewVisible(), "Lost preview after changing documents.");
    const auto size = host.size();
    host.resize(480, 480);
    QApplication::processEvents();
    auto *compact = doc->findChild<QToolButton *>("previewCompact");
    check(compact && compact->isVisible() && compact->menu() == menu && !compact->icon().isNull() &&
              compact->toolTip().contains(gates->text()), "Missing compact preview selector.");
    cells->defaultAction()->trigger();
    check(compact->toolTip().contains(cells->text()) && !canvas->tileOverviewVisible(),
          "The compact preview selector lost the active mode.");
    host.resize(size);
    QApplication::processEvents();
    check(cells->isVisible() && cells->isChecked(), "The full selector did not restore the active mode.");
    automatic->click();
    check(!canvas->tileOverviewVisible() && automatic->isChecked(), "Could not return to automatic preview.");
}
} // namespace

int main(int argc, char **argv)
{
    qputenv("IFCN_NONINTERACTIVE", "1");
    QStandardPaths::setTestModeEnabled(true);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QTemporaryDir work;
    check(work.isValid(), "No scratch directory.");
    qputenv("IFCN_MOLFCN_ROOT", work.path().toUtf8());
    qunsetenv("IFCN_FABRIC_AUTOSHOW");
    if (argc > 1 && qEnvironmentVariableIsEmpty("IFCN_FABRIC_PYTHON"))
        qputenv("IFCN_FABRIC_PYTHON", argv[1]);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work.path());
    const auto defaultPython = db17::Job::python();
    UiScale::settings().setValue("molecular/python", work.filePath("obsolete-python"));
    check(db17::Job::python() == defaultPython, "A removed virtual environment blocked PULSE startup.");
    if (qEnvironmentVariableIsSet("IFCN_MOLECULAR_ZH")) {
        UiScale::settings().setValue("appearance/language", "zh_CN");
        UiScale::settings().setValue("appearance/theme", "light");
        UiScale::settings().setValue("appearance/zoom", 140);
    }
    UiScale::initialize();
    TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
    host.resize(1200, 760);
    host.show();
    app.processEvents();
    auto *newMol = host.findChild<QAction *>("newMolecularDesign");
    check(newMol, "Missing molecular menu action.");
    newMol->trigger();
    app.processEvents();
    auto *doc = host.findChild<MolecularEditor *>();
    auto *tabs = host.findChild<QTabBar *>("editorTabs");
    check(doc && doc->isVisible() && tabs->count() == 2, "Cannot open independent molecular page.");
    auto *library = doc->findChild<QListWidget *>("molecularLibrary");
    auto *canvas = doc->findChild<MolecularCanvas *>();
    check(library && library->count() == 7 && canvas, "Missing library or canvas.");
    click(library->viewport(), library->visualItemRect(library->item(0)).center());
    click(canvas, canvas->rect().center());
    app.processEvents();
    check(doc->layoutData().tiles.size() == 1 && doc->isWindowModified(), "Click did not place a cell.");
    check(doc->settings().words == QStringList({"00", "01", "10", "11"}),
          "Missing default binary combinations.");
    auto *orient = doc->findChild<QComboBox *>("molecularOrientation");
    check(orient && orient->count() == 12, "AND orientations missing.");
    trigger(doc, QKeySequence::Undo);
    check(doc->layoutData().tiles.isEmpty() && !doc->isWindowModified(), "Undo failed.");
    trigger(doc, QKeySequence::Redo);
    check(doc->layoutData().tiles.size() == 1, "Redo failed.");
    checkPreview(host, doc, canvas, tabs);
    checkAdaptiveOptions(doc, work);
    checkAdaptiveReplay(doc, work);
    tabs->setCurrentIndex(0);
    app.processEvents();
    check(host.findChild<MainWindow *>()->isVisible() && !doc->isVisible(), "QCA page lost.");
    tabs->setCurrentIndex(1);
    app.processEvents();
    for (QSize size : {QSize(640, 480), QSize(1366, 768)}) {
        host.resize(size);
        app.processEvents();
        auto *preview = doc->findChild<QWidget *>("previewSelector");
        check(preview && preview->isVisible() && tabs->width() + preview->width() == canvas->width() &&
                  canvas->width() >= 120,
              "Document tabs or canvas out of bounds.");
        auto *bar = doc->findChild<QToolBar *>("molecularToolbar");
        auto *pulse = doc->findChild<QAction *>("molecularAdaptiveSimulation");
        auto *button = bar && pulse ? bar->widgetForAction(pulse) : nullptr;
        check(button && !button->visibleRegion().isEmpty(), "PULSE is hidden in toolbar overflow.");
        auto *arrayButton = doc->findChild<QToolButton *>("fabricRouteButton");
        check(arrayButton && !arrayButton->visibleRegion().isEmpty(), "FPGA is hidden in toolbar overflow.");
        capture(&host, "mol-" + QString::number(size.width()));
    }
    const int savedZoom = UiScale::percent();
    for (int zoom : {100, 150, savedZoom}) {
        UiScale::setPercent(zoom);
        app.processEvents();
        auto *slot = doc->tabSlot();
        auto *preview = slot->findChild<QWidget *>("previewSelector");
        const QRect controls(preview->mapTo(&host, QPoint()), preview->size());
        check(tabs->geometry().right() + 1 == controls.left() &&
                  tabs->geometry().united(controls) == QRect(slot->mapTo(&host, QPoint()), slot->size()),
              "The document tabs must follow the molecular canvas when the toolbar resizes.");
    }
    const auto beforeArray = mol::writeQll(doc->layoutData());
    const auto words = doc->settings().words;
    auto *pages = qobject_cast<QStackedWidget *>(host.centralWidget());
    auto *bar = doc->findChild<QToolBar *>("molecularToolbar");
    auto *fpga = bar ? bar->findChild<QToolButton *>("fabricRouteButton") : nullptr;
    check(pages && fpga && fpga->isEnabled() && !fpga->visibleRegion().isEmpty(),
          "FPGA toolbar button unavailable.");
    check(fpga->popupMode() == QToolButton::MenuButtonPopup && fpga->menu(), "Missing FPGA menu.");
    auto *route16 = doc->findChild<QAction *>("fabricRoutes");
    check(route16 && !route16->isEnabled() && fpga->menu()->actions().contains(route16) &&
              route16->toolTip().contains("IFCN_MOLFCN_ROOT") &&
              fpga->defaultAction() == doc->findChild<QAction *>("newArray32"),
          "Without external MolFCN tools the toolbar must default to the built-in 32-lane editor.");
    auto *editArray = fpga->menu()->findChild<QAction *>("openFpgaArray");
    check(editArray && editArray->isEnabled() && fpga->menu()->actions().contains(editArray),
          "Missing 32-lane editor in the FPGA menu.");
    editArray->trigger();
    app.processEvents();
    auto *array = qobject_cast<Array32Editor *>(pages->currentWidget());
    check(array && array->isVisible() && !doc->isVisible() && tabs->count() == 3 &&
              tabs->currentIndex() == 2 && pages->indexOf(doc) >= 0,
          "FPGA menu did not open a separate 32-lane array.");
    capture(&host, "mol-fpga");
    auto *close = tabs->tabButton(2, QTabBar::RightSide);
    if (!close)
        close = tabs->tabButton(2, QTabBar::LeftSide);
    check(close && close->isVisible(), "FPGA tab close button unavailable.");
    click(close, close->rect().center());
    app.processEvents();
    check(tabs->count() == 2 && tabs->currentIndex() == 1 && pages->currentWidget() == doc &&
              canvas->isVisible() && doc->isWindowModified() && doc->settings().words == words &&
              mol::writeQll(doc->layoutData()) == beforeArray,
          "Closing the FPGA tab lost the unsaved molecular design or its input vectors.");
    auto db = qEnvironmentVariable("IFCN_SCERPA_ROOT");
    if (db.isEmpty()) {
        const auto candidate =
            QFileInfo(QString::fromUtf8(__FILE__)).dir().absoluteFilePath("../../molfcn/SCERPA");
        if (QFileInfo::exists(candidate + "/Database/17.ideal_zwitterionic/info.txt")) {
            db = candidate;
            UiScale::settings().setValue("molecular/scerpa", db);
        }
    }
    if (!db.isEmpty()) {
        waitForRun(doc, [&] { doc->runSimulation(); });
        WaveformData data;
        check(data.load(doc->lastResult()) && data.molecular && data.samples == 140 && data.traces.size() == 5,
              "Bad DB17 capture.");
        check(data.traces[2].values.at(0) == 0 && data.traces[2].values.at(35) == -1 &&
                  data.traces[2].values.at(63) == -1 && data.traces[2].values.at(91) == -1 &&
                  data.traces[2].values.at(119) == 1 && data.traces[3].values.at(119) > 0.45,
              "DB17 AND decode or voltage failed.");
        for (auto *w : app.topLevelWidgets())
            if (qobject_cast<WaveformWindow *>(w)) {
                capture(w, "mol-wave");
                w->close();
            }
    }
    QTimer::singleShot(30, doc, [&] {
        auto *dlg = qobject_cast<QDialog *>(app.activeModalWidget());
        check(dlg && dlg->objectName() == "molecularSetup", "Missing simulation settings.");
        auto *table = dlg->findChild<QTableView *>("molecularVectors");
        auto *load = dlg->findChild<QSpinBox *>("molecularLoad");
        check(table && load, "Missing vector/parameter controls.");
        const auto first = table->model()->index(0, 2);
        click(table->viewport(), table->visualRect(first).center());
        load->setValue(3);
        capture(dlg, "mol-setup");
        applySettings(dlg);
    });
    auto *sim = doc->findChild<QAction *>("molecularSimulation");
    check(sim, "No simulation action.");
    sim->trigger();
    check(doc->settings().words.first() == "10" && doc->settings().load == 3, "Settings lost.");
    check(doc->lastResult().isEmpty() && !doc->sampleSummary().samples,
          "Editing simulation settings left a stale waveform.");
    const auto file = work.filePath("device 1.molfcn");
    check(doc->saveAs(file) && !doc->isWindowModified(), "Cannot save project.");
    QFile project(file);
    check(project.open(QIODevice::ReadOnly), "Cannot inspect project.");
    auto json = QJsonDocument::fromJson(project.readAll()).object();
    json["latency"] = QJsonObject{{"Y", 11}};
    QFile broken(work.filePath("bad-delay.molfcn"));
    check(broken.open(QIODevice::WriteOnly) && broken.write(QJsonDocument(json).toJson()) > 0,
          "Cannot prepare invalid project.");
    broken.close();
    check(!host.openMolecularTab(broken.fileName()) && tabs->count() == 2, "Bad latency silently accepted.");
    auto *reopened = host.openMolecularTab(file);
    check(reopened && reopened->settings().words == doc->settings().words && reopened->settings().load == 3 &&
              reopened->layoutData().tiles.size() == 1,
          "Cannot restore project or vectors.");
    const auto geom = work.filePath("cell.qll");
    QFile xml(geom);
    check(xml.open(QIODevice::WriteOnly) && xml.write(mol::writeQll(doc->layoutData())) > 0,
          "Cannot write QLL.");
    xml.close();
    host.openFileInNewTab(geom);
    app.processEvents();
    check(tabs->count() == 4 && tabs->currentIndex() == 3, "QLL did not open in its own tab.");
    tabs->setCurrentIndex(2);
    if (argc > 1) {
        waitForRun(reopened, [&] {
            reopened->runPlacement("and3", false, 1);
            check(reopened->load(file), "Failed to reload while routing.");
        }, false);
        check(!reopened->isWindowModified() && reopened->layoutData().tiles.size() == 1 &&
                  reopened->settings().words == doc->settings().words,
              "Stale routing replaced the reloaded project.");
        waitForRun(reopened, [&] { routeDialog(reopened, work, true); });
        check(reopened->layoutData().tiles.size() == 3 && reopened->settings().latency.value("y") == 2,
              "Verified reference layout or delay incorrect.");
        capture(&host, "mol-routed");
        if (!db.isEmpty()) {
            waitForRun(reopened, [&] { reopened->runSimulation(); });
            WaveformData data;
            check(data.load(reopened->lastResult()) && data.samples == 280 &&
                      data.traces[3].values.at(259) == 1,
                  "Routed AND3 simulation failed.");
        }
        const auto netlist = QString::fromLocal8Bit(argv[argc - 1]);
        waitForRun(reopened, [&] { reopened->runPlacement(netlist, true, 8); });
        check(!mol::check(reopened->layoutData()).latency.isEmpty(), "Verilog placement failed.");
        const auto original = mol::writeQll(reopened->layoutData());
        QFile invalid(work.filePath("feedback.sv"));
        check(invalid.open(QIODevice::WriteOnly) &&
                  invalid.write("module broken(input a, output y); assign y = a & ~y; endmodule") > 0,
              "Cannot prepare invalid Verilog.");
        invalid.close();
        waitForRun(reopened, [&] { reopened->runPlacement(invalid.fileName(), true, 1); }, false);
        check(mol::writeQll(reopened->layoutData()) == original, "Failed routing destroyed design.");
        waitForRun(reopened, [&] {
            reopened->runPlacement("carry4", false, 30);
            auto *progress = reopened->findChild<QProgressDialog *>();
            check(progress && progress->isVisible(), "Missing routing progress dialog.");
            progress->findChild<QPushButton *>()->click();
        }, false);
        check(mol::writeQll(reopened->layoutData()) == original, "Canceled routing destroyed design.");
    } else {
        routeDialog(reopened, work, false);
        check(!reopened->isWindowModified() && reopened->layoutData().tiles.size() == 1,
              "Canceled placement changed the design.");
    }
    auto *openSwitch = reopened->findChild<QAction *>("newMolecularSwitch");
    check(openSwitch, "Missing switch action.");
    openSwitch->trigger();
    app.processEvents();
    auto *sw = host.findChild<QStackedWidget *>()->currentWidget();
    auto *switchDoc = qobject_cast<MolecularEditor *>(sw);
    check(switchDoc && switchDoc->layoutData().tiles.size() == 30, "Missing switch geometry.");
    capture(&host, "mol-switch");
    QTimer::singleShot(50, sw, [&] {
        auto *dlg = qobject_cast<QDialog *>(app.activeModalWidget());
        check(dlg && dlg->objectName() == "molecularLogic", "Digital verification dialog missing.");
        auto *mode = dlg->findChild<QComboBox *>("switchMode");
        check(mode, "Switch control unavailable.");
        mode->setCurrentIndex(3);
        auto *table = dlg->findChild<QTableView *>()->model();
        check(table->rowCount() == 4 && table->index(1, 4).data().toString() == "1" &&
                  table->index(1, 5).data().toString() == "0",
              "Swap result incorrect.");
        capture(dlg, "mol-digital");
        dlg->accept();
    });
    switchDoc->findChild<QAction *>("molecularVerification")->trigger();
    check(switchDoc->settings().words == QStringList({"0010", "0110", "1010", "1110"}),
          "Switch configuration was not applied to DB17 stimuli.");
    if (!db.isEmpty()) {
        const auto files = db17Files();
        waitForRun(
            switchDoc,
            [&] {
                switchDoc->runSimulation();
                QTimer::singleShot(30, switchDoc, [&] {
                    auto *dialog = switchDoc->findChild<QProgressDialog *>();
                    check(dialog && dialog->isVisible(), "No molecular progress dialog.");
                    dialog->findChild<QPushButton *>()->click();
                });
            },
            false);
        check(switchDoc->lastResult().isEmpty() && db17Files() == files,
              "Canceled run left a waveform or changed existing results.");
    }
    UiScale::setAppearance("light", 110);
    host.resize(1120, 720);
    app.processEvents();
    capture(&host, "mol-light");
    checkCellEditing(work);
    checkFabricExport(host, work);
    qInfo() << "Molecular UI flow passed";
}
