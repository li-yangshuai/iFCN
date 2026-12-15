#ifndef TABBEDMAINWINDOW_H
#define TABBEDMAINWINDOW_H

#include <QMainWindow>
#include <QStackedWidget>
#include <QString>

class QEvent;
class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;
class MainWindow;
class QTabBar;
class QWidget;

class TabbedMainWindow : public QMainWindow
{
public:
    explicit TabbedMainWindow(QWidget *parent = nullptr);
    ~TabbedMainWindow() override;

    void openNewTab();
    void updateTabTitle(MainWindow *editor, const QString &fileName);
    MainWindow *openFileInNewTab(const QString &fileName, bool forceGateLevelMapping = false);
    MainWindow *openVerilogSourceInNewTab(const QString &sourceText,
                                          const QString &sourcePath);

private:
    void updateWindowFont();
    void alignDocumentTabs();
    MainWindow *editorAt(int index) const;
    int tabIndex(MainWindow *editor) const;
    void resizeEvent(QResizeEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    bool shouldCenterPopupWidget(QWidget *popup) const;
    void scheduleCenterPopupWidget(QWidget *popup) const;
    void centerPopupWidget(QWidget *popup) const;
    MainWindow *addEditorTab(const QString &title);

    QStackedWidget *editors;
    QTabBar *documentTabs;
    bool tabPressed = false;
};

#endif
