#include "molecular/Array32Logic.h"
#include "ui/UiScale.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/molecular/Array32Canvas.h"
#include "ui/molecular/Array32Editor.h"
#include "ui/molecular/Array32Schematic.h"
#include "ui/molecular/MolecularEditor.h"
#include <QApplication>
#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QElapsedTimer>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QToolBar>
#include <QWheelEvent>

using namespace mol::fpga;
namespace
{
void check(bool ok, const char *why)
{
    if (!ok)
        qFatal("%s", why);
}
template <class T> T *field(QWidget *parent, const char *name)
{
    auto *result = parent->findChild<T *>(name);
    if (!result)
        qFatal("Missing field %s", name);
    return result;
}
void capture(QWidget &host, const QString &name)
{
    qApp->processEvents();
    const auto dir = qEnvironmentVariable("IFCN_ARRAY32_SCREENSHOTS");
    if (!dir.isEmpty())
        check(host.grab().save(dir + "/" + name + ".png"), "Capture failed");
}
void pointer(Array32Schematic *view, QPointF start, QPointF end)
{
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        const auto pos = view->mapFromScene(type == QEvent::MouseButtonPress ? start : end);
        QMouseEvent mouse(type, pos, Qt::LeftButton,
                          type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        qApp->sendEvent(view->viewport(), &mouse);
    }
}
void activate(QComboBox *box, int index)
{
    check(index >= 0 && index < box->count(), "Invalid combo index");
    box->setCurrentIndex(index);
    box->activated(index);
}

void checkInspectorEdits(Array32Editor *doc)
{
    auto *program = field<QComboBox>(doc, "arrayProgram");
    auto *blocks = field<QComboBox>(doc, "arrayBlocks");
    auto *pi = field<QLineEdit>(doc, "arrayInputs");
    auto *bar = doc->findChild<QToolBar *>();
    auto *undo = qobject_cast<QToolButton *>(bar->widgetForAction(field<QAction>(doc, "arrayUndo")));
    auto *redo = qobject_cast<QToolButton *>(bar->widgetForAction(field<QAction>(doc, "arrayRedo")));
    check(undo && redo, "Missing history controls");
    activate(program, program->findData("c17"));
    const auto bits = doc->configuration();
    doc->window()->activateWindow();
    pi->setFocus();
    qApp->processEvents();
    pi->selectAll();
    pi->insert("1234abcd");
    check(pi->hasFocus() && undo->isEnabled(), "Pending PI edit is not undoable");
    undo->click();
    check(doc->configuration() == bits && pi->text() == "00000000" && redo->isEnabled(),
          "Toolbar undo skipped the pending PI edit");
    redo->click();
    check(doc->configuration() == bits && doc->inputWord() == 0x1234abcdu,
          "Toolbar redo lost the pending PI edit");
    for (auto *box : {program, blocks}) {
        const auto index = box->currentIndex();
        const auto center = box->rect().center();
        QWheelEvent wheel(center, box->mapToGlobal(center), {}, {0, -120}, Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        qApp->sendEvent(box, &wheel);
        check(box->currentIndex() == index && doc->configuration() == bits && doc->inputWord() == 0x1234abcdu,
              "Scrolling the inspector changed the program, PI or selected block");
    }
    undo->click();
    undo->click();
    check(doc->configuration() == blankArray32() && !doc->isWindowModified(), "Program undo failed");
    pi->selectAll();
    pi->insert("1");
    check(undo->isEnabled() && !redo->isEnabled(), "Pending PI edit left stale undo/redo availability");
    undo->click();
    check(!doc->isWindowModified() && doc->inputWord() == 0 && redo->isEnabled(), "First PI undo failed");
    pi->clearFocus();
}

bool compileFile(Array32Editor *doc, const QString &path, bool cancel = false)
{
    auto *action = field<QAction>(doc, "arrayCompileVerilog");
    auto *toolbar = doc->findChild<QToolBar *>();
    check(action->isEnabled() && toolbar && toolbar->widgetForAction(action)->isVisible(),
          "Missing Compile Verilog toolbar command");
    QEventLoop loop;
    bool done = false, result = false;
    QObject::connect(doc, &Array32Editor::compilationFinished, &loop, [&](bool success) {
        result = success;
        done = true;
        loop.quit();
    });
    const QFileInfo source(path);
    check(source.isFile(), "Missing Verilog input");
    action->trigger();
    auto *files = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
    check(files && files->objectName() == "arrayCompileSource", "No Verilog file picker");
    files->setDirectory(source.absolutePath());
    files->selectFile(source.fileName());
    field<QLineEdit>(files, "fileNameEdit")->setText(source.fileName());
    static_cast<QDialog *>(files)->accept();
    auto *stop = field<QToolButton>(doc, "arrayCompileCancel");
    check(!done && !action->isEnabled() && stop->isVisible(), "Compilation did not start asynchronously");
    if (cancel)
        stop->click();
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    loop.exec();
    check(done && action->isEnabled() && !stop->isVisible(), "Compilation did not finish cleanly");
    return result;
}

QStringList ports(Array32Editor *doc)
{
    QStringList result;
    QTimer::singleShot(0, doc, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        check(dialog && dialog->objectName() == "arrayPortDialog", "Missing FPGA port map");
        auto *table = field<QTableWidget>(dialog, "arrayPortTable");
        for (int row = 0; row < table->rowCount(); ++row)
            result << table->item(row, 0)->text() + "=" + table->item(row, 1)->text();
        dialog->reject();
    });
    field<QToolButton>(doc, "arrayPortMap")->click();
    check(!result.isEmpty(), "Port table was not opened");
    return result;
}

void checkPlanner(Array32Editor *editor, const QString &path)
{
    const auto original = editor->configuration();
    field<QAction>(editor, "arrayPlanPasses")->trigger();
    // A previously closed planner may still be waiting for deferred deletion.
    auto *plan = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    check(plan && plan->objectName() == "arrayPlanDialog", "Missing active multipass planner");
    auto *choose = field<QPushButton>(plan, "planChoose");
    QTimer::singleShot(0, plan, [path] {
        auto *file = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        check(file, "No multipass source chooser");
        file->setDirectory(QFileInfo(path).absolutePath());
        field<QLineEdit>(file, "fileNameEdit")->setText(QFileInfo(path).fileName());
        static_cast<QDialog *>(file)->accept();
    });
    choose->click();
    QElapsedTimer timer;
    timer.start();
    while (!choose->isEnabled() && timer.elapsed() < 30000)
        qApp->processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 50);
    auto *grid = field<QTableWidget>(plan, "planConfigurations");
    if (grid->rowCount() == 0)
        qFatal("No multipass schedule: %s", qPrintable(field<QLabel>(plan, "planSummary")->text()));
    auto *cost = field<QLabel>(plan, "planCost");
    auto previous = cost->text();
    field<QSpinBox>(plan, "planBatch")->setValue(1);
    check(!previous.isEmpty() && cost->text() != previous, "Batch-size change did not update I/O");
    capture(*plan, "plan");
    field<QComboBox>(plan, "planArray")->setCurrentIndex(1);
    check(grid->rowCount() == 0 && cost->text().isEmpty(), "Stale schedule after changing array");
    plan->reject();
    check(original == editor->configuration(), "Planner modified the array");
}

void checkCompilation(TabbedMainWindow &host, const QString &source, const QTemporaryDir &work)
{
    auto *doc = host.openArray32Tab();
    auto *preset = field<QComboBox>(doc, "arrayProgram");
    activate(preset, preset->findData("mux41"));
    const auto previous = doc->configuration();
    host.resize(640, 480);
    qApp->processEvents();
    check(compileFile(doc, source), "Could not compile the XOR benchmark");
    const auto bits = doc->configuration();
    check(bits != previous && !array32DelayMismatches(bits), "Invalid compiled configuration");
    for (quint32 i = 0; i < 4; ++i)
        check((evaluateArray32(bits, i) & 1) == (i == 1 || i == 2), "Incorrect compiled XOR");
    const auto pins = ports(doc);
    check(pins == QStringList{"PI0=a", "PI1=b", "PO0=y"} || pins == QStringList{"PI0=b", "PI1=a", "PO0=y"},
          "Physical I/O names missing");
    auto *label = field<QLabel>(doc, "arrayVerification");
    auto *undo = field<QAction>(doc, "arrayUndo");
    auto *redo = field<QAction>(doc, "arrayRedo");
    const auto summary = label->text();
    check(summary.contains("4") && summary.contains("5288") && summary.contains("LUT"),
          "Missing frame verification or resources");
    undo->trigger();
    check(doc->configuration() == previous && preset->currentData() == "mux41" && label->text().isEmpty(),
          "Compilation was not a single undo step");
    redo->trigger();
    check(doc->configuration() == bits && label->text() == summary, "Compilation redo lost the report");
    host.resize(1366, 768);
    capture(host, "compiled");
    auto *all = field<QAction>(doc, "arrayAllRoutes");
    auto *schematic = doc->findChild<Array32Schematic *>();
    const auto filtered = schematic->grab().toImage();
    all->trigger();
    check(schematic->grab().toImage() != filtered && bits == doc->configuration(),
          "View filter failed or modified the image");
    all->trigger();
    checkPlanner(doc, QFileInfo(source).dir().absoluteFilePath("../fontes18/parity.v"));
    auto *yosys = field<QAction>(doc, "arrayUseYosys");
    if (yosys->isEnabled()) {
        QFile sv(work.filePath("typed.sv"));
        check(sv.open(QIODevice::WriteOnly), "Cannot create SystemVerilog input");
        sv.write("module t(input bit a,b,output bit y); assign y = a ^ b; endmodule");
        sv.close();
        const bool previousMode = yosys->isChecked();
        yosys->setChecked(true);
        checkPlanner(doc, sv.fileName());
        yosys->setChecked(previousMode);
    }
    const auto file = work.filePath("compiled.molfcn");
    check(doc->saveAs(file), "Compiled project save failed");
    doc->findChild<Array32Schematic *>()->inputToggled(0);
    check(label->text() == summary, "PI toggle invalidated a verified configuration");
    undo->trigger();
    doc->findChild<Array32Canvas *>()->padToggleRequested("L0_0_cfg0");
    check(!label->text().contains("5288") && ports(doc) == pins, "LUT edit left stale verification");
    undo->trigger();
    check(label->text() == summary && !doc->isWindowModified(), "Undo lost the verified state");
    QFile bad(work.filePath("invalid.v"));
    check(bad.open(QIODevice::WriteOnly), "Cannot create malformed Verilog");
    bad.write("module missing(input x, output y); assign y = ; endmodule");
    bad.close();
    check(!compileFile(doc, bad.fileName()) && !compileFile(doc, source, true),
          "Malformed or canceled compilation was accepted");
    check(doc->configuration() == bits && label->text() == summary && !doc->isWindowModified(),
          "Failed compilation replaced the previous design");
    auto *again = host.openArray32Tab(file);
    check(again && again->configuration() == bits && ports(again) == pins &&
              field<QComboBox>(again, "arrayProgram")->currentText() == QFileInfo(source).fileName() &&
              !field<QLabel>(again, "arrayVerification")->text().contains("5288"),
          "Port map lost or stale verification after reload");

    QFile project(file);
    check(project.open(QIODevice::ReadOnly), "Could not read compiled project");
    const auto saved = QJsonDocument::fromJson(project.readAll()).object();
    project.close();
    const auto rejectProject = [&](const QJsonObject &invalid) {
        QFile malformed(work.filePath("malformed.molfcn"));
        check(malformed.open(QIODevice::WriteOnly), "Could not create malformed project");
        malformed.write(QJsonDocument(invalid).toJson());
        malformed.close();
        check(!again->load(malformed.fileName()) && again->documentName() == file &&
                  again->configuration() == bits && ports(again) == pins,
              "Malformed metadata was accepted or changed the current project");
    };
    auto invalid = saved;
    auto map = invalid["ports"].toObject();
    map["outputs"] = QJsonArray{map["inputs"].toArray().first().toString()};
    invalid["ports"] = map;
    rejectProject(invalid);
    invalid = saved;
    invalid["program"] = 42;
    rejectProject(invalid);

    // A constant module has no PI names and only one possible input frame.
    QFile constant(work.filePath("constant.sv"));
    check(constant.open(QIODevice::WriteOnly), "Cannot create constant Verilog");
    constant.write("module fixed(output high); assign high = 1'b1; endmodule");
    constant.close();
    const auto constantFile = work.filePath("constant.molfcn");
    check(compileFile(again, constant.fileName()) && ports(again) == QStringList{"PO0=high"} &&
              again->saveAs(constantFile),
          "Constant-output compilation or save failed");
    auto *restored = host.openArray32Tab(constantFile);
    check(restored && ports(restored) == QStringList{"PO0=high"} &&
              (evaluateArray32(restored->configuration(), 0) & 1u),
          "Zero-input module failed to reload");

    // A background compile may finish while the PI field still has focus.
    auto *pi = field<QLineEdit>(restored, "arrayInputs");
    const auto before = restored->configuration();
    QEventLoop loop;
    bool done = false, compiled = false;
    QObject::connect(restored, &Array32Editor::compilationFinished, &loop, [&](bool success) {
        done = true;
        compiled = success;
        loop.quit();
    });
    host.activateWindow();
    pi->setFocus();
    qApp->processEvents();
    restored->compileDraft("module buffer1(input i, output y); assign y = i; endmodule");
    pi->selectAll();
    pi->insert("deadbeef");
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    loop.exec();
    check(done && !compiled && restored->configuration() == before && pi->text() == "deadbeef",
          "Compilation replaced a pending PI edit");
    check(restored->saveAs(constantFile) && restored->inputWord() == 0xdeadbeefu,
          "Canceled compilation lost pending input on save");
    field<QAction>(restored, "arrayUndo")->trigger();
    check(restored->inputWord() == 0 && restored->configuration() == before,
          "PI edit during compilation was not independently undoable");
    check(restored->load(constantFile) && restored->inputWord() == 0xdeadbeefu &&
              restored->configuration() == before && ports(restored) == QStringList{"PO0=high"},
          "Reload lost the input or replaced the original constant-output design");

    // Closing a tab is not an implicit cancellation of the current compile.
    restored->findChild<Array32Schematic *>()->inputToggled(0);
    check(restored->isWindowModified(), "Expected an unsaved FPGA design");
    auto *tabs = field<QTabBar>(&host, "editorTabs");
    const int count = tabs->count();
    done = compiled = false;
    restored->compileDraft("module buffer1(input i, output y); assign y = i; endmodule");
    QTimer::singleShot(0, restored, [] {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            box->reject();
    });
    tabs->tabCloseRequested(tabs->currentIndex());
    check(tabs->count() == count && restored->isVisible() && !restored->statusBar()->currentMessage().isEmpty(),
          "Closing a compiling tab did not keep it open and explain how to cancel");
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    if (!done)
        loop.exec();
    check(done && compiled && restored->verifiedCompilation(), "Closing the tab silently canceled compilation");
}
} // namespace

int main(int argc, char **argv)
{
    qputenv("IFCN_NONINTERACTIVE", "1");
    QStandardPaths::setTestModeEnabled(true);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    QTemporaryDir work;
    check(work.isValid(), "Missing temporary directory");
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work.path());
    UiScale::initialize();
    TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
    host.resize(1366, 768);
    host.show();
    app.processEvents();
    field<QAction>(&host, "newArray32")->trigger();
    app.processEvents();
    auto *doc = host.findChild<Array32Editor *>();
    auto *tabs = field<QTabBar>(&host, "editorTabs");
    check(doc && doc->isVisible() && tabs->count() == 2 && doc->configuration() == blankArray32(),
          "Missing blank array");
    auto *view = doc->findChild<Array32Schematic *>();
    auto *physical = doc->findChild<Array32Canvas *>();
    check(view && view->isVisible() && physical && !physical->isVisible(), "Wrong initial view");
    auto *program = field<QComboBox>(doc, "arrayProgram");
    auto *blocks = field<QComboBox>(doc, "arrayBlocks");
    auto *undo = field<QAction>(doc, "arrayUndo");
    auto *redo = field<QAction>(doc, "arrayRedo");
    capture(host, "blank");
    checkInspectorEdits(doc);
    bool allow = true;
    int warnings = 0;
    QTimer answer;
    QObject::connect(&answer, &QTimer::timeout, [&] {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            ++warnings;
            box->button(allow ? QMessageBox::Apply : QMessageBox::Cancel)->click();
        }
    });
    answer.start(5);
    // Draw PI0 -> L0_0.A0 by dragging. Use the inspector to replicate
    // the signal on A1, then drive B with PI2 and select XOR.
    pointer(view, {120, 48}, {184, 60});
    check(array32Source(doc->configuration(), 0, 0) == 0 && doc->isWindowModified(), "Drag failed");
    undo->trigger();
    check(doc->configuration() == blankArray32() && !doc->isWindowModified(), "Undo failed");
    redo->trigger();
    check(array32Source(doc->configuration(), 0, 0) == 0, "Redo failed");
    field<QComboBox>(doc, "sourceA1")->setCurrentIndex(0);
    field<QComboBox>(doc, "sourceB")->setCurrentIndex(2);
    field<QToolButton>(doc, "lutTruth1")->click();
    field<QToolButton>(doc, "lutTruth2")->click();
    check(ArrayUi::truthTable(doc->configuration(), "L0_0") == 6, "Truth table edits failed");
    for (int b = 1; b < 4; ++b) {
        auto center = QPointF(184 + b * 220 + 75, 83);
        pointer(view, center, center);
        check(blocks->currentText() == ArrayUi::lutName(b, 0), "Selecting the LUT failed");
        field<QComboBox>(doc, "sourceA0")->setCurrentIndex(0);
        field<QComboBox>(doc, "sourceA1")->setCurrentIndex(0);
        field<QComboBox>(doc, "lutFunction")->setCurrentIndex(10);
    }
    pointer(view, {976, 84}, {976, 84});
    pointer(view, {1040, 48}, {1040, 48});
    check(blocks->currentText() == "PO0" && array32Source(doc->configuration(), 4, 0) == 0,
          "Two-click PO connection failed");
    // The blank egress also broadcasts to PO16. Tie this unused pin low.
    activate(blocks, blocks->findText("PO16"));
    field<QComboBox>(doc, "sourcePO")->setCurrentIndex(16);
    activate(blocks, blocks->findText("PO0"));
    for (int n : {0, 1, 4, 5})
        check(evaluateArray32(doc->configuration(), n) == quint32(n == 1 || n == 4),
              "Incorrect user-routed XOR");
    pointer(view, {45, 48}, {45, 48});
    check(doc->inputWord() == 1 && (field<QLabel>(doc, "arrayOutputs")->text().toUInt(nullptr, 16) & 1),
          "PI or PO mismatch");
    check(array32DelayMismatches(doc->configuration()) == 0, "Automatic tap alignment failed");
    const auto design = doc->configuration();
    const auto path = work.filePath("array.molfcn");
    check(doc->saveAs(path) && !doc->isWindowModified() && QFileInfo(path).size() < 1024, "Saving failed");
    const auto dir = qEnvironmentVariable("IFCN_ARRAY32_SCREENSHOTS");
    if (!dir.isEmpty())
        doc->saveAs(dir + "/Array32-XOR.molfcn");
    capture(host, "routed");
    activate(blocks, blocks->findText("L0_0"));
    field<QComboBox>(doc, "delayA0")->setCurrentIndex(3);
    auto *align = field<QPushButton>(doc, "alignArrayDelays");
    check(array32DelayMismatches(doc->configuration()) == 1 && !align->isHidden(), "Delay mismatch was missed");
    physical->padToggleRequested("S2_4_0_u");
    check(array32DelayMismatches(doc->configuration()) == 1, "Changing another bank discarded a manual delay");
    undo->trigger();
    align->click();
    check(doc->configuration() == design, "Delay repair altered logic");
    field<QPushButton>(doc, "showPhysical")->click();
    check(physical->isVisible(), "Did not switch to physical view");
    capture(host, "lut");
    activate(blocks, blocks->findText("S0_0_0"));
    physical->padToggleRequested("PI31");
    check(doc->inputWord() == 0x80000001u, "Physical input toggle failed");
    undo->trigger();
    physical->padToggleRequested("L0_0_cfg0");
    check(ArrayUi::truthTable(doc->configuration(), "L0_0") == 7, "Physical LUT editing failed");
    undo->trigger();
    const auto mode = field<QComboBox>(doc, "switchMode")->currentIndex();
    field<QComboBox>(doc, "switchMode")->setCurrentIndex(mode ^ 3);
    check(doc->configuration() != design, "Switch edit failed");
    undo->trigger();
    check(doc->configuration() == design, "Switch undo failed");
    physical->fit();
    capture(host, "physical");
    physical->focusBank(0);
    capture(host, "bank");
    field<QAction>(doc, "arrayLogic")->trigger();
    for (int i = 0; i < array32().programs.size(); ++i) {
        activate(program, i + 1);
        check(doc->configuration() == array32().programs[i].matched, "Preset was not loaded");
    }
    activate(program, program->findData("mux41"));
    activate(blocks, blocks->findText("L0_0"));
    capture(host, "mux41");
    if (!dir.isEmpty())
        doc->saveAs(dir + "/Array32-MUX41.molfcn");
    host.resize(960, 640);
    capture(host, "small");
    host.resize(640, 480);
    capture(host, "compact");
    host.resize(1350, 850);
    // Deliberately find a route sharing a selector, decline it and check
    // that neither the configuration nor the inspector accepts that edit.
    const auto before = doc->configuration();
    bool tested = false;
    allow = false;
    for (int src = 0; src < 32 && !tested; ++src) {
        auto copy = before;
        routeArray32(copy, 0, src, 0);
        for (int d = 1; d < 32; ++d) {
            if (d % 4 != 3 && array32Source(copy, 0, d) != array32Source(before, 0, d)) {
                const int count = warnings;
                field<QComboBox>(doc, "sourceA0")->setCurrentIndex(src);
                check(warnings > count && before == doc->configuration() &&
                          field<QComboBox>(doc, "sourceA0")->currentIndex() == array32Source(before, 0, 0),
                      "Declining shared route failed");
                tested = true;
                break;
            }
        }
    }
    check(tested, "Missing shared route case");
    answer.stop();
    host.openFileInNewTab(path);
    app.processEvents();
    auto *reopened = host.findChildren<Array32Editor *>().last();
    check(reopened != doc && reopened->isVisible() && reopened->configuration() == design &&
              reopened->inputWord() == 1 && !reopened->isWindowModified(),
          "Project reload mismatch");
    // A save shortcut does not send editingFinished to the focused PI field.
    auto *pi = field<QLineEdit>(reopened, "arrayInputs");
    host.activateWindow();
    pi->setFocus();
    app.processEvents();
    pi->selectAll();
    pi->insert("000000FE");
    check(pi->hasFocus(), "PI edit lost focus before Save");
    QKeyEvent save(QEvent::KeyPress, Qt::Key_S, Qt::ControlModifier);
    QApplication::sendEvent(pi, &save);
    QFile saved(path);
    check(saved.open(QIODevice::ReadOnly) &&
              QJsonDocument::fromJson(saved.readAll()).object()["inputs"].toString() == "000000fe" &&
              reopened->inputWord() == 0xfe && !reopened->isWindowModified(),
          "Saving while editing PI lost the pending input");
    saved.close();
    field<QAction>(reopened, "arrayUndo")->trigger();
    check(reopened->inputWord() == 1 && reopened->isWindowModified(), "Saved PI edit was not undoable");
    field<QAction>(reopened, "arrayRedo")->trigger();
    check(reopened->inputWord() == 0xfe && !reopened->isWindowModified(), "Redo lost the saved PI input");
    QFile bad(work.filePath("bad.molfcn"));
    check(bad.open(QIODevice::WriteOnly), "Test temp failed");
    bad.write("{\"model\":\"SIM7-Array32\",\"version\":1,\"configuration\":\"bad\"}");
    bad.close();
    host.openFileInNewTab(bad.fileName());
    check(tabs->count() == 3 && reopened->isVisible(), "Accepted malformed project");
    auto *mol = host.openMolecularTab();
    check(mol && tabs->count() == 4, "Molecular editor unavailable");
    tabs->setCurrentIndex(0);
    app.processEvents();
    tabs->setCurrentIndex(2);
    app.processEvents();
    check(reopened->isVisible() && tabs->width() == reopened->tabSlot()->width(), "Mixed document tabs broke");
    tabs->tabCloseRequested(2);
    app.processEvents();
    check(tabs->count() == 3, "Clean tab did not close");
    check(argc >= 2, "Expected repository root as argv[1]");
    checkCompilation(host, QDir(app.arguments().at(1)).filePath("benchmarks/TOY/xor2_demo.v"), work);
    return 0;
}
