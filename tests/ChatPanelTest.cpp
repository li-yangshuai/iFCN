#include "ChatTestService.h"
#include "ui/chatfcn/ChatPanel.h"
#include "ui/chatfcn/Experiment.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/UiScale.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QTimer>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QThread>
#include <cassert>

namespace {
template<typename Predicate>
void waitFor(Predicate ready)
{
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready()) {
        assert(elapsed.elapsed() < 25000);
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(3);
    }
}
}

int main(int argc, char **argv)
{
    QTemporaryDir temp;
    assert(temp.isValid());
    qputenv("XDG_CONFIG_HOME", temp.path().toUtf8());
    qputenv("XDG_DATA_HOME", temp.path().toUtf8());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    QApplication app(argc, argv);
    UiScale::initialize();
    UiScale::setLanguage("en");
    Service mock;
    qputenv("IFCN_CHATFCN_ENDPOINT", mock.endpoint);
    qputenv("IFCN_CHATFCN_MODEL", "offline-model");
    qputenv("IFCN_CHATFCN_API_KEY", "test-secret");

    MainWindow editor;
    editor.disableStartupRestore();
    const QString source = "module xor2(input a, input b, output y);\nassign y = a ^ b;\nendmodule";
    editor.setVerilogSourceContent(source + "\n// private-editor");
    chatfcn::ChatPanel panel(&editor);
    panel.show();
    auto *prompt = panel.findChild<QPlainTextEdit *>("chatPrompt");
    auto *draft = panel.findChild<QPlainTextEdit *>("chatDraft");
    auto *report = panel.findChild<QPlainTextEdit *>("chatReport");
    auto *log = panel.findChild<QTextEdit *>("chatTranscript");
    auto *job = panel.findChild<chatfcn::Experiment *>();
    const auto button = [&](const char *id) {
        auto *b = panel.findChild<QPushButton *>(id);
        assert(b);
        return b;
    };
    const auto click = [&](const char *id) {
        auto *b = button(id);
        assert(b->isEnabled());
        b->click();
    };
    const auto run = [&](const char *id) {
        click(id);
        waitFor([&] { return !job->busy(); });
        assert(!report->toPlainText().isEmpty());
    };

    // Saving another model must populate the quick switcher on the same tab.
    auto *models = panel.findChild<QComboBox *>("chatModelPicker");
    assert(models && models->currentData() == "offline-model");
    QTimer::singleShot(0, [] {
        auto *dialog = QApplication::activeModalWidget();
        dialog->findChild<QComboBox *>("chatModelName")->setEditText("offline-model-2");
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
    });
    click("chatSettings");
    assert(models->currentData() == "offline-model-2" && models->itemData(1) == "offline-model");
    models->setCurrentIndex(1);
    emit models->activated(1);
    assert(models->currentData() == "offline-model");
    auto *attach = panel.findChild<QCheckBox *>("chatAttachDraft");
    click("chatGenerate");
    assert(!prompt->toPlainText().isEmpty() && mock.requests == 0);
    click("chatExplain");
    assert(attach->isChecked() && draft->toPlainText() == editor.verilogSourceContent());
    run("chatOffline");
    assert(mock.requests == 0 && draft->toPlainText() == source && !attach->isChecked());
    assert(!report->toPlainText().contains("private-editor"));
    panel.resetDocument();
    click("chatLoadEditor");
    assert(draft->toPlainText() == editor.verilogSourceContent());
    draft->setPlainText(source);
    click("chatPin");
    const QString bad = QString(source).replace('^', '|');
    const auto respond = [&](const QString &text) {
        const QJsonObject msg{{"content", text}};
        const QJsonArray choices{QJsonObject{{"message", msg}}};
        mock.answer = QJsonDocument(QJsonObject{{"choices", choices}}).toJson();
        click("chatSend");
        const auto parts = text.split("```");
        waitFor([&] { return log->toPlainText().contains(parts.first().trimmed()); });
        if (parts.size() == 3) {
            assert(log->toPlainText().contains(parts.at(1).section('\n', 1).trimmed()));
            assert(!log->toPlainText().contains("```"));
        }
    };
    prompt->setPlainText("Make a gate");
    respond("Draft\n```verilog\n" + bad + "\n```");
    assert(!mock.body.contains("private-editor") && !mock.body.contains("module xor2"));
    assert(QJsonDocument::fromJson(mock.body).object()["model"] == "offline-model");
    assert(!mock.body.contains("test-secret") && mock.headers.contains("Bearer test-secret"));
    assert(draft->toPlainText() == source);
    click("chatUseReply");
    assert(draft->toPlainText() == bad);
    run("chatInspect");
    assert(report->toPlainText().contains("Not equivalent"));
    click("chatReview");
    assert(mock.requests == 1 && !prompt->toPlainText().isEmpty());
    respond("Repair\n```verilog\n" + source + "\n```");
    assert(mock.body.contains("Not equivalent") && mock.body.contains("a | b"));
    assert(!mock.body.contains("private-editor"));
    click("chatUseReply");
    assert(!button("chatReview")->isEnabled());
    assert(draft->toPlainText() == source);
    run("chatRun");
    assert(report->toPlainText().contains("4/4") && report->toPlainText().contains("equivalent to reference"));
    QString path;
    QObject::connect(&panel, &chatfcn::ChatPanel::layoutRequested, [&](const QString &value) { path = value; });
    click("chatLayout");
    assert(QFileInfo(path).isFile() && path.endsWith(".ifcn") && button("chatWave")->isEnabled());
    QFile file(QFileInfo(path).absoluteDir().filePath("../report.json"));
    assert(file.open(QIODevice::ReadOnly));
    const auto saved = file.readAll();
    assert(!saved.contains("test-secret") && !saved.contains("private-editor"));
    assert(editor.verilogSourceContent().endsWith("private-editor"));

    prompt->setPlainText("New question");
    respond("No code");
    assert(!mock.body.contains("4/4") && !mock.body.contains("a | b") && !mock.body.contains("a ^ b"));
    assert(button("chatUseReply")->isHidden());
    click("chatRun");
    panel.resetDocument();
    assert(!job->busy() && report->toPlainText().isEmpty() && draft->toPlainText().isEmpty());
    assert(!button("chatLayout")->isEnabled() && !button("chatReview")->isEnabled());
    assert(log->toPlainText().isEmpty() && prompt->toPlainText().isEmpty());
}
