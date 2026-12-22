#pragma once

#include <QObject>
#include <QPointer>
#include <functional>

class QAction;
class QSystemTrayIcon;
class QTimer;
class QWidget;

// Created only for the interactive desktop workspace. Task dialogs are shown
// asynchronously, so hiding one does not end a nested QDialog::exec() loop.
class DesktopTray final : public QObject
{
    Q_OBJECT
public:
    explicit DesktopTray(QWidget *window);
    static bool closeForExit(QWidget *window);
    static void beginTask(QWidget *dialog);
    static void endTask(QWidget *dialog, bool success);
    static void whenVisible(QWidget *owner, std::function<void()> show);

private:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void restore();
    void quit();
    void updateLabels();

    QWidget *host;
    QSystemTrayIcon *icon;
    QAction *openAction, *quitAction;
    QPointer<QWidget> task, hiddenDialog;
    QTimer *trayCheck;
    bool closing = false, background = false, quitOnClose = true, notified = false;
    std::function<void()> pending;
};
