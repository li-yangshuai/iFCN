#pragma once

#include <QMainWindow>

class QBoxLayout;
class QLabel;
class QPushButton;
class QScrollArea;
class QVBoxLayout;
class TabbedMainWindow;

// The start tab owns no circuit, scene or device library.
class DesignHome final : public QMainWindow
{
    Q_OBJECT
public:
    DesignHome(TabbedMainWindow *host, QWidget *parent);
    QWidget *tabSlot() const { return tabs; }
    void refresh();

protected:
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void reflow();
    void openFile();
    TabbedMainWindow *host;
    QWidget *tabs;
    QWidget *content;
    QScrollArea *scroll;
    QVBoxLayout *column;
    QBoxLayout *families;
    QLabel *logo, *hint;
    QList<QPushButton *> recent;
    int scale = 0;
};
