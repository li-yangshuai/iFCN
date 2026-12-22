#include "ui/UiScale.h"
#include "ui/widgets/DesktopTray.h"
#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDialog>
#include <QMessageBox>
#include <QSettings>
#include <QSystemTrayIcon>
#include <QTemporaryDir>
#include <QTimer>

namespace {
void check(bool ok, const char *error)
{
    if (!ok) qFatal("%s", error);
}

class Window final : public QWidget
{
public:
    bool allowExit = false;
    int prompts = 0;
    void closeEvent(QCloseEvent *event) override
    {
        ++prompts;
        event->setAccepted(allowExit);
    }
};
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir work;
    check(work.isValid(), "Could not create test preferences.");
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, work.path());
    UiScale::initialize();
    Window host;
    QWidget page(&host);
    new DesktopTray(&host);
    auto *open = host.findChild<QAction *>("trayOpen");
    auto *quit = host.findChild<QAction *>("trayQuit");
    auto *icon = host.findChild<QSystemTrayIcon *>();
    check(open && quit && icon, "Missing tray controls.");
    host.show();
    app.processEvents();

    // Check the actual close path even on a headless CI runner.
    UiScale::settings().setValue("general/closeToTray", false);
    check(!host.close() && host.prompts == 1 && host.isVisible(), "Preference ignored.");
    UiScale::settings().setValue("general/closeToTray", true);
    check(!DesktopTray::closeForExit(&page) && host.prompts == 2 && host.isVisible(),
          "Updating from an editor tab must honor a canceled save on the host.");
    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        host.allowExit = true;
        check(host.close() && host.prompts == 3 && !icon->isVisible(), "Hidden without a system tray.");
        return 0;
    }

    // Also run directly under a desktop with a tray (e.g. Xvfb + stalonetray).
    QDialog dialog(&page);
    dialog.setWindowModality(Qt::WindowModal);
    dialog.show();
    DesktopTray::beginTask(&dialog);
    app.processEvents();
    check(!DesktopTray::closeForExit(&page) && host.prompts == 2, "Restart interrupted a running task.");
    auto *notice = dialog.findChild<QMessageBox *>();
    check(notice && notice->isVisible(), "No reason given for deferring restart.");
    notice->accept();
    app.processEvents();
    check(!dialog.close() && !dialog.isVisible() && !host.isVisible() && icon->isVisible(),
          "Closing a task canceled it or left windows on screen.");
    check(!app.quitOnLastWindowClosed() && host.prompts == 2, "Hiding attempted to quit.");
    bool presented = false;
    DesktopTray::whenVisible(&page, [&] { presented = true; });
    DesktopTray::endTask(&dialog, true);
    check(!presented && !host.isVisible(), "Completion interrupted background mode.");
    open->trigger();
    app.processEvents();
    check(presented && host.isVisible() && dialog.isVisible() && !icon->isVisible() &&
              app.quitOnLastWindowClosed(), "Failed to restore task and desktop close policy.");
    check(dialog.close() && host.isVisible(), "Completed task still intercepts the close button.");
    check(!host.close() && !host.isVisible() && icon->isVisible(), "Main window did not enter the tray.");
    quit->trigger();
    check(host.isVisible() && host.prompts == 3, "Canceling a save while quitting must restore the workspace.");
    host.allowExit = true;
    host.close();
    QTimer::singleShot(0, quit, &QAction::trigger);
    QTimer::singleShot(3000, &app, [] { qFatal("Tray quit did not exit."); });
    const auto result = app.exec();
    check(!host.isVisible() && host.prompts == 4 && !icon->isVisible(), "Quit did not close normally.");
    return result;
}
