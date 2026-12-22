#pragma once
#include <QDialog>
#include <QList>

class QAction;
class QMenu;

class PreferencesDialog final : public QDialog
{
public:
    PreferencesDialog(QWidget *editor, const QList<QAction *> &panels = {});
    static QAction *addToEditMenu(QWidget *editor, QMenu *edit, const QList<QAction *> &panels = {});
    static void installShortcut(QWidget *window);
    static QAction *addInspector(QMenu *view, QWidget *panel, const QString &name);
    static void fitInspector(QAction *action, bool hasRoom);
};
