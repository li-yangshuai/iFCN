#pragma once

#include <QDialog>
#include <QList>

class QComboBox;
class QLabel;
class QListView;
class QScrollArea;
class QTimer;

class AlgorithmReferencesDialog final : public QDialog
{
    Q_OBJECT
public:
    explicit AlgorithmReferencesDialog(QWidget *parent = nullptr);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void updateNavigation();
    void jumpTo(int row);
    void selectRow(int row);

    QWidget *sidebar;
    QWidget *compactBar;
    QComboBox *navigator;
    QListView *timeline;
    QScrollArea *reader;
    QTimer *reflow;
    QList<QLabel *> headings;
};
