#pragma once

#include "ui/PreviewMode.h"
#include <QWidget>

class QMenu;
class QActionGroup;
class QAction;
class QToolButton;

// The editor owns its preview actions. Only the document tab bar is shared.
class PreviewSelector final : public QWidget
{
    Q_OBJECT
public:
    PreviewSelector(QWidget *slot, QMenu *viewMenu);
    int fitToTabRow(int height, const QFont &text);
    void setGatesOnly(bool enabled);

signals:
    void modeSelected(PreviewMode mode);

private:
    QWidget *choices;
    QToolButton *compact;
    QActionGroup *group;
    QAction *previousMode = nullptr;
};
