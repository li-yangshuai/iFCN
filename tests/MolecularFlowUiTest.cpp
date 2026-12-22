#include "ui/UiScale.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/molecular/MolecularCanvas.h"
#include "ui/molecular/MolecularComparison.h"
#include "ui/molecular/MolecularEditor.h"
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
#include <QFileInfo>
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
#include <QTabBar>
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

void capture(QWidget *widget, const QString &file)
{
    const auto dir = qEnvironmentVariable("IFCN_MOLECULAR_SCREENSHOTS");
    if (!dir.isEmpty())
        widget->grab().save(dir + "/" + file + ".png");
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
        qunsetenv("IFCN_MOLECULAR_PYTHON"); // Use the deliberately missing interpreter in test settings.
        qputenv("IFCN_FFT_RESULTS", work.path().toUtf8());
        choose(true);
        if (!python.isNull()) qputenv("IFCN_MOLECULAR_PYTHON", python);
        if (results.isNull()) qunsetenv("IFCN_FFT_RESULTS");
        else qputenv("IFCN_FFT_RESULTS", results);
        check(QDir(prefs.value(key).toString()) == root, "Database folder was not normalized to the SCERPA root.");
        const auto jobs = QDir(work.filePath("scerpa")).entryList({"and2_*"}, QDir::Dirs);
        check(jobs.size() == 1 && QFileInfo::exists(work.filePath("scerpa/" + jobs.first() + "/layout.qll")),
              "Saving DB17 must submit the selected comparison once without another click.");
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
} // namespace

int main(int argc, char **argv)
{
    qputenv("IFCN_NONINTERACTIVE", "1");
    QStandardPaths::setTestModeEnabled(true);
    QApplication app(argc, argv);
    QTemporaryDir work;
    check(work.isValid(), "No scratch directory.");
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work.path());
    UiScale::settings().setValue("molecular/python", work.filePath("obsolete-python"));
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
    auto trigger = [&](QKeySequence key) {
        for (auto *a : doc->findChildren<QAction *>())
            if (a->shortcut() == key && a->isEnabled()) {
                a->trigger();
                return;
            }
        qFatal("Missing document shortcut.");
    };
    trigger(QKeySequence::Undo);
    check(doc->layoutData().tiles.isEmpty() && !doc->isWindowModified(), "Undo failed.");
    trigger(QKeySequence::Redo);
    check(doc->layoutData().tiles.size() == 1, "Redo failed.");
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
        check(tabs->width() == canvas->width() && canvas->width() >= 120,
              "Document tabs or canvas out of bounds.");
        auto *bar = doc->findChild<QToolBar *>("molecularToolbar");
        auto *pulse = doc->findChild<QAction *>("molecularAdaptiveSimulation");
        auto *button = bar && pulse ? bar->widgetForAction(pulse) : nullptr;
        check(button && !button->visibleRegion().isEmpty(), "PULSE is hidden in toolbar overflow.");
        capture(&host, "mol-" + QString::number(size.width()));
    }
    auto db = qEnvironmentVariable("IFCN_SCERPA_ROOT");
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
        auto *buttons = dlg->findChild<QDialogButtonBox *>();
        for (auto *button : buttons->buttons())
            if (buttons->buttonRole(button) == QDialogButtonBox::ActionRole) {
                button->click();
                return;
            }
        qFatal("No Apply Only action.");
    });
    auto *sim = doc->findChild<QAction *>("molecularSimulation");
    check(sim, "No simulation action.");
    sim->trigger();
    check(doc->settings().words.first() == "10" && doc->settings().load == 3, "Settings lost.");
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
        check(switchDoc->lastResult().isEmpty(), "Canceled run left a waveform.");
    }
    UiScale::setAppearance("light", 110);
    host.resize(1120, 720);
    app.processEvents();
    capture(&host, "mol-light");
    qInfo() << "Molecular UI flow passed";
}
