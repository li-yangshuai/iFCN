#include "DesktopTray.h"
#include "ui/UiScale.h"

#include <QApplication>
#include <QCloseEvent>
#include <QMenu>
#include <QMessageBox>
#include <QScopedValueRollback>
#include <QSettings>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QWidget>
#include <utility>

namespace {
constexpr auto t = UiScale::bilingual;

DesktopTray *trayFor(QWidget *page)
{
    return page ? page->window()->findChild<DesktopTray *>(QString(), Qt::FindDirectChildrenOnly) : nullptr;
}
}

DesktopTray::DesktopTray(QWidget *window)
    : QObject(window), host(window), icon(new QSystemTrayIcon(this)), trayCheck(new QTimer(this))
{
    icon->setIcon(host->windowIcon().isNull() ? QIcon(":/icons/ifcn-small.png") : host->windowIcon());
    auto *menu = new QMenu(host);
    openAction = menu->addAction(QString(), this, &DesktopTray::restore);
    openAction->setObjectName("trayOpen");
    menu->addSeparator();
    quitAction = menu->addAction(QString(), this, &DesktopTray::quit);
    quitAction->setObjectName("trayQuit");
    icon->setContextMenu(menu);
    updateLabels();
    UiScale::onLanguageChanged(this, [this] { updateLabels(); });
    connect(icon, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
            restore();
    });
    connect(icon, &QSystemTrayIcon::messageClicked, this, &DesktopTray::restore);
    // Never leave the workspace unreachable if the desktop loses its tray.
    connect(trayCheck, &QTimer::timeout, this, [this] {
        if (!QSystemTrayIcon::isSystemTrayAvailable()) restore();
    });
    host->installEventFilter(this);
}

void DesktopTray::updateLabels()
{
    openAction->setText(t("Open iFCN", "打开 iFCN"));
    quitAction->setText(t("Quit iFCN", "退出 iFCN"));
    icon->setToolTip(task ? t("iFCN · Task running", "iFCN · 任务运行中") : QStringLiteral("iFCN"));
}

void DesktopTray::beginTask(QWidget *dialog)
{
    if (auto *tray = trayFor(dialog->parentWidget())) {
        tray->task = dialog;
        dialog->installEventFilter(tray);
        tray->updateLabels();
    }
}

void DesktopTray::endTask(QWidget *dialog, bool success)
{
    auto *tray = trayFor(dialog->parentWidget());
    if (!tray || tray->task != dialog) return;
    dialog->removeEventFilter(tray);
    tray->task.clear();
    tray->updateLabels();
    if (tray->background)
        tray->icon->showMessage("iFCN", success ? t("Task complete. Open iFCN to see the result.", "任务完成，打开 iFCN 查看结果。")
                                                : t("Task stopped. Open iFCN for details.", "任务已停止，打开 iFCN 查看详情。"),
                                success ? QSystemTrayIcon::Information : QSystemTrayIcon::Warning);
}

void DesktopTray::whenVisible(QWidget *owner, std::function<void()> show)
{
    auto *tray = trayFor(owner);
    if (tray && tray->background) {
        tray->pending = [guard = QPointer<QWidget>(owner), show = std::move(show)] {
            if (guard) show();
        };
    } else {
        show();
    }
}

bool DesktopTray::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() != QEvent::Close || closing || (watched != host && watched != task) ||
        !UiScale::settings().value("general/closeToTray", true).toBool())
        return false;
#ifndef QT_NO_SESSIONMANAGER
    if (qApp->isSavingSession()) return false;
#endif
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return false;
    event->ignore();
    if (background) return true;
    if (auto *modal = QApplication::activeModalWidget(); modal && modal != task) {
        modal->raise();
        modal->activateWindow();
        return true;
    }
    icon->show();
    if (!icon->isVisible()) return false;
    background = true;
    quitOnClose = QApplication::quitOnLastWindowClosed();
    QApplication::setQuitOnLastWindowClosed(false);
    if (task && task->isVisible()) {
        hiddenDialog = task;
        task->hide();
    }
    host->hide();
    trayCheck->start(5000);
    if (!notified) {
        notified = true;
        icon->showMessage("iFCN", t("iFCN is still running. Use the tray icon to reopen or quit.",
                                    "iFCN 正在后台运行。可通过托盘图标重新打开或退出。"));
    }
    return true;
}

void DesktopTray::restore()
{
    if (background) {
        trayCheck->stop();
        background = false;
        host->show();
        if (hiddenDialog) hiddenDialog->show();
        hiddenDialog.clear();
        QApplication::setQuitOnLastWindowClosed(quitOnClose);
        icon->hide();
    }
    auto *front = QApplication::activeModalWidget();
    if (!front) front = host;
    front->setWindowState(front->windowState() & ~Qt::WindowMinimized);
    front->raise();
    front->activateWindow();
    if (auto show = std::exchange(pending, {})) show();
}

// Explicit quit and update/restart must still run the host's per-tab save checks.
bool DesktopTray::closeForExit(QWidget *window)
{
    auto *host = window->window();
    auto *tray = trayFor(host);
    if (tray) {
        if (tray->closing) return false;
        tray->restore();
        if (tray->task) {
            // Progress dialogs can finish and be deleted at any moment.
            auto *notice = new QMessageBox(QMessageBox::Information, "iFCN",
                t("Finish or cancel the running task before quitting.", "请先完成或取消正在运行的任务，再退出。"),
                QMessageBox::Ok, tray->task);
            notice->setAttribute(Qt::WA_DeleteOnClose);
            notice->open();
            return false;
        }
    }
    // The caller only quits once an installer has started or the user has
    // confirmed an explicit exit. A failed launch must be able to reopen iFCN.
    const bool quitOnClose = QApplication::quitOnLastWindowClosed();
    QApplication::setQuitOnLastWindowClosed(false);
    bool closed;
    if (tray) {
        QScopedValueRollback<bool> guard(tray->closing, true);
        closed = host->close();
    } else {
        closed = host->close();
    }
    QApplication::setQuitOnLastWindowClosed(quitOnClose);
    return closed;
}

void DesktopTray::quit()
{
    if (closeForExit(host)) QApplication::quit();
}
