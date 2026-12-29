#include "ui/UiScale.h"
#include "ui/chatfcn/ChatPanel.h"
#include "ui/mainwindow/MainWindow.h"
#include "ui/mainwindow/TabbedMainWindow.h"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QKeyEvent>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabBar>
#include <QTemporaryDir>
#include <QToolButton>

namespace {
void check(bool ok, const char *reason)
{
    if (!ok) qFatal("%s", reason);
}

void settle()
{
    qApp->processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    qApp->processEvents();
}
}

int main(int argc, char **argv)
{
    QTemporaryDir dir;
    check(dir.isValid() && argc == 2, "Expected a temporary directory and an IFCN layout");
    qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
    qputenv("IFCN_NONINTERACTIVE", "1");
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QApplication app(argc, argv);
    app.setOrganizationName("iFCN-tests");
    app.setApplicationName("ChatDock");
    UiScale::initialize();

    TabbedMainWindow host(TabbedMainWindow::InitialPage::FCN);
    const auto capture = [&host](const QString &name) {
        const auto output = qEnvironmentVariable("IFCN_CHAT_SCREENSHOTS");
        if (!output.isEmpty())
            check(QDir().mkpath(output) && host.grab().save(QDir(output).filePath(name)),
                  "Cannot write ChatFCN screenshot");
    };
    host.resize(640, 480);
    host.show();
    settle();
    auto *pages = qobject_cast<QStackedWidget *>(host.centralWidget());
    auto *tabs = host.findChild<QTabBar *>("editorTabs");
    auto *owner = qobject_cast<MainWindow *>(pages->currentWidget());
    check(owner && tabs, "Missing FCN editor");
    auto *action = owner->findChild<QAction *>("panel_chatfcn");
    auto *activity = owner->findChild<QToolBar *>("activityBar");
    check(action && !action->isChecked() && activity, "ChatFCN should be closed by default");
    auto *button = qobject_cast<QToolButton *>(activity->widgetForAction(action));
    check(button && button->isVisible(), "Missing activity button on narrow screen");
    bool inMenu = false;
    for (auto *menu : owner->findChildren<QMenu *>())
        if (menu->actions().contains(action)) inMenu = true;
    check(inMenu, "Missing ChatFCN menu action");

    const QString source = "module gate(input a, input b, output y); assign y = a & b; endmodule";
    owner->setVerilogSourceContent(source);
    owner->verilogSourceEditor->moveCursor(QTextCursor::End);
    owner->verilogSourceEditor->insertPlainText("  ");
    int resets = 0;
    QObject::connect(owner, &MainWindow::documentReplaced, [&] { ++resets; });
    button->click();
    settle();
    auto *panel = owner->findChild<chatfcn::ChatPanel *>();
    check(panel && action->isChecked() && panel->isVisible(), "Assistant did not open");
    auto *dock = owner->findChild<QDockWidget *>("chatFcnDock");
    check(dock && !dock->isFloating() && dock->isAncestorOf(panel) && panel->window() == &host
              && owner->dockWidgetArea(dock) == Qt::RightDockWidgetArea,
          "Assistant must stay in the editor's right-hand dock");
    auto checkColumn = [&] {
        const auto central = owner->centralWidget->geometry();
        const auto column = dock->geometry();
        check(column.top() == central.top() && column.bottom() == central.bottom()
                  && column.left() > central.right() && column.right() >= owner->width() - 3,
              "ChatFCN must occupy the full-height rightmost column");
    };
    capture("chat-narrow.png");
    checkColumn();
    check(host.size() == QSize(640, 480), "Assistant forced the host to grow");
    auto *send = panel->findChild<QPushButton *>("chatSend");
    check(send && send->visibleRegion().boundingRect() == send->rect(),
          "Send button is clipped on narrow screens");
    auto *input = panel->findChild<QPlainTextEdit *>("chatPrompt");
    auto *picker = panel->findChild<QComboBox *>("chatModelPicker");
    auto checkComposer = [&] {
        check(input && input->isVisible() && picker && picker->isVisible(), "Missing composer controls");
        const QPoint corner = picker->mapTo(panel, QPoint());
        check(corner.y() >= input->mapTo(panel, input->rect().bottomLeft()).y() &&
                  corner.x() + picker->width() <= send->mapTo(panel, QPoint()).x() &&
                  picker->visibleRegion().boundingRect() == picker->rect(),
              "Model picker must stay below the prompt and left of Send");
    };
    checkComposer();
    host.resize(1580, 860);
    settle();
    capture("chat-wide.png");
    checkColumn();
    check(dock->width() >= 300 && dock->width() <= 500, "Unexpected assistant width");
    checkComposer();
    host.activateWindow();
    input->setFocus();
    settle();
    input->insertPlainText("AB");
    input->moveCursor(QTextCursor::Start);
    QKeyEvent erase(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
    QApplication::sendEvent(input, &erase);
    check(input->toPlainText() == "B" && !owner->findChild<QAction *>("editUndo")->isEnabled(),
          "Assistant editing leaked to the design");

    const auto draft = QString(source).replace("a & b", "a ^ b");
    auto *buffer = panel->findChild<QPlainTextEdit *>("chatDraft");
    auto *open = panel->findChild<QPushButton *>("chatOpenDraft");
    check(buffer && open, "Missing draft controls");
    buffer->setPlainText(draft);
    open->click();
    settle();
    auto *target = qobject_cast<MainWindow *>(pages->currentWidget());
    check(tabs->count() == 2 && target && target != owner && !panel->isVisible(),
          "Draft did not open in its own editor");
    check(target->verilogSourceContent() == draft && target->verilogSourcePath().isEmpty()
              && target->verilogSourceEditor->document()->isModified() && target->verilogSourceDock->isVisible(),
          "Draft must remain visible and prompt to save");
    auto *other = target->findChild<QAction *>("panel_chatfcn");
    check(other && !other->isChecked(), "A new tab inherited the old assistant");
    other->trigger();
    settle();
    auto *second = target->findChild<chatfcn::ChatPanel *>();
    check(second && second != panel && second->isVisible(), "Assistant was shared across tabs");
    tabs->setCurrentIndex(0);
    settle();
    check(!second->isVisible() && panel->isVisible() && input->toPlainText() == "B",
          "Tab switch lost the draft or showed another session");
    auto *close = panel->findChild<QPushButton *>("chatClose");
    check(close && close->isVisible(), "No sidebar close button");
    close->click();
    settle();
    check(!action->isChecked() && dock->isHidden(), "Dock close did not reset the ChatFCN action");
    action->trigger();
    settle();
    check(panel->isVisible() && !resets, "Reopening reset the conversation");
    emit panel->layoutRequested(QString::fromLocal8Bit(argv[1]));
    settle();
    auto *layout = qobject_cast<MainWindow *>(pages->currentWidget());
    check(tabs->count() == 3 && layout && layout != owner && !layout->currentFilePath().isEmpty()
              && !panel->isVisible(), "Layout did not open in a separate tab");
    check(owner->verilogSourceContent() == source + "  " && owner->verilogSourceEditor->document()->isModified(),
          "A ChatFCN operation overwrote the original unsaved source");
    tabs->setCurrentIndex(0);
    settle();
    owner->verilogSourceEditor->insertPlainText(" ");
    check(resets == 0, "An ordinary source edit reset the conversation");
    owner->loadFile(QString::fromLocal8Bit(argv[1]), false);
    settle();
    capture("chat-mapped.png");
    checkColumn();
    check(owner->circuitSchematicDock->isVisible() && owner->circuitSchematicDock->geometry().right() < dock->x(),
          "Wide layout did not preserve the inspector next to ChatFCN");
    host.resize(960, 640);
    settle();
    checkColumn();
    check(!owner->circuitSchematicDock->isVisible(), "Narrow layout did not fold the inspector");
    check(resets == 1 && input->toPlainText().isEmpty(), "Replacing a design retained assistant data");
    owner->findChild<QAction *>("resetWorkspace")->trigger();
    settle();
    check(!panel->isVisible() && !action->isChecked(), "Reset failed to hide the assistant");
}
