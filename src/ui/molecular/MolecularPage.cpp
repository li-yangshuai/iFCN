#include "MolecularPage.h"
#include "ui/UiScale.h"
#include "ui/chatfcn/ChatPanel.h"
#include "ui/mainwindow/WorkbenchIcons.h"
#include "ui/mainwindow/DesignFile.h"
#include "ui/widgets/PreferencesDialog.h"
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDockWidget>
#include <QFileDialog>
#include <QKeyEvent>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSaveFile>
#include <QToolBar>
#include <stdexcept>

MolecularPage::MolecularPage(QWidget *parent) : QMainWindow(parent, Qt::Widget)
{
    setWindowFlags(Qt::Widget);
    menuBar()->hide();
}

void MolecularPage::setupChat(QMenu *tools, QToolBar *bar, QAction *inspector, int threshold,
                              const QList<QAction *> &editActions, QWidget *library)
{
    designInspector = inspector;
    inspectorThreshold = threshold;
    libraryPane = library;

    chatAction = tools->addAction(QStringLiteral("ChatFCN"));
    chatAction->setObjectName("panel_chatfcn");
    chatAction->setCheckable(true);
    WorkbenchIcons::line(chatAction,
                         "M5 3h14q2 0 2 2v10q0 2-2 2h-8l-6 4v-4q-2 0-2-2V5q0-2 2-2zM7 8h10M7 12h7");
    bar->addAction(chatAction);
    centralWidget()->installEventFilter(this);
    connect(chatAction, &QAction::toggled, this, &MolecularPage::toggleChat);
    connect(inspector, &QAction::triggered, this, [this](bool open) {
        if (open && designInspector->property("compact").toBool())
            chatAction->setChecked(false);
    });

    // Keep text undo and deletion local to the composer and draft. Grouping
    // preserves the enabled state supplied by the undo stack and selection.
    auto *edits = new QActionGroup(this);
    edits->setExclusive(false);
    for (auto *action : editActions)
        edits->addAction(action);
    connect(qApp, &QApplication::focusChanged, edits, [this, edits](QWidget *, QWidget *next) {
        if (chatDock && next && !qobject_cast<QMenu *>(next))
            edits->setEnabled(!chatDock->isAncestorOf(next));
    });
    connect(chatAction, &QAction::toggled, edits, [edits](bool open) {
        if (!open)
            edits->setEnabled(true);
    });
}

void MolecularPage::toggleChat(bool visible)
{
    if (!visible) {
        if (!chatDock)
            return;
        if (auto *focus = QApplication::focusWidget(); focus && chatDock->isAncestorOf(focus))
            centralWidget()->setFocus();
        chatDock->hide();
        return;
    }
    const int preferred = chatDock ? chatDock->width()
                                   : qBound(380, UiScale::px(410, UiScale::workspacePercent(size())), 460);
    if (!chatDock) {
        auto *panel = chatfcn::ChatPanel::createDock(this, chatAction, chatDock);
        connect(this, &MolecularPage::documentReplaced, panel, &chatfcn::ChatPanel::resetDocument);
        addDockWidget(Qt::RightDockWidgetArea, chatDock);
    }
    const int column = qBound(300, preferred, qMax(300, width() - 330));
    fitPanels(width() - column, true);
    chatDock->show();
    resizeDocks({chatDock}, {column}, Qt::Horizontal);
    auto *prompt = chatDock->findChild<QPlainTextEdit *>("chatPrompt");
    if (prompt && prompt->isVisible())
        prompt->setFocus();
}

void MolecularPage::fitPanels(int available, bool openingChat)
{
    const bool compact = available < inspectorThreshold;
    const auto previous = designInspector->property("compact");
    if (openingChat || !previous.isValid() || previous.toBool() != compact)
        PreferencesDialog::fitInspector(designInspector, !compact);
    if (libraryPane) {
        const int needed = libraryPane->minimumSizeHint().width() + 140;
        libraryPane->setVisible(!chatAction->isChecked() || available >= needed);
    }
}

bool MolecularPage::eventFilter(QObject *watched, QEvent *event)
{
    // Dock drags resize the central splitter independently of the window.
    if (watched == centralWidget() && event->type() == QEvent::Resize)
        fitPanels(centralWidget()->width());
    if (watched == chatDock) {
        if (event->type() == QEvent::Close)
            chatAction->setChecked(false);
        if (event->type() == QEvent::ShortcutOverride) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_F || key->key() == Qt::Key_R || key->key() == Qt::Key_F5) {
                key->accept();
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

QString MolecularPage::savePath(QWidget *parent, const QString &title, const QString &suggested,
                                const QString &filter, const QString &suffix)
{
    QFileDialog dialog(parent, title, suggested, filter);
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setDefaultSuffix(suffix);
    if (dialog.exec() != QDialog::Accepted)
        return {};
    const auto path = dialog.selectedFiles().value(0);
    if (path.isEmpty() || path.endsWith("." + suffix, Qt::CaseInsensitive))
        return path;

    // A typed dotted name can suppress defaultSuffix. In this case the
    // native dialog has not confirmed replacement of the actual destination.
    const auto destination = path + "." + suffix;
    return DesignFile::confirmReplacement(parent, destination) ? destination : QString();
}

void MolecularPage::persist(const QString &path, const QByteArray &contents)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size() || !file.commit())
        throw std::runtime_error(QString("%1 — %2").arg(path, file.errorString()).toStdString());
}

void MolecularPage::closeEvent(QCloseEvent *e)
{
    if (maybeSave())
        e->accept();
    else
        e->ignore();
}
