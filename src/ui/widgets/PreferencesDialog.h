#pragma once
#include <QDialog>
#include <QList>

class MainWindow;
class QAction;

class PreferencesDialog final : public QDialog
{
public:
    PreferencesDialog(MainWindow *editor, const QList<QAction *> &panels);
};
