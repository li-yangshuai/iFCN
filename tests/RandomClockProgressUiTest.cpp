#include "ui/UiScale.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"

#include <QApplication>
#include <QDockWidget>
#include <QEventLoop>
#include <QFile>
#include <QKeyEvent>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <cassert>

int main(int argc, char **argv)
{
    QTemporaryDir directory;
    assert(directory.isValid());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory.path());
    qputenv("XDG_CONFIG_HOME", directory.path().toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    QApplication app(argc, argv);
    app.setStyle("Fusion");
    UiScale::settings().setValue("appearance/zoom", 150);
    // Exercise the persisted choice to show the editor while working on source.
    UiScale::settings().setValue("panels/source", true);
    UiScale::initialize();
    QFile source(directory.filePath("example.v"));
    assert(source.open(QIODevice::WriteOnly));
    source.write("module example(input a, input b, output y); assign y=a&b; endmodule\n");
    source.close();

    TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
    host.resize(640, 480);
    host.show();
    QApplication::processEvents();
    auto *editor = host.openFileInNewTab(source.fileName());
    QApplication::processEvents();
    assert(editor && editor->verilogSourceDock->isVisible());
    auto *code = editor->verilogSourceEditor;
    code->setFocus();
    code->moveCursor(QTextCursor::End);
    code->insertPlainText("// source edit\n");
    QKeyEvent save(QEvent::KeyPress, Qt::Key_S, Qt::ControlModifier);
    QApplication::sendEvent(code, &save);
    assert(source.open(QIODevice::ReadOnly));
    assert(source.readAll() == code->toPlainText().toUtf8());
    assert(!code->document()->isModified());
    source.close();

    auto *status = editor->customStatusBar;
    status->startOperation("Search", "Preparing");
    auto *bar = status->findChild<QProgressBar *>("operationProgress");
    auto *count = status->findChild<QLabel *>("operationCount");
    assert(bar && count && bar->maximum() == 0 && count->isHidden());
    LayoutOptions options;
    status->updateOperation("Evaluating", 1, options.maxAttempts);
    auto *timer = status->findChild<QTimer *>(QString(), Qt::FindDirectChildrenOnly);
    assert(timer && timer->isActive());
    for (int i = 0; i < 30; ++i)
        QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection);
    assert(bar->maximum() == 200 && bar->value() == 1 && count->text() == "1 / 200");
    status->failOperation("Stopped");
    assert(!bar->isVisible());
    status->addMessage("Edited");
    assert(status->findChild<QLabel *>("statusBadge")->property("state") == "ready");

    options.method = LayoutMethod::Irregular;
    options.maxAttempts = 16;
    options.timeBudgetSeconds = 10;
    QEventLoop loop;
    auto *handler = editor->layoutHandler();
    bool finished = false, refining = false;
    int completed = -1;
    QObject::connect(handler, &VerilogHandler::operationProgress, &loop,
                     [&](const QString &, int current, int total) {
        assert(bar->maximum() == total);
        if (total == 0) {
            assert(count->isHidden());
            if (completed == options.maxAttempts) refining = true;
        } else {
            assert(total == options.maxAttempts && current == completed + 1);
            assert(bar->value() == current && !count->isHidden());
            completed = current;
        }
    });
    QObject::connect(handler, &VerilogHandler::operationFinished, &loop, [&] {
        finished = true;
        loop.quit();
    });
    QObject::connect(handler, &VerilogHandler::operationFailed, &loop, [](const QString &error) {
        qFatal("Random clocking failed: %s", qPrintable(error));
    });
    handler->runLayout(source.fileName(), options);
    assert(!finished && !editor->placeRouteButton->isEnabled());
    assert(editor->schematicTabs->isTabEnabled(0) && !editor->schematicTabs->isTabEnabled(1));
    // Incomplete changes in the editor must not replace the submitted netlist.
    const auto submitted = code->toPlainText();
    code->setPlainText("module incomplete;");
    QTimer::singleShot(15000, &loop, &QEventLoop::quit);
    loop.exec();
    QApplication::processEvents();
    assert(finished && refining && completed == options.maxAttempts);
    assert(editor->schematicTabs->isTabEnabled(0) && editor->schematicTabs->isTabEnabled(1));
    assert(editor->schematicTabs->currentIndex() == 0);
    code->setPlainText(submitted);
    assert(!bar->isVisible() && editor->placeRouteButton->isEnabled());
    assert(editor->verilogSourceDock->isHidden() && editor->view->width() > 500);
    assert(editor->currentFilePath().endsWith(".ifcn"));
    host.resize(1280, 750);
    UiScale::setPercent(100);
    QApplication::processEvents();
    assert(editor->verilogSourceDock->isHidden());
    assert(editor->circuitSchematicDock->isVisible() && editor->layoutInfoDock->isVisible());
    assert(editor->view->width() > host.width() / 2);
    editor->findChild<QAction *>("panel_source")->trigger();
    assert(editor->verilogSourceDock->isVisible() && editor->verilogSourceContent() == code->toPlainText());
    // Closing a tab mid-search must stop its worker without applying a result.
    auto *other = host.openFileInNewTab(source.fileName());
    other->layoutHandler()->runLayout(source.fileName(), options);
    delete other;
}
