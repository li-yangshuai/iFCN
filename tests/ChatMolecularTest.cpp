#include "ChatTestService.h"
#include "molecular/Array32Logic.h"
#include "ui/UiScale.h"
#include "ui/mainwindow/TabbedMainWindow.h"
#include "ui/molecular/Array32Editor.h"
#include "ui/molecular/MolecularEditor.h"
#include "ui/widgets/waveformwindow.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QThread>

namespace {
void check(bool ok, const char *reason)
{
    if (!ok) qFatal("%s", reason);
}

template<class T> T *field(QWidget *owner, const char *name)
{
    auto *widget = owner->findChild<T *>(name);
    if (!widget) qFatal("Missing %s", name);
    return widget;
}

void click(QWidget *owner, const char *name)
{
    auto *button = field<QPushButton>(owner, name);
    if (!button->isVisible() || !button->isEnabled()) qFatal("Cannot click %s", name);
    button->click();
}

template<class Predicate> void waitFor(Predicate ready, const char *reason)
{
    QElapsedTimer timer;
    timer.start();
    while (!ready()) {
        check(timer.elapsed() < 20000, reason);
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
}

void capture(QWidget *host, const QString &name, int excludeBottom = 0)
{
    const auto output = qEnvironmentVariable("IFCN_CHAT_SCREENSHOTS");
    if (output.isEmpty()) return;
    qApp->processEvents();
    const QRect region = host->rect().adjusted(0, 0, 0, -excludeBottom);
    check(QDir().mkpath(output) && host->grab(region).save(QDir(output).filePath(name)),
          "Cannot save molecular ChatFCN screenshot");
}

QDockWidget *openSidebar(MolecularPage *editor)
{
    auto *action = field<QAction>(editor, "panel_chatfcn");
    check(!action->isChecked(), "A new document inherited an open assistant");
    action->trigger();
    qApp->processEvents();
    auto *dock = field<QDockWidget>(editor, "chatFcnDock");
    check(action->isChecked() && dock->isVisible() && !dock->isFloating() &&
              editor->dockWidgetArea(dock) == Qt::RightDockWidgetArea,
          "ChatFCN did not open on the right of its editor");
    auto *model = field<QComboBox>(dock, "chatModelPicker");
    auto *prompt = field<QPlainTextEdit>(dock, "chatPrompt");
    check(model->isVisible() && model->currentData() == "offline-model" &&
              prompt->isVisible() && prompt->toPlainText().isEmpty() &&
              field<QTextEdit>(dock, "chatTranscript")->toPlainText().isEmpty(),
          "Missing model selector or nonempty conversation in a new tab");
    auto *host = editor->window();
    const auto size = host->size();
    host->resize(640, 480);
    qApp->processEvents();
    auto *send = field<QPushButton>(dock, "chatSend");
    check(host->size() == QSize(640, 480) && !prompt->visibleRegion().isEmpty() &&
              model->visibleRegion().boundingRect() == model->rect() &&
              send->visibleRegion().boundingRect() == send->rect() &&
              editor->centralWidget()->geometry().right() < dock->x(),
          "The narrow sidebar hides the composer or overlaps the design");
    host->resize(size);
    qApp->processEvents();
    return dock;
}

void review(QDockWidget *dock, Service &mock, const QByteArray &bits = {})
{
    const int before = mock.requests;
    auto *draft = field<QPlainTextEdit>(dock, "chatDraft");
    auto *prompt = field<QPlainTextEdit>(dock, "chatPrompt");
    auto *report = field<QPlainTextEdit>(dock, "chatReport");
    auto *attachReport = field<QCheckBox>(dock, "chatAttachReport");
    auto *attachDraft = field<QCheckBox>(dock, "chatAttachDraft");
    draft->setPlainText("// private-draft");
    attachDraft->setChecked(true);
    click(dock, "chatOffline");
    qApp->processEvents();
    const auto summary = report->toPlainText();
    check(report->isVisible() && mock.requests == before, "Local analysis must only display a report");
    if (bits.isEmpty()) {
        check(field<QPushButton>(dock, "molecularVerification")->isEnabled() &&
                  field<QPushButton>(dock, "molecularAdaptiveSimulation")->isEnabled(),
              "Missing SIM(7) verification or PULSE controls");
        check(summary.contains("MolFCN") && summary.contains("y0 (+8)") && summary.contains("y1 (+8)"),
              "Wrong output delays for the molecular switch");
    } else {
        check(field<QPushButton>(dock, "arrayCompileVerilog")->isEnabled() &&
                  field<QPushButton>(dock, "arrayExperiments")->isEnabled(),
              "Missing FPGA compilation or experiment controls");
        check(summary.contains("Array32 FPGA") && summary.contains("k + 5288") &&
                  !summary.toLower().contains(QString::fromLatin1(bits).toLower()),
              "Wrong FPGA timing or exposed configuration");
        capture(dock->window(), "chat-fpga.png");
    }
    click(dock, "chatReview");
    const auto question = prompt->toPlainText().trimmed();
    check(prompt->isVisible() && !question.isEmpty() && attachReport->isChecked() &&
              !attachDraft->isChecked() && mock.requests == before,
          "Review must prepare only the report and wait for Send");
    auto *log = field<QTextEdit>(dock, "chatTranscript");
    click(dock, "chatSend");
    waitFor([&] { return mock.requests == before + 1 && log->toPlainText().contains("设计草稿"); },
            "Missing mock reply");
    const auto request = QJsonDocument::fromJson(mock.body).object();
    const auto messages = request["messages"].toArray();
    check(messages.size() == 2 && messages.first().toObject()["role"] == "system" &&
              messages.first().toObject()["content"].toString().contains(bits.isEmpty() ? "SIM(7)" : "Array32 FPGA") &&
              messages.last().toObject()["role"] == "user",
          "Wrong design context or unexpected history");
    const auto payload = messages.last().toObject()["content"].toString();
    const auto instructions = messages.first().toObject()["content"].toString();
    check(instructions.contains(bits.isEmpty() ? "MolFCN" : "Array32") && !instructions.contains("irregular"),
          "The request used the wrong target technology");
    check(mock.requests == before + 1 && request["model"] == "offline-model" &&
              payload.contains(question) && payload.contains(summary) && !attachReport->isChecked(),
          "Wrong model, missing report or retained attachment");
    check(mock.headers.contains("Bearer test-secret") && !mock.body.contains("test-secret") &&
              !mock.body.contains("private-draft") && !mock.body.contains("switch_2x2.qll") &&
              (bits.isEmpty() || !mock.body.toLower().contains(bits.toLower())),
          "Unselected or private data in the request");
    attachReport->setChecked(true);
}

void checkEdit(QDockWidget *dock, const QString &updated)
{
    auto *attachment = field<QCheckBox>(dock, "chatAttachReport");
    auto *review = field<QPushButton>(dock, "chatReview");
    check(!review->isEnabled() && !attachment->isEnabled() && !attachment->isChecked(),
          "A design edit left the old report available to send");

    auto *prompt = field<QPlainTextEdit>(dock, "chatPrompt");
    dock->window()->activateWindow();
    prompt->setFocus();
    qApp->processEvents();
    const auto previous = prompt->toPlainText();
    prompt->moveCursor(QTextCursor::End);
    QKeyEvent type(QEvent::KeyPress, Qt::Key_R, Qt::NoModifier, "r");
    qApp->sendEvent(prompt, &type);
    check(prompt->toPlainText() == previous + "r", "Design shortcut stole prompt input");
    QKeyEvent undo(QEvent::KeyPress, Qt::Key_Z, Qt::ControlModifier);
    qApp->sendEvent(prompt, &undo);
    check(prompt->toPlainText() == previous, "Undo escaped the prompt");

    field<QTabWidget>(dock, "chatTabs")->setCurrentIndex(2);
    click(dock, "chatRefreshDesign");
    check(review->isEnabled() && field<QPlainTextEdit>(dock, "chatReport")->toPlainText().contains(updated),
          "Refreshing the report missed the design edit");
}

template<class Editor>
Editor *openXor(TabbedMainWindow &host, QDockWidget *dock, void (Editor::*finished)(bool))
{
    auto *tabs = field<QTabBar>(&host, "editorTabs");
    auto *pages = qobject_cast<QStackedWidget *>(host.centralWidget());
    check(pages, "Missing editor stack");
    const int count = tabs->count();
    auto *source = pages->currentWidget();
    field<QTabWidget>(dock, "chatTabs")->setCurrentIndex(1);
    field<QPlainTextEdit>(dock, "chatDraft")->setPlainText(
        "module xor2(input a, input b, output y);\nassign y = a ^ b;\nendmodule");
    // Subscribe as soon as the new page is active, before the worker starts.
    QObject context;
    Editor *target = nullptr;
    bool done = false, passed = false;
    QObject::connect(pages, &QStackedWidget::currentChanged, &context, [&](int index) {
        target = qobject_cast<Editor *>(pages->widget(index));
        check(target && target != source, "Draft opened in the wrong editor");
        QObject::connect(target, finished, &context, [&](bool success) {
            passed = success;
            done = true;
        });
    });
    click(dock, "chatOpenDraft");
    check(target && tabs->count() == count + 1 && !dock->isVisible(), "Draft needs its own editor tab");
    waitFor([&] { return done; }, "XOR draft processing timed out");
    check(passed, "XOR draft processing failed");
    return target;
}

void checkDb17(TabbedMainWindow &host)
{
    auto db = qEnvironmentVariable("IFCN_SCERPA_ROOT");
    if (db.isEmpty()) {
        db = QFileInfo(QString::fromUtf8(__FILE__)).dir().absoluteFilePath("../../molfcn/SCERPA");
        if (!QFileInfo::exists(db + "/Database/17.ideal_zwitterionic/info.txt")) {
            qInfo("Skipping DB17 simulation because no local SCERPA database was found");
            return;
        }
    }
    UiScale::settings().setValue("molecular/scerpa", db);
    auto *editor = host.openMolecularTab();
    check(editor, "Cannot open DB17 design");
    editor->place("0_AND_dw", QPoint(0, 0));
    auto *dock = openSidebar(editor);
    click(dock, "chatOffline");
    auto *report = field<QPlainTextEdit>(dock, "chatReport");
    auto *review = field<QPushButton>(dock, "chatReview");
    check(review->isEnabled() && report->toPlainText().contains("AND") && !report->toPlainText().contains("DB17"),
          "Digital preview incorrectly claimed a DB17 result");

    QObject context;
    bool done = false, passed = false;
    QObject::connect(editor, &MolecularEditor::calculationFinished, &context, [&](bool success) {
        passed = success;
        done = true;
    });
    editor->runSimulation();
    waitFor([&] { return done; }, "DB17 simulation timed out");
    check(passed && QFileInfo::exists(editor->lastResult()), "Native DB17 simulation failed");
    for (auto *window : qApp->topLevelWidgets())
        if (qobject_cast<WaveformWindow *>(window)) window->close();
    check(!review->isEnabled(), "Simulation did not invalidate the digital-only report");
    click(dock, "chatRefreshDesign");
    const auto summary = report->toPlainText();
    // The digital preview also has four vectors. Check the physical result separately.
    check(review->isEnabled() && summary.contains("DB17") && summary.mid(summary.indexOf("DB17")).contains("4/4") &&
              !summary.contains(editor->lastResult()),
          "Missing DB17 verification or exposed waveform path");
    // The status bar displays the temporary waveform path.
    capture(&host, "chat-db17.png", editor->statusBar()->height());

    editor->place("0_OR_dw", QPoint(0, 0), 0);
    check(!review->isEnabled(), "Replacing the AND left the DB17 report available to send");
    click(dock, "chatRefreshDesign");
    check(review->isEnabled() && report->toPlainText().contains("OR") && !report->toPlainText().contains("DB17"),
          "A different gate inherited the AND simulation");
}
}

int main(int argc, char **argv)
{
    QTemporaryDir temp;
    check(temp.isValid(), "Cannot isolate settings");
    qputenv("XDG_CONFIG_HOME", temp.path().toUtf8());
    qputenv("XDG_DATA_HOME", temp.path().toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    QApplication app(argc, argv);
    Service mock;
    qputenv("IFCN_CHATFCN_ENDPOINT", mock.endpoint);
    qputenv("IFCN_CHATFCN_MODEL", "offline-model");
    qputenv("IFCN_CHATFCN_API_KEY", "test-secret");
    UiScale::initialize();
    UiScale::setLanguage("zh_CN");
    UiScale::setAppearance("light", 100);

    TabbedMainWindow host;
    host.resize(1580, 900);
    host.show();
    auto *tabs = field<QTabBar>(&host, "editorTabs");
    const QString path = ":/molecular/examples/switch_2x2.qll";
    auto *layout = host.openMolecularTab(path);
    check(layout && layout->layoutData().tiles.size() == 30, "Cannot open switch layout");
    const int layoutTab = tabs->currentIndex();
    auto *molChat = openSidebar(layout);
    capture(&host, "chat-molecular.png");
    review(molChat, mock);
    auto *prompt = field<QPlainTextEdit>(molChat, "chatPrompt");
    prompt->setPlainText("unsent layout question");
    click(molChat, "chatClose");
    auto *action = field<QAction>(layout, "panel_chatfcn");
    check(molChat->isHidden() && !action->isChecked(), "Close did not reset the sidebar action");
    action->trigger();
    qApp->processEvents();
    check(molChat->isVisible() && prompt->toPlainText() == "unsent layout question",
          "Reopening the assistant lost an unsent question");

    auto *array = host.openArray32Tab();
    check(array && !molChat->isVisible(), "Layout sidebar leaked into the FPGA tab");
    const int arrayTab = tabs->currentIndex();
    auto *preset = field<QComboBox>(array, "arrayProgram");
    preset->setCurrentIndex(preset->findData("mux41"));
    check(preset->currentIndex() > 0, "Missing mux41 preset");
    emit preset->activated(preset->currentIndex());
    const auto bits = array->configuration();
    auto *fpgaChat = openSidebar(array);
    review(fpgaChat, mock, bits);
    auto *input = field<QLineEdit>(array, "arrayInputs");
    input->setText("1");
    emit input->editingFinished();
    check(array->inputWord() == 1, "FPGA input edit failed");
    checkEdit(fpgaChat, "PI 0x00000001");

    tabs->setCurrentIndex(layoutTab);
    check(!fpgaChat->isVisible() && molChat->isVisible() && prompt->toPlainText() == "unsent layout question" &&
              field<QCheckBox>(molChat, "chatAttachReport")->isChecked(),
          "FPGA changes affected the layout conversation");
    layout->place("0_AND_dw", QPoint(200, 200));
    check(layout->layoutData().tiles.size() == 31, "Layout edit failed");
    checkEdit(molChat, "31 个单元");
    check(layout->load(path) && prompt->toPlainText().isEmpty() &&
              field<QTextEdit>(molChat, "chatTranscript")->toPlainText().isEmpty(),
          "Replacing the layout kept the old conversation");
    if (qEnvironmentVariableIsSet("IFCN_MOLECULAR_PYTHON")) {
        const auto original = mol::writeQll(layout->layoutData());
        auto *routed = openXor(host, molChat, &MolecularEditor::calculationFinished);
        check(routed->settings().latency.value("y") > 0 &&
                  mol::evaluate(routed->layoutData(), {"a", "b"}, {"00", "01", "10", "11"}).value("y") == "0110",
              "Wrong timing or logic in the routed SIM(7) XOR");
        check(mol::writeQll(layout->layoutData()) == original, "Routing overwrote the molecular switch");
    }

    tabs->setCurrentIndex(arrayTab);
    QPointer<QDockWidget> closed = molChat;
    emit tabs->tabCloseRequested(layoutTab);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    check(!closed && fpgaChat->isVisible(), "Closing a layout tab affected the FPGA sidebar");
    auto *target = openXor(host, fpgaChat, &Array32Editor::compilationFinished);
    check(!mol::fpga::array32DelayMismatches(target->configuration()), "Invalid compiled XOR");
    for (quint32 i = 0; i < 4; ++i)
        check((mol::fpga::evaluateArray32(target->configuration(), i) & 1u) == (i == 1 || i == 2),
              "Wrong compiled XOR truth table");
    auto *compiled = openSidebar(target);
    click(compiled, "chatOffline");
    const auto summary = field<QPlainTextEdit>(compiled, "chatReport")->toPlainText();
    check(summary.contains("4/4") && summary.contains("k + 5288"),
          "Missing verified FPGA frame count or read cycle");
    capture(&host, "chat-fpga-verified.png");
    check(array->configuration() == bits && array->inputWord() == 1, "Compilation changed the original array");
    checkDb17(host);
    check(mock.requests == 2, "Local operations contacted the model");
}
